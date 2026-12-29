#!/bin/sh
# Brings up the USB network link to the camera dongle for one CarPlay process.
# Started in the background by babycam_start.sh. usage: babycam_link.sh <dio pid>
#
# Touches only an interface that carries the dongle's own MAC address, never by
# name or number: ecm0/ecm1 belong to the car's modem. Starts the driver only
# after both of those exist, so the dongle can never be given their names.
# Everything here lives in RAM; a restart of the MMI removes it.
PATH=/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin:$PATH
export PATH
unset LD_PRELOAD
H=${0%/*}
PID=${1:-}
case $PID in ''|*[!0-9]*|0|1) exit 2 ;; esac
. "$H/babycam.env" || exit 1
LOG=${BABYCAM_LOG:-/tmp/babycam.log}
PPS=${BABYCAM_PPS:-/ramdisk/pps/device}
DRV=${BABYCAM_DRIVER:-/lib/dll/devnp-ecm.so}
OWNED=${BABYCAM_OWNED:-/tmp/babycam_link}          # "bus.dev" the current interface was made for
W=${BABYCAM_LINK_WAIT:-3}
MAC=02:00:00:ba:bc:02
log() { echo "[link] $*" >> "$LOG"; }
once() { [ "$said" = "$*" ] || { said=$*; log "$*"; }; }

# PPS objects are live, not plain files: "read" on one gets nothing in the car
# (it asks for one byte at a time). cat takes the whole object at once.
# Prints "seen" for any USB device listed and "bus.dev" (decimal) for the dongle.
from_pps() {
    for f in "$PPS"/usb-*; do
        cat "$f" 2>/dev/null | {
            b= d= v= p= s= k=0
            while read -r l; do
                case $l in
                    busno::*) b=${l#*::} ;;
                    devno::*) d=${l#*::} ;;
                    vendor_id::*) v=${l#*::}; echo seen ;;
                    product_id::*) p=${l#*::} ;;
                    serial_number::*) s=${l#*::} ;;
                    stackno::*) k=${l#*::} ;;
                esac
            done
            [ "$k.$v.$p.$s" = 0.0x1d6b.0x0104.bc0001 ] && num "$b" "$d"
        }
    done
}
# The same from the car's usb tool, used only when PPS lists no USB device at all.
from_usb() {
    usb -vvv 2>/dev/null | {
        b= d= v= p=
        while read -r w x y z q; do
            case "$w $x" in
                "USB "[0-9]*) [ -n "$y" ] && { b=$x; d=; } ;;
                "Device Address") d=$z v= p= ;;
                "Vendor :") v=$y ;;
                "Product :") p=$y ;;
                "Serial Number") [ "$v.$p.$z" = 0x1d6b.0x0104.bc0001 ] && num "$b" "$d" ;;
            esac
        done
    }
}
num() { case $1$2 in *[!0-9abcdefx]*) ;; *) [ -n "$1" ] && [ -n "$2" ] && echo "$(($1)).$(($2))" ;; esac; }
dongle() {
    r=`from_pps`
    [ -n "$r" ] || r=`from_usb`
    for x in $r; do case $x in [0-9]*.[0-9]*) echo "$x"; return ;; esac; done
}
# name of the interface with the dongle's MAC, or nothing
iface() {
    ifconfig -a 2>/dev/null | while read -r a b c; do
        case $a in
            [a-z]*[0-9]:) n=${a%:} ;;
            address:) [ "$b" = $MAC ] && { echo "$n"; break; } ;;
        esac
    done
}
modem_up() { ifconfig ecm0 >/dev/null 2>&1 && ifconfig ecm1 >/dev/null 2>&1; }
ours_ok() { case $1 in ecm0|ecm1) return 1 ;; ecm[0-9]*) return 0 ;; *) return 1 ;; esac; }
drop() { ours_ok "$1" && { log "removing $1"; ifconfig "$1" destroy >> "$LOG" 2>&1; }; rm -f "$OWNED"; }

said= tried= n=0 gone=0
log "started for CarPlay process $PID"
while kill -0 "$PID" 2>/dev/null; do
    D=`dongle`; I=`iface`; O=
    [ -r "$OWNED" ] && read -r O < "$OWNED"
    if [ -z "$D" ]; then
        # Give the driver a few seconds to notice the unplug itself.
        gone=$((gone+1)); tried= n=0
        [ -n "$I" ] && [ $gone -ge 3 ] && drop "$I"
        [ "$said" = "dongle not plugged in" ] || log "USB devices listed: "`from_pps | grep -c seen`
        once "dongle not plugged in"
    elif [ -n "$I" ] && [ "$O" = "$D" ]; then
        gone=0
        ours_ok "$I" || { once "unexpected interface name $I, leaving it alone"; sleep "$W"; continue; }
        case `ifconfig "$I" 2>/dev/null` in
            *"inet $BABYCAM_LINK_IP "*) once "link up on $I" ;;
            *) ifconfig "$I" "$BABYCAM_LINK_IP" netmask 255.255.255.0 up >> "$LOG" 2>&1 ;;
        esac
    elif [ -n "$I" ]; then
        gone=0; drop "$I"                           # left over from before a replug
    elif ! modem_up; then
        gone=0; once "waiting for the car's modem to come up first"
    else
        gone=0
        [ "$tried" = "$D" ] || { tried=$D; n=0; }
        if [ $n -lt 2 ]; then
            n=$((n+1)); echo "$D" > "$OWNED"
            log "starting driver for USB device $D (try $n)"
            mount -Tio-pkt -opath=/dev/io-usb/io-usb,busnum=${D%.*},devnum=${D#*.} "$DRV" >> "$LOG" 2>&1 || log "mount failed"
        else
            once "driver did not accept the dongle; replug it to try again"
        fi
    fi
    sleep "$W"
done
