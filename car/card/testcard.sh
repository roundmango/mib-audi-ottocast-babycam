#!/bin/sh
# M.I.B. -> Advanced Settings -> Run Custom Script. Baby camera test card.
# Not installed yet: installs it (the MMI restarts). Already installed: only saves logs to this card.
case $0 in */*) D=${0%/*} ;; *) D=. ;; esac
D=$(cd "$D" && pwd) || exit 1
if [ -z "${BABYCAM_ROOT:-}" ] && [ ! -d /mnt/app/eso/hmi/lsd ] && [ -d /net/mmx/mnt/app/eso/hmi/lsd ]; then
    exec on -f mmx /bin/sh "$D/custom.sh"
fi
PATH=/proc/boot:/bin:/usr/bin:/usr/sbin:/sbin:$PATH; export PATH
unset LD_PRELOAD
R=${BABYCAM_ROOT:-}
S=/tmp/bc_same_t.$$
installed=1
cp "$D/babycam/bc_same" "$S" && chmod 755 "$S" || { echo "FAILED: cannot use /tmp. Nothing was changed."; exit 1; }
for f in "$D"/babycam/new/*; do
    n=${f##*/}
    case $n in *.jar) t=$R/mnt/app/eso/hmi/lsd/jars/$n ;; *) t=$R/mnt/app/root/hooks/$n ;; esac
    [ -f "$t" ] && "$S" "$f" "$t" || installed=0
done
rm -f "$S"
if [ $installed = 1 ]; then
    echo "OK, not an error: the camera is installed. Now saving logs. Leave the card in until it says DONE."
    CHECK_ROOT=$R; export CHECK_ROOT
    exec /bin/sh "$D/logs.sh"
fi
exec /bin/sh "$D/babycam/setup.sh" install
