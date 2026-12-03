# Class demo

Scripts for the in-class demo. It runs on a virtual bus (vcan as `can0`), so it needs no HAT or NUCLEO. The
hardware version of the demo is [../../docs/demo.md](../../docs/demo.md).

- `demo.sh`: runs on the Pi, one step at a time with Enter in between
- `stream.ps1`: runs on the laptop, shows the live TCP stream (the same as `nc <pi> 9000`)

## Setup
The Pi is on the laptop's Ethernet share (Windows ICS). These aren't on the image, so copy them to `/root` once:
```
scp rpi/demo/demo.sh fakenode sendburst app_v1.bin app_v2.bin car-capture.log root@<pi>:/root/
```
Then on the Pi move `fakenode` and `sendburst` into `/usr/bin` and rename the capture to `/root/car-capture.log` if
needed. `fakenode` and `sendburst` are cross-built with `make fakenode` in `rpi/canflash` and `make sendburst` in
`rpi/canlogd`. `app_v1.bin` and `app_v2.bin` are any two app builds (the demo flashes them into `fakenode`).

## demo.sh
```
ssh root@<pi>
/root/demo.sh                 # every step, Enter between them
/root/demo.sh loss            # one step
DEMO_NOPAUSE=1 /root/demo.sh  # no Enter prompts
```
| Step | What it shows |
|---|---|
| `setup` | stops slcan, makes `can0` a vcan interface |
| `status` | `canlog` loaded, `canlogd` running, the clock from NTP, `can0` up |
| `car` | the start of the real car bus capture from 2026-12-02 (listen-only, through the USB slcan adapter) |
| `traffic` | `cangen` on 3 IDs, frames counted on `can0`, in `canlog-dump`, in the log file and in `canlogctl stats` |
| `filter` | `canlogctl filter 0A0:7FF`, only 0x0A0 gets through, then `filter none` |
| `loss` | `sendburst` sends 10000 numbered frames and `canloss --no-trigger` counts them |
| `flash` | `canflash` writes `app_v1.bin`, then `app_v2.bin`, into `fakenode`, and the flash frames show up in the log |
| `stop` | stops `cangen` and `fakenode` |

During `traffic`, start `stream.ps1` in two windows on the laptop to show two TCP clients getting the same stream.

## stream.ps1
```
.\stream.ps1                  # find the Pi on the Ethernet share and stream
.\stream.ps1 -Pi 192.168.137.44
.\stream.ps1 -Count 20        # stop after 20 lines
.\stream.ps1 -FindOnly        # print the Pi's IP and the ssh command
```
Without `-Pi` it looks up the Pi's MAC in the laptop's ARP table and tries each IP it has had (ICS hands out a new
one after a reboot sometimes). The MAC is set at the top of the script.
