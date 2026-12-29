set -e
cd /work
[ -s busybox ] || { U=$(curl -fsSL http://deb.debian.org/debian/pool/main/b/busybox/ | grep -oE 'busybox-static_[^"<>]*_armhf\.deb' | grep -v bpo | sort -uV | tail -1); echo $U; mkdir -p dl; curl -fsSL -o dl/bb.deb http://deb.debian.org/debian/pool/main/b/busybox/$U; rm -rf dl/x; mkdir dl/x; dpkg-deb -x dl/bb.deb dl/x; cp $(find dl/x -type f -path "*bin/busybox" | head -1) busybox; }
chmod 755 busybox init
K=/work/tv/kernel/linux-5.15
cp sun8i-v851s3-babycam.dts $K/arch/arm/boot/dts/
grep -q babycam $K/arch/arm/boot/dts/Makefile || echo 'dtb-y += sun8i-v851s3-babycam.dtb' >> $K/arch/arm/boot/dts/Makefile
cd $K; M="make -s ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- O=/work/out"
mkdir -p /work/out; $M tinyvision_defconfig
./scripts/kconfig/merge_config.sh -m -O /work/out /work/out/.config /work/frag.config >/dev/null
$M olddefconfig
nice $M -k -j7 zImage
nice $M sun8i-v851s3-babycam.dtb
echo BUILD_OK; ls -l /work/out/arch/arm/boot/zImage /work/out/arch/arm/boot/dts/sun8i-v851s3-babycam.dtb
