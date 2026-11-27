# Reflashing the NUCLEO over CAN

The Pi pushes new firmware to the NUCLEO-H723ZG over the same 500 kbit/s CAN bus the logger listens on. ST's ROM CAN
bootloader is CAN FD only and the Pi's MCP2515 is classic CAN only, so this is my own bootloader in flash sector 0.

## 1. The bootloader
`stm32/bootloader/` builds `can_boot.elf`, a bare metal program (no FreeRTOS) that lives in sector 0 and never erases
or writes it. At power up it sends one announce frame and listens for 200 ms. A HELLO in that window keeps it in the
bootloader. With no HELLO and a valid app it starts the app. With no valid app it stays. In the bootloader with no
frame for 30 s and a valid app, it starts the app.

The app (`can_emulator.elf`) resets into the bootloader when it sees a HELLO on its command ID.

## 2. Flash layout
| Region | Address | Size |
|---|---|---|
| Bootloader (sector 0) | `0x08000000` | 128 KB |
| App (sectors 1-7) | `0x08020000` | 896 KB |
| App record (last 32-byte flash word) | `0x080FFFE0` | 32 B |

The image can be at most 896 KB - 32 B (917472 bytes). The record holds the magic `0x424C4F4B`, the image size, the
CRC and its complement. A valid app has a good record, a CRC that matches the image, an initial SP in DTCM or RAM_D1
and an odd reset vector inside the app region.

## 3. Protocol
Classic CAN, 500 kbit/s, standard IDs, `node` 0-15. The emulator is node 1.

| ID | Name | Direction | Node 1 |
|---|---|---|---|
| `0x700 + node` | `BL_ID_CMD` | Pi to node, commands | `0x701` |
| `0x740 + node` | `BL_ID_DATA` | Pi to node, 8 image bytes per frame | `0x741` |
| `0x780 + node` | `BL_ID_RSP` | node to Pi, replies | `0x781` |

The base IDs are defines in `blproto.h`. All values are little endian.

| Command (byte 0) | DLC | Bytes 1-4 | What it does |
|---|---|---|---|
| `0x00` ANNOUNCE | 8 | INFO layout | Node to Pi, sent once when the bootloader starts. |
| `0x01` HELLO | 1 | | In the app: reset into the bootloader (no reply). In the bootloader: reply INFO and stay. |
| `0x02` ERASE | 5 | image size (multiple of 32, 32..917472) | Erases sectors 1-7, then replies. |
| `0x03` WRITE | 5 | offset into the app region (multiple of 32) | Followed by exactly 4 `BL_ID_DATA` frames (DLC 8, in order) that make the 32-byte flash word. The node programs it and replies with the offset. |
| `0x04` VERIFY | 5 | CRC-32 of the whole image | The node computes the CRC over the size from ERASE. On a match it writes the app record and replies OK, otherwise `CRC`. |
| `0x05` RUN | 1 | | Replies OK, then starts the app if it is valid. Replies `NO_APP` and stays if not. |

Reply (`BL_ID_RSP`, DLC 8): byte 0 = the command it answers, byte 1 = status, bytes 2-5 = argument (WRITE: offset,
VERIFY: the CRC the node computed, others 0), bytes 6-7 = 0. A WRITE or DATA error reply that has no usable offset
(wrong DLC, or a data frame without a WRITE) carries argument `0xFFFFFFFF`.

INFO reply (byte 0 = `0x01`, the announce is the same with byte 0 = `0x00`): byte 1 = status, byte 2 = bootloader
version (1), byte 3 = 1 if the app is valid else 0, bytes 4-5 = max image size in KB (896), bytes 6-7 = 0.

| Status | Name | Meaning |
|---|---|---|
| 0 | OK | |
| 1 | BAD_CMD | unknown command or wrong DLC |
| 2 | RANGE | size or offset out of range or not a multiple of 32 |
| 3 | FLASH | HAL erase or program error |
| 4 | CRC | VERIFY CRC does not match |
| 5 | SEQ | WRITE before ERASE, data frame without a WRITE, offset not the next expected one |
| 6 | NO_APP | RUN with no valid app |

Retries are safe. A WRITE for an offset that was already programmed with exactly the same 32 bytes replies OK without
programming. The same offset with different bytes is `SEQ`. A new WRITE in the middle of a word drops the partial
word. The CRC is the IEEE CRC-32 (`crc32("123456789") = 0xCBF43926`).

The app also sends a version frame, ID `0x0F0`, every 1000 ms, DLC 8: bytes 0-3 = `EMU_FW_VERSION` (little endian),
bytes 4-7 = 0.

## 4. First-time setup with the ST-LINK
The bootloader has to get in once with the ST-LINK. Build both parts (see [stm32/README.md](../stm32/README.md)):
```
cd stm32/bootloader && cmake --preset Release && cmake --build --preset Release
cd stm32 && cmake --preset Debug && cmake --build --preset Debug
```
Attach the ST-LINK to WSL from an admin PowerShell (`usbipd list` shows its bus id, then
`usbipd attach --wsl --busid <busid>`), then flash both images:
```
openocd -f interface/stlink.cfg -f target/stm32h7x.cfg -c "program can_boot.elf verify" -c "program can_emulator.elf verify reset exit"
```
`can_boot.elf` is `stm32/bootloader/build/Release/can_boot.elf` and `can_emulator.elf` is
`stm32/build/Debug/can_emulator.elf`.

The ST-LINK does not write the app record (only a successful VERIFY does), so right after this the board has no valid
app and stays in the bootloader. Do the first CAN flash once to start the app: copy `can_emulator.bin` (version 1,
built with the default `EMU_FW_VERSION`) to the Pi as in section 5 and run `canflash /root/app.bin`. After that the
app runs and sends `0x0F0` with version 1.

## 5. Getting a .bin onto the Pi
The Pi tool takes the raw `can_emulator.bin` that the app build writes next to the `.elf`:
```
cat can_emulator.bin | ssh root@<pi> 'cat > /root/app.bin'
```

## 6. canflash
```
canflash [-i can0] [-n node] <image.bin>
canflash [-i can0] [-n node] --info
```
The defaults are `can0` and node 1. `--info` prints the INFO reply, but it gets it by sending HELLO, so a running app
resets into the bootloader and comes back after the 200 ms window (about 200 ms of downtime).

The flow: send HELLO every 10 ms for up to 3 s until an INFO or announce reply comes back (the app resets on the first
HELLO and the bootloader catches a later one in its 200 ms window). Then pad the image to a multiple of 32 with
`0xFF`, ERASE (30 s timeout), WRITE every word (200 ms timeout, 5 tries each), VERIFY (2 s) and RUN. An image over
917472 bytes, or an empty (0-byte) image, is refused before anything is sent. ERASE, VERIFY and RUN are tried once and
fail on a timeout without a retry. WRITE is retried up to 5 times, only after a timeout. On any error status or
used-up retries it prints the step, offset and status and exits 1. A WRITE error reply that carries `0xFFFFFFFF`
instead of the offset is not matched to the word and shows up as a timeout.

It prints progress every 10% and at the end the size, the CRC, the time and KB/s. It exits 0 only after VERIFY and RUN
both replied OK.

## 7. Recovery
- If the board does not answer, press its reset button while `canflash` is in its HELLO phase.
- The ST-LINK always works, the bootloader is never the only way in. Repeat section 4.

## 8. What is not covered
- No signing of the image.
- No encryption.
- Sector 0 is not write-protected, so a bad ST-LINK session can still overwrite the bootloader.
- A power cut during ERASE (while the old app record is still in sector 7) can leave flash whose reads raise a
  double-ECC bus fault. The bootloader then blinks the red LED on every boot and only the ST-LINK recovers the board.

## 9. Hardware results
Filled in after the first runs on the real board.

| Image size | Flash time | KB/s | Retries | Result |
|---|---|---|---|---|
| | | | | |
