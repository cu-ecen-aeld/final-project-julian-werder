#!/bin/sh
# canlogd + S41canlog test on a vcan interface (QEMU or any target without a CAN bus).
# Expects in the current directory: canlogd, canlog.ko, cansend-seq, S41canlog, and
# can.ko / can-raw.ko / can-dev.ko / vcan.ko if the kernel builds CAN as modules that
# aren't installed. Exits non-zero on the first failed check.
#
#   sh qemu-canlogd-test.sh

set -u
LOG=/tmp/canlogd-test.log
fail() { echo "FAIL: $*"; dmesg | tail -10; exit 1; }
step() { echo; echo "== $*"; }

for m in can can-raw can-dev vcan; do
    if [ -f "$m.ko" ] && ! grep -q "^$(echo $m | tr - _) " /proc/modules; then
        insmod "./$m.ko" || fail "insmod $m.ko"
    fi
done
ip link add dev vcan0 type vcan && ip link set vcan0 up || fail "vcan0"

step "1. canlogd refuses to start without the module"
./canlogd -f $LOG && fail "canlogd started with no /dev/canlog"
echo "ok: exited non-zero"

step "2. daemon logs every frame in order"
insmod ./canlog.ko ifname=vcan0 || fail "insmod canlog"
rm -f $LOG
./canlogd -d -f $LOG || fail "canlogd -d"
sleep 1
pidof canlogd > /dev/null || fail "canlogd not running"
./cansend-seq vcan0 500 > /dev/null
sleep 2
N=$(wc -l < $LOG); echo "lines: $N"
[ "$N" = 500 ] || fail "expected 500 lines"
head -2 $LOG
# frame i has id 0x100 + i % 256 and payload seq (LE) CA FE 00 i&FF
awk '{ id = sprintf("%03X", 256 + (NR - 1) % 256); seq = (NR - 1) % 256;
       if ($2 != id || $3 != "[8]" || $8 != "CA" || $9 != "FE" || $11 != sprintf("%02X", seq)) bad++ }
     END { print "bad lines: " bad + 0; exit bad > 0 }' $LOG || fail "frames out of order or malformed"

step "3. SIGTERM stops it and everything is on disk"
kill -TERM $(pidof canlogd)
sleep 1
pidof canlogd > /dev/null && fail "canlogd still running after SIGTERM"
[ "$(wc -l < $LOG)" = 500 ] || fail "lines lost on stop"
grep canlogd /var/log/messages 2>/dev/null | tail -2
rmmod canlog || fail "rmmod after canlogd stopped"

step "4. restart appends instead of truncating"
insmod ./canlog.ko ifname=vcan0 || fail "insmod canlog"
./canlogd -d -f $LOG || fail "canlogd -d"
sleep 1
./cansend-seq vcan0 10 > /dev/null
sleep 2
kill -TERM $(pidof canlogd); sleep 1
[ "$(wc -l < $LOG)" = 510 ] || fail "expected 510 lines after restart"
rmmod canlog || fail "rmmod"

step "5. S41canlog start/stop with the installed module"
M=/lib/modules/$(uname -r)
mkdir -p $M/updates
cp canlog.ko $M/updates/ && echo "updates/canlog.ko:" >> $M/modules.dep
cp canlogd /usr/bin/canlogd
sh ./S41canlog start || fail "S41canlog start"
sleep 1
grep -q "^canlog " /proc/modules || fail "module not loaded by S41canlog"
pidof canlogd > /dev/null || fail "canlogd not started by S41canlog"
[ -f /root/canlog.log ] || fail "/root/canlog.log not created"
sh ./S41canlog stop
grep -q "^canlog " /proc/modules && fail "module still loaded after stop"
pidof canlogd > /dev/null && fail "canlogd still running after stop"
sh ./S41canlog start && sh ./S41canlog restart && sh ./S41canlog stop || fail "start/restart/stop"

step "6. kernel log is clean"
dmesg | grep -E "WARNING|BUG|Oops" && fail "kernel warnings"
echo
echo "ALL CHECKS PASSED"
