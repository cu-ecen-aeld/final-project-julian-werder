#!/bin/sh
# canlog test on a vcan interface (QEMU or any target without a CAN bus).
# Expects in the current directory: canlog.ko, cansend-seq, canlog-dump, and
# can.ko / can-raw.ko / can-dev.ko / vcan.ko if the kernel builds CAN as
# modules that aren't installed. Exits non-zero on the first failed check.
#
#   sh qemu-canlog-test.sh

set -u
RING=256
fail() { echo "FAIL: $*"; dmesg | tail -20; exit 1; }
step() { echo; echo "== $*"; }

for m in can can-raw can-dev vcan; do
    if [ -f "$m.ko" ] && ! grep -q "^$(echo $m | tr - _) " /proc/modules; then
        insmod "./$m.ko" || fail "insmod $m.ko"
    fi
done
dmesg -c > /dev/null

step "1. load before the interface exists"
insmod ./canlog.ko ifname=vcan0 ring_size=$RING || fail "insmod canlog"
dmesg | grep -q "waiting for vcan0" || fail "no 'waiting for vcan0' message"
[ -c /dev/canlog ] || fail "/dev/canlog not created"
ls -l /dev/canlog

step "2. interface appears: canlog attaches"
ip link add dev vcan0 type vcan || fail "ip link add vcan0"
ip link set vcan0 up || fail "ip link set vcan0 up"
dmesg | grep -q "vcan0.*canlog: capturing" || fail "did not attach to vcan0"

step "3. frames come back in order"
./cansend-seq vcan0 3
./canlog-dump -n 3
./cansend-seq vcan0 100
OUT=$(./canlog-dump -n 100 -q); echo "$OUT"
[ "$OUT" = "read 100 frames, 100 in sequence" ] || fail "in-order read"

step "4. full ring drops the oldest frames and counts them"
./canlog-dump -c
./cansend-seq vcan0 1000
STATS=$(./canlog-dump -s); echo "$STATS"
[ "$STATS" = "received=1000 dropped=$((1000 - RING)) ignored=0 buffered=$RING capacity=$RING" ] \
    || fail "overflow counters"
# The survivors are the newest RING frames: seq 744..999, all consecutive.
OUT=$(./canlog-dump -n $RING -q); echo "$OUT"
[ "$OUT" = "read $RING frames, $((RING - 1)) in sequence" ] || fail "survivors not consecutive"

step "5. blocking read wakes up when frames arrive"
./canlog-dump -c
( ./canlog-dump -n 5 > dump5.txt; echo "rc=$?" >> dump5.txt ) &
sleep 1
./cansend-seq vcan0 5 1000
wait
cat dump5.txt
[ "$(grep -c '^(' dump5.txt)" = 5 ] || fail "blocking read did not get 5 frames"

step "6. interface removed and re-added while loaded"
ip link del vcan0 || fail "ip link del"
dmesg | grep -q "canlog: stopped capturing" || fail "did not detach"
ip link add dev vcan0 type vcan && ip link set vcan0 up || fail "re-add vcan0"
./cansend-seq vcan0 10
OUT=$(./canlog-dump -n 10 -q); echo "$OUT"
[ "$OUT" = "read 10 frames, 10 in sequence" ] || fail "capture after re-attach"

step "7. rmmod while frames are being sent"
./cansend-seq vcan0 200000 > /dev/null &
SENDER=$!
sleep 1
kill -0 $SENDER 2>/dev/null || fail "sender finished before rmmod; raise the frame count"
rmmod canlog || fail "rmmod canlog under traffic"
kill -0 $SENDER 2>/dev/null && echo "rmmod done while the sender was still running"
wait $SENDER
[ ! -e /dev/canlog ] || fail "/dev/canlog left behind"
insmod ./canlog.ko ifname=vcan0 ring_size=$RING || fail "reload"
rmmod canlog || fail "second rmmod"

step "8. kernel log is clean"
if dmesg | grep -E "WARNING|BUG|Oops|refcount|waiting for vcan0 to become free"; then
    fail "kernel warnings"
fi
dmesg | grep canlog
echo
echo "ALL CHECKS PASSED"
