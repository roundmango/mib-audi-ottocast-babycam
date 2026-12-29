#!/bin/bash
# RAM-boot our Linux on the dongle (must be freshly in FEL). Never writes flash.
cd "$(dirname "$0")" || exit 1; D=$PWD; W=$PWD/fel
FEL=${SUNXI_FEL:-sunxi-fel}   # patched, see README
T=$(mktemp -d); die(){ echo "STOP: $*"; exit 1; }
timeout 8 $FEL version || die "not in FEL"
if [ "$1" != "--live" ]; then
$FEL write 0x28000 $W/ddr3_vendor.bin && timeout 20 $FEL exe 0x28000 || die "dram init"
timeout 10 $FEL read 0x2c400 0x3100 $T/log; LC_ALL=C grep -aq "simple test OK" $T/log || die "DRAM init did not report OK"
echo "DRAM OK"
fi
s=$SECONDS; timeout 120 $FEL write 0x42000000 $D/zImage-babycam || die "kernel upload"
timeout 20 $FEL write 0x44000000 $D/babycam.dtb || die "dtb upload"
SZ=$(stat -f%z $D/zImage-babycam); : > $T/z; o=0   # 512 KB pieces: bigger or odd-sized reads wedge FEL
while [ $o -lt $SZ ]; do n=$((SZ-o)); [ $n -gt 524288 ] && n=524288
  timeout 15 $FEL read $((0x42000000+o)) $n $T/p || die "readback failed at offset $o"; cat $T/p >> $T/z; o=$((o+n)); done
cmp $T/z $D/zImage-babycam || die "kernel data mismatch"
timeout 20 $FEL read 0x44000000 $(stat -f%z $D/babycam.dtb) $T/d && cmp $T/d $D/babycam.dtb || die "dtb readback mismatch"
echo "kernel + dtb uploaded and verified in $((SECONDS-s))s"
$FEL write 0x28000 $D/klaunch.bin || die "launcher"
ls /dev/cu.* > $T/before; timeout 5 $FEL exe 0x28000; echo "launched rc=$? (124 is expected)"
for i in $(seq 1 40); do
  N=$(ls /dev/cu.* | diff $T/before - | grep '^> ' | cut -c3-); U=$(ioreg -p IOUSB -l -w0 | grep -c "Babycam Dongle")
  [ -n "$N" ] && { echo "LINUX IS UP after ${i}s: $N"; exit 0; }
  [ "$U" != 0 ] && [ -z "$seen" ] && { echo "USB device 'Babycam Dongle' seen after ${i}s"; seen=1; }
  ping -c 1 -t 1 192.168.77.1 >/dev/null 2>&1 && { echo "LINUX IS UP after ${i}s (network answers)"; exit 0; }
  sleep 1
done
echo "no USB serial device within 40 s"; exit 2
