#!/bin/bash
# Boot flash-image.bin from RAM the way boot0 would. Never writes flash.
cd "$(dirname "$0")" || exit 1; W=$PWD/fel; FEL=${SUNXI_FEL:-sunxi-fel}; T=$(mktemp -d); die(){ echo "STOP: $*"; exit 1; }
[ $(stat -f%z rehearse.bin) -lt 1024 ] || die "launcher too big"
timeout 8 $FEL version >/dev/null || die "not in loader mode"
$FEL write 0x28000 $W/ddr3_vendor.bin && timeout 20 $FEL exe 0x28000 || die dram; timeout 10 $FEL read 0x2c400 0x3100 $T/log; LC_ALL=C grep -aq "simple test OK" $T/log || die "dram test"
timeout 120 $FEL write 0x40007800 flash-image.bin || die upload
head -c 65536 /dev/urandom > $T/junk; $FEL write 0x41d00000 $T/junk || die junk
SZ=$(stat -f%z flash-image.bin); : > $T/z; o=0
while [ $o -lt $SZ ]; do n=$((SZ-o)); [ $n -gt 524288 ] && n=524288; timeout 15 $FEL read $((0x40007800+o)) $n $T/p || die read; cat $T/p >> $T/z; o=$((o+n)); done
cmp $T/z flash-image.bin || die "image mismatch"; echo "image in place and verified"
$FEL write 0x28000 rehearse.bin || die launcher; timeout 5 $FEL exe 0x28000
for i in $(seq 1 40); do ping -c 1 -t 1 192.168.77.1 >/dev/null 2>&1 && { echo "REHEARSAL: LINUX IS UP after ${i}s"; exit 0; }; sleep 1; done; echo "did not come up"; exit 2
