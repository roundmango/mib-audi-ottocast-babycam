#!/bin/sh
# Baby camera add-on for the CarPlay mod pre-release 2026-12-26 (17:50). QNX 6.5 /bin/sh is ksh.
# usage: setup.sh install|uninstall
#
# Changes two mod files, and only if they are byte for byte the known ones:
#   carplay_hook.jar     camera layer in the CarPlay screen, camera button and move/resize controls
#   carplay_monitor.sh   one line that starts babycam_start.sh
# Adds camera_overlay, babycam_start.sh, babycam_link.sh and babycam.env next to the mod's hooks.
# Everything is copied and verified beside its target first, then renamed into
# place, so a full disk or a pulled card leaves the old files working.
set -u
PATH=/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:/mnt/app/armle/bin:/mnt/app/armle/usr/bin:$PATH
export PATH
unset LD_PRELOAD
ACTION=${1:-}
C=${0%/*}
R=${BABYCAM_ROOT:-}                       # tests only
HOOKS=$R/mnt/app/root/hooks
JARS=$R/mnt/app/eso/hmi/lsd/jars
PATCHED="$HOOKS/carplay_monitor.sh $JARS/carplay_hook.jar"
OURS="$HOOKS/camera_overlay $HOOKS/babycam_start.sh $HOOKS/babycam_link.sh $HOOKS/babycam.env"
SAME=/tmp/bc_same.$$

die() {
    echo "FAILED: $*"
    for f in $PATCHED $OURS; do rm -f "$f.babycam-new"; done
    rm -f "$SAME"
    exit 1
}
same() { "$SAME" "$1" "$2"; }
# known NAME FILE: FILE is one of our own versions, this one or an earlier one
known() {
    for v in "$C/new/$1" "$C"/prev/*/"$1"; do [ -f "$v" ] && same "$v" "$2" && return 0; done
    return 1
}

# stage SRC DST MODE: verified copy beside DST
stage() {
    cp "$1" "$2.babycam-new" && chmod "$3" "$2.babycam-new" && same "$1" "$2.babycam-new" ||
        die "could not write $2 (disk full?). Nothing was changed."
}
activate() { mv -f "$1.babycam-new" "$1" || die "could not replace $1. Run this card again."; }
mode_of() { case $1 in *.jar|*.env) echo 644 ;; *) echo 755 ;; esac; }

case $ACTION in install|uninstall) ;; *) echo "usage: setup.sh install|uninstall"; exit 2 ;; esac
echo "Baby camera: $ACTION"
[ -d "$HOOKS" ] && [ -d "$JARS" ] || {
    [ "$ACTION" = uninstall ] && { echo "DONE. The CarPlay mod is not installed; nothing to remove."; exit 0; }
    echo "FAILED: the CarPlay mod is not installed. Nothing was changed."; exit 1
}
cp "$C/bc_same" "$SAME" && chmod 755 "$SAME" || die "cannot use /tmp. Nothing was changed."
same "$C/orig/carplay_monitor.sh" "$C/orig/carplay_monitor.sh" || die "helper does not run here. Nothing was changed."
same "$C/orig/carplay_monitor.sh" "$C/new/carplay_monitor.sh" && die "bad card. Nothing was changed."
[ -n "$R" ] || mount -uw /mnt/app 2>/dev/null

if [ "$ACTION" = install ]; then
    for f in $PATCHED; do
        n=${f##*/}
        same "$C/orig/$n" "$f" || known "$n" "$f" ||
            die "$f is not from CarPlay pre-release 2026-12-26 (17:50). Nothing was changed."
    done
    for f in $OURS $PATCHED; do stage "$C/new/${f##*/}" "$f" `mode_of "$f"`; done
    sync
    # Ours first, the jar last: every step in between is a working system.
    for f in $OURS $PATCHED; do activate "$f"; echo "  installed ${f##*/}"; done
else
    TODO=
    for f in $PATCHED; do
        n=${f##*/}
        if [ ! -f "$f" ]; then echo "  $n is not there; skipped"
        elif same "$C/orig/$n" "$f"; then echo "  $n is already the original"
        elif known "$n" "$f"; then stage "$C/orig/$n" "$f" `mode_of "$f"`; TODO="$TODO $f"
        else echo "  $n is from another CarPlay version; left alone"
        fi
    done
    sync
    for f in $TODO; do activate "$f"; echo "  restored ${f##*/}"; done
    for f in $OURS; do
        [ -f "$f" ] && rm -f "$f" && echo "  removed ${f##*/}"
    done
    rm -f "$R/mnt/persist/carplay/babycam_tile" "$R/mnt/persist/carplay/babycam_tile.new" "$R/mnt/persist/carplay/babycam_events" "$R/mnt/persist/carplay/babycam_events.old"
    rm -f /tmp/babycam_visible /tmp/babycam_link /tmp/babycam.log
fi
rm -f "$SAME"

sync
echo "Making sure it is saved (${BABYCAM_SAVE_WAIT:-20} s)..."
sleep "${BABYCAM_SAVE_WAIT:-20}"
sync
if [ -z "$R" ] && [ -x /net/rcc/usr/apps/mib2_ioc_flash ]; then
    echo "DONE ($ACTION). Restarting the MMI, about 60 s..."
    on -f rcc /usr/apps/mib2_ioc_flash reboot || echo "Please restart the MMI."
else
    echo "DONE ($ACTION). Restart the MMI."
fi
