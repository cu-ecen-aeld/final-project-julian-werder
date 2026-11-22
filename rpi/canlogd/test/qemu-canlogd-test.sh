#!/bin/sh
# canlogd + S41canlog test on a vcan interface (QEMU or any target without a CAN bus).
# Expects in the current directory: canlogd, canlog.ko, cansend-seq, canloss, sendburst,
# tcpclient (built from tcpclient.c next to this script; BusyBox has no nc), S41canlog, and
# can.ko / can-raw.ko / can-dev.ko / vcan.ko if the kernel builds CAN as modules that
# aren't installed. Exits non-zero on the first failed check. The TCP checks use port 9000: on
# the Assignment 5 QEMU image stop aesdsocket first (/etc/init.d/S99aesdsocket stop).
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

# TCP streaming. BusyBox here has no nc, so tcpclient stands in for `nc 127.0.0.1 9000`.
# A big ring so a burst from cansend-seq can't overflow the module while canlogd is busy.
step "4b. two TCP clients both get all 500 lines"
PORT=9000
ERR=/tmp/canlogd-test.err
T=/tmp/tcpt
mkdir -p $T
insmod ./canlog.ko ifname=vcan0 ring_size=65536 || fail "insmod canlog"
rm -f $LOG $ERR
./canlogd -f $LOG -p $PORT 2> $ERR &
CPID=$!
sleep 1
kill -0 $CPID 2> /dev/null || fail "canlogd -p $PORT not running: $(cat $ERR)"
./tcpclient -t 5 $PORT $T/a.txt > $T/a.out &
PA=$!
./tcpclient -t 5 $PORT $T/b.txt > $T/b.out &
PB=$!
sleep 1
./cansend-seq vcan0 500 > /dev/null
sleep 1
wait $PA $PB
cat $T/a.out $T/b.out
[ "$(wc -l < $T/a.txt)" = 500 ] || fail "client A got $(wc -l < $T/a.txt) lines, expected 500"
[ "$(wc -l < $T/b.txt)" = 500 ] || fail "client B got $(wc -l < $T/b.txt) lines, expected 500"
cmp $LOG $T/a.txt || fail "client A stream differs from the log file"
cmp $LOG $T/b.txt || fail "client B stream differs from the log file"
grep -q "slow client" $ERR && fail "a client was dropped as slow with normal traffic"
echo "ok: both clients identical to the log file"

# Why this drops the client: canlogd gives each client socket a 64 KiB send buffer (the kernel
# doubles it to 128 KiB) and this client has a 1 KiB receive buffer (about 2.3 KiB) and never reads
# for 8 s. 8000 lines of about 52 bytes are about 416 KB, well over the roughly 130 KiB the two
# buffers can hold, so send() has to hit EAGAIN or a partial send. 500 lines (26 KB) could never.
step "4c. a client that stops reading is dropped, the log file still gets every line"
./tcpclient -r 1024 -w 8 -t 12 $PORT $T/slow.txt > $T/slow.out &
PS=$!
sleep 1
./cansend-seq vcan0 8000 > /dev/null
sleep 3
kill -0 $CPID 2> /dev/null || fail "canlogd died while a client stalled"
[ "$(wc -l < $LOG)" = 8500 ] || fail "log file has $(wc -l < $LOG) lines, expected 8500"
[ "$(grep -c 'slow client' $ERR)" = 1 ] || fail "expected exactly one slow client drop: $(cat $ERR)"
wait $PS
cat $T/slow.out
grep -q "eof=1" $T/slow.out || fail "stalled client was not disconnected by canlogd"
[ "$(wc -l < $T/slow.txt)" -lt 8000 ] || fail "stalled client received every line"
echo "ok: stalled client dropped after $(wc -l < $T/slow.txt) lines, log file has 8500"

step "4d. a 9th client is closed at once, a freed slot is reusable"
PIDS=""
for i in 1 2 3 4 5 6 7 8; do
    ./tcpclient -t 5 $PORT $T/c$i.txt > $T/c$i.out &
    PIDS="$PIDS $!"
done
sleep 1
./tcpclient -t 3 $PORT $T/c9.txt > $T/c9.out || fail "9th client failed to connect"
cat $T/c9.out
grep -q "bytes=0 eof=1" $T/c9.out || fail "9th client was not closed"
grep -q "too many clients" $ERR || fail "no 'too many clients' message"
./cansend-seq vcan0 10 > /dev/null
sleep 1
kill -0 $CPID 2> /dev/null || fail "canlogd died with 9 clients"
wait $PIDS
for i in 1 2 3 4 5 6 7 8; do
    [ "$(wc -l < $T/c$i.txt)" = 10 ] || fail "client $i got $(wc -l < $T/c$i.txt) lines, expected 10"
done
echo "ok: 8 clients served, 9th closed"

step "4e. SIGTERM with TCP enabled stops it cleanly"
kill -TERM $CPID
wait $CPID
RC=$?
[ "$RC" = 0 ] || fail "canlogd exit status $RC after SIGTERM"
[ "$(wc -l < $LOG)" = 8510 ] || fail "log file has $(wc -l < $LOG) lines, expected 8510"
tail -3 $ERR
rmmod canlog || fail "rmmod after canlogd stopped"
rm -rf $T

# Needs canloss and sendburst (built from test/sendburst.c) in the current directory too.
# canloss with --no-trigger: sendburst plays the emulator (0x7F1 + LE sequence on vcan0). canloss
# connects to the stream first, sendburst starts a second later.
step "4f. canloss --no-trigger counts a 1000-frame burst with 0 missing"
insmod ./canlog.ko ifname=vcan0 ring_size=65536 || fail "insmod canlog"
rm -f $LOG $ERR
./canlogd -f $LOG -p 9000 2> $ERR &
CPID=$!
sleep 1
kill -0 $CPID 2> /dev/null || fail "canlogd not running: $(cat $ERR)"
./canloss -i vcan0 -H 127.0.0.1 -p 9000 -n 1000 --no-trigger > /tmp/canloss.out &
PL=$!
sleep 1
./sendburst vcan0 1000 > /dev/null || fail "sendburst"
wait $PL || fail "canloss failed: $(cat /tmp/canloss.out)"
cat /tmp/canloss.out
grep -q "^received=1000 missing=0 duplicates=0 out_of_order=0" /tmp/canloss.out || fail "canloss did not report 1000 received, 0 missing"
grep -q "^canlog dropped=0 " /tmp/canloss.out || fail "canlog dropped frames"
echo "ok: canloss saw all 1000 frames"
kill -TERM $CPID
wait $CPID || fail "canlogd exit status after SIGTERM"
rmmod canlog || fail "rmmod after canlogd stopped"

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
