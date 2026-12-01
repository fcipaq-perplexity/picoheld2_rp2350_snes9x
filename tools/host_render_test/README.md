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

Test ROMs are not included. The PPU demos from github.com/PeterLemon/SNES (BG maps,
HDMA, windows, mosaic, Mode 7, hi-res, interlace) were used: all lo-res ROMs render
identically to the reference; hi-res (drawn at half width) and interlace (one field)
differ by design.
