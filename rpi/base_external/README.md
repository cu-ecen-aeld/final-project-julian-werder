# base_external: Buildroot external tree

Everything Buildroot needs on top of its stock Raspberry Pi 3 64-bit setup. The external is named `CANLOG`, so
paths in here use `$(BR2_EXTERNAL_CANLOG_PATH)`. `../build.sh` passes it to Buildroot.

## Files
| Path | What it does |
|---|---|
| `external.desc`, `external.mk`, `Config.in` | register the external and its three packages |
| `configs/canlog_rpi3_defconfig` | the image config, see below |
| `board/config.txt` | Pi boot config: 64-bit, serial console on `ttyAMA0`, SPI on, `mcp2515-can0` overlay |
| `board/linux-can.fragment` | kernel options: CAN, raw sockets, CAN dev, vcan, MCP251x, USB ACM, slcan (all `=m`) |
| `rootfs_overlay/etc/init.d/S40can` | brings `can0` up at 500 kbit/s |
| `rootfs_overlay/etc/init.d/S41canlog` | loads `canlog`, starts `canlogd` |
| `rootfs_overlay/etc/modules-load.d/can.conf` | modules `S11modules` loads at boot |
| `package/canlog/` | builds `../canlog` with the `kernel-module` infra, plus `canlogctl` and `canlog-dump` |
| `package/canlogd/` | builds `../canlogd` (`canlogd`, `canloss`), depends on `canlog` for `canlog.h` |
| `package/canflash/` | builds `../canflash`, copies `../../common/blproto` into its build dir first |

All three packages use `SITE_METHOD = local`, so the sources come straight from this repo (no separate source repo
and no hash bumps like in assignment 9). After a source change, `make -C buildroot <pkg>-rebuild all`.

## defconfig
Buildroot's `raspberrypi3_64_defconfig` plus:
- the CAN kernel fragment and our `config.txt`
- `can-utils` (`cansend`, `candump`, `cangen`, `slcand`), `iproute2` (`ip link ... type can`), `kmod`
- `dropbear` for ssh, `ntp` (`ntpd`, the Pi has no RTC), DHCP on `eth0`
- hostname `canlog`, root password `root`, 120 MB ext4 rootfs
- the `canlog`, `canlogd` and `canflash` packages

Change it with `make -C buildroot menuconfig`, then `../save-config.sh` writes it back here.

## Boot scripts
- `can.conf` loads `spi-bcm2835` and `mcp251x` because a devtmpfs-only `/dev` never autoloads modules for device
  tree devices, so without it there's no SPI controller and no `can0`. `cdc-acm` and `slcan` are for the USB
  adapter.
- `S40can`: if `/sys/class/net/can0` exists (the HAT probed), sets the bitrate and brings it up. Otherwise it waits
  up to 5 s for `/dev/ttyACM0`, starts `slcand -o -c -s6` (500 kbit/s) on it as `can0` and brings that up. With
  neither it exits 1, and `canlog` still attaches if `can0` shows up later.
- `S41canlog`: `modprobe canlog`, then `canlogd -d -f /root/canlog.log` through `start-stop-daemon`. `stop` sends
  SIGTERM, waits up to 5 s for `canlogd` to exit, then `rmmod canlog`.

The overlay scripts have to be mode 755 in git. A 644 script is skipped by `rcS` without a message (that happened
on the first boot).
