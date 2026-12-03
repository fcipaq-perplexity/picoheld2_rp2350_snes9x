# Host render test

Runs the snes9x core on the PC and compares the 240 pixel wide renderer (this repo) with
a 256 pixel wide reference core, frame by frame, on the visible columns 8..247.
It also checks for writes outside the frame/z buffers (guard bytes), pixels that were
never written, and that the border rows of 224 line games are black.

```
# reference: the core before the 240 pixel change, with 239 line mode enabled
mkdir ref && git archive 9d89e09 snes9x | tar -x -C ref
sed -i 's|//PPU.ScreenHeight = SNES_HEIGHT_EXTENDED;|PPU.ScreenHeight = SNES_HEIGHT_EXTENDED;|' ref/snes9x/ppu.c
./build.sh $PWD/ref/snes9x h_ref
./build.sh $PWD/../../snes9x h_new -DNEW

./h_ref game.sfc 900 ref.bin
./h_new game.sfc 900 new.bin     # exit code 3 = guard violation
mkdir -p out && python3 compare.py ref.bin new.bin game out   # numpy + pillow; writes out/game.png
```

Two core rendering (`snes9x/render_core1.h`): build the new core once without and once with
the core 1 renderer and compare the output bit by bit (it must be identical):

```
./build.sh $PWD/../../snes9x h_single -DNEW
EXTRA_FILES="render_core1.c render_split.c" ./build.sh $PWD/../../snes9x h_split "-DNEW -DRENDER_ON_CORE1=1 -DRENDER_SPLIT_TEST"
./h_single game.sfc 900 a.bin; ./h_split game.sfc 900 b.bin; cmp a.bin b.bin     # threads
SHARE=128 ./h_split game.sfc 900 b.bin; cmp a.bin b.bin                          # fixed split, serial
```

`SUBBUF=1` provides a separate sub screen buffer (PSRAM on the device); `SUBMODE=0/1/2` selects how it is used (`SUBSCREEN_*` in `snes9x/gfx.h`: never (shared, default) / only for batches with colour math / always).

Adding `-fsanitize=thread` (to the compile and link lines of build.sh) checks for data races;
the only expected report is two threads converting the same tile into the tile cache at the
same time (identical data).

Save states: `SAVESTATE_AT=n` saves the state after frame n (in memory, in the same order
as emumgr's `save_state_handler`), resets and loads it again; `FOREIGN=1` first moves all
pointers in the saved state by a fake offset, as if the state came from another platform
(the ESP32-P4 port). Both runs must give identical output:
```
SAVESTATE_AT=400 ./h_new game.sfc 900 a.bin; SAVESTATE_AT=400 FOREIGN=1 ./h_new game.sfc 900 b.bin; cmp a.bin b.bin
```
(Against a run without save/load, the first frame after loading differs and the sound
drifts slightly: some state, e.g. the echo buffer, is not part of a save state.)

Loading a save state from the device: `LOADSTATE=file` (after the ROM is loaded). Save
states hold the raw 32 bit structs, so build the harness as a 32 bit program (needs
`gcc-multilib`; the layout is then identical to the RP2350/ESP32-P4 one):
```
CFLAGS_EXTRA=-m32 ./build.sh $PWD/../../snes9x h_32 "-DNEW -DFLUSH_STATS"
LOADSTATE=MYGAME1 ./h_32 game.smc 300 out.bin
```
`-DFLUSH_STATS` prints which register writes end render batches (per frame), and for
palette writes which colours - many batches per frame make rendering slow and prevent
the two core split (batches below 16 lines are not split).

Test ROMs are not included. The PPU demos from github.com/PeterLemon/SNES (BG maps,
HDMA, windows, mosaic, Mode 7, hi-res, interlace) were used: all lo-res ROMs render
identically to the reference; hi-res (drawn at half width) and interlace (one field)
differ by design.
