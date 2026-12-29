# armhf iw + wpa_supplicant with their libraries, straight from Debian
set -e; dpkg --add-architecture armhf; apt-get update -qq
P=$(apt-cache depends --recurse --no-recommends --no-suggests --no-conflicts --no-breaks --no-replaces --no-enhances iw:armhf wpasupplicant:armhf | grep -E '^[a-z0-9].*:armhf$' | sort -u | grep -vE 'debconf|perl|systemd|^dbus|adduser|gcc-.*-base|cdebconf')
mkdir -p /work/debs && cd /work/debs && apt-get download -qq $P 2>/dev/null; rm -rf /work/toolroot; mkdir /work/toolroot; for d in *.deb; do dpkg-deb -x $d /work/toolroot; done
cd /work/toolroot; rm -rf usr/share usr/lib/systemd etc var; find . -name "gconv" -prune -exec rm -rf {} +; du -sh .; find . -name iw -o -name wpa_supplicant -o -name wpa_cli -o -name "ld-linux*"
