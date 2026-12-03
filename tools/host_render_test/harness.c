/* Host test harness: run a ROM for N frames, dump the visible picture (SNES columns 8..247)
 * of every frame. Built twice: REF (original 256 wide renderer) and NEW (240 wide, clipped). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "snes9x.h"
#include "memmap.h"
#include "apu.h"
#include "soundux.h"
#include "gfx.h"
#include "display.h"
#include "cpuexec.h"
#include "save.h"
#ifdef CALLGRIND
#include <valgrind/callgrind.h>
#endif
#include "ppu.h"
#if RENDER_ON_CORE1
#include <pthread.h>
#include "render_core1.h"
static volatile int core1_run = 1;
static void* core1_thread(void* arg)
{
   (void) arg;
   while (core1_run)
      if (!S9xRenderCore1Poll())
         ; /* spin like core 1 does */
   return NULL;
}
#endif

static int frame_no;
bool overclock_cycles = false;
int one_c = 4, slow_one_c = 5, two_c = 6;
uint32_t S9xReadJoypad(int32_t port)
{
   if (port) return 0;
   /* deterministic input: start now and then, then run right and jump */
   int f = frame_no;
   uint32_t j = 0;
   if ((f % 120) >= 60 && (f % 120) < 66) j |= SNES_START_MASK;
   if (f > 200) j |= SNES_RIGHT_MASK;
   if (f > 200 && (f % 40) < 10) j |= SNES_B_MASK;
   if ((f % 300) > 250) j |= SNES_LEFT_MASK | SNES_A_MASK | SNES_UP_MASK;
   if ((f % 500) > 450) j |= SNES_DOWN_MASK | SNES_X_MASK | SNES_TR_MASK;
   return j | 0x80000000;
}
bool S9xReadMousePosition(int32_t w, int32_t* x, int32_t* y, uint32_t* b) { return false; }
bool S9xReadSuperScopePosition(int32_t* x, int32_t* y, uint32_t* b) { return false; }
bool JustifierOffscreen(void) { return true; }
void JustifierButtons(uint32_t* j) {}

#define GUARD 4096
static uint8_t* guarded(size_t n)
{
   uint8_t* p = malloc(n + 2 * GUARD);
   memset(p, 0xA5, n + 2 * GUARD);
   return p + GUARD;
}
static int check_guard(uint8_t* p, size_t n, const char* name)
{
   int bad = 0;
   for (int i = 1; i <= GUARD; i++) if (p[-i] != 0xA5) { bad++; }
   for (size_t i = 0; i < GUARD; i++) if (p[n + i] != 0xA5) { bad++; }
   if (bad) printf("GUARD VIOLATION %s: %d bytes\n", name, bad);
   return bad;
}

#ifdef FLUSH_STATS
uint32_t S9xFlushReg, S9xFlushCount[0x101], S9xFlushCG[256];
static int stats_frames;
#ifdef M7_CACHESIM
/* RP2350 XIP cache: 16 kB, 2 ways, 8 byte lines -> 1024 sets. Only the Mode 7 VRAM
 * reads are simulated (code, ROM and other data compete for the cache, too). */
static uint32_t m7_tag[1024][2], m7_lru[1024], m7_px, m7_miss, m7_cnt_on;
static void m7_access(uint32_t addr)
{
   uint32_t line = addr >> 3, set = line & 1023, tag = line >> 10 | 0x80000000u;
   if (m7_tag[set][0] == tag) { m7_lru[set] = 1; return; }
   if (m7_tag[set][1] == tag) { m7_lru[set] = 0; return; }
   m7_miss += m7_cnt_on;
   m7_tag[set][m7_lru[set]] = tag; m7_lru[set] ^= 1;
}
uint32_t m7_oob, m7_rep[4];
static const char* m7_vn[16]; static uint32_t m7_vc[16];
void m7_var(const char* n) { int i; if (!m7_cnt_on) return; for (i = 0; i < 16 && m7_vn[i] && m7_vn[i] != n; i++); if (i < 16) { m7_vn[i] = n; m7_vc[i]++; } }
void m7_trace(uint32_t a, uint32_t b) { m7_px += m7_cnt_on; m7_access(a); m7_access(b); }
#endif
uint32_t S9xFlushLines[5];
#endif

/* LOADSTATE=file: load a save state written by emumgr (same layout as on the device:
 * build this harness with -m32, the structs then match the RP2350/ESP32-P4 ones) */
static bool load_state_file(const char* name)
{
   FILE* f = fopen(name, "rb");
   if (!f) return false;
   size_t n = 0;
   S9xReset();
   n += fread(&CPU, sizeof(CPU), 1, f); n += fread(&ICPU, sizeof(ICPU), 1, f);
   n += fread(&PPU, sizeof(PPU), 1, f); n += fread(&DMA, sizeof(DMA), 1, f);
   n += fread(Memory.VRAM, VRAM_SIZE, 1, f); n += fread(Memory.RAM, RAM_SIZE, 1, f);
   S9xLowRAMSyncFromRAM();
   n += fread(Memory.SRAM, SRAM_SIZE, 1, f); n += fread(Memory.FillRAM, FILLRAM_SIZE, 1, f);
   n += fread(&APU, sizeof(APU), 1, f);
   uint8_t* apu_ram = IAPU.RAM;
   n += fread(&IAPU, sizeof(IAPU), 1, f);
   S9xRelocateAPUPointers(apu_ram);
   n += fread(IAPU.RAM, 0x10000, 1, f); n += fread(&SoundData, sizeof(SoundData), 1, f);
   long rest = ftell(f); fseek(f, 0, SEEK_END); rest = ftell(f) - rest;
   fclose(f);
   S9xLoadState();
   printf("loaded state %s: %zu/12 parts, %ld bytes left over\n", name, n, rest);
   return n == 12 && rest == 0;
}

/* SAVESTATE_AT=n: after frame n, save the state to memory exactly like emumgr's
 * save_state_handler, reset, and load it again like load_state_handler. With
 * FOREIGN=1 the pointers in the saved state are moved by a fake offset first, as if
 * the state came from another platform (save states store raw addresses). */

static uint8_t* ss_buf;
static size_t ss_len;
static void ss_put(const void* p, size_t n) { memcpy(ss_buf + ss_len, p, n); ss_len += n; }
static void ss_get(void* p, size_t n) { memcpy(p, ss_buf + ss_len, n); ss_len += n; }
static void savestate_roundtrip(int foreign)
{
   if (!ss_buf) ss_buf = malloc(1 << 20);
   ss_len = 0;
   S9xLowRAMSyncToRAM();
   ss_put(&CPU, sizeof(CPU)); ss_put(&ICPU, sizeof(ICPU)); ss_put(&PPU, sizeof(PPU)); ss_put(&DMA, sizeof(DMA));
   ss_put(Memory.VRAM, VRAM_SIZE); ss_put(Memory.RAM, RAM_SIZE); ss_put(Memory.SRAM, SRAM_SIZE);
   ss_put(Memory.FillRAM, FILLRAM_SIZE); ss_put(&APU, sizeof(APU));
   SIAPU iapu = IAPU;
   if (foreign) {
      const uintptr_t d = 0x13570000;
      iapu.RAM += d; iapu.PC += d; iapu.DirectPage += d;
      if (iapu.WaitAddress1) iapu.WaitAddress1 += d;
      if (iapu.WaitAddress2) iapu.WaitAddress2 += d;
   }
   ss_put(&iapu, sizeof(iapu)); ss_put(IAPU.RAM, 0x10000);
   SSoundData sd = SoundData;
   SCPUState* cpu = (SCPUState*) ss_buf;
   if (foreign) {
      for (int i = 0; i < 8; i++)
         if (sd.channels[i].echo_buf_ptr) sd.channels[i].echo_buf_ptr = (int32_t*) 0x1357;
      cpu->PC += 0x2468000; cpu->PCBase += 0x2468000; cpu->PCAtOpcodeStart += 0x2468000;
      cpu->WaitAddress = (uint8_t*) 0x2468;
   }
   ss_put(&sd, sizeof(sd));
   size_t total = ss_len;

   /* the local SPC700 RAM is somewhere else from now on, too */
   uint8_t* moved = malloc(0x10000);
   memcpy(moved, IAPU.RAM, 0x10000);
   IAPU.RAM = moved;

   S9xReset();
   ss_len = 0;
   ss_get(&CPU, sizeof(CPU)); ss_get(&ICPU, sizeof(ICPU)); ss_get(&PPU, sizeof(PPU)); ss_get(&DMA, sizeof(DMA));
   ss_get(Memory.VRAM, VRAM_SIZE); ss_get(Memory.RAM, RAM_SIZE);
   S9xLowRAMSyncFromRAM();
   ss_get(Memory.SRAM, SRAM_SIZE); ss_get(Memory.FillRAM, FILLRAM_SIZE); ss_get(&APU, sizeof(APU));
   uint8_t* apu_ram = IAPU.RAM;
   ss_get(&IAPU, sizeof(IAPU));
#ifndef OLD_LOAD
   S9xRelocateAPUPointers(apu_ram);
#endif
   ss_get(IAPU.RAM, 0x10000); ss_get(&SoundData, sizeof(SoundData));
   S9xLoadState();
   printf("savestate: %zu bytes saved and loaded%s, IAPU.RAM %s\n", total, foreign ? " (foreign pointers)" : "",
          IAPU.RAM == apu_ram ? "ok" : "WRONG");
}

int main(int argc, char** argv)
{
   if (argc < 4) { fprintf(stderr, "usage: rom frames out\n"); return 2; }
   int frames = atoi(argv[2]);
   FILE* out = fopen(argv[3], "wb");

   Settings.CyclesPercentage = 100;
   Settings.H_Max = SNES_CYCLES_PER_SCANLINE;
   Settings.FrameTimePAL = 20000;
   Settings.FrameTimeNTSC = 16667;
   Settings.ControllerOption = SNES_JOYPAD;
   Settings.HBlankStart = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
   Settings.SoundPlaybackRate = 16000;
   Settings.DisableSoundEcho = false;
   Settings.InterpolatedSound = true;
   Memory.ROM = NULL;
   if (!S9xInitMemory()) return 1;

#ifdef NEW
   size_t fbsz = SNES_VIS_WIDTH * SNES_FB_HEIGHT * 2, zsz = SNES_VIS_WIDTH * SNES_HEIGHT_EXTENDED;
   uint8_t* fb = guarded(fbsz);
   uint8_t* zb = guarded(zsz);
   uint8_t* szb = guarded(zsz);
   S9xFrameBuffer = fb; S9xSubFrameBuffer = NULL; S9xZBufferMem = zb; S9xSubZBufferMem = szb;
   GFX.Pitch = SNES_VIS_WIDTH * 2;
   GFX.ZPitch = SNES_VIS_WIDTH;
   GFX.Screen = GFX.SubScreen = fb; GFX.ZBuffer = zb; GFX.SubZBuffer = szb;
#else
   size_t fbsz = 256 * 240 * 2, zsz = 256 * 240;
   uint8_t* fb = guarded(fbsz);
   uint8_t* zb = guarded(zsz);
   uint8_t* szb = guarded(zsz);
   GFX.Pitch = 256 * 2;
   GFX.ZPitch = 256;
   GFX.Screen = GFX.SubScreen = fb; GFX.ZBuffer = zb; GFX.SubZBuffer = szb;
#endif
   if (!S9xInitAPU()) return 1;
   if (!S9xInitSound(0, 0)) return 1;
   if (!S9xInitGFX()) return 1;

   FILE* f = fopen(argv[1], "rb");
   if (!f) return 1;
   Memory.ROM = Memory.PSRAM;
   Memory.ROM_Size = fread(Memory.ROM, 1, MAX_ROM_SIZE, f);
   fclose(f);
   S9xReset();
   if (!LoadROM(NULL)) { printf("LoadROM failed\n"); return 1; }
   S9xSetPlaybackRate(Settings.SoundPlaybackRate);
   if (getenv("LOADSTATE") && !load_state_file(getenv("LOADSTATE"))) { printf("LOADSTATE failed\n"); return 1; }

#if RENDER_ON_CORE1
#ifdef RENDER_SPLIT_TEST
   extern int render_test_share, render_test_serial;
   if (getenv("SHARE")) { render_test_share = atoi(getenv("SHARE")); render_test_serial = 1; core1_run = 0; }
#endif
   pthread_t th;
   pthread_create(&th, NULL, core1_thread, NULL);
#endif
   static int16_t snd[4096];
   int violations = 0, modes = 0;
   uint64_t snd_hash = 0;
   for (frame_no = 0; frame_no < frames; frame_no++)
   {
      IPPU.RenderThisFrame = true;
      memset(fb, 0x55, fbsz);  /* catch pixels that are never written */
#ifdef NEW
      {
         static uint8_t* subbuf = NULL;   /* SUBBUF=1: separate sub screen buffer (the PSRAM option) */
         if (getenv("SUBBUF") && !subbuf)
            subbuf = guarded(fbsz);
         if (getenv("SUBMODE"))   /* SUBSCREEN_* in gfx.h */
            S9xSubScreenMode = atoi(getenv("SUBMODE"));
         S9xSetFrameBuffers(fb, subbuf);
         if (subbuf) violations += check_guard(subbuf, fbsz, "subscreen");
      }
#endif
#ifdef CALLGRIND
      if (getenv("STATS_FROM") && frame_no == atoi(getenv("STATS_FROM")))
         CALLGRIND_TOGGLE_COLLECT;
#endif
#ifdef FLUSH_STATS
      if (getenv("STATS_FROM") && frame_no == atoi(getenv("STATS_FROM")))
      {   /* count only from this frame on */
         memset(S9xFlushCount, 0, sizeof(S9xFlushCount));
         memset(S9xFlushCG, 0, sizeof(S9xFlushCG));
         memset(S9xFlushLines, 0, sizeof(S9xFlushLines));
         stats_frames = frames - frame_no;
#ifdef M7_CACHESIM
         m7_cnt_on = 1; m7_oob = 0; memset(m7_rep, 0, sizeof(m7_rep));
#endif
      }
#endif
      S9xMainLoop();
      S9xMixSamples(snd, 640);
      for (int i = 0; i < 640; i++) snd_hash = snd_hash * 31 + (uint16_t) snd[i];
      if (getenv("SAVESTATE_AT") && frame_no == atoi(getenv("SAVESTATE_AT")))
         savestate_roundtrip(getenv("FOREIGN") != NULL);
      modes |= 1 << PPU.BGMode;
      int h = IPPU.RenderedScreenHeight;
      uint16_t row[240];
      fwrite(&h, 4, 1, out);
      int bgmode = PPU.BGMode; fwrite(&bgmode, 4, 1, out);
      for (int y = 0; y < h; y++)
      {
#ifdef NEW
         int top = (h < SNES_FB_HEIGHT - 1) ? (SNES_FB_HEIGHT - h) / 2 : 0;
         memcpy(row, fb + ((top + y) * 240) * 2, 480);
#else
         memcpy(row, fb + (y * 256 + 8) * 2, 480);
#endif
         fwrite(row, 2, 240, out);
      }
#ifdef NEW
      /* full 240x240 frame incl. borders for inspection */
      fwrite(fb, 1, fbsz, out);
#endif
      violations += check_guard(fb, fbsz, "fb") + check_guard(zb, zsz, "zbuf") + check_guard(szb, zsz, "subzbuf");
   }
#if RENDER_ON_CORE1
   core1_run = 0;
   pthread_join(th, NULL);
   printf("split: batches %u single %u taken_back %u share %u/256 min_us %u\n", S9xRenderSplitStats.batches,
          S9xRenderSplitStats.single, S9xRenderSplitStats.taken_back, S9xRenderSplitStats.share, S9xRenderSplitStats.min_us);
#endif
   fclose(out);
#ifdef FLUSH_STATS
   {
      uint32_t total = 0;
      if (!stats_frames) stats_frames = frames;
#ifdef M7_CACHESIM
      printf("mode 7: %.0f pixels per frame, %.0f VRAM cache misses per frame (%.1f%% of the reads)\n",
             (double) m7_px / stats_frames, (double) m7_miss / stats_frames, 100.0 * m7_miss / (2.0 * m7_px + 1));
      printf("mode 7: %.0f pixels per frame outside the map; span pixels per frame by repeat mode 0/1/2/3: %.0f %.0f %.0f %.0f\n",
             (double) m7_oob / stats_frames, (double) m7_rep[0] / stats_frames, (double) m7_rep[1] / stats_frames,
             (double) m7_rep[2] / stats_frames, (double) m7_rep[3] / stats_frames);
      for (int i = 0; i < 16 && m7_vn[i]; i++) printf("  %s: %.1f calls per frame\n", m7_vn[i], (double) m7_vc[i] / stats_frames);
#endif
      for (int i = 0; i <= 0x100; i++) total += S9xFlushCount[i];
      printf("render batches started by register writes: %u (%.1f per frame)\n", total, (double) total / stats_frames);
      for (int i = 0; i < 0x100; i++)
         if (S9xFlushCount[i])
            printf("  $21%02x: %8u  %5.1f per frame\n", i, S9xFlushCount[i], (double) S9xFlushCount[i] / stats_frames);
      if (S9xFlushCount[0x100])
         printf("  end of frame: %8u  %5.1f per frame\n", S9xFlushCount[0x100], (double) S9xFlushCount[0x100] / stats_frames);
      {
         const char* names[5] = { "1-3", "4-7", "8-15", "16-63", "64+" };
         uint32_t all = 0;
         for (int i = 0; i < 5; i++) all += S9xFlushLines[i];
         printf("  lines drawn in batches of (lines): ");
         for (int i = 0; i < 5; i++) printf("%s: %.0f%%  ", names[i], all ? 100.0 * S9xFlushLines[i] / all : 0.0);
         printf("\n");
      }
      for (int i = 0; i < 0x100; i++)
         if (S9xFlushCG[i] * 10 >= (uint32_t) stats_frames)
            printf("  palette colour %3d: %5.1f per frame\n", i, (double) S9xFlushCG[i] / stats_frames);
   }
#endif
   printf("frames %d modes 0x%x violations %d sound %016llx\n", frames, modes, violations, (unsigned long long) snd_hash);
   return violations ? 3 : 0;
}
