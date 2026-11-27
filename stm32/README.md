# STM32: car CAN bus emulator

Firmware for the NUCLEO-H723ZG that emulates the car's CAN bus, sending test traffic for the Raspberry Pi logger to
capture. It can be reflashed over CAN, see [../docs/reflash.md](../docs/reflash.md).

## Build
The firmware has two parts, the bootloader in flash sector 0 and the app in sectors 1-7.

Bootloader, from `stm32/bootloader/`, output `stm32/bootloader/build/Release/can_boot.elf`:
```
cmake --preset Release && cmake --build --preset Release
```
App, from `stm32/`, output `stm32/build/Debug/can_emulator.elf` and `can_emulator.bin`:
```
cmake --preset Debug && cmake --build --preset Debug
```
For a version 2 app, add `-DEMU_EXTRA_DEFINES="EMU_FW_VERSION=2"` to the configure. To go back to version 1,
reconfigure with `-DEMU_EXTRA_DEFINES=""` and build again.

Host tests: `bash stm32/tests/run_tests.sh`.
