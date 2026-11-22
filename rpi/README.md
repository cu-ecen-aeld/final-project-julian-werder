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
- `canlog/`: kernel module source and `canlogctl`
- `canlogd/`: daemon source and `canloss`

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
`canlogctl` (installed to `/usr/bin`) shows the counters and sets which frames the module keeps:
```
canlogctl stats                       # received dropped ignored filtered buffered capacity
canlogctl clear                       # discard buffered frames, zero the counters (filters stay)
canlogctl filter 0A0:7FF 0B0:7F0      # keep only matching frames, <id>:<mask> in hex, up to 16
canlogctl filter none                 # keep everything again (the default)
canlogctl filters                     # print the current set ("none" if empty)
```
A frame is kept if `(can_id & mask) == (id & mask)` for any filter, like a SocketCAN filter. `can_id` includes the
EFF (`80000000`) and RTR (`40000000`) flags. Frames that don't match are counted in `filtered`, not stored. More than
16 filters fails with `EINVAL`.
- The interface may come up after the module loads, or go away while it's loaded: canlog attaches when it registers
  and detaches when it's removed.
- When the ring is full the oldest frame is overwritten and `dropped` goes up.

Test without a CAN bus (vcan, e.g. in QEMU): copy `canlog.ko`, the test programs built from `canlog/test/` and
`canlog/test/qemu-canlog-test.sh` to the target, together with `canlogctl` (built from `canlog/canlogctl.c`, the test
needs it in the same directory), and run `sh qemu-canlog-test.sh`. It checks load before the
interface exists, in-order reads, overflow counting, blocking reads, the ID/mask filters (matching frames kept, the
rest counted in `filtered`, `filter none`, more than 16 filters rejected), interface removal, and `rmmod` under traffic.

## canlogd daemon
`canlogd` reads `/dev/canlog` and appends every frame to `/root/canlog.log` (on the SD card; `/var/log` is tmpfs),
one candump-style line per frame: `(1731700000.123456) 0A0 [8] 01 02 03 04 05 06 07 08`. It flushes after every read
and syncs to the card at most once a second. `-d` runs it as a daemon (messages go to syslog), `-f` changes the file,
`-m` the size at which it rotates to `canlog.log.1` (default 32 MiB, so the log stays under ~64 MiB of the rootfs).

At boot `S40can` brings up `can0`, then `S41canlog` loads the module and starts `canlogd`. `S41canlog stop` stops the
daemon before `rmmod`, since the module can't unload while `canlogd` holds `/dev/canlog` open.

### TCP stream
`canlogd` also streams the same lines live on TCP port 9000 (`-p port` changes it, `-p 0` turns it off):
```
nc <pi> 9000
```
Up to 8 clients, each gets every line from the moment it connects. A client that can't keep up is disconnected
("slow client" in syslog) so the log file never waits for it. A 9th client is closed right away. Whatever a client
sends is ignored.

### canloss
`canloss` measures how many frames of a numbered burst make it from the bus to a TCP client. It connects to the
stream, sends the emulator's start frame (ID `0x7F0`: byte 0 = 1, bytes 1-2 = frames per second, bytes 3-6 = frame
count, little endian), and counts the `0x7F1` lines that come back. The emulator numbers them from 0 in bytes 0-3.
```
canloss [-i can0] [-H host] [-p 9000] -r <fps> -n <count> [--no-trigger]
canloss -r 1000 -n 10000
```
It stops when `count` different sequence numbers have arrived (`received` is the total line count) or 2 s pass without a new `0x7F1` line. `--no-trigger` doesn't send the start
frame, so something else has to send the burst (`-r` isn't needed then). Output:
```
expected=10000
received=10000 missing=0 duplicates=0 out_of_order=0
canlog dropped=0 (+0 during the run)
rx_dropped=0 (+0 during the run)
rx_over_errors=0 (+0 during the run)
```
- `missing` counts sequence numbers never seen, including the tail up to `count-1`. `received` counts every `0x7F1`
  line, duplicates included.
- `canlog dropped` is the module's ring overflowing. `rx_dropped` and `rx_over_errors` are `can0`'s counters from
  `/sys/class/net/can0/statistics/`, so loss inside the MCP2515 driver shows up separately from loss in canlog. Each
  is the absolute value with the change during the run in brackets. A counter that can't be read (no `/dev/canlog`,
  no such interface) prints `unavailable`.

### Loss test
This is the procedure for the Pi. An 8-byte standard frame is about 125 bits, so 4000 frames/s is 100% of the
500 kbit/s bus.
1. Boot the Pi with the emulator wired to the HAT and `canlogd` running (the default after boot).
2. `canlogctl clear` and `canlogctl filter none`, so the counters start from 0 and nothing is filtered.
3. Run `canloss -r <fps> -n 10000` for each row below, one after the other. Wait for the output before the next.
4. Copy the numbers into the table. `canlog dropped`, `rx_dropped` and `rx_over_errors` are the values in brackets
   (the change during the run).

| fps  | bus load | received | missing | dup | ooo | canlog dropped | rx_dropped | rx_over_errors |
|------|----------|----------|---------|-----|-----|----------------|------------|----------------|
| 1000 | 25%      |          |         |     |     |                |            |                |
| 2000 | 50%      |          |         |     |     |                |            |                |
| 3000 | 75%      |          |         |     |     |                |            |                |
| 3600 | 90%      |          |         |     |     |                |            |                |

Each run is 10000 frames. The emulator's normal messages keep running during a burst, so the real bus load is a bit
higher than the column says.

### Clock
The Pi has no RTC, so after boot the clock starts at 1970 and `ntpd` (Buildroot's `ntp` package, started by `S49ntp`)
sets it once it reaches a server over `eth0`. Frames logged before NTP syncs have 1970 timestamps. `canlogd` logs
a warning at start if the clock looks unset ("clock not set, timestamps start at 1970 until NTP syncs"). It needs a
network with internet access; without one the timestamps stay at 1970.

### Tests without a CAN bus
Copy `canlogd`, `canloss`, `canlog.ko`, `cansend-seq`, `S41canlog`, the test helpers `tcpclient` and `sendburst`
(built from `canlogd/test/`, BusyBox has no `nc`) and `canlogd/test/qemu-canlogd-test.sh` to the target and run
`sh qemu-canlogd-test.sh`. It checks startup without the module, in-order logging, nothing lost on SIGTERM, appending
across restarts, two TCP clients, a stalled client being dropped, the 9th client being closed, `canloss` reporting
0 missing on a 1000-frame burst, and the init script.

## Notes
- The overlay's `oscillator` must match the crystal on the CAN HAT (12 MHz on current boards, 8 MHz on older ones).
