# canflash: reflash the NUCLEO over CAN

Pi side of the CAN reflasher. It talks to my bootloader on the NUCLEO-H723ZG (`stm32/bootloader/`) and pushes a new
app image over the same bus the logger listens on. The protocol, flash layout, first-time ST-LINK setup and recovery
are in [../../docs/reflash.md](../../docs/reflash.md).

## Files
- `canflash.c`: the tool
- `Makefile`: builds `canflash` (and `fakenode` on request) with `../../common/blproto`, or a copy in `blproto/`
  when Buildroot builds it (the package copies it in, since a local site only gets this folder)
- `test/fakenode.c`: the bootloader core (`bl_core.c`) on a RAM "flash" behind a raw CAN socket, in place of the NUCLEO
- `test/qemu-canflash-test.sh`: the vcan test

## Usage
```
canflash [-i can0] [-n node] [-x] <image.bin>
canflash [-i can0] [-n node] [-x] --info
```
- Defaults are `can0` and node 1 (the emulator). Nodes are 0-15.
- `-x` sends and expects 29-bit IDs (same numbers, EFF flag set), for USB adapters that only pass extended frames.
  The bootloader answers in whatever format the HELLO came in.
- `--info` prints the bootloader version, whether the app is valid and the max image size. It gets that by sending
  HELLO, so a running app resets into the bootloader for about 200 ms.
- The image is the raw `can_emulator.bin` from the app build. Up to 917472 bytes, padded to 32 with `0xFF`.

Steps: HELLO every 10 ms for up to 3 s until INFO or an announce, then ERASE (30 s), WRITE every 32-byte word as a
WRITE frame plus 4 DATA frames (200 ms, 5 tries each), VERIFY with the CRC-32 (2 s) and RUN (2 s). It only accepts a
reply for the step it's on, so stale replies from a retry are dropped. It prints progress every 10%, then:
```
done: size=102400 crc=1a2b3c4d time=1.86 s rate=53.8 KB/s
```
Exit 0 only after VERIFY and RUN both replied OK, 1 on any failure (it prints the step, offset and status), 2 on a
usage error.

## fakenode
```
fakenode [-i vcan0] [-n node] [-f offset]
```
Sends the announce at start, answers HELLO, and on RUN prints `RUN size=<n> crc=<8 hex>` and exits. `-f` makes
programming fail at that offset, to test the error path. It uses 11-bit IDs only. Built on demand with
`make fakenode`, not part of the image.

## Test without a CAN bus
```
bash rpi/canflash/test/qemu-canflash-test.sh
```
Runs on the host. It cross-compiles `canflash` and `fakenode`, copies them into a fresh copy of the QEMU rootfs and
boots it, then checks over ssh:
- a. `--info` reports bootloader version 1 and 896 KB
- b. a 100 KB random image flashes, and the CRC and size match on both ends and the host's crc32
- c. a programming failure at offset `0x4e20` exits 1 and names the offset
- d. a 917473-byte image is refused before anything is sent

Paths are set with `CROSS_CC`, `IMG_DIR`, `KO_DIR` and `WORK` (see the top of the script). Only one QEMU can run at a
time, it uses host ports 10022 and 9000. On vcan it moves 100 KB at about 55 KB/s.
