# picoheld2_rp2350_snes9x
This is Snes9x running on the Pico Held 2 (Raspberry Pi RP2350 edition)

It's based on Ducalex's Snes9x port for the Retro-Go project (https://github.com/ducalex/retro-go)

![Snes9x on the Pico Held 2](assets/picoheld_snes9.jpeg)

## Overview

It's a SNES emulator running on the RP2350 microcontroller with just 520 KB of internal RAM and 8 MB PSRAM.
It features a UI to configure the emulator, load and save games, and to load ROM files (from SD card into PSRAM).
The target framerate is locked at 50 Hz. However, only a few games can consistently achieve this framerate. For less demanding titles like Super Mario World you get about 30-50 fps. More demanding games might cause framerates of 20 fps and below.

## Building and flashing

Build with Pico SDK 2.2.0 (2.1.1 works as well).
Prebuilt versions are in the `artifacts` directory:
- `SNES.uf2`: normal build
- `SNES_profile.uf2`: build with the profiler (see below); `SNES_profile.elf` is the matching ELF for `tools/prof_report.py`

Turn off the Pico Held 2, then hold SELECT while pressing POWER (i.e. START) to enter bootloader mode.

## Profiling

There is a built-in statistical profiler (PC sampling via each core's SysTick at ~10 kHz, histogram kept in PSRAM, so it costs no internal RAM and ~0.1% CPU). It is off by default:

```
mkdir build-prof && cd build-prof
cmake .. -DSNES_PROFILE=ON && make -j
```

Flash `build-prof/SNES.uf2`, load a game and play for a while (time in the menu is not counted). Press **SELECT + L + R** to print the profile over USB serial; the profile is then reset, so each dump covers the time since the previous one. Turn the dump into a per-function report with the matching ELF:

```
python3 tools/prof_report.py --port /dev/ttyACM0 build-prof/SNES.elf    # needs pyserial
python3 tools/prof_report.py --log serial_capture.txt build-prof/SNES.elf
```

The report shows busy/idle time per core (core 0 = 65816 and rendering, core 1 = SPC700, audio and part of the rendering), the XIP cache hit rate (flash code and PSRAM data share that 16 kB cache), the hottest functions and code lines, hot functions that still run from flash, and RAM functions that were never sampled.

## Performance notes

- **SPC700 on core 1** (CMake option `APU_ON_CORE1`, default ON): the sound CPU runs in parallel with the 65816. Core 0 publishes its cycle count after every instruction and core 1 runs the SPC700 up to that point, so the APU never runs ahead of the CPU. When the 65816 accesses the APU ports ($2140-$217F) it first waits until the APU has caught up, so port communication behaves as in the original lockstep code. The SPC700 timers and the audio mixing (in small chunks) also run on core 1. Build with `-DAPU_ON_CORE1=OFF` to get the old lockstep behaviour back for comparison.
- **First 8 kB of WRAM in internal RAM** (`S9xLowRAM`): direct page and stack are the hottest SNES memory, so they don't go through PSRAM. `Memory.RAM[0..0x1FFF]` is only filled when a state is saved.
- **Rendering on both cores** (CMake option `RENDER_ON_CORE1`, default ON): every batch of lines the PPU renderer draws is split; core 0 draws the upper part, core 1 the lower part at the same time (emulation is stopped meanwhile, so the result is identical to one core). Core 1 runs a second copy of the renderer (`snes9x/render_core1.c`) with its own render state. If core 1 is busy, core 0 draws the rest itself; the split adapts to the speed of both cores. The tile cache has separate slots per colour depth so both cores can fill it at once.
- **Sub screen** (menu: Options > Subscreen memory): by default the sub screen shares the frame buffer with the main screen. That is fast and fine for most games, but **some games show graphics glitches with colour math (transparency, fades, shadows) in this mode. If a game shows such glitches, switch "Subscreen memory" in the menu** to:
  - "PSRAM for colour math": a separate sub screen buffer in PSRAM, used only for lines with colour math, or
  - "PSRAM": always the separate buffer.

  Both cost speed because of the PSRAM accesses, depending on the game a lot (Super Mario World intro: 50 fps shared, ~25 fps with "PSRAM for colour math").
- Function placement in RAM follows the profiler output (see `tools/prof_report.py`).

## Crash reports

The machine holds its own power on, so a reset (watchdog, lockup) used to switch it off silently. `debug/crash.c` catches HardFaults on both cores, hangs (watchdog about to expire), core 1 not responding and panics, keeps the power on and shows a report on the screen and over USB serial (every 2 s) with the registers, fault status and the emulated CPU program counters. Look up `pc`/`lr` with `arm-none-eabi-addr2line -f -e SNES.elf <address>` (use the ELF of the exact build). After 2 minutes the machine switches off.

## Display: 240 x 240

The LCD shows 240 x 240 pixels (720 x 720 at 3x). The SNES picture is 256 pixels wide, of which columns 8..247 are shown. The renderer only draws those 240 columns into a 240 x 240 frame buffer that the LCD driver scans out directly; 224 line games are centred with 8 black lines above and below, games using the 239 line (overscan) mode fill the screen. Hi-res modes 5/6 are drawn at half width, interlace shows one field. See `SNES_VIS_*` in `snes9x/gfx.h` and `tools/host_render_test` for the PC test that compares the renderer with the original one.

## Directory structure

The subdirectories are as follows:

### emumgr
Emulator manager - everything related to the emulator like loading/saving and parts of the HAL (TODO: tidy up :) )

### pico_fatfs
FatFS implementation (see credits below)

### picoengine
The actual hardware engine handling all hardware stuff like LCD driver, sound, input, power management and so on (see https://github.com/fcipaq/picoengine)

### snes9x
Well... Snes9x :)

### profiler
On-device PC sampling profiler (see Profiling)

### debug
Crash / hang reporter (see Crash reports)

### tools
`prof_report.py` (profiler report) and `host_render_test` (PC test of the renderer)

### artifacts
Prebuilt, flashable builds

### sparkfun_pico
PSRAM driver (see credits below)

## Credits

Special thanks go to all Snes9x contributors (Snes9x), Ducalex (port to MCU), Sparkfun (PSRAM driver), the FatFS team (https://elm-chan.org/fsw/ff/) and Elehobica (Pico FatFS, https://github.com/elehobica/pico_fatfs)


Enjoy! :)