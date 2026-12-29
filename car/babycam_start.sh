#!/bin/sh
# Keeps camera_overlay running for one CarPlay (dio_manager) process.
# Started in the background by carplay_monitor.sh; CarPlay never waits for it.
# usage: babycam_start.sh <dio pid>
H=${0%/*}
PID=${1:-}
LOG=${BABYCAM_LOG:-/tmp/babycam.log}
case $PID in ''|*[!0-9]*|0|1) exit 2 ;; esac

set -a
. "$H/babycam.env" || exit 1
BABYCAM_OWNER_PID=$PID
BABYCAM_STATE=${BABYCAM_STATE:-/tmp/babycam_visible}
LD_PRELOAD=
GRAPHICS_ROOT=/proc/boot
set +a

# USB network link to the dongle; ends by itself when CarPlay does.
[ -r "$H/babycam_link.sh" ] && /bin/sh "$H/babycam_link.sh" "$PID" </dev/null >/dev/null 2>&1 &

# The overlay leaves with status 0 when CarPlay ends. Anything else is a crash:
# try again a few times, then stay off until the next CarPlay start.
n=0
while [ $n -lt 6 ] && kill -0 "$PID" 2>/dev/null; do
    "$H/camera_overlay" </dev/null >>"$LOG" 2>&1
    rc=$?
    [ $rc = 0 ] && exit 0
    n=`expr $n + 1`
    echo "[start] camera_overlay ended rc=$rc ($n of 6)" >>"$LOG"
    sleep "${BABYCAM_RESTART_WAIT:-20}"
done
