# picoheld2_rp2350_snes9x
This is Snes9x running on the Pico Held 2 (Raspberry Pi RP2350 edition)

It's based on Ducalex's Snes9x port for the Retro-Go project (https://github.com/ducalex/retro-go)

![Snes9x on the Pico Held 2](assets/picoheld_snes9.jpeg)

## Overview

It's a SNES emulator running on the RP2350 microcontroller with just 520 KB of internal RAM and 8 MB PSRAM.
It features a UI to configure the emulator, load and save games, and to load ROM files (from SD card into PSRAM).
The target framerate is locked at 50 Hz. Since the optimizations described in "Architecture and performance" below, many games run at or close to 50 fps (e.g. The Lion King: ~15 fps before, 50 fps now); demanding games can still drop frames.

## Building and flashing

Build with Pico SDK 2.2.0 (set in the VS Code extension block of CMakeLists.txt; 2.1.1 builds too). The board is `pico_held_2` (`boards/pico_held_2.h`, the same file as in the launcher project).

```
mkdir build && cd build
cmake .. && make -j
```

Output: `build/SNES.bin` (for the launcher) and `build/SNES.uf2` (stand-alone).

Prebuilt versions are in the `artifacts` directory:
- `Snes9x.fap`: for the launcher (this is `SNES.bin`), `Snes9x_profile.fap` with the profiler
- `SNES.uf2`: stand-alone, `SNES_profile.uf2` with the profiler
- `SNES.elf`, `SNES_profile.elf`: the matching ELF files (for crash reports and `tools/prof_report.py`)

### With the launcher (recommended)

The [Pico Held 2 launcher](https://github.com/fcipaq-perplexity/picoheld2_flash_launcher_rp2350) lives at the start of the flash and starts apps from the SD card. Copy `Snes9x.fap` (i.e. `build/SNES.bin`, **not** the `.uf2`) to `/apps/` on the SD card and choose it in the launcher; ROMs stay in the emulator's ROM folder as before. The menu entry "Back to launcher" returns to the launcher, "Shut down" switches off.

What the app does for the launcher (see the launcher's README, "Making apps launcher-friendly"):
- `app_support/` (copied from the launcher project) latches the power (`PWR_EN`) right after the SDK's GPIO reset, long before `main()`, because an app started by the launcher is not held on by the power button any more.
- Brightness and volume come from the shared settings file `/config/settings.ini` on the SD card and are written back when they are changed in the menu, so the launcher and other apps use them too. The emulator's own options are stored there as well (`snes.region`, `snes.show_fps`, `snes.show_bat`, `snes.subscreen`).
- No flash access outside the app's own slot: `CAP_FLASH_ROM` (ROM in flash at offset 5 MB) is switched off.
- "Back to launcher" waits until all buttons are released (otherwise picoengine would enter BOOTSEL), then `ph2_return_to_launcher()` stops core 1, DMA, interrupts and the watchdog and chain-loads the launcher without a reset (a reset would switch the device off).
- RAM: the settings code's work buffers are in PSRAM (`ph2_settings_get_buffers()` in emumgr.cpp) and the boot ROM's work area for chain-loading is the z buffer (`ph2_chain_workarea()` in SNES.cpp), both through optional hooks added to `app_support`, which saves 12.5 kB of static RAM.

### Stand-alone

Turn off the Pico Held 2, then hold SELECT while pressing POWER (i.e. START) to enter bootloader mode, and copy `SNES.uf2`. **On a device with the launcher installed, don't do this**: the partition table puts the UF2 at offset 0, i.e. over the launcher. Install the launcher again afterwards to undo it.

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

## Architecture and performance

This section explains how the emulator is laid out on the RP2350 and why, so that changes (by humans or AI assistants) don't undo the optimizations or break their invariants. The numbers come from the on-device profiler (see Profiling) and the PC render test (`tools/host_render_test`).

### Build options (CMake)

| Option | Default | Effect |
|---|---|---|
| `APU_ON_CORE1` | ON | SPC700 (sound CPU) emulated on core 1, in parallel with the 65816 |
| `RENDER_ON_CORE1` | ON | every batch of rendered lines is split between core 0 and core 1 |
| `SNES_PROFILE` | OFF | PC sampling profiler, dump with SELECT + L + R |

Turning an option off gives the previous single core behaviour, which is useful to check whether a bug or a slowdown comes from it.

### Where things live

The RP2350 has 520 kB of SRAM (512 kB main + two 4 kB scratch banks), 16 MB flash and 8 MB PSRAM. **Flash and PSRAM are both behind the QSPI memory interface (QMI) and share one 16 kB XIP cache.** Every cache miss, for code in flash or data in PSRAM, stalls the core for roughly 100 cycles, and both cores compete for that cache. Most of the work below is about keeping hot code and data out of it.

**PSRAM clock and RXDELAY**: the PSRAM runs at 100 MHz (300 MHz sys clock / 3; the divider is an integer, so the next steps down are 75 and 60 MHz). At that speed the read data comes back late (output pad, board, PSRAM access time, input pad), and the QMI has to sample it later: `RXDELAY` in `sfe_psram.c` (`SFE_PSRAM_RXDELAY`) delays the sampling point in half system clock cycles (1.67 ns at 300 MHz). With the old value 1, 100 MHz did not boot and 75 MHz gave random bit errors. Measured with a test that wrote and read back all 8 MB (uncached) for every value at 100 MHz: 0 and 1 fail completely, 2 has a few errors, 3-7 are error free. It is set to 5, the middle of the working range, for margin against temperature and supply voltage. Because the delay is counted in system clock cycles, measure again when the sys clock or the PSRAM clock changes (the test is in the git history: commit 388273c, `PSRAM_RXDELAY_TEST` in SNES.cpp).

| What | Where | Notes |
|---|---|---|
| Hot code: CPU core loop, memory access, hot 65816/SPC700 opcodes, tile renderers, mixer | SRAM (`__not_in_flash_func`) | chosen from profiler output; ~60 kB (incl. initialized data) |
| Everything else (code) | flash | |
| Frame buffers 2 x 240 x 240 x 16 bit | SRAM (`LCD_DPI::m_fb`, 230 kB) | scanned out directly by the LCD driver |
| Z buffers (main + sub) 2 x 240 x 239 | SRAM (`ZBuffer`, `SubZBuffer` in `SNES.cpp`) | |
| First 8 kB of WRAM (direct page, stack) | SRAM (`S9xLowRAM`) | see below |
| Tile cache flags (7 kB) | SRAM (`TileCached`) | |
| `IPPU` / `SoundData` | SCRATCH_X / SCRATCH_Y | the rest of these banks are the two cores' 2 kB stacks |
| ROM (up to 5 MB), WRAM above 8 kB, VRAM, SRAM, APU RAM, tile cache (512 kB), separate sub screen buffer, profiler histogram | PSRAM | |

RAM is almost full (~99.3 % used, ~3.5 kB free plus the 2 kB minimum heap; nothing in the firmware calls `malloc` at run time). Note that `.bss` starts on a 4 kB boundary (the LCD driver's aligned lookup table comes first), so a little more `.data`/RAM code can cost up to 4 kB of padding at once. The linker prints the usage; keep an eye on it when adding RAM functions or buffers. Code placed in RAM that the profiler never samples should go back to flash (`tools/prof_report.py` lists it).

### Cores

- **Core 0**: 65816 CPU, DMA/HDMA, PPU register emulation, the upper part of every rendered batch of lines, LCD page flips, menu.
- **Core 1** (`core1task` in `SNES.cpp`): the SPC700 (`snes9x/apu_core1.c`), audio mixing (in small chunks, so render jobs are picked up quickly), and the lower part of each rendered batch (`snes9x/render_split.c`). Core 1 never blocks; it loops over: pause request, render job, SPC700 slice, audio state machine.

**SPC700 on core 1** (`apu_core1.h`): both cores count master cycles on a shared, wrapping 32 bit time line. Core 0 publishes its time after every 65816 instruction (`APU_EXECUTE()` -> `S9xAPUPublishCPUTime()`), core 1 runs the SPC700 up to that time, so the APU never runs ahead of the CPU - the same rule as the original lockstep loop. When the 65816 reads or writes the APU ports ($2140-$217F), `S9xAPUSync()` first waits until the APU has caught up, so the CPU/APU communication sees exactly the state it would in lockstep. The SPC700 timers are clocked on core 1 when its time crosses a scanline. While the menu is open, core 1 is paused (`S9xAPUCore1Pause/Resume`), because save states, reset and ROM loading touch the APU state. If core 1 doesn't catch up for 1 s, the crash reporter is called.

**First 8 kB of WRAM in SRAM** (`memmap.c`, `S9xMapLowRAM`): the memory map entries for $0000-$1FFF (banks $00-$3F/$80-$BF and $7E) point to `S9xLowRAM`; the rest of WRAM stays in PSRAM. Direct page and stack are by far the most accessed SNES memory. `Memory.RAM[0..0x1FFF]` is unused while a game runs and only synchronized for save states (`S9xLowRAMSyncToRAM/FromRAM`); the $2180 WRAM port and DMA handle the split. Code running from WRAM across $1FFF/$2000 or HDMA tables crossing that boundary would not work (never seen).

### Rendering pipeline

Snes9x does not render line by line: `RenderLine` only records scroll / Mode 7 parameters per line, and `S9xUpdateScreen` draws all lines since the last call (a *batch*) whenever a PPU register changes that affects the picture, and at the end of the frame.

**Backdrop colour per line** (`S9xBackdropLine` in ppu.h): many games draw sky or water gradients by rewriting palette colour 0 (the backdrop) every line or two, usually with HDMA. Each write used to end a batch - Maui Mallard had 120 batches per frame, which made the per-batch setup expensive and left nothing for core 1 to split. Colour 0 is only ever used as the backdrop (tile pixel value 0 is transparent), so a write to it now only records the colour for the lines drawn so far (`FLUSH_REDRAW_CGRAM`), and `S9xRenderLines` takes the backdrop colour line by line from that table. Writes to all other colours still end the batch. To see what ends batches in a game, use the `FLUSH_STATS` build of the PC harness (tools/host_render_test).

`S9xUpdateScreen` (gfx.c) = setup (sprite tables `S9xSetupOBJ`, clip windows, register snapshot, sub screen buffer choice, direct colour maps) + `S9xRenderLines(starty, endy)`, which does everything else line by line: z-buffer clear, sub screen, main screen, colour math / backdrop.

**240 x 240 output** (gfx.h `SNES_VIS_*`): the LCD shows 240 x 240, so only SNES columns 8..247 are visible. The frame buffer, z buffers and the optional sub screen buffer are 240 pixels wide, and `GFX.Screen` / `GFX.ZBuffer` point 8 pixels *before* each row, so the renderer keeps using SNES x coordinates. **Invariant: the renderer must only write x = 8..247.** This is enforced by limiting the clip windows of all layers to [8, 248) (`ComputeClipWindows` in clip.c) and the full-row loops in `S9xRenderLines`. A write outside that range lands in the neighbouring row (or outside the buffer on the first/last row). 224 line games are centred (8 black rows above and below), 239 line (overscan) games fill the screen. Hi-res modes 5/6 are drawn at half width (no colour math in those batches), interlace shows one field. The port hands over each back buffer with `S9xSetFrameBuffers()`, which takes effect immediately (a long DMA can start the next frame's refresh before `S9xMainLoop` returns). Skipping the 16 invisible columns saves 6-11 % of the rendering work.

**Rendering on both cores** (`render_core1.h`, `render_split.c`, `render_core1.c`): each batch is split by lines - core 0 renders the upper part, core 1 the lower part, at the same time. Emulation is stopped while a batch is drawn, so the PPU state is constant and **the output is bit-identical to one core** (verified on the PC). Details:
- `render_core1.c` compiles `gfx.c` and `tile.c` a second time for core 1, with its own render state (`GFX` -> `GFX1`, `TBG` -> `TBG1`, own static variables) and all global functions renamed to `c1_*`. That copy runs from flash, except its five hottest functions.
- Shared, read-only data while drawing: PPU state, VRAM, `LineData`/`LineMatrixData`, sprite tables (`GFXOBJ`, moved out of `GFX` so the per core state is small), the tile bit masks. Their definitions are guarded with `#ifndef RENDER_CORE1_COPY` so the copy doesn't duplicate them.
- **When you add a global function or variable to gfx.c or tile.c:** a function needs a `c1_` rename in `render_core1.c`; shared data needs the `RENDER_CORE1_COPY` guard; per core state belongs in `GFX`/`TBG` or a `static`. Anything the renderer writes besides its own rows of the frame/z buffers is a race.
- The hand-over uses acquire/release atomics on `S9xRenderJobState`. If core 1 hasn't started its part when core 0 is done, core 0 takes it back - never slower than one core per batch, no deadlock. The share of lines for core 1 adapts to the measured time per line of both cores; batches whose estimated time is below a minimum (which also adapts) are not split.
- The tile cache has separate slots and flags per colour depth (`TILE_CACHE_BASE` in ppu.h), so 2bpp and 4bpp layers don't evict each other and both cores can fill it at the same time (two cores converting the same tile write identical data; the flag is published with a release store).
- Batches below 16 lines are never split. A game that ends batches every few lines therefore runs on core 0 only: check `render_split` in the profile dump (`batches` = split, `single` = not split) and find the cause with the `FLUSH_STATS` harness. Backdrop gradients (the most common cause) are handled, see above.

**Sub screen** (menu: Options > Subscreen memory): by default the sub screen shares the frame buffer with the main screen. That is fast and fine for most games, but **some games show graphics glitches with colour math (transparency, fades, shadows) in this mode. If a game shows such glitches, switch "Subscreen memory" in the menu** to:
- "PSRAM for colour math": a separate sub screen buffer in PSRAM, used only for batches with colour math (the only ones that draw a sub screen), or
- "PSRAM": always the separate buffer.

Both cost speed because of the PSRAM accesses, depending on the game a lot (Super Mario World intro: 50 fps shared, ~25 fps with "PSRAM for colour math"). Modes: `SUBSCREEN_*` in gfx.h. `S9xSetupOBJ` uses the separate buffer as scratch memory in every mode (in the frame buffer it would overwrite lines already drawn when sprites change mid-frame).

### Other notes

- `COLOR_SUB1_2` (subtract and halve) computes what the original 128 kB `GFX.ZERO` lookup table contained; that table is not allocated on this port (it used to be read through a NULL pointer, crashing e.g. Donkey Kong Country).
- The power is held by a GPIO latch (`PIN_PWR_EN`): any reset switches the machine off. Hence the crash reporter (below), which never resets.
- Launched by the launcher, the app runs from a 5 MB flash slot that the boot ROM maps to `0x10000000`: never read or write flash at absolute addresses beyond the app (see "With the launcher").
- Pico SDK 2.2.0's linker script reserves a 2 kB minimum heap and checks the SCRATCH banks properly; `audio_buf` had to move out of SCRATCH_Y because it overlapped the main stack.
- Save states are the raw structs `CPU`, `ICPU`, `PPU`, `DMA`, `APU`, `IAPU` and `SoundData` plus the memories (`emumgr.cpp`, `save_state_handler`/`load_state_handler`). The structs have the same layout on the RP2350 and the ESP32-P4 (both 32 bit little-endian), so save states are interchangeable with the ESP32-P4 port, as long as both use the same `save.c` and the same struct definitions. The raw pointers in them (addresses of the saving machine) are repaired on loading: `S9xRelocateAPUPointers()` (SPC700) and `S9xLoadState()` (65816, sound). Changing one of these structs breaks existing save states.
- PSRAM runs at 70 MHz (`sfe_pico_alloc_init` in `SNES.cpp`); raising it is a possible next step, but needs careful testing.

### Testing changes

- On the device: the profiler (`SNES_PROFILE`) shows where time goes and the XIP cache hit rate.
- On the PC: `tools/host_render_test` runs the core with test ROMs and compares frames bit by bit - the 240 pixel renderer against the original 256 pixel one (columns 8..247), two core against single core rendering (as threads, also with fixed split points), and checks for writes outside the buffers. Run it after any change to `gfx.c`, `tile.c`, `clip.c` or `render_*`. See its README.

## Crash reports

The machine holds its own power on, so a reset (watchdog, lockup) used to switch it off silently. `debug/crash.c` catches HardFaults on both cores, hangs (watchdog about to expire), core 1 not responding and panics, keeps the power on and shows a report on the screen and over USB serial (every 2 s) with the registers, fault status and the emulated CPU program counters. Look up `pc`/`lr` with `arm-none-eabi-addr2line -f -e SNES.elf <address>` (use the ELF of the exact build). Holding A+B+X+Y (shown below the report) switches it off; otherwise it switches off after 2 minutes. The watchdog (2 s) is fed once per displayed frame and, during SD card accesses (save states, SRAM, ROM loading), by the loops that wait for the card (`pico_fatfs/tf_card.c`); before that a slow card could trigger a false "hang" report in `spi_write_read_blocking`.

Some hangs cannot be reported: core 0 locked up, running with interrupts off, or stalled on the flash/PSRAM bus - the hang interrupt cannot run and the watchdog resets the chip. A reset normally releases the power latch, so the machine just switched off. Now the watchdog leaves the RESETS block and SIO alone (`PSM_WDSEL`), so the power pin stays high, and the hang interrupt leaves breadcrumbs in the watchdog scratch registers 0..3 every 100 ms (uptime, phase start-up/menu/emulation, `pc`/`lr` of core 0). After such a reset the launcher starts again, and the next start of the emulator shows "THE LAST SESSION ENDED IN A WATCHDOG RESET" with those values (START continues). A machine that still switches off silently was not reset by the watchdog: look at the power supply / battery (brown-out). Test: hold SELECT + START + L + R for 2 s while a game runs - core 0 stops with interrupts off.

## ROM integrity check

`debug/romcheck.c` checks the loaded ROM continuously, to find PSRAM read errors (a single wrong bit can break a game in odd ways, e.g. a wrong HDMA table address) or a corrupted ROM copy. The first pass after loading (and after every visit to the menu) records a CRC32 per 64 kB block, then every 30 s a pass compares against it. It reads 16 kB per frame by DMA through the uncached XIP alias (the DMA sniffer computes the CRC, the XIP cache is not touched), so a 4 MB ROM takes about 5 s per pass. On a mismatch the block is read twice more: if a re-read matches, it was a **read** error (R), if both re-reads agree on new contents the ROM copy **changed** (C). The status is shown below the FPS counter ("ROM OK n", n = passes; "ROM R1 C0 n" in red - always shown once there was an error), printed over USB serial with the block address, and included in crash reports. The counters run from power on.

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
Crash / hang reporter (see Crash reports) and the ROM integrity check (see ROM integrity check)

### tools
`prof_report.py` (profiler report) and `host_render_test` (PC test of the renderer)

### artifacts
Prebuilt builds (`.fap` for the launcher, `.uf2` stand-alone, `.elf`)

### app_support, boards
Launcher support code and the `pico_held_2` board definition, copied from the launcher project (picoheld2_flash_launcher_rp2350). `app_support` has two additional optional hooks (`ph2_settings_get_buffers`, `ph2_chain_workarea`) that let an app provide its own buffers; the defaults behave as before.

### sparkfun_pico
PSRAM driver (see credits below)

## Credits

Special thanks go to all Snes9x contributors (Snes9x), Ducalex (port to MCU), Sparkfun (PSRAM driver), the FatFS team (https://elm-chan.org/fsw/ff/) and Elehobica (Pico FatFS, https://github.com/elehobica/pico_fatfs)


Enjoy! :)