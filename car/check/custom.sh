#!/bin/sh
# M.I.B. -> Advanced Settings -> Run Custom Script. Baby camera: CHECK ONLY.
# Reads the MMI's USB and network state and saves it to <card>/babycam_check/NNN/.
# Installs nothing, starts no driver, changes nothing on the MMI, does not restart it.
# QNX 6.5 /bin/sh is ksh (pdksh).
set -u
PATH=/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:/mnt/app/armle/sbin:/mnt/app/armle/usr/sbin:$PATH
export PATH
unset LD_PRELOAD
case $0 in */*) D=${0%/*} ;; *) D=. ;; esac
D=$(cd "$D" && pwd) || exit 1
R=${CHECK_ROOT:-}                         # tests only
# GEM runs on MMX. Forward a launch on RCC (false once on MMX, so no loop).
if [ -z "$R" ] && [ ! -d /mnt/app/eso/hmi/lsd ] && [ -d /net/mmx/mnt/app/eso/hmi/lsd ]; then
    exec on -f mmx /bin/sh "$D/custom.sh"
fi
CARD=${D%/mod}
can_write() { ( : > "$1/.babycam_write" ) 2>/dev/null && rm -f "$1/.babycam_write"; }
if ! can_write "$CARD" && [ -z "$R" ]; then      # only ever remounts the card this script is on
    for m in "$CARD" /fs/sda0 /fs/sdb0 /fs/usb0_0 /net/mmx/fs/sda0 /net/mmx/fs/sdb0 /net/mmx/fs/usb0_0; do
        [ -f "$m/mod/BABYCAM_CHECK" ] || continue
        mount -uw "$m" 2>/dev/null
        can_write "$m" && { CARD=$m; break; }
    done
fi
can_write "$CARD" || { echo "FAILED: cannot write to the SD card. Is its lock switch on?"; exit 1; }
BASE=$CARD/babycam_check
[ -d "$BASE" ] || mkdir "$BASE" || { echo "FAILED: SD card"; exit 1; }
n=1; while [ -d "$BASE/run$n" ]; do n=$((n+1)); done
OUT=$BASE/run$n
mkdir "$OUT" || { echo "FAILED: SD card"; exit 1; }
echo "Baby camera check, run $n. Takes about a minute. Nothing is changed on the MMI."

run() {   # run <secs> <file> <command...>: bounded, best effort
    lim=$1; f=$OUT/$2; shift 2
    "$@" > "$f" 2>&1 </dev/null &
    p=$!; i=0
    while kill -0 "$p" 2>/dev/null && [ "$i" -lt "$lim" ]; do
        sleep 1 & s=$!; wait "$s" 2>/dev/null
        i=$((i+1))
    done
    if kill -0 "$p" 2>/dev/null; then
        kill "$p" 2>/dev/null; sleep 1; kill -9 "$p" 2>/dev/null
        echo "(stopped after ${lim}s)" >> "$f"
    fi
    wait "$p" 2>/dev/null
}
show() {  # contents of small text files, with their names
    for x in "$@"; do [ -f "$x" ] && { echo "##### $x"; cat "$x"; echo; }; done
}
drivers() {
    for x in "$R"/lib/dll "$R"/mnt/app/armle/lib/dll "$R"/mnt/system/lib/dll "$R"/mnt/app/lib/dll "$R"/armle/lib/dll "$R"/proc/boot; do
        [ -d "$x" ] && { echo "##### $x"; ls -la "$x"; }
    done
}
tools() { for x in usb mount umount ifconfig if_up waitfor pfctl route ping nicinfo slay dhcp.client nc telnet; do echo "$x: `whence -p $x 2>/dev/null || type $x 2>&1`"; done; }
usb_all() {
    echo "##### default"; usb -vvv
    for x in "$R"/dev/io-usb/* "$R"/dev/usb/*; do [ -e "$x" ] && { echo "##### $x"; usb -d "$x" -vvv; }; done
}

run 5  tools.txt        tools
run 5  uname.txt        uname -a
run 15 drivers.txt      drivers
echo "  1 of 4: drivers listed"
run 10 dev_usb.txt      ls -la "$R/dev" "$R/dev/io-usb" "$R/dev/usb" "$R/dev/otg"
run 20 usb.txt          usb_all
run 10 pps.txt          show "$R"/ramdisk/pps/device/* "$R"/pps/qnx/device/* "$R"/ramdisk/pps/qnx/device/*
run 10 pps_ls.txt       ls -laR "$R/ramdisk/pps/device" "$R/pps/qnx/device"
echo "  2 of 4: USB devices read"
run 10 processes.txt    pidin ar
run 10 iopkt.txt        pidin -p io-pkt-v6-hc mem
run 10 ifconfig.txt     ifconfig -a
run 10 routes.txt       netstat -rn
run 10 firewall.txt     pfctl -sr
run 10 firewall_info.txt pfctl -si
run 10 firewall_ifs.txt  pfctl -sI
run 10 sockets.txt      ls -la "$R/dev/socket" "$R/cplay/dev/socket"
run 10 mounts.txt       mount
echo "  3 of 4: network read"
run 20 rules.txt        show "$R"/etc/usblauncher*.lua "$R"/mnt/system/etc/usblauncher*.lua "$R"/mnt/app/etc/usblauncher*.lua "$R"/etc/scripts/als6.sh "$R"/etc/scripts/huawei.sh "$R"/etc/scripts/extnet.sh "$R"/etc/scripts/startncm.sh "$R"/mnt/system/etc/scripts/*ncm.sh
run 20 log.txt          sloginfo
run 10 babycam_log.txt  show "$R"/tmp/babycam.log "$R"/tmp/babycam_link "$R"/tmp/babycam_visible "$R"/mnt/persist/carplay/babycam_tile "$R"/mnt/persist/carplay/babycam_events.old "$R"/mnt/persist/carplay/babycam_events
run 10 carplay_log.txt  show "$R"/tmp/carplay_wrapper.log
run 20 carplay_java.txt show "$R"/tmp/carplay_java.log
# Wireless CarPlay: which phones asked, and what they were told. Holds phone names and addresses.
run 20 wireless_log.txt show "$R"/tmp/carplay_wireless.log.old "$R"/tmp/carplay_wireless.log "$R"/tmp/carplay_settings "$R"/mnt/persist/carplay/wireless_policy.conf "$R"/tmp/carplay_rfcomm_active "$R"/tmp/carplay_bt_fallback "$R"/tmp/carplay_hfp_active
run 10 hooks.txt        ls -la "$R/mnt/app/root/hooks" "$R/mnt/app/eso/hmi/lsd/jars"
# Copies of the network drivers, to check on the Mac which devices they accept.
for x in "$R"/lib/dll/devnp-ecm*.so "$R"/mnt/app/armle/lib/dll/devnp-ecm*.so "$R"/mnt/system/lib/dll/devnp-ecm*.so; do
    [ -f "$x" ] || continue
    c=${x#"$R"/}; c=`echo "$c" | sed 's#/#_#g'`
    cp "$x" "$OUT/$c"
done

found() { grep -iE "$1" "$2" >/dev/null 2>&1; }
{
    if ls "$OUT"/*devnp-ecm*.so >/dev/null 2>&1; then echo "network driver: FOUND"; else echo "network driver: NOT FOUND"; fi
    if found "0x1d6b|1d6b|babycam" "$OUT/usb.txt" || found "1d6b|babycam" "$OUT/pps.txt"; then echo "dongle on USB: SEEN"; else echo "dongle on USB: NOT SEEN"; fi
} > "$OUT/RESULT.txt"
echo done > "$OUT/COMPLETE"
sync
echo "  4 of 4: saved to the card"
cat "$OUT/RESULT.txt"
echo "DONE. You can take the SD card out."
