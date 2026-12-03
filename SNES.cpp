/*
 * Snes9x on the Pico Held 2 RP2350
 *
 * Copyright (C) 2025-26 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include <picoengine.h>
#include <fonts/fontfiles/picoheld_pixel_14_numbers.h>
#include <fonts/fontfiles/picoheld_pixel_5x7_rosa.h>

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "pico/mutex.h"
#include "pico/multicore.h"
#include "pico/flash.h"
#include "hardware/vreg.h"

#include "pico/stdlib.h"  // overclock
#include "hardware/clocks.h"

extern "C" {
#include "sparkfun_pico/sfe_pico.h"
}

#include "hwcfg.h"
#include "controls.h"

#include "emumgr.h"
#include "emumgr_hal.h"
#include "profiler/snes_prof.h"
#include "debug/crash.h"

extern "C" {
#include "snes9x/snes9x.h"
#include "snes9x/soundux.h"
#include "snes9x/memmap.h"
#include "snes9x/apu.h"
#include "snes9x/display.h"
#include "snes9x/cpuexec.h"
#include "snes9x/srtc.h"
#include "snes9x/save.h"
#include "snes9x/gfx.h"
#include "snes9x/apu_core1.h"
#include "snes9x/render_core1.h"
}

#define AUDIO_ENABLE

// display
// 240 pixels wide (only SNES columns 8..247 are visible on the LCD), up to 239 lines
uint8_t ZBuffer[SNES_VIS_WIDTH * SNES_HEIGHT_EXTENDED * 1] __attribute__((aligned(16)));  // aligned: see ph2_chain_workarea
uint8_t SubZBuffer[SNES_VIS_WIDTH * SNES_HEIGHT_EXTENDED * 1];

LCD_DPI lcd = LCD_DPI();

gbuffer_t fb_back;
uint8_t* subscreen;

// snes stuff
bool overclock_cycles = false;
int one_c = 4, slow_one_c = 5, two_c = 6;
extern SGFX GFX;  // snes9x API

volatile int target_fps;
mutex_t audio_generate;

#define TARGET_FPS (50)

// sound
#define AUDIO_BUF_MARGIN 108 / 100
#define NUM_AUDIO_BUF (3)
#define AUDIO_SAMPLE_RATE (16000)  // 32000 is (of course) slower and needs more RAM
#define AUDIO_LOW_PASS_RANGE ((60 * 65536) / 100)
#ifdef AUDIO_ENABLE
// Not in SCRATCH_Y any more: 2070 bytes + the 2 kB main stack do not fit into the 4 kB bank
// (SDK 2.1.1 silently let the stack overlap the buffer, SDK 2.2.0 refuses to link).
int16_t audio_buf[NUM_AUDIO_BUF][AUDIO_SAMPLE_RATE * AUDIO_BUF_MARGIN / TARGET_FPS]  __attribute__((aligned(4))); // 2 kb
#endif

// misc
extern emulator_state_t emulator_state;

// --- MAIN
static void update_keymap(int id)
{
}

uint32_t timer_str_ld = 0;
int str_ld_debounce = 0;

static bool reset_handler(bool hard)
{
    S9xReset();
    return true;
}

bool S9xInitDisplay(void)
{
    em_get_backbuffer(&fb_back);

    // The frame buffer is 240 x 240 (see SNES_VIS_* in gfx.h); the core points
    // GFX.Screen etc. into it, 8 pixels left of each row
    GFX.Pitch = SNES_VIS_WIDTH * 2;
    GFX.ZPitch = SNES_VIS_WIDTH;

    subscreen = (uint8_t*) sfe_mem_malloc(SNES_VIS_WIDTH * SNES_FB_HEIGHT * 2);
    S9xZBufferMem = ZBuffer;
    S9xSubZBufferMem = SubZBuffer;
    S9xSetFrameBuffers((uint8_t*) fb_back.data, NULL);

    return GFX.Screen && subscreen && GFX.ZBuffer && GFX.SubZBuffer;
}

void S9xDeinitDisplay(void)
{
}

uint32_t S9xReadJoypad(int32_t port)
{
  if (port != 0)
    return 0;

  uint32_t joypad = 0;

  if (ctrl_is_pressed(BUTTON_LEFT)) joypad |= SNES_LEFT_MASK;
  if (ctrl_is_pressed(BUTTON_RIGHT)) joypad |= SNES_RIGHT_MASK;
  if (ctrl_is_pressed(BUTTON_UP)) joypad |= SNES_UP_MASK;
  if (ctrl_is_pressed(BUTTON_DOWN)) joypad |= SNES_DOWN_MASK;
  
  if (ctrl_is_pressed(BUTTON_ST)) joypad |= SNES_START_MASK;
  if (ctrl_is_pressed(BUTTON_SEL)) joypad |= SNES_SELECT_MASK;
  
  if (ctrl_is_pressed(BUTTON_A)) joypad |= SNES_A_MASK;
  if (ctrl_is_pressed(BUTTON_B)) joypad |= SNES_B_MASK;
  if (ctrl_is_pressed(BUTTON_X)) joypad |= SNES_X_MASK;
  if (ctrl_is_pressed(BUTTON_Y)) joypad |= SNES_Y_MASK;

  if (ctrl_is_pressed(BUTTON_R)) joypad |= SNES_TR_MASK;
  if (ctrl_is_pressed(BUTTON_L)) joypad |= SNES_TL_MASK;

  return joypad;
}

bool S9xReadMousePosition(int32_t which1, int32_t *x, int32_t *y, uint32_t *buttons)
{
    return false;
}

bool S9xReadSuperScopePosition(int32_t *x, int32_t *y, uint32_t *buttons)
{
    return false;
}

bool JustifierOffscreen(void)
{
    return true;
}

void JustifierButtons(uint32_t *justifiers)
{
    (void)justifiers;
}

void emu_panic(char* str)
{
  // reports over USB and on the screen, keeps the power on for a while (debug/crash.c)
  crash_panic(str);
}

/* ---- crash reporter hooks (debug/crash.h) ---- */

// Draw the crash report into the buffer that is currently scanned out. Must not block,
// so no get_backbuffer() / page flip.
static void crash_draw(const char* text)
{
  gbuffer_t fb;
  if (lcd.get_fb(&fb) != LCD_SUCCESS || !fb.data)
    return;

  draw_rect_fill(0, 0, fb.width - 1, fb.height - 1, rgb_col_888_565(120, 0, 0), fb);

  const int cols = 38;
  char line[cols + 1];
  int y = 4;
  const char* p = text;
  while (*p && y < fb.height - 10) {
    int n = 0;
    while (p[n] && p[n] != '\n' && n < cols)
      n++;
    memcpy(line, p, n);
    line[n] = 0;
    if (n)
      font_write_string(4, y, rgb_col_888_565(255, 255, 255), line, (font_t*) picoheld_pixel_5x7_rosa, fb);
    y += 9;
    p += n;
    if (*p == '\n')
      p++;
  }
}

static int crash_context(char* buf, int len)
{
  return snprintf(buf, len, "65816 PB:PC %02x:%04x  SPC700 PC %04x  V-line %d\n",
                  (unsigned) ICPU.Registers.PB, (unsigned) (CPU.PC - CPU.PCBase) & 0xffff,
                  (unsigned) (IAPU.PC - IAPU.RAM) & 0xffff, (int) CPU.V_Counter);
}

// Work area for the boot ROM when going back to the launcher (app_support/ph2_chain.c).
// It is used after core 1, DMA and interrupts are stopped, so the z buffer is free then;
// this saves the 4 kB static default.
extern "C" uint8_t* ph2_chain_workarea(uint32_t* size)
{
  *size = 4096;
  return ZBuffer;
}

static void crash_shutdown(void)
{
  pwr_shutdown();
}

// called by S9xAPUSync when core 1 does not catch up for a long time
extern "C" void S9xAPUCore1Stalled(void)
{
  crash_panic("core 1 (SPC700 / audio) stopped responding");
}

#if APU_ON_CORE1 && !defined(AUDIO_ENABLE)
#error "APU_ON_CORE1 needs AUDIO_ENABLE (core 1 is only started for audio)"
#endif

#define MIX_CHUNK 32  // stereo sample values mixed per step, so core 1 keeps running the SPC700 (and picks up render jobs) in between

void core1task() {
  flash_safe_execute_core_init();

#ifdef AUDIO_ENABLE
  int16_t* audio_buf_9x = (int16_t*) sfe_mem_malloc(AUDIO_SAMPLE_RATE * AUDIO_BUF_MARGIN / target_fps * 2 * 2); // 16 bit, stereo
  
  int ret = snd_init();
  if (ret != SND_SUCCESS)
    emu_panic("error init sound\n");
  snd_set_freq(AUDIO_SAMPLE_RATE);  // must never overtake video
  snd_unmute();

  int cur_audio_buf = 0;

  int buffer_length = AUDIO_SAMPLE_RATE * AUDIO_BUF_MARGIN / target_fps;  // add some margin to prevent crackling

  // Core 1 never blocks: it runs the SPC700 (APU_ON_CORE1) and, interleaved with it,
  // a small state machine that mixes one audio buffer per emulated frame.
  enum { AUDIO_WAIT_FRAME, AUDIO_MIX, AUDIO_ENQUEUE } audio_state = AUDIO_WAIT_FRAME;
  int mix_pos = 0;

  prof_start_this_core();

  while (1) {
    bool busy = false;

#if APU_ON_CORE1
    if (S9xAPUCore1PollPause())
      continue;
#endif
#if RENDER_ON_CORE1
    // core 0 hands over part of each batch of lines (snes9x/render_core1.h)
    if (S9xRenderCore1Poll()) {
      prof_set_idle(false);
      continue;
    }
#endif
#if APU_ON_CORE1
    busy = S9xAPUCore1Run() > 0;
#endif

    switch (audio_state) {
      case AUDIO_WAIT_FRAME:
        // core 0 releases the mutex once per emulated frame
        if (mutex_try_enter(&audio_generate, NULL)) {
          if (emulator_state.volume) {
            if (emulator_state.muted) {
              emulator_state.muted = 0;
              snd_unmute();
            }
            mix_pos = 0;
            audio_state = AUDIO_MIX;
          } else if (!emulator_state.muted) {
            emulator_state.muted = 1;
            snd_mute();
          }
        }
        break;

      case AUDIO_MIX: {
        int n = buffer_length * 2 - mix_pos;
        if (n > MIX_CHUNK)
          n = MIX_CHUNK;
        S9xMixSamples(audio_buf_9x + mix_pos, n);
        mix_pos += n;
        busy = true;
        if (mix_pos >= buffer_length * 2) {
          for (int i = 0; i < buffer_length; i++)
            audio_buf[cur_audio_buf][i] = audio_buf_9x[i * 2] / (6 - emulator_state.volume / 2);

          cur_audio_buf++;
          cur_audio_buf %= NUM_AUDIO_BUF;
          audio_state = AUDIO_ENQUEUE;
        }
        break;
      }

      case AUDIO_ENQUEUE:
        if (snd_can_enqueue()) {
          snd_enqueue_buffer_blocking(audio_buf[cur_audio_buf], buffer_length);  // does not block here
          audio_state = AUDIO_WAIT_FRAME;
        }
        break;
    }

    prof_set_idle(!busy);
  }
#endif
}

uint32_t millis() {
  return to_ms_since_boot(get_absolute_time());
}

uint32_t micros() {
  return to_us_since_boot(get_absolute_time());
}

// ---------------------------------------------------------------------------------------------
// PSRAM read timing test: sweeps QMI RXDELAY (when the read data is sampled, in half system
// clock cycles) at the PSRAM clock below and counts read errors for each value. Enable the
// define, build, start the app and open the USB serial port: the result table is printed every
// 3 s (the machine switches off after 5 minutes). Pick the middle of the range without errors.
// The test overwrites the whole PSRAM and does not start the emulator.
//#define PSRAM_RXDELAY_TEST
#ifdef PSRAM_RXDELAY_TEST
#include "hardware/structs/qmi.h"
#include "hardware/sync.h"

#define PSRAM_TEST_FREQ_HZ   100000000   // PSRAM clock to test (becomes sys clock / integer divider)
#define PSRAM_TEST_PASSES    3           // passes per RXDELAY value, each with another pattern
#define PSRAM_TEST_DELAYS    8           // RXDELAY is 3 bits: 0..7

// one pass: write a pseudo random pattern (mixed with the address) to the whole PSRAM through
// the uncached window, so every read really goes to the chip, then read it back.
// RXDELAY only affects reads; the writes are the same for every value.
static uint32_t __no_inline_not_in_flash_func(psram_test_pass)(uint32_t rxdelay, uint32_t seed,
                                                               uint32_t words, uint32_t* flipped)
{
  uint32_t irq = save_and_disable_interrupts();
  qmi_hw->m[1].timing = (qmi_hw->m[1].timing & ~QMI_M1_TIMING_RXDELAY_BITS) |
                        (rxdelay << QMI_M1_TIMING_RXDELAY_LSB);
  restore_interrupts(irq);

  volatile uint32_t* p = (volatile uint32_t*) 0x15000000;  // XIP, uncached, chip select 1 (PSRAM)
  uint32_t x = seed, errors = 0, bits = 0;
  for (uint32_t i = 0; i < words; i++) {
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    p[i] = x ^ i;
  }
  x = seed;
  for (uint32_t i = 0; i < words; i++) {
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    uint32_t d = p[i] ^ x ^ i;
    if (d) {
      errors++;
      bits |= d;
    }
  }
  *flipped |= bits;
  return errors;
}

static void psram_rxdelay_test(void)
{
  static uint32_t errors[PSRAM_TEST_DELAYS], flipped[PSRAM_TEST_DELAYS];
  size_t size = sfe_setup_psram(PIN_PSRAM_CS, PSRAM_TEST_FREQ_HZ);
  uint32_t sys_hz = clock_get_hz(clk_sys);
  uint32_t clkdiv = (qmi_hw->m[1].timing & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;
  uint32_t original = (qmi_hw->m[1].timing & QMI_M1_TIMING_RXDELAY_BITS) >> QMI_M1_TIMING_RXDELAY_LSB;
  uint32_t words = size / 4;

  sleep_ms(3000);  // time to open the serial port (progress only, the table is repeated)
  printf("PSRAM RXDELAY test: %u kB, sys clock %lu MHz, CLKDIV %lu -> PSRAM clock %lu MHz\n",
         (unsigned) (size / 1024), (unsigned long) (sys_hz / 1000000), (unsigned long) clkdiv,
         (unsigned long) (clkdiv ? sys_hz / clkdiv / 1000000 : 0));

  for (uint32_t d = 0; d < PSRAM_TEST_DELAYS && words; d++) {
    for (uint32_t pass = 0; pass < PSRAM_TEST_PASSES; pass++)
      errors[d] += psram_test_pass(d, 0x12345678u + pass * 0x9E3779B9u, words, &flipped[d]);
    printf("  RXDELAY %lu: %lu errors\n", (unsigned long) d, (unsigned long) errors[d]);
  }

  // the longest run of values without errors; its middle has the most margin
  int best_lo = -1, best_hi = -2;
  for (int lo = 0; lo < PSRAM_TEST_DELAYS; lo++) {
    int hi = lo;
    while (hi < PSRAM_TEST_DELAYS && errors[hi] == 0 && words)
      hi++;
    if (hi - 1 - lo > best_hi - best_lo) {
      best_lo = lo;
      best_hi = hi - 1;
    }
  }

  uint32_t start = millis();
  while (millis() - start < 5 * 60 * 1000) {
    printf("\n=== PSRAM RXDELAY test, PSRAM clock %lu MHz (sys %lu MHz / CLKDIV %lu), %lu passes over %u kB ===\n",
           (unsigned long) (clkdiv ? sys_hz / clkdiv / 1000000 : 0), (unsigned long) (sys_hz / 1000000),
           (unsigned long) clkdiv, (unsigned long) PSRAM_TEST_PASSES, (unsigned) (size / 1024));
    if (!words)
      printf("no PSRAM found\n");
    for (uint32_t d = 0; d < PSRAM_TEST_DELAYS && words; d++)
      printf("RXDELAY %lu: %10lu errors, flipped bits %08lx%s%s\n", (unsigned long) d,
             (unsigned long) errors[d], (unsigned long) flipped[d],
             d == original ? "   <- value in sfe_psram.c" : "",
             d >= 2 * clkdiv ? "   (beyond one SCK period)" : "");
    if (best_lo >= 0)
      printf("no errors for RXDELAY %d..%d -> suggested: %d\n", best_lo, best_hi, (best_lo + best_hi) / 2);
    else
      printf("every value had errors: lower PSRAM_TEST_FREQ_HZ\n");
    sleep_ms(3000);
  }
  pwr_shutdown();
  while (1)
    tight_loop_contents();
}
#endif  // PSRAM_RXDELAY_TEST

void setup(void) {
  int ret;

  #if 1
  vreg_set_voltage(VREG_VOLTAGE_1_20);
  sleep_ms(10);
  uint32_t sys_clock_khz = 300000;
  set_sys_clock_khz(sys_clock_khz, true);
  #endif
 
  stdio_init_all();

  // crash / hang reporter (USB + screen, keeps the power latched)
  static const crash_hooks_t crash_hooks = { crash_draw, crash_context, crash_shutdown };
  crash_init(&crash_hooks);

#ifdef PSRAM_RXDELAY_TEST
  psram_rxdelay_test();  // does not return
#endif

  // PSRAM
  if (!sfe_pico_alloc_init(PIN_PSRAM_CS, 70000000))  //70  // Pimoroni can do 90 - why?
    emu_panic("sfe error\n");
  printf("Trying to get some PSRAM\n");
  uint16_t* test = (uint16_t*) sfe_mem_malloc(1024);
  if (!test)
    emu_panic("PSRAM ERROR\n");
  sfe_mem_free(test);


  pe_config_t pe_cfg = {
    .lcd_num_fb = 2,
    .lcd_refresh_mode = LCD_FRR_REFRESH,
    .lcd_scale = 3,
  };

  if (pe_init(pe_cfg) != PE_SUCCESS)
    emu_panic("picoengine error\n");

  sleep_ms(5);  // 750 us required. TODO: investigate why

  // power up SD card
  pwr_sd_sply(1); 

  ret = lcd.init(pe_cfg.lcd_num_fb, pe_cfg.lcd_refresh_mode, pe_cfg.lcd_scale);
  if (ret != LCD_SUCCESS)
    emu_panic("lcd error\n");

  emulator_state.volume = 2;
  emulator_state.brightness = 20;

  lcd_backlight_init();
  lcd_backlight_set(0);

}

int main(void)
{
  setup();

  Settings.CyclesPercentage = 100;
  Settings.H_Max = SNES_CYCLES_PER_SCANLINE;
  Settings.FrameTimePAL = 20000;
  Settings.FrameTimeNTSC = 16667;
  Settings.ControllerOption = SNES_JOYPAD;
  Settings.HBlankStart = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
  Settings.SoundPlaybackRate = AUDIO_SAMPLE_RATE;
  Settings.DisableSoundEcho = false;
  Settings.InterpolatedSound = true;
  Memory.ROM = NULL;

  if (!S9xInitMemory())
      emu_panic("Memory init failed!\n");

  if (!S9xInitDisplay())
      emu_panic("Display init failed!\n");

  if (!S9xInitAPU())
      emu_panic("APU init failed!\n");

  if (!S9xInitSound(0, 0))
      emu_panic("Sound init failed!\n");

  if (!S9xInitGFX())
      emu_panic("Graphics init failed!\n");

  em_request_pageflip();
  emumgr_menu(fb_back);

  target_fps = TARGET_FPS;//Memory.ROMFramesPerSecond;
  int frame_time = 1000000 / target_fps;

  S9xSetPlaybackRate(Settings.SoundPlaybackRate);

  // speed control
  uint32_t startTime;

  int32_t framedrop_balance = 0;
  int frame_no = 0;
  int dropped_frames = 0;
  int manual_framedrop = 0;  // between two drawn frames there be skipped manual_framedrop frames
  int manual_framedrop_cnt = 0;
  int dfps = 0;
  unsigned long fps_timer = millis();

  // battery
  uint32_t bat_volt = 0;
  uint32_t bat_volt_cnt = 0;

  // profiler (only active when built with -DSNES_PROFILE=ON)
  // SELECT + L + R dumps the profile over USB serial and starts a new one
  bool prof_combo_held = false;
  if (!prof_init())
    printf("profiler init failed\n");

#ifdef AUDIO_ENABLE
  mutex_init(&audio_generate);
  mutex_try_enter(&audio_generate, NULL);
  multicore_reset_core1();
  multicore_launch_core1(core1task);
#endif
#if APU_ON_CORE1
  S9xAPUCore1Resume();
#endif

    while (1) {
      ctrl_button_state_update();

#if SNES_PROFILE
      bool prof_combo = ctrl_is_pressed(BUTTON_SEL) && ctrl_is_pressed(BUTTON_L) && ctrl_is_pressed(BUTTON_R);
      if (prof_combo && !prof_combo_held)
        prof_dump();
      prof_combo_held = prof_combo;
#endif

      if (ctrl_is_pressed(BUTTON_SW)) {
        prof_pause();
#if APU_ON_CORE1
        S9xAPUCore1Pause();   // the menu loads/saves states and resets the emulator
#endif
        emumgr_menu(fb_back);
#if APU_ON_CORE1
        S9xAPUCore1Resume();
#endif
        prof_resume();
        IPPU.RenderThisFrame == false;
        framedrop_balance = 0;
        fps_timer = millis();
        startTime = micros();
      }      

      if (emulator_state.manual_framedrop) {
        if (!manual_framedrop) {
          manual_framedrop = 1;
          manual_framedrop_cnt = 0;
        }
      } else {
        manual_framedrop = 0;
      }

      startTime = micros();

      if (IPPU.RenderThisFrame == false)
        dropped_frames++;

      if (IPPU.RenderThisFrame) {
        em_get_backbuffer(&fb_back);
        S9xSubScreenMode = emulator_state.subscreen_mode;  // see SUBSCREEN_* in snes9x/gfx.h
        S9xSetFrameBuffers((uint8_t*) fb_back.data, (uint8_t*) subscreen);
      }

      prof_frame(IPPU.RenderThisFrame);
      S9xMainLoop();

#ifdef AUDIO_ENABLE
      mutex_exit(&audio_generate);
#endif

      /* ---------- LCD ------------*/
    if (IPPU.RenderThisFrame) {

      if (emulator_state.show_fps) {
        char debug_print[20];
          //pwr_sd_sply(1);
          //itoa(pwr_sd_det() == true ? 1 : 0, debug_print, 10);
        itoa(target_fps - dfps, debug_print, 10);
        font_write_string(6, 6, 0x0, debug_print, (font_t*) picoheld_pixel_14_numbers, fb_back);  // x - 8: 240 pixel wide frame buffer
        int r = (511 * dfps) / target_fps;
        int g = 511 - r;
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        font_write_string(5, 5, rgb_col_888_565(r, g, 0), debug_print, (font_t*) picoheld_pixel_14_numbers, fb_back);
      }
      draw_battery(211, 5, pwr_get_bat_level(4), fb_back);  // x - 8: 240 pixel wide frame buffer
    }

    if (IPPU.RenderThisFrame == true)
      em_request_pageflip();

    em_lcd_refresh();  // for FRR this does nothing

    /* ---------- LCD END------------*/
    IPPU.RenderThisFrame = true;
      
    if (manual_framedrop) {
      if (manual_framedrop_cnt == manual_framedrop) {
        manual_framedrop_cnt = 0;
      } else {
        manual_framedrop_cnt++;
        IPPU.RenderThisFrame = false;
      }
    }

    framedrop_balance += (micros() - startTime) - frame_time;

    // Are we too slow?
    if (framedrop_balance > frame_time / 2) // fcipaq: TODO: what's the best amount here?
      IPPU.RenderThisFrame = false;
  
    // Are we too fast?
    if (framedrop_balance < (-frame_time / 2)) {   // Allow some jitter
      int32_t fpsLimiter = micros();
      prof_set_idle(true);
      while (micros() - fpsLimiter < (-framedrop_balance))
        tight_loop_contents();
      prof_set_idle(false);
      framedrop_balance = 0;
    }

    bat_volt = pwr_get_bat_vol();

    frame_no++;
    if (millis() - fps_timer > 1000) {
      dfps = dropped_frames;
      dropped_frames = 0;
      frame_no = 0;
      fps_timer = millis();
    }

  }
}
