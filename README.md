# AESD Final Project: CAN Logger Gateway

A CAN bus logger and network gateway on a Raspberry Pi 3 Model B+ running a custom Buildroot image. A custom kernel
module captures every frame from the Linux CAN stack, timestamps it, and stores it in a ring buffer exposed as a
character device. A userspace daemon writes the frames to a log file on the SD card and streams them live to multiple
TCP clients. CAN hardware is a Waveshare RS485 CAN HAT connected over SPI, with a NUCLEO-H723ZG sending test traffic.

The main feature is the CAN reflasher: the Pi pushes new firmware to the NUCLEO over the same CAN bus, using my own
bootloader in flash sector 0 and the `canflash` tool on the Pi. The logger supports it by recording the flash traffic.
See [docs/reflash.md](docs/reflash.md).

The project is split by board. `stm32` holds the NUCLEO-H723ZG firmware that emulates the car's CAN bus, and `rpi`
holds the Raspberry Pi side: the Buildroot setup, kernel module, daemon and client.

## Using it
- Live stream: `nc <pi> 9000` prints every frame as a candump-style line, e.g. `(1731700000.123456) 0A0 [8] 01 02 ...`.
  Up to 8 clients; the log file is `/root/canlog.log` on the Pi.
- `canlogctl stats | clear | filters | filter none | filter <id>:<mask> [...]` (hex) shows the module's counters and
  chooses which frames it keeps, like a SocketCAN filter.
- `canloss -r <fps> -n <count>` asks the emulator for a numbered burst and reports received, missing, duplicate and
  out-of-order frames plus the canlog and `can0` drop counters. The loss procedure and the results table (1000 to 3600
  frames/s, about 125 bits per frame, so 4000 frames/s is a full 500 kbit/s bus) are in [rpi/README.md](rpi/README.md).
- `canflash [-i can0] [-n node] <image.bin>` reflashes the NUCLEO over CAN, `canflash [-i can0] [-n node] --info`
  prints the bootloader info (it sends HELLO, so a running app restarts through the bootloader). Setup, protocol and recovery are in [docs/reflash.md](docs/reflash.md).
- The Pi has no RTC. `ntpd` sets the clock after boot, and frames logged before it syncs have 1970 timestamps.
- The demo script is in [docs/demo.md](docs/demo.md).

See the [Project Overview](https://github.com/cu-ecen-aeld/final-project-julian-werder/wiki/Project-Overview) for the
project plan, and the [Schedule](https://github.com/cu-ecen-aeld/final-project-julian-werder/wiki/Schedule) for sprint
status.
