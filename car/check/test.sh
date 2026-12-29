#!/bin/zsh
# Mock unit under dash, ksh, bash: result right, unit tree byte-identical, hung commands bounded.
P=${0:A:h:h:h}
if [ $# = 0 ]; then pids=(); r=0; for s in /bin/dash /bin/ksh /bin/bash; do $0 $s & pids+=$!; done; for p in $pids; do wait $p || r=1; done; exit $r; fi
S=$1; W=$(mktemp -d); trap 'chmod -R u+w $W; rm -rf $W' EXIT; f=0
ok() { if eval "$2"; then echo "ok   [$S] $1"; else echo "FAIL [$S] $1"; f=1; fi }
U=$W/unit; C=$W/card; B=$W/bin; mkdir -p $U/lib/dll $U/mnt/app/armle/lib/dll $U/dev/io-usb $U/ramdisk/pps/device $U/etc $C $B; cp -R $P/dist/check/mod $C/
echo drv > $U/lib/dll/devnp-ecm.so; echo lua > $U/etc/usblauncher_otg.lua; : > $U/dev/io-usb/io-usb; echo "vendor_id::0x1d6b" > $U/ramdisk/pps/device/usb1
mkdir -p $U/tmp; echo hello-wireless > $U/tmp/carplay_wireless.log; echo hello-java > $U/tmp/carplay_java.log
for c in pidin sloginfo pfctl usb mount slay on; do print "#!/bin/sh\necho \"$c \$*\" >> $W/calls\necho mock $c" > $B/$c; done; print '#!/bin/sh\nexec sleep 300' > $B/pidin; chmod +x $B/*
tree() { (cd $U && find . -type f | sort | xargs shasum; find . | sort; ls -lR .) | shasum; }
b=$(tree); sed "s#run 10 processes#run 3 processes#;s#run 10 iopkt#run 3 iopkt#" $C/mod/custom.sh > $W/t; cp $W/t $C/mod/custom.sh
go() { PATH=$B:$PATH CHECK_ROOT=$U $S $C/mod/command.sh > $W/out 2>&1; }
# the script puts system folders first in PATH; mocks must win here
sed -i '' "s#^PATH=/proc/boot#PATH=$B:/proc/boot#" $C/mod/custom.sh
go; ok "runs to the end" "[ $? = 0 ] && grep -q '^DONE' $W/out && [ -f $C/babycam_check/run1/COMPLETE ]"
R1=$C/babycam_check/run1
ok "driver found and copied" "grep -q 'driver: FOUND' $R1/RESULT.txt && cmp -s $U/lib/dll/devnp-ecm.so $R1/lib_dll_devnp-ecm.so"
ok "wireless CarPlay log saved" "grep -q hello-wireless $R1/wireless_log.txt && grep -q hello-java $R1/carplay_java.txt"
ok "dongle seen" "grep -q 'USB: SEEN' $R1/RESULT.txt"
ok "hung command stopped" "grep -q 'stopped after' $R1/processes.txt"
ok "unit unchanged" "[ '$(tree)' = '$b' ]"
ok "only harmless commands used" "! grep -vE '^(sloginfo |pfctl -s[riI]|usb (-d .* )?-vvv|mount \$)' $W/calls"
rm $U/lib/dll/devnp-ecm.so $U/ramdisk/pps/device/usb1; go
ok "second run: nothing there, says so" "grep -q 'NOT FOUND' $C/babycam_check/run2/RESULT.txt && grep -q 'NOT SEEN' $C/babycam_check/run2/RESULT.txt && [ -f $R1/COMPLETE ]"
chmod 555 $C; mv $C/babycam_check $W/old 2>/dev/null; go; r=$?; chmod 755 $C; ok "locked card: says so, stops" "[ $r != 0 ] && grep -q 'lock switch' $W/out"
exit $f
