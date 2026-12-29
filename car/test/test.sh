#!/bin/zsh
# Tests the built cards on a mock unit, under each shell given (default: dash, ksh, bash).
# The unit's own shell is pdksh; these three bracket it.
set -u
if [ $# = 0 ]; then                 # one run per shell, side by side
    pids=(); r=0
    for s in /bin/dash /bin/ksh /bin/bash; do $0 $s & pids+=$!; done
    for p in $pids; do wait $p || r=1; done
    exit $r
fi
P=${0:A:h:h:h}; W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
cc -Wall -Werror $P/car/bc_same.c -o $W/bc_same
fail=0; ok() { if eval "$2"; then echo "ok   [$SH_] $1"; else echo "FAIL [$SH_] $1"; fail=1; fi }
tree() { (cd $U && find . -type f | sort | xargs shasum); }
fresh() { chmod -R u+w $U 2>/dev/null; rm -rf $U; mkdir -p $U/mnt/app/root/hooks $U/mnt/app/eso/hmi/lsd/jars
    cp $I/orig/carplay_monitor.sh $U/mnt/app/root/hooks/; cp $I/orig/carplay_hook.jar $U/mnt/app/eso/hmi/lsd/jars/
    echo other > $U/mnt/app/root/hooks/carplay.env; chmod 755 $U/mnt/app/root/hooks/carplay_monitor.sh; }
run() { BABYCAM_ROOT=$U BABYCAM_SAVE_WAIT=0 $SH_ $W/$1/mod/babycam/setup.sh $1 > $W/out 2>&1; }
for SH_ in $@; do
    rm -rf $W/install $W/uninstall; cp -R $P/dist/install $P/dist/uninstall $W/
    cp $W/bc_same $W/install/mod/babycam/; cp $W/bc_same $W/uninstall/mod/babycam/     # host build of the helper
    I=$W/install/mod/babycam; U=$W/unit; H=$U/mnt/app/root/hooks; J=$U/mnt/app/eso/hmi/lsd/jars
    fresh; before=$(tree)
    run install; ok "install" "[ $? = 0 ] && cmp -s $I/new/carplay_hook.jar $J/carplay_hook.jar && cmp -s $I/new/carplay_monitor.sh $H/carplay_monitor.sh && [ -x $H/camera_overlay ] && [ -x $H/carplay_monitor.sh ]"
    after=$(tree); run install; ok "install twice changes nothing" "[ $? = 0 ] && [ '$(tree)' = '$after' ]"
    run uninstall; ok "uninstall restores every byte" "[ $? = 0 ] && [ '$(tree)' = '$before' ] && [ -x $H/carplay_monitor.sh ]"
    run uninstall; ok "uninstall twice" "[ $? = 0 ] && [ '$(tree)' = '$before' ]"
    for f in $J/carplay_hook.jar $H/carplay_monitor.sh; do
        fresh; echo x >> $f; b=$(tree); run install; ok "other mod version (${f:t}): refused, untouched" "[ $? != 0 ] && [ '$(tree)' = '$b' ] && grep -q 'Nothing was changed' $W/out"
    done
    fresh; rm $J/carplay_hook.jar; b=$(tree); run install; ok "jar missing: refused, untouched" "[ $? != 0 ] && [ '$(tree)' = '$b' ]"
    fresh; chmod 555 $J; run install; rc=$?; chmod 755 $J; ok "cannot write the jar: refused, untouched" "[ $rc != 0 ] && [ '$(tree)' = '$before' ]"
    fresh; run install; echo x >> $J/carplay_hook.jar; b=$(shasum < $J/carplay_hook.jar)
    run uninstall; ok "mod updated since: its jar left alone, ours removed" "[ $? = 0 ] && [ '$(shasum < $J/carplay_hook.jar)' = '$b' ] && [ ! -e $H/camera_overlay ] && cmp -s $I/orig/carplay_monitor.sh $H/carplay_monitor.sh"
    fresh; run install; rm $J/carplay_hook.jar $H/carplay_monitor.sh; run uninstall
    ok "mod uninstalled first: ours removed, nothing brought back" "[ $? = 0 ] && [ ! -e $J/carplay_hook.jar ] && [ ! -e $H/babycam.env ]"
    rm -rf $U; run uninstall; ok "nothing installed at all" "[ $? = 0 ] && [ ! -e $U ]"

    # Supervisor, with a stand-in for camera_overlay.
    S=$W/sup; rm -rf $S; mkdir $S; cp $P/car/babycam_start.sh $P/car/babycam.env $S/
    print '#!/bin/sh\necho "$BABYCAM_OWNER_PID $BABYCAM_BOX $BABYCAM_TILE [$LD_PRELOAD] $GRAPHICS_ROOT" >> ${0%/*}/ran\nexit `cat ${0%/*}/rc`' > $S/camera_overlay; chmod +x $S/camera_overlay
    sleep 60 & dio=$!
    echo 0 > $S/rc; BABYCAM_LOG=$S/log BABYCAM_RESTART_WAIT=0 $SH_ $S/babycam_start.sh $dio
    ok "supervisor passes settings, stops on clean exit" "[ \"\$(cat $S/ran)\" = '$dio 192.168.77.1 708,12,304,171 [] /proc/boot' ]"
    rm $S/ran; echo 139 > $S/rc; BABYCAM_LOG=$S/log BABYCAM_RESTART_WAIT=0 $SH_ $S/babycam_start.sh $dio
    ok "supervisor gives up after 6 crashes" "[ \$(wc -l < $S/ran) = 6 ]"
    kill $dio; wait $dio 2>/dev/null; rm $S/ran; BABYCAM_LOG=$S/log $SH_ $S/babycam_start.sh $dio
    ok "supervisor does nothing once CarPlay is gone" "[ ! -e $S/ran ]"
    ok "monitor script still parses" "$SH_ -n $I/new/carplay_monitor.sh"
done
exit $fail
