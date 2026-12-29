#!/bin/bash
# Builds the three small programs that run on the dongle from its USB loader:
#   fel/ddr3_vendor.bin  switches on the memory (128 MB DDR3)
#   klaunch.bin          starts a kernel that was loaded into memory
#   rehearse.bin         starts the flash image from memory, the way the dongle itself would
# Needs Linux with git, make, python3, gcc-arm-none-eabi. SyterKit is GPL-2.0+; syterkit.patch is our change to it.
set -e; cd "$(dirname "$0")"; F=$PWD; export CROSS_COMPILE=arm-none-eabi-
[ -d SyterKit ] || { git clone -q https://github.com/YuzukiHD/SyterKit.git; cd SyterKit; git checkout -q 1e6944853a4ef37a6111b2a834490f106b78f2ea; git apply "$F/syterkit.patch"; }
cd "$F/SyterKit"; mkdir -p soc/sun8iw21/app_efex/klaunch; cp "$F/../src/klaunch.c" soc/sun8iw21/app_efex/klaunch/main.c
make O=out sun8iw21_efex_defconfig >/dev/null; make O=out -j4 >build.log 2>&1 || { tail -20 build.log; exit 1; }
A=out/build/soc/sun8iw21/app_efex; cp $A/klaunch/klaunch_efex.bin "$F/../klaunch.bin"; cp $A/init_dram/init_dram_efex.bin "$F/ddr3_vendor.bin"
# The scripts read the program's log from 0x2c400 on
L=$((0x$(arm-none-eabi-nm $A/init_dram/init_dram_efex.elf | awk '$3=="g_fel_memlog"{print $1}')))
[ $L -ge $((0x2c400)) ] && [ $L -lt $((0x2c500)) ] || { printf 'log is at %#x: change 0x2c400 in the scripts\n' $L; exit 1; }
# The DDR3 values in the dongle's own boot0. SyterKit's default is DDR2, which can never work on this chip (V851s3).
i=0
for v in 0x3a8 3 0x7b7bf9 0 0x10f2 0 0x1c70 0x42 0x18 0 0x4a2195 0x2423190 0x8b061 0xb4787896 0x1000 0x48484848 0x48 0x1621121e 0 0 0 0x120000 0x57 0x34080100; do
  python3 tools/efex-param.py set "$F/ddr3_vendor.bin" "dram.para[$i]=$v"; i=$((i+1)); done
cd "$F"; arm-none-eabi-gcc -c -o rehearse.o ../src/rehearse.S; arm-none-eabi-ld -Ttext=0x28000 -o rehearse.elf rehearse.o
arm-none-eabi-objcopy -O binary -j .text rehearse.elf ../rehearse.bin
ls -l ddr3_vendor.bin ../klaunch.bin ../rehearse.bin
