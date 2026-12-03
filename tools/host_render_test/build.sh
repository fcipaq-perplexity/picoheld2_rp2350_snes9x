#!/bin/sh
# Build the snes9x core for the PC with the render test harness.
#   build.sh <snes9x source dir> <output binary> [-DNEW]
# -DNEW: the 240 pixel wide renderer of this repo; without: an older 256 wide core (reference)
# Two core rendering: EXTRA_FILES="render_core1.c render_split.c" and
#   -DRENDER_ON_CORE1=1 -DRENDER_SPLIT_TEST   (core 1 is a thread; SHARE=n runs it serially with a fixed split)
cd "$(dirname "$0")"
SRC=$1
FILES="apu.c clip.c dma.c getset.c obc1.c spc700.c cpu.c dsp1.c gfx.c ppu.c srtc.c c4.c cpuexec.c dsp1emu.c globals.c save.c tile.c c4emu.c cpuops.c dsp2emu.c memmap.c soundux.c $EXTRA_FILES"
OBJS=""
mkdir -p obj_$2
for f in $FILES; do
  gcc $CFLAGS_EXTRA -O2 -g -w -fno-strict-aliasing -include stub/host_stub.h -Istub -I$SRC $3 -c $SRC/$f -o obj_$2/$f.o || exit 1
  OBJS="$OBJS obj_$2/$f.o"
done
gcc $CFLAGS_EXTRA -O2 -g -w -include stub/host_stub.h -Istub -I$SRC $3 -c harness.c -o obj_$2/harness.o || exit 1
gcc $CFLAGS_EXTRA -o $2 $OBJS obj_$2/harness.o -lm -lpthread
