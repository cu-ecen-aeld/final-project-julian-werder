# Workflow prompts

The briefs I gave Claude Code to develop this project, in order. Each one was handed to the agent hierarchy (a
director agent that splits the work and checks it) or to a single Claude Code session, one run at a time. They're
copied here as they were when the runs started, with the headings pushed down one level so they fit in one file.

| # | Date | Brief | What it produced | Commits |
|---|---|---|---|---|
| 1 | 2026-11-10 | STM32 car CAN bus emulator | `stm32/` emulator firmware on the VCU platform | `a1e40a8` |
| 2 | 2026-11-22 | Sprint 3: TCP streaming, filters, loss test, NTP | canlog filters + `canlogctl`, canlogd TCP, `canloss`, emulator burst, NTP, docs, image rebuild | `ce4ba02`..`cac8b64` |
| 3 | 2026-11-27 | Reflash the NUCLEO over CAN | `common/blproto`, the bootloader, app at `0x08020000`, `canflash`, `fakenode`, image rebuild | `ed965b6`..`7e22b41` |

Work that had no brief (done in normal Claude Code chat sessions, from my instructions there):
- Sprint 1-2: the Buildroot external tree, the `canlog` module and its QEMU test, `canlogd` and `S41canlog`
  (`f261ec8`), and the review fixes after it (`d3d6b71`, `e721f92`).
- Hardware day, 2026-12-02: first Pi boot fixes (`6420754`), the USB slcan fallback (`b447f0d`), 29-bit IDs and the
  `EMU_CAR_BUS` build (`30a88db`), and the demo scripts (`eece546`).
- The READMEs in each folder and this file.

The rules each brief points to in `~/AESD/.claude/PROJECT.md` are my local Claude Code project rules for the course
(never push, one QEMU at a time, how to wait on long builds). They aren't in this repo.

---

## Final project: STM32 car CAN bus emulator

This is one run. It builds the firmware in `stm32/` that turns a NUCLEO-H723ZG into a fake car CAN bus, so the
Raspberry Pi logger has realistic traffic to capture. The platform (CubeMX/HAL/FreeRTOS/CMake setup) gets copied from
my FSAE VCU repo, and the emulator code is new.

The hard rules (no pushing, commit trailer, how to wait on builds) are in `~/AESD/.claude/PROJECT.md`. I'm not
repeating them here. When you hand work to someone, point them at the section of this file they own instead of
copying it into their prompt.

### Where things are right now
I checked all of this on 2026-11-10, so you don't need to survey it again.
- Everything runs in WSL. The repo is `~/AESD/final-project-<username>` (public, `cu-ecen-aeld`, branch `main`,
  last commit `4c2957a` and it's on GitHub). Get my username with `gh api user -q .login`. Uncommitted right now:
  `README.md` (edited), new `rpi/README.md` and `stm32/README.md`, and this file. Don't commit any of those except
  `stm32/README.md`.
- WSL has a global git identity, so a plain `git commit` works.
- Toolchain is in `/usr/bin`: arm-none-eabi-gcc 13.2.1, cmake 3.28.3, ninja 1.11.1. libcheck 0.15.2 for host tests
  (`pkg-config --cflags --libs check`).
- The VCU repo is under my Windows home (`ls -d /mnt/c/Users/*/FSAE/VCU_Firmware` finds it), branch
  `bench/bringup`, commit `8747b7e`. Read it, never write to it, and never build inside it (its `build/Debug`
  belongs to CubeIDE on Windows).
- No kernel modules in this run, so the missing host kernel headers don't matter.
- The VCU is a CubeMX CMake project for the STM32H723ZGT6: FreeRTOS (CMSIS-RTOS v2), HSI 64 MHz -> 192 MHz, VOS1,
  D-cache and I-cache off, all RAM in DTCM. FDCAN1 is 500 kbit/s (kernel clock PLL1Q 96 MHz, prescaler 12,
  1+13+2 tq) and the `HAL_FDCAN_MspInit` USER CODE moves it to PD0 RX / PD1 TX. HAL timebase is TIM6. Nucleo LEDs
  come from the BSP (`BSP_LED_Init(LED_GREEN/YELLOW/RED)`).
- The VCU repo is private team code and this repo is public. Only the platform comes across. Team logic stays out.

---

## Run 1: emulator firmware (hierarchy)

### How to split it up
- Keep it flat. Director sends work straight to workers, no manager. Skip the intake survey.
- R1-1 and R1-2 can run in parallel (different files). R1-3 needs both. Then R1-4 review, R1-5 fix and commit.
- No flashing, no attaching to the board, no CubeMX regeneration. I flash it myself afterwards.
- Please don't add checks or stop conditions unless you have an actual reason.

### R1-1: copy and strip the platform (worker, only `stm32/` except `stm32/Core/*/emu_*`)
I already decided how this should work, just implement it:
- Copy from the VCU working tree into `stm32/`: `Core/`, `Drivers/`, `Middlewares/`, `cmake/`, `CMakeLists.txt`,
  `CMakePresets.json`, `startup_stm32h723xx.s`, `STM32H723XG_FLASH.ld`, `.clang-format`. Nothing else: no `.ioc`,
  `.documention/`, `scripts/`, `EWARM/`, `.claude/`, `build/`, or the bench markdown files.
- Delete the team files: `canprocessing`, `localgpio`, `secondarygpio`, `tsshandler`, `pedal_input`,
  `pedal_monitor`, `bench_diag`, `bench_config.h`, `pdu_control`, `scheduler` (.c and .h). Remove them from
  `CMakeLists.txt` and remove their includes and calls from `main.c` and `freertos.c`.
- Keep `debug_uart.c/.h` (the non-blocking log ring). Rename its `vcu_` symbols and the `VCU_` macros to `emu_` /
  `EMU_`, and drop comments that talk about VCU tasks (pedal, TSS, PDU).
- `main.c`: keep `MPU_Config`, `SystemClock_Config`, `MX_GPIO_Init`, `MX_FDCAN1_Init`, the BSP LED/COM init and
  FreeRTOS start. Remove `MX_ADC1/2/3_Init`, `MX_DMA_Init` and their handles, MSP code and IRQ handlers. In
  `MX_GPIO_Init` keep only what FDCAN, the LEDs and SWD need. Drop `BENCH_CAN_LISTEN_ONLY`, `VCU_CAN_ON_PD0_PD1` and
  any other bench switch, keeping PD0/PD1 and normal mode as the only behaviour. Remove ADC/DMA/I2C HAL modules and
  sources that nothing uses any more.
- No `.ioc` comes across, so from now on this is a hand-maintained project. Edits outside USER CODE blocks are fine.
- Project name `can_emulator` (`CMAKE_PROJECT_NAME`). Remove `VCU_EXTRA_DEFINES`, add an `EMU_EXTRA_DEFINES` cache
  variable the same way. Add `stm32/.gitignore` with `build/`.
- Prune `Drivers/CMSIS` to what the build includes (the DSP/NN/etc. folders go). The clean build must still pass.
- Grep check, must print nothing: `grep -rniE 'pedal|tss|pdu|bms|inverter|apps|vcu' stm32 --include=*.c --include=*.h
  --include=*.txt --include=*.json` (excluding `Drivers/` and `Middlewares/`).
- Acceptance: in `stm32/`, `cmake --preset Debug && cmake --build --preset Debug --clean-first 2>&1 | grep -cE
  'warning:|error:'` prints `0`, and `can_emulator.elf` exists. `du -sh stm32` is under 15M.

### R1-2: message model and host tests (worker, only `stm32/Core/Inc/emu_messages.h`, `stm32/Core/Src/emu_messages.c`,
### `stm32/tests/`)
I already decided how this should work, just implement it:
- Pure C, no HAL or FreeRTOS includes, so it builds on the host.
- `void emuModelStep(EmuState_t *s, uint32_t t_ms)` fills the state from time alone (deterministic, 20 s cycle):
  0-5 s ERPM ramps 0 -> 30000, 5-12 s holds 30000, 12-17 s ramps back to 0, 17-20 s idle at 0. Pack current =
  ERPM * 0.005 A while ramping up or holding (max 150 A), -40 A while ramping down (regen), 0 at idle. Pack voltage
  = 400.0 V - 0.05 * current. SoC starts at 90 % and drops 0.5 % per full cycle, wrapping back to 90 % at 50 %.
  Temperatures follow current: inverter 30 + current/10 C, motor 35 + current/8 C, cells 25 + current/20 C.
  PDU channels are fixed made-up loads. IMD isolation is 2000 kOhm, status 0 (ok).
- One pack function per message: `void emuPack<Name>(const EmuState_t *s, uint8_t data[8])`. Standard 11-bit IDs,
  DLC 8, big-endian multi-byte fields, unused bytes 0:

  - 0x0A0 INV_STATUS, 10 ms: 0-3 ERPM int32, 4-5 duty int16 (0.1 %), 6-7 DC voltage uint16 (0.1 V)
  - 0x0A1 INV_TEMPS, 100 ms: 0-1 ctrl temp int16 (0.1 C), 2-3 motor temp int16 (0.1 C), 4 fault code,
    5 drive enable
  - 0x0B0 BMS_PACK, 20 ms: 0-1 pack voltage uint16 (0.1 V), 2-3 pack current int16 (0.1 A), 4 SoC (0.5 %),
    5-6 discharge limit uint16 (A), 7 rolling counter
  - 0x0B1 BMS_CELLS, 100 ms: 0-1 max cell uint16 (mV), 2-3 min cell uint16 (mV), 4 max temp int8 (C),
    5 min temp int8 (C), 6 avg temp int8 (C)
  - 0x0C0 PDU_STATUS, 100 ms: 0-7 channel 1-8 current uint8 (0.1 A)
  - 0x0D0 IMD_STATUS, 100 ms: 0-1 isolation uint16 (kOhm), 2 status

  Duty = ERPM / 30000 * 100 %. Discharge limit 200 A. Cells: pack voltage / 96 for the average, max = avg + 10 mV,
  min = avg - 10 mV. Drive enable 1 while ERPM > 0. Fault code 0. The BMS rolling counter goes up by 1 per frame.
- A schedule table (ID, period, pack function) and `uint32_t emuDueMessages(uint32_t t_ms, const EmuMsg_t **out,
  uint32_t max)` that returns the messages due at that millisecond (due when `t_ms % period == 0`).
- Tests in `stm32/tests/test_emu_messages.c` with libcheck: exact bytes of every message at t = 0, 2500, 8000 and
  15000 ms (work the values out by hand in the test), and a count check that over t = 0..999 each ID is due
  100/10/50/10/10/10 times. Add `stm32/tests/run_tests.sh` that builds with `gcc -std=c11 -Wall -Wextra -Werror` and
  runs it.
- Acceptance: `bash stm32/tests/run_tests.sh` ends with `Checks: N, Failures: 0, Errors: 0` and N > 0. Then break one
  expected byte on purpose, see it fail, and put it back.

### R1-3: CAN TX task (worker, only `stm32/Core/Inc/emu_can.h`, `stm32/Core/Src/emu_can.c`, `stm32/Core/Src/main.c`,
### `stm32/Core/Src/freertos.c`, `stm32/CMakeLists.txt`)
I already decided how this should work, just implement it:
- One FreeRTOS task `emuCanTask` with a static stack, created next to the default task. It runs every 1 ms with
  `vTaskDelayUntil`, calls `emuModelStep` and sends every due message with `HAL_FDCAN_AddMessageToTxFifoQ`. Check
  the return value and the free level: a full TX FIFO counts `tx_fail` and skips the frame, never blocks.
- Once a second it logs one line through `debug_uart` with frames sent, `tx_fail` and the model time, and toggles
  the green LED. Red LED on (`Error_Handler`) only for HAL init failures.
- `EMU_CAN_LOOPBACK` (default 0, set through `EMU_EXTRA_DEFINES`) switches FDCAN1 to `FDCAN_MODE_EXTERNAL_LOOPBACK`
  so I can check it on the bench without a transceiver.
- Acceptance: the R1-1 build command still prints `0`, the `EMU_CAN_LOOPBACK=1` build also prints `0`, and the host
  tests from R1-2 still pass.

### R1-4: review (worker, read only)
Read `stm32/` against this file: no team logic left (rerun the R1-1 grep), every `HAL_*` return checked, no blocking
call in `emuCanTask`, FDCAN message RAM offset and sizes unchanged from the VCU, the messages match the R1-2 table.
List findings by severity. The Director decides what gets fixed.

### R1-5: fix and commit (worker)
One fix round for what the Director picked, then rerun the R1-1 and R1-2 acceptance commands. Commit only the
`stm32/` folder (`git add stm32`) with the message `final project: stm32 CAN bus emulator` and the trailer from
PROJECT.md.

### When Run 1 is done
Give me the commit hash, the build output (warnings, flash and RAM use from the link), the test summary line, the
review findings and what got fixed. Then stop.

---

### Stuff I do myself
- Flash the board and check it: green LED blinking, the log line counting frames, `tx_fail` 0 in loopback.
- Wire a 3.3 V CAN transceiver to PD0/PD1 and the Pi's CAN HAT, 120 Ohm at both ends of the bus.
- Push the repo.

---

## Final project Sprint 3: TCP streaming, filters, loss test, NTP

This finishes the software for my CAN logger final project. It's split into 2 runs: Run 1 writes and tests the code
in QEMU and on the host, Run 2 rebuilds the Pi image with it. Nothing gets pushed in between, so Run 2 can start
right after Run 1.

The hard rules (no pushing, one QEMU at a time, port 9000) are in `~/AESD/.claude/PROJECT.md`. I'm not repeating
them here. Two repo rules on top of PROJECT.md:
- Commit messages look like the existing ones: `final project: <summary>`, with a short body if it helps.
- **No `Co-Authored-By` trailer** on any commit in this repo (the final project doesn't allow it).

When you hand work to someone, point them at the section of this file they own instead of copying it into their
prompt.

### Where things are right now
I checked all of this on 2026-11-22, so you don't need to survey it again.
- Repo `~/AESD/final-project-<username>` (`gh api user -q .login`), branch `main`, clean, 2 commits ahead
  of origin (`e721f92` is HEAD).
  Git identity is global in WSL, plain `git commit` works.
- `rpi/canlog/`: the `canlog` kernel module (`canlog.c`, `canlog.h`). 24-byte `struct canlog_record`, ioctls
  `CANLOG_IOC_GET_STATS` (magic `'k'`, nr 1) and `CANLOG_IOC_CLEAR` (nr 2), module params `ifname`, `ring_size`.
  Tools in `rpi/canlog/test/`: `cansend-seq.c`, `canlog-dump.c`, `qemu-canlog-test.sh`.
- `rpi/canlogd/canlogd.c`: single-threaded, `ppoll()` on `/dev/canlog` with SIGINT/SIGTERM unblocked only inside
  it, writes candump-style lines `(sec.usec) ID [len] bytes` to `/root/canlog.log`, rotates at 32 MiB. Options
  `-d -f -m`. Its QEMU test is `rpi/canlogd/test/qemu-canlogd-test.sh`.
- Buildroot: external tree `rpi/base_external`, defconfig `canlog_rpi3_defconfig` (has `BR2_SYSTEM_DHCP="eth0"`,
  can-utils, dropbear). Packages `canlog` (kernel-module + installs `canlog-dump`) and `canlogd` (`CANLOGD_DEPENDENCIES
  = canlog`, `CANLOG_INC=$(CANLOG_DIR)`). Boot scripts `S40can` (can0 at 500k) and `S41canlog` in the rootfs overlay.
- BusyBox here has no ntpd (`# CONFIG_NTPD is not set`). Buildroot's `ntp` package has `BR2_PACKAGE_NTP` and
  `BR2_PACKAGE_NTP_NTPD`, and installs `S49ntp` itself.
- `stm32/`: NUCLEO-H723ZG car CAN bus emulator (FreeRTOS, CMake). Message table in `Core/Inc/emu_messages.h`
  (IDs 0x0A0-0x0D0, periods 10-100 ms), packing in `Core/Src/emu_messages.c` (HAL-free), CAN in
  `Core/Src/emu_can.c`. Host tests: `bash stm32/tests/run_tests.sh` (libcheck, 9 checks pass today).
- QEMU harness from Sprint 2 (no host kbuild tree, see PROJECT.md): kernel `~/scratch/linux-can-6.18.7` (CAN
  enabled, `arch/arm64/boot/Image`, also copied to `~/scratch/canlog-img/Image`), rootfs
  `~/scratch/canlog-img/rootfs.ext4`, test dirs `~/scratch/canlog-test` and `~/scratch/canlogd-test` (with the CAN
  `.ko`s, `run.out`, `console.log`). How the files got into the rootfs isn't written down: work on a copy of
  `rootfs.ext4` and copy files in without sudo (`debugfs -w` or `e2cp`). The module builds against the scratch kernel
  tree with the A5 cross compiler (`~/AESD/assignment-5-<username>/buildroot/output/host/bin/aarch64-*-gcc`).
- **A full Pi image build is running in the background** (started 2026-11-22 from `rpi/build.sh`, log
  `~/scratch/final-build/build.log`, exit code lands in `~/scratch/final-build/build.rc`). Nobody in Run 1 runs
  Buildroot. Don't touch `rpi/buildroot/output`.

---

## Run 1: the code (hierarchy)

### What I already decided
Just implement this. Don't redesign it.

**Filters in the module (`rpi/canlog/`)**
- `CANLOG_MAX_FILTERS 16`. `struct canlog_filter { __u32 id; __u32 mask; }` and
  `struct canlog_filters { __u32 count; struct canlog_filter f[CANLOG_MAX_FILTERS]; }`.
- `CANLOG_IOC_SET_FILTERS _IOW('k', 3, struct canlog_filters)`, `CANLOG_IOC_GET_FILTERS _IOR('k', 4, ...)`.
  `count` above 16 gives `-EINVAL`. `count == 0` means keep everything (the default).
- Match rule is SocketCAN's: a frame is kept if any filter has `(can_id & mask) == (id & mask)`. `can_id` includes
  the EFF/RTR flags, same as the record.
- Frames that don't match are counted in a new `__u64 filtered` field in `struct canlog_stats`, not stored.
  `CLEAR` zeroes counters but leaves the filters alone. Filters are checked in the receive callback under the lock
  that already protects the ring.
- New tool `rpi/canlog/canlogctl.c`, installed to `/usr/bin` by the canlog package:
  `canlogctl stats`, `canlogctl clear`, `canlogctl filter <id>:<mask> [...]` (hex), `canlogctl filter none`,
  `canlogctl filters` (print the current set).

**TCP streaming in canlogd (`rpi/canlogd/`)**
- `-p port`, default 9000, `-p 0` turns it off. Up to 8 clients. Each client gets exactly the lines that go to the
  log file, from the moment it connects.
- Everything stays in the one `ppoll()` loop: `/dev/canlog`, the listening socket and the clients. Client sockets
  are non-blocking and sent with `MSG_NOSIGNAL`.
- A client that can't take a whole line right away gets disconnected and logged ("slow client"). The SD log is
  never held up by a client. A 9th client is accepted and closed right away. Anything a client sends is read and
  thrown away.

**Loss test**
- Emulator (`stm32/`): it listens for a control frame on ID `0x7F0`: byte 0 = command (0 stop, 1 start burst),
  bytes 1-2 = frames per second (uint16 LE), bytes 3-6 = frame count (uint32 LE). A burst sends ID `0x7F1`, DLC 8,
  bytes 0-3 = sequence number from 0 (uint32 LE), bytes 4-7 = `0xA5`. The normal message table keeps running during a
  burst. Packing and parsing go in `emu_messages.c` (HAL-free) with host tests; `emu_can.c` must receive 0x7F0, and
  a full TX FIFO counts a failure instead of waiting (existing behaviour, keep it).
- New tool `rpi/canlogd/canloss.c`, installed to `/usr/bin` by the canlogd package: `canloss [-i can0] [-H host]
  [-p 9000] -r <fps> -n <count>`. It connects to canlogd's TCP stream, sends the 0x7F0 start frame on a raw CAN socket,
  and counts the 0x7F1 lines it gets back: received, missing (gaps in the sequence), duplicates, out of order. When
  it's done (count reached or 2 s with no new 0x7F1 line) it prints those plus the canlog `dropped` counter and
  can0's `/sys/class/net/<if>/statistics/rx_dropped` and `rx_over_errors`, so loss in the MCP2515 driver shows
  separately from loss in canlog. `--no-trigger` skips sending 0x7F0 (for QEMU, where `cansend`-style frames stand in
  for the emulator).
- Bus-load points for the README (8-byte standard frame is about 125 bits, so 4000 fps is 100% at 500 kbit/s):
  1000, 2000, 3000, 3600 fps, 10000 frames each. Run 1 only writes the procedure and an empty results table; I fill
  it in on the Pi.

**Clock**
- Add `BR2_PACKAGE_NTP=y` and `BR2_PACKAGE_NTP_NTPD=y` to `canlog_rpi3_defconfig`.
- canlogd logs one warning at start if the clock is before 2024 ("clock not set, timestamps start at 1970 until NTP
  syncs"). The README says frames logged before NTP syncs have 1970 timestamps. Leave `S41canlog`'s order alone.

**Docs**
- `rpi/README.md` and the top `README.md`: TCP use (`nc <pi> 9000`), `canlogctl`, `canloss`, the loss procedure
  with the empty table, the NTP note. New `docs/demo.md`: the demo script (boot, `ip -s link show can0`, emulator
  traffic, log file, two `nc` clients, a filter, stats, one loss run).

### How to split it up
- Keep it flat. Director sends work straight to workers, no manager. Skip the intake survey.
- R1-1, R1-2 and R1-3 run in parallel (separate folders). R1-4 after R1-1 and R1-2 (it needs both). Then R1-5, then
  R1-6. Only R1-6 runs QEMU.
- Please don't add checks or stop conditions unless you have an actual reason.

### R1-1: filters + canlogctl (worker, only `rpi/canlog/` and `rpi/base_external/package/canlog/`)
- As decided above. Extend `qemu-canlog-test.sh` with: set a filter, send a mix, only matching IDs come out and
  `filtered` counts the rest; `filter none` brings everything back; 17 filters gets EINVAL.
- Acceptance: module builds against the scratch kernel with `W=1` and 0 warnings; `checkpatch.pl --no-tree -f
  canlog.c` from the scratch kernel tree has no errors; `canlogctl` cross-compiles with `-Wall -Werror`.

### R1-2: TCP streaming (worker, only `rpi/canlogd/` except `canloss.c`)
- As decided above. Extend `qemu-canlogd-test.sh`: two clients (BusyBox `nc` if the QEMU rootfs has it, otherwise a
  tiny C client in `test/`) both get all 500 lines; a client that stops reading gets dropped while the log file still
  gets every line; a 9th client is closed; canlogd still stops cleanly on SIGTERM.
- Acceptance: `canlogd` cross-compiles with `-Wall -Werror`.

### R1-3: emulator burst mode (worker, only `stm32/`)
- As decided above. Host tests for the control-frame parse (good frame, short DLC, unknown command) and burst frame
  pack (sequence LE, 0xA5 tail).
- Acceptance: `bash stm32/tests/run_tests.sh` prints 0 failures with more checks than the 9 today; the firmware
  builds with 0 warnings from a clean build (`stm32/README.md` has the commands; build into its own dir, don't flash).

### R1-4: canloss + defconfig + docs (worker, `rpi/canlogd/canloss.c`, the canlogd package `.mk`, the defconfig,
READMEs, `docs/`)
- As decided above. `canloss` cross-compiles with `-Wall -Werror`. Add a `--no-trigger` step to
  `qemu-canlogd-test.sh` (send sequence frames on vcan0 with 0x7F1 + LE sequence, `canloss` reports 0 missing).

### R1-5: review (worker, read only)
- Read R1-1 to R1-4 against this brief. Look hard at: locking around the filters in the receive path, ABI (the stats
  struct grew, so `GET_STATS` changes number; everything is built together, just make sure nothing still uses the old
  size), canlogd's client handling (partial writes, EAGAIN, closed sockets, fd leaks), canloss parsing.
- Findings ranked P0 to P3 with `file:line`. The Director picks what gets fixed, one round.

### R1-6: fixes, QEMU tests, commit (worker)
- Fix what the Director picked. Build everything again, run both QEMU tests on a fresh copy of the rootfs, and the
  stm32 host tests. Save the outputs to `~/scratch/sprint3-test/` (`canlog.out`, `canlogd.out`).
- Acceptance: both QEMU scripts end with every check passing, host tests 0 failures.
- Commit in 2-4 commits by area (module, canlogd + canloss, emulator, docs/defconfig), message style above, no
  trailer.

### When Run 1 is done
Give me: the commit hashes, the QEMU and host test summaries, the review findings and what got fixed. Then Run 2.

---

## Run 2: rebuild the Pi image (solo, no hierarchy)
1. Check the background build has finished: `cat ~/scratch/final-build/build.rc` exists. If it's still running,
   wait for it with a bounded loop (check every few minutes, give up after 3 hours and tell me). If it's not `0`,
   show me the last 40 lines of `build.log` and stop.
2. From `rpi/`: reload the defconfig so NTP gets in (`make -C buildroot BR2_EXTERNAL=../base_external
   canlog_rpi3_defconfig`), then `make -C buildroot BR2_EXTERNAL=../base_external canlog-rebuild canlogd-rebuild all`,
   detached with a log and an exit-code file like the first build.
3. Check the image: `ls -l rpi/buildroot/output/images/sdcard.img`, and that `output/target/usr/bin/` has `canlogd`,
   `canloss`, `canlogctl`, `canlog-dump`, `output/target/etc/init.d/S49ntp` exists, and `canlog.ko` is under
   `output/target/lib/modules/`.
4. No commit needed unless step 2 changed tracked files (it shouldn't).

### When Run 2 is done
Give me the image path and size and the step 3 results.

---

### Stuff I do myself
- Push the repo and the wiki, post the Sprint 3 issues.

---

## Final project: reflash the NUCLEO over CAN

The professor OK'd making the CAN reflasher the main part of my final project. The Pi pushes new firmware to the
NUCLEO-H723ZG over the same CAN bus the logger listens on. It's split into 2 runs: Run 1 writes the bootloader, the
app changes, the Pi tool and the tests. Run 2 rebuilds the Pi image with the tool in it. Nothing gets pushed in
between, so Run 2 can start right after Run 1.

The hard rules (no pushing, one QEMU at a time, how to wait on builds) are in `~/AESD/.claude/PROJECT.md`. I'm not
repeating them here. Two repo rules on top of PROJECT.md:
- Commit messages look like the existing ones: `final project: <summary>`, with a short body if it helps.
- **No `Co-Authored-By` trailer** on any commit in this repo (the final project doesn't allow it).

When you hand work to someone, point them at the section of this file they own instead of copying it into their
prompt.

### Where things are right now
I checked all of this on 2026-11-27, so you don't need to survey it again.
- Repo `~/AESD/final-project-<username>` (`gh api user -q .login`), branch `main`, HEAD `cac8b64`, 7 commits ahead
  of origin, nothing pushed. Untracked: `WORKFLOW_PROMPT_SPRINT3.md` and this file, leave both alone. Git identity is
  global in WSL, plain `git commit` works.
- Hardware is not here (I'm away until after Thanksgiving). Nothing in this brief gets flashed or run on a board.
- `stm32/`: the car CAN bus emulator (CubeMX project, FreeRTOS, HAL, CMake + Ninja, no `.ioc` in the repo). App is
  `can_emulator.elf`, 48,904 B text. Build: `cmake --preset Debug && cmake --build --preset Debug` from `stm32/`
  (output `stm32/build/Debug/`). Toolchain `/usr/bin/arm-none-eabi-gcc` 13.2.1, cmake, ninja, openocd all in WSL.
  - Linker script `stm32/STM32H723XG_FLASH.ld`: `FLASH ORIGIN = 0x8000000, LENGTH = 1024K`; RAM is DTCM 0x20000000
    128K, RAM_D1 0x24000000 320K, RAM_D2 0x30000000 32K, RAM_D3 0x38000000 16K, ITCM 0x00000000 64K. The `-T` comes
    from `stm32/cmake/gcc-arm-none-eabi.cmake` line 43.
  - Flash: 1 MB, one bank, 8 sectors of 128 KB (`FLASH_SECTOR_SIZE 0x20000`), programmed in 32-byte flash words
    (`FLASH_NB_32BITWORD_IN_FLASHWORD 8`). `HAL_FLASH_MODULE_ENABLED` and the flash HAL sources are already in.
  - Clock (`main.c` `SystemClock_Config`): HSI 64 MHz, PLL1 M4 N12 P1 Q2 R2, VOS1, `FLASH_LATENCY_2`. FDCAN kernel
    clock = PLL1Q = 96 MHz (`FdcanClockSelection = RCC_FDCANCLKSOURCE_PLL` in `stm32h7xx_hal_msp.c`).
  - FDCAN1 on PD0 (RX) / PD1 (TX), AF9. Classic CAN, `NominalPrescaler 12, SJW 2, TimeSeg1 13, TimeSeg2 2` = 500
    kbit/s. `StdFiltersNbr = 1`, RX FIFO0 64 elements, TX FIFO queue 16.
  - `emu_can.c`: `emuCanRxConfig()` sets the one standard filter as `FDCAN_FILTER_DUAL` with ID1 = ID2 = `0x7F0`
    (`EMU_ID_BURST_CTRL`), global filter rejects everything else. `emuCanPollControl()` reads FIFO0 every 1 ms in the
    `emuCan` task. Message IDs in `emu_messages.h`: 0x0A0, 0x0A1, 0x0B0, 0x0B1, 0x0C0, 0x0D0 (`EMU_MSG_COUNT 6`),
    burst 0x7F0/0x7F1.
  - `system_stm32h7xx.c` has `USER_VECT_TAB_ADDRESS` commented out, so `SystemInit()` doesn't touch VTOR.
  - `main.c` has an empty `/* USER CODE BEGIN 1 */` block at the top of `main()`, before `HAL_Init()`.
  - `stm32/CMakeLists.txt` has user sections and `EMU_EXTRA_DEFINES` (cache string, passed as compile definitions).
  - Host tests: `bash stm32/tests/run_tests.sh` (libcheck, 13 tests in `test_emu_messages.c`, 0 failures today).
- `rpi/`: Buildroot external tree `rpi/base_external` (name `CANLOG`, so `$(BR2_EXTERNAL_CANLOG_PATH)`), defconfig
  `canlog_rpi3_defconfig` with `BR2_PACKAGE_CANLOG=y` and `BR2_PACKAGE_CANLOGD=y`, packages in
  `rpi/base_external/package/{canlog,canlogd}`, both `SITE_METHOD = local`. `canlogd.mk` is the pattern to copy:
  `CANLOGD_SITE = $(BR2_EXTERNAL_CANLOG_PATH)/../canlogd`. The Pi image built cleanly on 2026-11-22
  (`rpi/buildroot/output/images/sdcard.img`, 159 MB), so Run 2 is an incremental build.
- QEMU harness from Sprint 2/3 (no host kbuild tree, see PROJECT.md): kernel `~/scratch/canlog-img/Image` (CAN and
  vcan built in, from `~/scratch/linux-can-6.18.7`), rootfs `~/scratch/canlog-img/rootfs.ext4`. Work on a copy of
  the rootfs and copy files in without sudo (`debugfs -w` or `e2cp`). `~/scratch/canlogd-test` has a working run
  script to copy from. Cross compiler: `~/AESD/assignment-5-<username>/buildroot/output/host/bin/aarch64-linux-gcc`.
  BusyBox in that rootfs has no `nc`.
- ST's ROM CAN bootloader is out: it's CAN FD only and the Pi's MCP2515 is classic CAN only. So this is my own
  bootloader in flash sector 0.

---

## Run 1: the code (hierarchy)

### What I already decided
Just implement this. Don't redesign it.

**Flash layout**
- Bootloader: sector 0, `0x08000000`, 128 KB.
- App: sectors 1-7, `0x08020000`, 896 KB. The last 32-byte flash word of the app region (`0x080FFFE0`) is the
  app record, so the image can be at most 896 KB - 32 B. The bootloader never erases or writes sector 0.

**Protocol (classic CAN, 500 kbit/s, standard IDs, `node` 0-15, the emulator is node 1)**
- `BL_ID_CMD(node) = 0x700 + node`: Pi to node, commands.
- `BL_ID_DATA(node) = 0x740 + node`: Pi to node, 8 image bytes per frame.
- `BL_ID_RSP(node) = 0x780 + node`: node to Pi, replies.
- The base IDs are defines in `blproto.h` so they can move when this goes on the real car.
- Commands (byte 0 of a `BL_ID_CMD` frame), all little endian:
  - `0x01 HELLO`, DLC 1. In the app: reset into the bootloader (no reply). In the bootloader: reply INFO and stay.
  - `0x02 ERASE`, DLC 5, bytes 1-4 = image size (multiple of 32, 32..917472). Erases sectors 1-7, then replies.
  - `0x03 WRITE`, DLC 5, bytes 1-4 = offset into the app region (multiple of 32). Then exactly 4 `BL_ID_DATA`
    frames, DLC 8, in order, make up the 32-byte flash word. The node programs it and replies with the offset.
  - `0x04 VERIFY`, DLC 5, bytes 1-4 = CRC-32 of the whole image. The node computes the CRC over the size from
    ERASE. On a match it writes the app record and replies OK, otherwise it replies `CRC`.
  - `0x05 RUN`, DLC 1. Reply OK, then start the app if it's valid. Reply `NO_APP` and stay if not.
- Reply (`BL_ID_RSP`, DLC 8): byte 0 = the command it answers, byte 1 = status, bytes 2-5 = argument (WRITE: offset,
  VERIFY: CRC the node computed, others 0), bytes 6-7 = 0.
- INFO reply (byte 0 = `0x01`): byte 1 = status, byte 2 = bootloader version (1), byte 3 = 1 if the app is valid else
  0, bytes 4-5 = max image size in KB (896), bytes 6-7 = 0.
- Announce: when the bootloader starts it sends one reply frame with byte 0 = `0x00`, byte 3 = app valid. Same
  layout as INFO.
- Status codes: `0 OK`, `1 BAD_CMD` (unknown command or wrong DLC), `2 RANGE` (size/offset out of range or not a
  multiple of 32), `3 FLASH` (HAL erase/program error), `4 CRC`, `5 SEQ` (WRITE before ERASE, data frame without a
  WRITE, offset not the next expected one), `6 NO_APP`.
- Retries are safe: a WRITE for an offset already programmed with exactly the same 32 bytes replies OK without
  programming. Same offset with different bytes is `SEQ`. A new WRITE in the middle of a word drops the partial word.
- CRC-32 is the IEEE one (reflected, poly `0xEDB88320`, init and final XOR `0xFFFFFFFF`). `crc32("123456789") =
  0xCBF43926`.
- App record, 32 bytes at `0x080FFFE0`: `u32 magic 0x424C4F4B`, `u32 size`, `u32 crc`, `u32 ~crc`, 16 bytes
  `0xFF`. Valid app = magic right, `crc == ~notcrc`, size in range, the CRC over the image matches, the first word of
  the image (initial SP) is inside DTCM or RAM_D1, and the second (reset vector) is odd and inside the app region.
  The CRC and record checks are in `bl_core`, the SP and vector checks in the firmware glue.

**Shared C, HAL-free (`common/blproto/`)**
Used by the bootloader, the Pi tool and a fake node for the QEMU test, so it must build with arm-none-eabi-gcc, host
gcc and the aarch64 cross compiler with `-std=c11 -Wall -Wextra -Werror`.
- `blproto.h/.c`: the IDs, command and status codes, the record layout, `uint32_t blCrc32(uint32_t crc, const
  uint8_t *p, size_t n)` (chainable, start with 0), and pack/parse helpers for every frame above.
- `bl_core.h/.c`: the bootloader state machine, no HAL, no CAN driver.
```c
typedef struct { uint32_t id; uint8_t dlc; uint8_t data[8]; } BlFrame_t;
typedef struct {
    int (*eraseApp)(void *ctx);                                    /* sectors 1-7, 0 = ok */
    int (*programWord)(void *ctx, uint32_t off, const uint8_t w[32]); /* off from 0x08020000, 0 = ok */
    const uint8_t *(*appBase)(void *ctx);                          /* readable view of the app region */
    void *ctx;
} BlFlashOps_t;
void blCoreInit(BlCore_t *bl, const BlFlashOps_t *ops, uint8_t node);
int blCoreOnFrame(BlCore_t *bl, const BlFrame_t *rx, BlFrame_t *reply); /* 1 = reply is set */
int blCoreAppValid(const BlCore_t *bl);                              /* record + CRC, 1 = valid */
int blCoreRunRequested(const BlCore_t *bl);                          /* RUN got an OK */
void blCoreAnnounce(const BlCore_t *bl, BlFrame_t *out);
```
  `BlCore_t` is a plain struct in the header (no malloc). Frames for other IDs are ignored (return 0).

**Bootloader firmware (`stm32/bootloader/`)**
- Its own CMake + Ninja project with its own presets and toolchain file (copy from `stm32/`), bare metal, no
  FreeRTOS. It uses the HAL and CMSIS from `stm32/Drivers/` by relative path (don't copy them). Linker script
  `STM32H723XG_BOOT.ld` = the app's with `FLASH ORIGIN = 0x08000000, LENGTH = 128K`. Output `can_boot.elf`,
  `-Os`, it must fit in 128 KB.
- Same clock and FDCAN1 setup as the app (copy `SystemClock_Config`, the FDCAN MSP and `MX_FDCAN1_Init` values).
  One standard `FDCAN_FILTER_DUAL` filter with ID1 = `BL_ID_CMD(node)` and ID2 = `BL_ID_DATA(node)` into FIFO0, global
  filter rejects the rest. Caches stay off.
- Node ID is a compile define `BL_NODE_ID`, default 1.
- Boot: init, send the announce, then listen 200 ms. A HELLO in that window keeps it in the bootloader. No HELLO and
  a valid app: start the app. No valid app: stay. In the bootloader with no frame for 30 s and a valid app: start the
  app. Error_Handler blinks the red LED forever.
- Starting the app: stop FDCAN1 and `HAL_FDCAN_DeInit`, `HAL_RCC_DeInit()`, `HAL_DeInit()`, SysTick off, disable and
  clear all NVIC IRQs, `__disable_irq()`, `SCB->VTOR = 0x08020000`, `__DSB(); __ISB();`, `__set_MSP(sp)`,
  `__enable_irq()`, jump to the reset vector.
- Flash glue: `HAL_FLASH_Unlock`, `HAL_FLASHEx_Erase` with `FLASH_TYPEERASE_SECTORS`, `FLASH_BANK_1`, sector 1,
  `NbSectors 7`, `FLASH_VOLTAGE_RANGE_3`; `HAL_FLASH_Program(FLASH_TYPEPROGRAM_FLASHWORD, addr, (uint32_t)buf)` with
  a 32-byte aligned buffer; lock again after each.

**App changes (`stm32/`, not `stm32/bootloader/`)**
- `STM32H723XG_FLASH.ld`: `FLASH ORIGIN = 0x08020000, LENGTH = 896K - 32` (the record stays free). This is the only
  edit outside a USER CODE block and I've OK'd it.
- `main.c` USER CODE 1: `SCB->VTOR = 0x08020000U; __DSB();` (the bootloader sets it too, this makes it explicit).
- `emuCanRxConfig()`: the dual filter becomes ID1 = `0x7F0`, ID2 = `BL_ID_CMD(EMU_NODE_ID)`. `StdFiltersNbr` stays 1.
  `EMU_NODE_ID` defaults to 1 (overridable through `EMU_EXTRA_DEFINES`).
- `emuCanPollControl()`: a HELLO on `BL_ID_CMD(EMU_NODE_ID)` (byte 0 = 0x01, DLC >= 1) calls `NVIC_SystemReset()`.
- Version frame so the demo shows which firmware runs: ID `0x0F0`, every 1000 ms, DLC 8, bytes 0-3 =
  `EMU_FW_VERSION` (uint32 LE, compile define, default 1), bytes 4-7 = 0. Add it to the message table (packing in
  `emu_messages.c` with a host test).
- Post-build: also write `can_emulator.bin` (`arm-none-eabi-objcopy -O binary`) next to the `.elf`, in a user
  section of `stm32/CMakeLists.txt`.

**Pi tool `canflash` (`rpi/canflash/`, installed to `/usr/bin`)**
- `canflash [-i can0] [-n node] <image.bin>` flashes. `canflash [-i can0] [-n node] --info` only prints the INFO.
  Defaults `can0` and node 1.
- Raw SocketCAN socket with a filter for `BL_ID_RSP(node)` only.
- Flow: send HELLO every 10 ms for up to 3 s until an INFO or announce reply (the app resets on the first HELLO, the
  bootloader catches a later one in its 200 ms window; pressing the board's reset button while it waits also works).
  Then pad the image to a multiple of 32 with `0xFF`, ERASE (30 s timeout), WRITE every word (200 ms timeout, 5
  tries each), VERIFY (2 s), RUN. Any error status or used-up retries: print which step, offset and status, exit 1.
  Size over 917472 is refused before anything is sent.
- Prints progress every 10% and at the end the size, the CRC, the time and KB/s. Exit 0 only after VERIFY and RUN
  both replied OK.
- Buildroot package `canflash` like `canlogd` (`CANFLASH_SITE = $(BR2_EXTERNAL_CANLOG_PATH)/../canflash`, local).
  `common/blproto/` is outside that site, so copy it in with a `CANFLASH_POST_RSYNC_HOOKS` hook from
  `$(BR2_EXTERNAL_CANLOG_PATH)/../../common/blproto` into `$(@D)/blproto/`. Add `source` to
  `rpi/base_external/Config.in` and `BR2_PACKAGE_CANFLASH=y` to the defconfig.

**Fake node for the QEMU test (`rpi/canflash/test/fakenode.c`)**
- `fakenode [-i vcan0] [-n node]`: `bl_core` on a 896 KB RAM "flash" (erase = fill 0xFF, program = memcpy, a second
  program of a different word fails like real flash), over a raw CAN socket. It sends the announce at start, answers
  HELLO at any time, and on RUN prints `RUN size=<n> crc=<hex>` and exits 0.

**Docs**
- New `docs/reflash.md`: what the bootloader is, the flash layout, the protocol table, first-time setup with the
  ST-LINK (`openocd -f interface/stlink.cfg -f target/stm32h7x.cfg -c "program can_boot.elf verify" -c "program
  can_emulator.elf verify reset exit"`, after `usbipd attach --wsl`), getting a `.bin` onto the Pi (`cat
  can_emulator.bin | ssh root@<pi> 'cat > /root/app.bin'`), `canflash`, recovery (reset button during `canflash`'s
  HELLO phase; the ST-LINK always works) and what isn't covered (no signing, no encryption, sector 0 isn't
  write-protected).
- `docs/demo.md`: add a reflash part after the loss run: `canlog-dump` shows `0x0F0` with version 1, build version 2
  (`-DEMU_EXTRA_DEFINES="EMU_FW_VERSION=2"`), `canflash /root/app.bin`, `0x0F0` now says 2, the flash frames are in
  `/root/canlog.log`.
- Top `README.md`: the reflasher is the main feature now, the logger supports it. `stm32/README.md`: the two-part
  build.
- An empty hardware results table in `docs/reflash.md`: image size, flash time, KB/s, retries, result.

### How to split it up
- Keep it flat. Director sends work straight to workers, no manager. Skip the intake survey.
- R1-1 to R1-5 all start right away against the contracts above, in separate folders. Launch each step as soon as its
  own inputs exist, not when a batch finishes. Code that includes `blproto.h` or `bl_core.h` before R1-1 lands codes
  against the contract above and compiles once R1-1 is in.
- Only R1-4 and R1-7 run QEMU, never at the same time.
- Please don't add checks or stop conditions unless you have an actual reason.

### R1-1: blproto + bl_core (worker, only `common/blproto/`)
- As decided above. Host tests with libcheck in `common/blproto/tests/` and a `run_tests.sh` like
  `stm32/tests/run_tests.sh`, against a RAM fake flash: the CRC vector; pack/parse round trips; a full session (HELLO,
  ERASE, all WRITEs, VERIFY, RUN) leaves a valid app; a repeated WRITE with the same bytes is OK and with other bytes
  is `SEQ`; WRITE before ERASE is `SEQ`; offset past the size is `RANGE`; wrong CRC is `CRC` and the app stays invalid;
  a failing `programWord` is `FLASH`; RUN with no valid app is `NO_APP`; frames for another node are ignored.
- Acceptance: `bash common/blproto/tests/run_tests.sh` 0 failures; `blproto.c` and `bl_core.c` also compile with
  `arm-none-eabi-gcc -mcpu=cortex-m7 -std=c11 -Wall -Wextra -Werror -c` and the aarch64 cross compiler.

### R1-2: bootloader firmware (worker, only `stm32/bootloader/`)
- As decided above. Inputs: this brief, `stm32/` for the clock and FDCAN code, `common/blproto/` once R1-1 lands.
- Acceptance: a clean build from `stm32/bootloader/` with 0 warnings; `arm-none-eabi-size` text + data under
  131072; `arm-none-eabi-readelf -l can_boot.elf` shows everything loaded inside 0x08000000-0x0801FFFF.

### R1-3: app changes (worker, only `stm32/` without `stm32/bootloader/`)
- As decided above. Host test for the 0x0F0 packing.
- Acceptance: clean Debug build with 0 warnings; `arm-none-eabi-readelf -l can_emulator.elf` shows the load address
  `0x08020000`; the first word of `can_emulator.bin` is inside DTCM or RAM_D1 and the second is odd and inside
  0x08020000-0x080FFFDF; `bash stm32/tests/run_tests.sh` 0 failures with more tests than 13.

### R1-4: canflash + fakenode + package (worker, only `rpi/canflash/`, `rpi/base_external/` package/Config.in/defconfig)
- As decided above. A QEMU test script `rpi/canflash/test/qemu-canflash-test.sh` (pattern: the canlogd one): bring up
  vcan0, start `fakenode`, flash a 100 KB random image (made in the script with `dd` from `/dev/urandom` on the host)
  with `canflash -i vcan0`, check `canflash` exits 0 and `fakenode` prints the CRC `canflash` printed. Then a bad
  case: start `fakenode` with an option that makes one `programWord` fail, `canflash` must exit 1 naming the offset.
  Also `canflash --info` against `fakenode`, and an image of 917473 bytes refused.
- Acceptance: `canflash` and `fakenode` cross-compile with `-Wall -Wextra -Werror`; the QEMU script passes every
  check. Save the output to `~/scratch/reflash-test/canflash.out`.

### R1-5: docs (worker, only `docs/`, `README.md`, `stm32/README.md`)
- As decided above. Use the CLI and file names from this brief; R1-7 fixes any drift.

### R1-6: review (worker, read only)
- Read R1-1 to R1-5 against this brief. Look hard at: anything that could write or erase sector 0, the jump sequence
  (stale interrupts, SysTick, VTOR, MSP), flash word alignment, bounds on every offset/size in `bl_core`, a WRITE
  that ends past the record, `canflash`'s retry and timeout logic, the dual filter change in the app.
- Findings ranked P0 to P3 with `file:line`. The Director picks what gets fixed, one round.

### R1-7: fixes, tests, commit (worker)
- Fix what the Director picked. Build both firmwares clean, run `common/blproto/tests/run_tests.sh`,
  `stm32/tests/run_tests.sh` and the QEMU canflash test again on a fresh rootfs copy.
- Acceptance: everything from R1-1 to R1-4 still passes.
- Build outputs stay out of git, the same way `stm32/build/` is kept out today.
- Commit in 3-5 commits by area (blproto, bootloader, app, canflash + package, docs), message style above, no
  trailer.

### When Run 1 is done
Give me: the commit hashes, the host test and QEMU summaries, both firmware sizes, the review findings and what got
fixed. Then Run 2.

---

## Run 2: rebuild the Pi image (solo, no hierarchy)
1. From `rpi/`, after `. ./shared.sh` (it drops the Windows PATH entries with spaces, which Buildroot refuses): reload the defconfig so canflash gets in (`make -C buildroot BR2_EXTERNAL=../base_external
   canlog_rpi3_defconfig`), then `make -C buildroot BR2_EXTERNAL=../base_external all`, detached with a log and an
   exit-code file (`~/scratch/reflash-build/build.log`, `build.rc`). Check every few minutes, give up after 2 hours
   and tell me. If it's not `0`, show me the last 40 lines of the log and stop.
2. Check: `ls -l rpi/buildroot/output/images/sdcard.img`, and `rpi/buildroot/output/target/usr/bin/canflash` exists
   and `file` says aarch64.
3. No commit needed unless step 1 changed tracked files (it shouldn't).

### When Run 2 is done
Give me the image path and size and the step 2 results.

---

### Stuff I do myself
- Push the repo.
