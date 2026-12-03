# blproto: CAN bootloader protocol

Plain C shared by the NUCLEO bootloader, the emulator app, `canflash` on the Pi and `fakenode` in the tests, so both
ends of the reflasher are built from the same protocol code. No HAL, no CAN driver, no allocation. The protocol
itself (IDs, commands, statuses, flash layout) is in [../../docs/reflash.md](../../docs/reflash.md).

## Files
- `blproto.h`, `blproto.c`: CAN IDs, command and status codes, flash layout constants, the CRC-32, and pack/parse
  helpers for every frame
- `bl_core.h`, `bl_core.c`: the bootloader state machine. A frame goes in, at most one reply comes out, and flash
  access goes through the `BlFlashOps_t` callbacks (erase, program a 32-byte word, read the app region)
- `tests/test_blproto.c`, `tests/run_tests.sh`: host tests (libcheck)

## Who uses what
| User | Files | Where |
|---|---|---|
| NUCLEO bootloader | `blproto.c`, `bl_core.c`, flash ops on the H7 HAL | `stm32/bootloader/` |
| emulator app | `blproto.h` only (IDs, to reset into the bootloader on HELLO) | `stm32/` |
| `canflash` | `blproto.c` | `rpi/canflash/` |
| `fakenode` | `blproto.c`, `bl_core.c`, flash ops on a RAM array | `rpi/canflash/test/` |

## bl_core rules
- ERASE checks the size and starts a fresh session. WRITE must be the next expected offset, or an earlier one with
  exactly the same bytes (a retry, replies OK without programming). Anything else is `SEQ`.
- A WRITE takes exactly 4 DATA frames of 8 bytes. A new WRITE drops a partial word.
- VERIFY computes the CRC over the size from ERASE and writes the 32-byte app record at the end of the region only on
  a match. RUN only works with a valid record and a matching CRC, so a half-written image never starts.

## Tests
```
bash common/blproto/tests/run_tests.sh
```
Needs `check` (`sudo apt install check pkg-config`). Builds with `-Wall -Wextra -Werror` into `tests/build/` and runs
33 checks: CRC-32 against the standard check value, pack/parse round trips, the app record, and the bootloader
state machine (sequence errors, retries, bad DLCs, range checks, VERIFY and RUN). Run it with `bash`, not `sh`.
