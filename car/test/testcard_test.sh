#!/bin/zsh
P=${0:A:h:h:h}; bad=0
for S in /bin/dash /bin/ksh /bin/bash; do W=$(mktemp -d); U=$W/u; mkdir -p $U/mnt/app/root/hooks $U/mnt/app/eso/hmi/lsd/jars $U/tmp $W/b; cp -R $P/dist/testcard/mod $W/mod
cc $P/car/bc_same.c -o $W/mod/babycam/bc_same; cp $W/mod/babycam/orig/carplay_monitor.sh $U/mnt/app/root/hooks/; cp $W/mod/babycam/orig/carplay_hook.jar $U/mnt/app/eso/hmi/lsd/jars/; echo hello > $U/tmp/babycam.log
for c in pidin sloginfo pfctl usb mount; do print '#!/bin/sh\necho x' > $W/b/$c; chmod +x $W/b/$c; done
sum() { (cd $U; find . -type f | sort | xargs shasum) }
go() { PATH=$PATH:$W/b BABYCAM_ROOT=$U BABYCAM_SAVE_WAIT=0 $S $W/mod/custom.sh > $W/out 2>&1; }
ok() { if eval "$2"; then echo "ok   [$S] $1"; else echo "FAIL [$S] $1"; bad=1; tail -3 $W/out; fi }
go; ok "first run installs" "grep -q 'DONE (install)' $W/out && [ -x $U/mnt/app/root/hooks/babycam_link.sh ] && [ ! -d $W/babycam_check ]"
b=$(sum); go; ok "second run saves logs, changes nothing" "[ '$(sum)' = '$b' ] && grep -q hello $W/babycam_check/run1/babycam_log.txt && grep -q '^DONE' $W/out"
echo x >> $U/mnt/app/root/hooks/babycam.env; go; ok "half-changed install is repaired" "grep -q 'DONE (install)' $W/out && [ \"\$(sum)\" = '$b' ]"
BABYCAM_ROOT=$U BABYCAM_SAVE_WAIT=0 $S $W/mod/babycam/setup.sh uninstall > $W/out 2>&1; ok "undo restores the originals" "cmp -s $W/mod/babycam/orig/carplay_hook.jar $U/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar && cmp -s $W/mod/babycam/orig/carplay_monitor.sh $U/mnt/app/root/hooks/carplay_monitor.sh && [ ! -e $U/mnt/app/root/hooks/babycam_link.sh ]"
rm -rf $W; done; exit $bad
