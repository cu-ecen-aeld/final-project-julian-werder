#!/bin/sh
# Class demo of the CAN logger on a virtual bus (vcan as can0), no HAT or NUCLEO needed.
# Usage: demo.sh           every step, Enter between them
#        demo.sh <step>    one step: setup status car traffic filter loss flash stop
# DEMO_NOPAUSE=1 skips the Enter prompts.

CAR_LOG=/root/car-capture.log

title() { printf '\n\033[1;36m== %s\033[0m\n' "$1"; }
say() { printf '\033[0;32m%s\033[0m\n' "$1"; }
# Prints a command, then runs it through sh so pipes work
run() { printf '\033[1;33m$ %s\033[0m\n' "$1"; sh -c "$1"; }
pause() {
	[ -n "$DEMO_NOPAUSE" ] && return
	printf '\n[Enter for the next step] '
	read -r _
}

setup() {
	title "Setup: virtual CAN bus as can0"
	ip link set can0 down 2>/dev/null
	killall slcand cangen fakenode 2>/dev/null
	sleep 1
	ip link del can0 2>/dev/null
	modprobe vcan
	ip link add dev can0 type vcan && ip link set can0 up
	sleep 1
	run "dmesg | grep canlog | tail -n 1"
}

status() {
	title "1. Everything starts at boot"
	run "lsmod | grep canlog"
	run "pidof canlogd"
	run "date"
	run "ip -br link show can0"
	say "canlog = kernel module, canlogd = daemon (SD log + TCP 9000), time from NTP"
}

car() {
	title "2. Real FSAE car bus (captured 2026-12-02)"
	if [ ! -f "$CAR_LOG" ]; then
		echo "no $CAR_LOG on the Pi"
		return
	fi
	run "head -n 8 $CAR_LOG"
	run "wc -l < $CAR_LOG"
	say "500 kbit/s through a USB slcan adapter, listen-only: the Pi never transmitted on the car"
}

traffic() {
	title "3. Traffic: driver -> canlog module -> canlogd -> SD card"
	killall cangen 2>/dev/null
	cangen can0 -I 0A0 -L 8 -g 10 > /dev/null 2>&1 &
	cangen can0 -I 0B0 -L 8 -g 20 > /dev/null 2>&1 &
	cangen can0 -I 0C0 -L 8 -g 100 > /dev/null 2>&1 &
	sleep 2
	run "ip -s link show can0 | sed -n 3,4p"
	sleep 2
	run "ip -s link show can0 | sed -n 3,4p"
	run "canlog-dump | head -n 12"
	run "tail -n 5 /root/canlog.log"
	run "canlogctl stats"
	say "Laptop: run stream.ps1 in two windows now (two TCP clients, same stream)"
}

filter() {
	title "4. Runtime filter"
	run "canlogctl filter 0A0:7FF"
	run "canlogctl filters"
	sleep 2
	run "canlog-dump | head -n 6"
	run "canlogctl stats"
	run "canlogctl filter none"
	say "Only 0x0A0 passed while the filter was on; 'filtered' counts the rest"
}

loss() {
	title "5. Loss test: 10000 numbered frames"
	killall cangen 2>/dev/null
	sleep 1
	run "canlogctl clear"
	(sleep 1; sendburst can0 10000 500 > /dev/null) &
	run "canloss --no-trigger -n 10000"
	say "missing=0 and dropped=0: nothing lost between the bus and the TCP client"
}

flash() {
	title "6. Reflash over CAN (fakenode stands in for the NUCLEO bootloader)"
	killall fakenode 2>/dev/null
	fakenode -i can0 > /tmp/fakenode.log 2>&1 &
	sleep 1
	run "canflash /root/app_v1.bin"
	sleep 1
	fakenode -i can0 > /tmp/fakenode.log 2>&1 &
	sleep 1
	run "canflash /root/app_v2.bin"
	run "grep -cE ' 7[048]1 ' /root/canlog.log"
	say "ERASE, WRITE, VERIFY (CRC32), RUN; the flash frames are in the log too"
}

stop() {
	killall cangen fakenode 2>/dev/null
	title "Done"
}

case "${1:-all}" in
setup | status | car | traffic | filter | loss | flash | stop)
	"$1"
	;;
all)
	setup
	pause
	status
	pause
	car
	pause
	traffic
	pause
	filter
	pause
	loss
	pause
	flash
	stop
	;;
*)
	echo "usage: $0 [setup|status|car|traffic|filter|loss|flash|stop]"
	exit 2
	;;
esac
