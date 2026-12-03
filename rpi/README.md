# Raspberry Pi: CAN logger gateway

Raspberry Pi 3 Model B+ side: the Buildroot setup, the `canlog` kernel module, the `canlogd` daemon, the `canflash`
reflash tool and the class demo scripts. Each folder has its own README with the details.

How a frame gets from the bus to the SD card and the network:
```
CAN bus -> mcp251x (HAT) or slcan (USB adapter) -> can0 -> canlog.ko ring buffer -> /dev/canlog
        -> canlogd -> /root/canlog.log (SD card)
                   -> TCP 9000 (up to 8 clients, e.g. nc or demo/stream.ps1)
```
`canflash` sits next to this on its own raw CAN socket and talks to the NUCLEO bootloader, see
[../docs/reflash.md](../docs/reflash.md).

## Layout
| Folder | What's in it | README |
|---|---|---|
| `buildroot/` | Buildroot submodule (same commit as the course assignments) | |
| `base_external/` | our Buildroot external tree: defconfig, boot config, kernel fragment, init scripts, packages | [base_external](base_external/README.md) |
| `canlog/` | kernel module, `canlogctl`, test tools | [canlog](canlog/README.md) |
| `canlogd/` | logger daemon with the TCP stream, `canloss`, test tools | [canlogd](canlogd/README.md) |
| `canflash/` | reflash tool, `fakenode`, QEMU test | [canflash](canflash/README.md) |
| `demo/` | `demo.sh` (Pi) and `stream.ps1` (laptop) for the class demo | [demo](demo/README.md) |

The bootloader protocol code shared with the NUCLEO is in [../common/blproto](../common/blproto/README.md).

Scripts in this folder:
- `build.sh`: builds the image (first run sets up `buildroot/.config` from our defconfig)
- `save-config.sh`: saves `make menuconfig` changes back to `base_external/configs/canlog_rpi3_defconfig`
- `clean.sh`: `make distclean` in the submodule
- `shared.sh`: shared names, and drops `PATH` entries with spaces (WSL adds Windows paths, Buildroot refuses them)

## Build and flash
```
./build.sh
```
The first build downloads the toolchain and kernel and takes a while (hours on the laptop). The image is
`buildroot/output/images/sdcard.img`. Write it to the SD card with Raspberry Pi Imager ("Use custom") or `dd`.
Login is root/root on the serial console or over ssh (dropbear, DHCP on eth0).

After editing module, daemon or flash tool source:
```
make -C buildroot canlog-rebuild canlogd-rebuild canflash-rebuild all
```
Always build through `build.sh` or after `. ./shared.sh`, a raw `make` in WSL fails with "PATH contains spaces".

## What's on the image
| Where | What |
|---|---|
| `/lib/modules/.../canlog.ko.xz` | the kernel module, loaded by `S41canlog` |
| `/usr/bin/canlogd` | the logger daemon, started by `S41canlog` |
| `/usr/bin/canlogctl` | counters and filters |
| `/usr/bin/canlog-dump` | prints frames straight from `/dev/canlog` |
| `/usr/bin/canloss` | loss test client |
| `/usr/bin/canflash` | reflashes the NUCLEO over CAN |
| `/root/canlog.log` (+ `.1`) | the log, on the SD card |

`fakenode`, `sendburst`, `demo.sh` and the demo `.bin` images are not packaged. They get copied over by hand, see
[demo/README.md](demo/README.md).

## Boot order
1. `S11modules` loads `spi-bcm2835`, `mcp251x`, `cdc-acm` and `slcan` (from `modules-load.d/can.conf`).
2. `S40can` brings up `can0` at 500 kbit/s: the HAT if it probed, otherwise a USB slcan adapter on `/dev/ttyACM0`.
3. `S41canlog` loads `canlog` and starts `canlogd -d`. canlog also attaches if `can0` shows up later.
4. `S49ntp` starts `ntpd`. The Pi has no RTC, so timestamps are 1970 until it syncs.

## CAN hardware
- **Waveshare RS485 CAN HAT (MCP2515)**: the plan. SPI0 CE0, interrupt on GPIO25, 12 MHz crystal in
  `board/config.txt`. The overlay's `oscillator` must match the crystal on the HAT (12 MHz on current boards, 8 MHz
  on older ones).
- **USB slcan adapter** (e.g. the team's DTI tool, shows up as `/dev/ttyACM0`): the fallback in `S40can` when the
  HAT doesn't probe. The one I tested only passes 29-bit frames, so `canflash -x` and the `EMU_CAR_BUS` emulator
  build (both use extended IDs) are needed with it.
- **vcan**: for tests and the class demo, `demo.sh setup` makes `can0` a virtual bus.

## Tests
| What | Where | Runs on |
|---|---|---|
| canlog module | `canlog/test/qemu-canlog-test.sh` | the target (QEMU or Pi), vcan |
| canlogd, TCP stream, canloss | `canlogd/test/qemu-canlogd-test.sh` | the target, vcan |
| canflash against fakenode | `canflash/test/qemu-canflash-test.sh` | the host, boots its own QEMU |
| blproto + bootloader core | `bash ../common/blproto/tests/run_tests.sh` | the host (libcheck) |

## Status (2026-12-02)
- The Pi boots the image, syncs NTP, and the vcan tests pass on it (log, 2 TCP clients, filter, 50k frames with 0
  dropped).
- The HAT's `mcp251x` probe fails with -110 (timeout), not solved yet (seating or crystal). The USB slcan adapter
  works as `can0` and captured a real car bus in listen-only mode.
- `canflash` on the real NUCLEO over the bus is not done yet. The demo uses `fakenode` on vcan.
