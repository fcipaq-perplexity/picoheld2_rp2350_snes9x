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

`SUBBUF=1` provides a separate sub screen buffer (PSRAM on the device); `SUBMODE=0/1/2` selects how it is used (`SUBSCREEN_*` in `snes9x/gfx.h`: only for batches with colour math (default) / never (shared) / always).

Adding `-fsanitize=thread` (to the compile and link lines of build.sh) checks for data races;
the only expected report is two threads converting the same tile into the tile cache at the
same time (identical data).

Test ROMs are not included. The PPU demos from github.com/PeterLemon/SNES (BG maps,
HDMA, windows, mosaic, Mode 7, hi-res, interlace) were used: all lo-res ROMs render
identically to the reference; hi-res (drawn at half width) and interlace (one field)
differ by design.
