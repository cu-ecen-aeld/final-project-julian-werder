# Demo script

Pi 3B+ with the Waveshare CAN HAT on a 500 kbit/s bus with the NUCLEO emulator (120 ohm at both ends), Pi on the same
network as my laptop. `<pi>` is its address.

## 1. Boot
Power the Pi and watch the serial console (or ssh in as root once dropbear is up). `S40can` brings up `can0`,
`S41canlog` loads the module and starts `canlogd`, `S49ntp` starts `ntpd`.
```
lsmod | grep canlog
pidof canlogd
date                      # 1970 until ntpd syncs, then the real time
```

## 2. The bus is alive
```
ip -s link show can0
```
Shows `can0` up at 500000 with RX packets counting. Run it twice a few seconds apart to show the numbers go up.

## 3. Emulator traffic
The NUCLEO sends the car message table (IDs 0x0A0 to 0x0D0, 10 to 100 ms periods).
```
canlog-dump
```
Ctrl+C after a few lines.

## 4. The log file
```
tail -f /root/canlog.log
wc -l /root/canlog.log
```
Same lines as the dump, one per frame: `(sec.usec) ID [len] bytes`.

## 5. Two nc clients
On the laptop, two terminals:
```
nc <pi> 9000
```
Both print the same live stream. Close one with Ctrl+C and show the other keeps going. On the Pi, `canlogd` logs
the connects and disconnects to syslog (`tail /var/log/messages`).

## 6. A filter
```
canlogctl filter 0A0:7FF 0B0:7FF
canlogctl filters
```
Only IDs 0x0A0 and 0x0B0 are left in the `nc` windows and the log. Then:
```
canlogctl stats           # filtered counts everything that was left out
canlogctl filter none     # all IDs are back
```

## 7. Stats
```
canlogctl stats
```
`received`, `dropped` (ring overflow, should be 0), `ignored`, `filtered`, `buffered`, `capacity`.

## 8. One loss run
```
canlogctl clear
canloss -r 2000 -n 10000
```
About 5 s. It prints `received`, `missing`, `duplicates`, `out_of_order`, then the canlog `dropped` counter and `can0`'s
`rx_dropped` and `rx_over_errors`. All zero missing means nothing was lost between the bus and the TCP client at 50%
bus load. The full table (1000 to 3600 frames/s) is in `rpi/README.md`.

## 9. Reflash over CAN
The emulator sends a version frame, ID 0x0F0, once a second. Bytes 0-3 are the firmware version. Before this part,
version 1 must be on the board: after the ST-LINK flash the board has no app record and sits in the bootloader, so
copy the default build `can_emulator.bin` to the Pi (`cat build/Debug/can_emulator.bin | ssh root@<pi> 'cat >
/root/app.bin'`) and run `canflash /root/app.bin` once.
```
canlog-dump | grep 0F0
```
Shows version 1 (`01 00 00 00`). On the laptop, build version 2 and copy it over:
```
cd stm32 && cmake --preset Debug -DEMU_EXTRA_DEFINES="EMU_FW_VERSION=2" && cmake --build --preset Debug
cat build/Debug/can_emulator.bin | ssh root@<pi> 'cat > /root/app.bin'
```
On the Pi:
```
canflash /root/app.bin
```
Progress prints every 10%, then the size, CRC, time and KB/s, and it exits 0 after VERIFY and RUN replied OK.
```
canlog-dump | grep 0F0
```
Now it says version 2. The flash frames (IDs 0x701, 0x741, 0x781) are in `/root/canlog.log`. Details are in
[reflash.md](reflash.md).
