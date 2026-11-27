#!/bin/bash
# canflash against fakenode on a vcan interface in QEMU (no CAN hardware needed).
#
#   bash rpi/canflash/test/qemu-canflash-test.sh
#
# Runs on the host: cross-compiles canflash and fakenode, makes the test images with dd,
# copies everything into a FRESH COPY of ~/scratch/canlog-img/rootfs.ext4 (debugfs, no
# sudo), boots one QEMU (ssh on host port 10022), runs the checks over ssh and prints
# PASS/FAIL per check. Exit 0 only if every check passed. Only one QEMU may run at a
# time on this machine (ports 10022/9000 are host-global).
#
# Environment: CROSS_CC (default: assignment-5 Buildroot aarch64-linux-gcc),
# KO_DIR (default ~/scratch/canlogd-test, the CAN/vcan modules for that kernel; insmod in the guest),
# IMG_DIR (default ~/scratch/canlog-img, holds Image and rootfs.ext4),
# WORK (default ~/scratch/reflash-test/run).
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "$HERE/.." && pwd)
CROSS_CC=${CROSS_CC:-$HOME/AESD/assignment-5-julian-werder/buildroot/output/host/bin/aarch64-linux-gcc}
IMG_DIR=${IMG_DIR:-$HOME/scratch/canlog-img}
KO_DIR=${KO_DIR:-$HOME/scratch/canlogd-test}   # can.ko can-raw.ko can-dev.ko vcan.ko built for this Image
WORK=${WORK:-$HOME/scratch/reflash-test/run}
GUEST_DIR=/root/cf
FAIL_OFFSET=20000                 # 0x4e20, inside the 100 KB image, multiple of 32
GOOD_SIZE=102400
BIG_SIZE=917473                   # BL_APP_MAX_SIZE + 1

FAILS=0
QP=""
SSH="sshpass -p root ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=5 -o LogLevel=ERROR -p 10022 root@127.0.0.1"

pass() { echo "PASS: $*"; }
fail() { echo "FAIL: $*"; FAILS=$((FAILS + 1)); }
step() { echo; echo "== $*"; }
# g <command>: run a command in the guest, return its exit status
g() { $SSH "cd $GUEST_DIR && $1" 2>&1; }

cleanup() {
    if [ -n "$QP" ] && kill -0 "$QP" 2>/dev/null; then
        $SSH poweroff > /dev/null 2>&1
        for _ in $(seq 1 20); do kill -0 "$QP" 2>/dev/null || break; sleep 1; done
        kill -0 "$QP" 2>/dev/null && kill "$QP"
    fi
}
trap cleanup EXIT

if pgrep -x qemu-system-aar > /dev/null; then
    echo "FAIL: another qemu-system-aarch64 is running, refusing to start a second one"
    exit 1
fi

step "build (cross, -Wall -Wextra -Werror) and images"
rm -rf "$WORK"; mkdir -p "$WORK"
make -C "$SRC" clean > /dev/null
make -C "$SRC" canflash fakenode CC="$CROSS_CC" > "$WORK/build.log" 2>&1 || { cat "$WORK/build.log"; echo "FAIL: build"; exit 1; }
cp "$SRC/canflash" "$SRC/fakenode" "$WORK/"
for m in can can-raw can-dev vcan; do cp "$KO_DIR/$m.ko" "$WORK/" || { echo "FAIL: $m.ko missing in $KO_DIR"; exit 1; }; done
make -C "$SRC" clean > /dev/null
dd if=/dev/urandom of="$WORK/img100k.bin" bs=$GOOD_SIZE count=1 2> /dev/null
dd if=/dev/urandom of="$WORK/img-big.bin" bs=$BIG_SIZE count=1 2> /dev/null
[ "$(stat -c %s "$WORK/img100k.bin")" = $GOOD_SIZE ] || { echo "FAIL: image size"; exit 1; }
[ "$(stat -c %s "$WORK/img-big.bin")" = $BIG_SIZE ] || { echo "FAIL: big image size"; exit 1; }

step "fresh rootfs copy, files in with debugfs"
cp "$IMG_DIR/rootfs.ext4" "$WORK/rootfs.ext4"     # follows a symlink: a copy, never the original
e2fsck -fy "$WORK/rootfs.ext4" > "$WORK/fsck.log" 2>&1
[ $? -le 1 ] || { echo "FAIL: e2fsck"; exit 1; }
{
    echo "mkdir $GUEST_DIR"
    echo "cd $GUEST_DIR"
    for f in canflash fakenode img100k.bin img-big.bin can.ko can-raw.ko can-dev.ko vcan.ko; do
        echo "write $WORK/$f $f"
        echo "sif $GUEST_DIR/$f mode 0100755"
    done
} > "$WORK/dbg.cmd"
debugfs -w -f "$WORK/dbg.cmd" "$WORK/rootfs.ext4" > "$WORK/debugfs.log" 2>&1 || { echo "FAIL: debugfs"; exit 1; }

step "boot QEMU"
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -smp 1 \
    -kernel "$IMG_DIR/Image" \
    -append "rootwait root=/dev/vda console=ttyAMA0" \
    -netdev user,id=eth0,hostfwd=tcp::10022-:22 \
    -device virtio-net-device,netdev=eth0 \
    -drive file="$WORK/rootfs.ext4",if=none,format=raw,id=hd0 \
    -device virtio-blk-device,drive=hd0 -device virtio-rng-pci \
    > "$WORK/console.log" 2>&1 &
QP=$!
up=0
for _ in $(seq 1 60); do
    if $SSH true 2> /dev/null; then up=1; break; fi
    sleep 3
done
[ $up = 1 ] || { echo "FAIL: ssh never came up"; exit 1; }
for m in can can-raw can-dev vcan; do g "grep -q \"^\$(echo $m | tr - _) \" /proc/modules || insmod ./$m.ko" || { echo "FAIL: insmod $m.ko"; exit 1; }; done
g "ip link add dev vcan0 type vcan && ip link set vcan0 up" || { echo "FAIL: vcan0"; exit 1; }
echo "guest up, vcan0 ready"

# start_fake <extra fakenode args>: fakenode in the background, log in fn.log
start_fake() {
    g "rm -f fn.log; (./fakenode -i vcan0 $1 > fn.log 2>&1 < /dev/null &) ; sleep 1; cat fn.log"
}
stop_fake() { g "kill \$(pidof fakenode) 2>/dev/null; sleep 1; true"; }

step "a. canflash --info"
start_fake ""
OUT=$(g "./canflash --info -i vcan0; echo rc=\$?")
echo "$OUT"
if echo "$OUT" | grep -q "bootloader version 1" && echo "$OUT" | grep -q "max image 896 KB" && echo "$OUT" | grep -q "rc=0"; then
    pass "a: --info prints bootloader version 1, max 896 KB"
else
    fail "a: --info output"
fi
stop_fake

step "b. flash a 100 KB random image"
start_fake ""
OUT=$(g "./canflash -i vcan0 img100k.bin; echo rc=\$?")
echo "$OUT"
sleep 1
FN=$(g "cat fn.log")
echo "fakenode: $FN"
CF_CRC=$(echo "$OUT" | sed -n 's/^done: size=[0-9]* crc=\([0-9a-f]\{8\}\) .*/\1/p')
CF_SIZE=$(echo "$OUT" | sed -n 's/^done: size=\([0-9]*\) crc=.*/\1/p')
FN_CRC=$(echo "$FN" | sed -n 's/^RUN size=[0-9]* crc=\([0-9a-f]\{8\}\)$/\1/p')
FN_SIZE=$(echo "$FN" | sed -n 's/^RUN size=\([0-9]*\) crc=.*/\1/p')
HOST_CRC=$(python3 -I -c 'import sys,zlib; print("%08x" % zlib.crc32(open(sys.argv[1],"rb").read()))' "$WORK/img100k.bin")
echo "canflash crc=$CF_CRC size=$CF_SIZE, fakenode crc=$FN_CRC size=$FN_SIZE, host crc32=$HOST_CRC"
if echo "$OUT" | grep -q "rc=0"; then pass "b: canflash exit 0"; else fail "b: canflash exit status"; fi
if [ -n "$CF_CRC" ] && [ "$CF_CRC" = "$FN_CRC" ] && [ "$CF_SIZE" = "$FN_SIZE" ] && [ "$CF_SIZE" = $GOOD_SIZE ]; then
    pass "b: fakenode RUN crc/size == canflash crc/size"
else
    fail "b: crc/size mismatch"
fi
if [ "$CF_CRC" = "$HOST_CRC" ]; then pass "b: crc matches host crc32 of the file"; else fail "b: crc differs from host crc32"; fi
stop_fake

step "c. fakenode -f $FAIL_OFFSET (programWord fails)"
start_fake "-f $FAIL_OFFSET"
OUT=$(g "./canflash -i vcan0 img100k.bin; echo rc=\$?")
echo "$OUT"
if echo "$OUT" | grep -q "rc=1"; then pass "c: canflash exit 1"; else fail "c: canflash exit status"; fi
if echo "$OUT" | grep -q "failed at offset 0x00004e20"; then pass "c: output names offset 0x00004e20"; else fail "c: offset not named"; fi
stop_fake

step "d. $BIG_SIZE byte image is refused"
start_fake ""
OUT=$(g "./canflash -i vcan0 img-big.bin; echo rc=\$?")
echo "$OUT"
if echo "$OUT" | grep -q "rc=1"; then pass "d: canflash exit 1"; else fail "d: canflash exit status"; fi
if echo "$OUT" | grep -q "refusing"; then pass "d: refusal message"; else fail "d: no refusal message"; fi
stop_fake

echo
if [ $FAILS = 0 ]; then
    echo "SUMMARY: ALL CHECKS PASSED"
    exit 0
fi
echo "SUMMARY: $FAILS CHECK(S) FAILED"
exit 1
