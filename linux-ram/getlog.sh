#!/bin/bash
# After a hang + watchdog reset with the button held (dongle back in FEL, never unplugged): recover the kernel log from RAM.
cd "$(dirname "$0")" || exit 1; D=$PWD; W=$PWD/fel; FEL=${SUNXI_FEL:-sunxi-fel}
timeout 8 $FEL version || { echo "not in FEL"; exit 1; }
$FEL write 0x28000 $W/ddr3_vendor.bin && timeout 20 $FEL exe 0x28000
A=$(awk '$3=="__log_buf"{print $1}' $D/System.map); P=$(printf '0x%x' $((0x$A - 0xc0000000 + 0x40000000)))
echo "__log_buf virt 0x$A phys $P"; timeout 30 $FEL read $P 131072 $D/klog.raw && LC_ALL=C strings -n 6 $D/klog.raw | tee $D/klog.txt | tail -${1:-80}
