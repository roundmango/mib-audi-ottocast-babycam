cd /work; K=/work/tv/kernel/linux-5.15; M="make -s -C $K ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- O=/work/out-wifi"
[ -d out-wifi ] || cp -a out out-wifi
cd out-wifi; $K/scripts/config --file .config -e AIC_WLAN_SUPPORT -e AIC_INTF_SDIO -m AIC8800_WLAN_SUPPORT -d AIC8800_BTLPM_SUPPORT
$M olddefconfig; grep -E "AIC|MODVERSIONS|MODULE_SIG[= ]" .config | grep -v TLV
$M modules_prepare; cp /work/out/Module.symvers . 2>/dev/null
make -s -C $K ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- O=/work/out-wifi M=/work/wlanstub modules 2>&1 | tail -5
nice $M KBUILD_MODPOST_WARN=1 -j7 modules 2>&1 | grep -E "error|undefined|\*\*\*|aic" | head -30
find /work/out-wifi /work/wlanstub -name "aic*.ko" -o -name "wlanstub.ko" -o -name "cfg80211.ko"
