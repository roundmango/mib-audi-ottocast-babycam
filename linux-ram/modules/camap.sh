#!/bin/sh
# Camera network: 5 GHz, dongle at 192.168.1.101 (address the camera expects), camd serves the video on USB (18554 raw, 18555 framed)
killall hostapd camrelay camd 2>/dev/null; [ -f /var/run/udhcpd-wlan.pid ] && kill $(cat /var/run/udhcpd-wlan.pid) 2>/dev/null; sleep 1
ip addr flush dev wlan0; ip link set wlan0 up; ip addr add 192.168.1.101/24 dev wlan0
printf 'start 192.168.1.110\nend 192.168.1.120\ninterface wlan0\noption subnet 255.255.255.0\noption router 192.168.1.101\noption lease 3600\nlease_file /var/lib/misc/wlan.leases\npidfile /var/run/udhcpd-wlan.pid\n' > /etc/udhcpd-wlan.conf
: > /var/lib/misc/wlan.leases
hostapd -B -t -f /tmp/hostapd.log /etc/hostapd.conf; echo hostapd=$?
udhcpd -S /etc/udhcpd-wlan.conf
ip addr add 10.20.74.2/24 dev usb0 2>/dev/null	# address the car's overlay connects to
(setsid sh -c 'while :; do camd; sleep 1; done' > /tmp/camd.log 2>&1 </dev/null &)
sleep 3; tail -3 /tmp/hostapd.log; iw dev wlan0 info | grep -E "ssid|type|channel"; cat /tmp/camd.log
