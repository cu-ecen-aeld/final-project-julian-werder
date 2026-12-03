# canlogd: logger daemon and canloss

`canlogd` reads `/dev/canlog` and appends every frame to a log file on the SD card, and streams the same lines live
over TCP. `canloss` measures how many frames of a numbered burst make it from the bus to a TCP client.

## Files
- `canlogd.c`: the daemon
- `canloss.c`: the loss test client
- `Makefile`: builds both (`CANLOG_INC` points at `canlog.h`, `../canlog` by default)
- `test/tcpclient.c`: small TCP client for the test (BusyBox has no `nc`)
- `test/sendburst.c`: sends `0x7F1` numbered frames on vcan in place of the emulator
- `test/qemu-canlogd-test.sh`: the vcan test

## canlogd
```
canlogd [-d] [-f logfile] [-m maxbytes] [-p port]
  -d          run as a daemon (messages go to syslog)
  -f logfile  log file (default /root/canlog.log; /var/log is tmpfs)
  -m maxbytes rotate the log at this size (default 32 MiB, 0 = no limit)
  -p port     TCP port that streams the same lines live (default 9000, 0 = off)
```
One candump-style line per frame, 29-bit IDs as 8 hex digits:
```
(1731700000.123456) 0A0 [8] 01 02 03 04 05 06 07 08
(1731700000.124001) 18FF50E5 [8] 00 11 22 33 44 55 66 77
(1731700000.125010) 123 [0] remote
```
- It flushes after every read and syncs to the card at most once a second, so a power cut loses about a second.
- At `maxbytes` the file becomes `canlog.log.1` (replacing the old one), so the log stays under about 64 MiB of the
  120 MB rootfs.
- It opens `/dev/canlog`, the log file and the TCP port before it forks, so `S41canlog` sees startup errors in the
  exit code. A busy port only turns the stream off, the file logging still runs.
- SIGINT/SIGTERM stop it cleanly and it logs the module's counters. The signals are only unblocked inside `ppoll()`,
  so a stop can't get lost on an idle bus.
- It warns at start if the clock looks unset (before 2024), since timestamps are 1970 until NTP syncs.

At boot `S41canlog` loads the module and starts `canlogd -d -f /root/canlog.log`. `S41canlog stop` stops the daemon
and waits up to 5 s before `rmmod`, since the module can't unload while `canlogd` holds `/dev/canlog` open.

### TCP stream
```
nc <pi> 9000
```
Up to 8 clients, each gets every line from the moment it connects. The client sockets are non-blocking with a 64 KB
send buffer. A client that can't take a whole line right away is disconnected ("slow client" in syslog), so the log
file never waits for it. A 9th client is closed right away. Whatever a client sends is ignored. On Windows,
`../demo/stream.ps1` does the same as `nc`.

## canloss
```
canloss [-i can0] [-H host] [-p 9000] -r <fps> -n <count> [--no-trigger]
canloss -r 1000 -n 10000
```
It connects to the stream first, then sends the emulator's start frame (ID `0x7F0`: byte 0 = 1, bytes 1-2 = frames
per second, bytes 3-6 = frame count, little endian), and counts the `0x7F1` lines that come back. The emulator
numbers them from 0 in bytes 0-3. It stops when `count` different sequence numbers have arrived or 2 s pass without
a new `0x7F1` line. `--no-trigger` doesn't send the start frame, so something else has to send the burst (`-r`
isn't needed then; on vcan that's `sendburst can0 <count> [gap_us]`).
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
  `/sys/class/net/can0/statistics/`, so loss inside the CAN driver shows up separately from loss in canlog. Each is
  the absolute value with the change during the run in brackets. A counter that can't be read prints `unavailable`.
- canloss only uses 11-bit IDs (`0x7F0` out, `7F1` lines in). It doesn't work through an adapter that only passes
  29-bit frames, or with the `EMU_CAR_BUS` emulator build.

### Loss test
The procedure for the Pi with the emulator on the HAT. An 8-byte standard frame is about 125 bits, so 4000 frames/s
is 100% of the 500 kbit/s bus.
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
higher than the column says. Not filled in yet: the HAT doesn't probe (see [../README.md](../README.md)). On vcan
the Pi took 50000 frames with 0 dropped.

## Clock
The Pi has no RTC, so after boot the clock starts at 1970 and `ntpd` (Buildroot's `ntp` package, started by `S49ntp`)
sets it once it reaches a server over `eth0`. Frames logged before NTP syncs have 1970 timestamps. Without a network
with internet access the timestamps stay at 1970.

## Test without a CAN bus
Copy `canlogd`, `canloss`, `canlog.ko`, `cansend-seq`, `S41canlog`, `tcpclient`, `sendburst` and
`test/qemu-canlogd-test.sh` to the target into one directory (plus the CAN `.ko` files if the kernel needs them, as for
the canlog test), then:
```
make tcpclient sendburst              # on the host, with CROSS_COMPILE set for the target
sh qemu-canlogd-test.sh               # on the target
```
It checks startup without the module, in-order logging, nothing lost on SIGTERM, appending across restarts, two TCP
clients, a stalled client being dropped, the 9th client being closed, `canloss` reporting 0 missing on a 1000-frame
burst, and the init script. The TCP checks use port 9000: on the Assignment 5 QEMU image stop `aesdsocket` first.
