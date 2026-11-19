# Raspberry Pi: CAN logger gateway

Raspberry Pi 3 Model B+ side: the Buildroot setup, the `canlog` kernel module, the `canlogd` daemon and the TCP
client.

## Layout
- `buildroot/`: Buildroot submodule (same commit as the course assignments)
- `base_external/`: our external tree
  - `configs/canlog_rpi3_defconfig`: Buildroot's Raspberry Pi 3 64 bit defconfig plus CAN, can-utils, iproute2,
    dropbear and the canlog packages
  - `board/config.txt`: boot config with SPI and the `mcp2515-can0` overlay for the Waveshare RS485 CAN HAT
  - `board/linux-can.fragment`: kernel CAN options (CAN core, raw sockets, vcan, MCP251x driver)
  - `rootfs_overlay/etc/init.d/S40can`: brings `can0` up at 500 kbit/s on boot
  - `package/canlog`, `package/canlogd`: build the sources below straight from this repo (`SITE_METHOD = local`)
- `canlog/`: kernel module source
- `canlogd/`: daemon source

## Build and flash
```
./build.sh
```
The first build downloads the toolchain and kernel and takes a while. The image is
`buildroot/output/images/sdcard.img`. Write it to the SD card with Raspberry Pi Imager ("Use custom") or `dd`.
Login is root/root on the serial console or over ssh (dropbear, DHCP on eth0).

After editing module or daemon source: `make -C buildroot canlog-rebuild canlogd-rebuild all`.
After `make -C buildroot menuconfig`: `./save-config.sh`.

## canlog module
The MCP2515 on the HAT is driven by the kernel's `mcp251x` driver, which makes it the SocketCAN interface `can0`.
`canlog` registers on that interface with `can_rx_register()` and keeps every received frame, timestamped, in a ring
buffer that userspace reads from `/dev/canlog` (record format and ioctls in `canlog/canlog.h`).
```
modprobe canlog                       # ifname=can0 ring_size=1024 by default
canlog-dump                           # print frames as they arrive (Ctrl+C to stop)
canlog-dump -s                        # received / dropped / buffered counters
```
- The interface may come up after the module loads, or go away while it's loaded: canlog attaches when it registers
  and detaches when it's removed.
- When the ring is full the oldest frame is overwritten and `dropped` goes up.

Test without a CAN bus (vcan, e.g. in QEMU): copy `canlog.ko`, the test programs built from `canlog/test/` and
`canlog/test/qemu-canlog-test.sh` to the target and run `sh qemu-canlog-test.sh`. It checks load before the
interface exists, in-order reads, overflow counting, blocking reads, interface removal, and `rmmod` under traffic.

## canlogd daemon
`canlogd` reads `/dev/canlog` and appends every frame to `/root/canlog.log` (on the SD card; `/var/log` is tmpfs),
one candump-style line per frame: `(1731700000.123456) 0A0 [8] 01 02 03 04 05 06 07 08`. It flushes after every read
and syncs to the card at most once a second. `-d` runs it as a daemon (messages go to syslog), `-f` changes the file,
`-m` the size at which it rotates to `canlog.log.1` (default 32 MiB, so the log stays under ~64 MiB of the rootfs).

At boot `S40can` brings up `can0`, then `S41canlog` loads the module and starts `canlogd`. `S41canlog stop` stops the
daemon before `rmmod`, since the module can't unload while `canlogd` holds `/dev/canlog` open.

Test without a CAN bus: copy `canlogd`, `canlog.ko`, `cansend-seq`, `S41canlog` and
`canlogd/test/qemu-canlogd-test.sh` to the target and run `sh qemu-canlogd-test.sh`. It checks startup without the
module, in-order logging, nothing lost on SIGTERM, appending across restarts, and the init script.

## Notes
- The overlay's `oscillator` must match the crystal on the CAN HAT (12 MHz on current boards, 8 MHz on older ones).
