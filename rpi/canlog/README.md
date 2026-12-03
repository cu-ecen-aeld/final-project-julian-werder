# canlog: kernel module

Out of tree kernel module that captures every classic CAN frame received on one SocketCAN interface (default `can0`)
into a ring buffer. Userspace reads the frames from `/dev/canlog`.

## Files
- `canlog.c`: the module
- `canlog.h`: record format and ioctls, shared with `canlogd`, `canloss` and `canlogctl`
- `canlogctl.c`: counters and filters from the shell
- `Makefile`: kbuild, `make KERNELDIR=<kernel build dir>` for a manual build (Buildroot uses `kernel-module` infra)
- `test/canlog-dump.c`: prints frames from `/dev/canlog` (installed on the image)
- `test/cansend-seq.c`: sends numbered frames without can-utils
- `test/qemu-canlog-test.sh`: the vcan test

## How it works
- A netdevice notifier watches for the interface named by `ifname`. When it registers, canlog calls
  `can_rx_register()` on it with id 0 and mask 0, so it sees every frame. When it goes away, canlog detaches. So the
  module can load before `can0` exists (the HAT or slcan coming up late) and survives the driver being removed.
- The receive callback runs in softirq context. It takes a timestamp (`CLOCK_REALTIME`), checks the filters and puts
  a 24-byte `struct canlog_record` in the ring, all under one spinlock.
- When the ring is full the oldest frame is overwritten and `dropped` goes up. CAN FD/XL frames are counted in
  `ignored`, frames that don't match a filter in `filtered`.
- `read()` returns whole records, oldest first, and blocks until there is at least one (or `-EAGAIN` with
  `O_NONBLOCK`). A read smaller than one record is `-EINVAL`. `poll()` works too.
- On unload it waits for in-flight callbacks (`synchronize_net()` + `rcu_barrier()`) before freeing the ring, so
  `rmmod` under traffic is safe.

Module parameters:
```
modprobe canlog                       # ifname=can0 ring_size=1024 by default
modprobe canlog ifname=vcan0 ring_size=4096
```
`ring_size` is 1 to 65536 frames (24 bytes each).

## Record and ioctls (`canlog.h`)
| Field | Size | |
|---|---|---|
| `timestamp_ns` | 8 | `CLOCK_REALTIME` when the frame reached canlog |
| `can_id` | 4 | as in `struct can_frame`: ID plus the EFF/RTR/ERR flags |
| `len` | 1 | payload bytes, 0..8 |
| `reserved` | 3 | 0 |
| `data` | 8 | payload |

| ioctl | What it does |
|---|---|
| `CANLOG_IOC_GET_STATS` | copies `received`, `dropped`, `ignored`, `filtered`, `buffered`, `capacity` |
| `CANLOG_IOC_CLEAR` | discards buffered frames and zeroes the counters (filters stay) |
| `CANLOG_IOC_SET_FILTERS` | replaces the filter set (`count` 0 = keep everything, more than 16 = `EINVAL`) |
| `CANLOG_IOC_GET_FILTERS` | copies the current filter set |

## canlog-dump and canlogctl
```
canlog-dump                           # print frames as they arrive (Ctrl+C to stop)
canlog-dump -s                        # print the counters and exit
canlog-dump -c                        # clear the ring and counters and exit
canlog-dump -n 100 -q                 # read 100 frames, check cansend-seq numbering instead of printing

canlogctl stats                       # received dropped ignored filtered buffered capacity
canlogctl clear                       # discard buffered frames, zero the counters (filters stay)
canlogctl filter 0A0:7FF 0B0:7F0      # keep only matching frames, <id>:<mask> in hex, up to 16
canlogctl filter none                 # keep everything again (the default)
canlogctl filters                     # print the current set ("none" if empty)
```
A frame is kept if `(can_id & mask) == (id & mask)` for any filter, like a SocketCAN filter. `can_id` includes the
EFF (`80000000`) and RTR (`40000000`) flags, so a 29-bit frame needs the EFF bit in both id and mask
(`800007F1:9FFFFFFF`). Frames that don't match are counted in `filtered`, not stored.

Reading `/dev/canlog` takes the frames out of the ring, so `canlog-dump` and `canlogd` share them: while `canlogd`
runs, `canlog-dump` only sees part of the traffic. Use the log file or the TCP stream to watch everything.

## Test without a CAN bus
Copy `canlog.ko`, `canlogctl`, `cansend-seq`, `canlog-dump` and `test/qemu-canlog-test.sh` to the target (QEMU or the
Pi) into one directory, plus `can.ko`, `can-raw.ko`, `can-dev.ko` and `vcan.ko` if that kernel has CAN as modules
that aren't installed, then:
```
sh qemu-canlog-test.sh
```
It checks load before the interface exists, in-order reads, overflow counting, blocking reads, the ID/mask filters
(matching frames kept, the rest counted in `filtered`, `filter none`, more than 16 filters rejected), interface
removal, and `rmmod` under traffic. It stops at the first failed check.
