/*
 * Statistical (PC sampling) profiler for the RP2350.
 *
 * Each core's private SysTick timer fires at PROF_SAMPLE_HZ. The handler
 * reads the interrupted program counter from the exception stack frame and
 * increments a histogram bucket (in PSRAM, so no internal RAM is used).
 * The histogram is dumped over stdio (USB CDC) as text and turned into a
 * per-function report on the host by tools/prof_report.py.
 *
 * Only compiled in when the CMake option SNES_PROFILE is ON; otherwise all
 * calls below are empty inline functions.
 */
#ifndef SNES_PROF_H
#define SNES_PROF_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if SNES_PROFILE

/* Allocate histograms and start sampling on the calling core. Call once on core 0. */
bool prof_init(void);
/* Start sampling on the calling core (call once on core 1, after prof_init()). */
void prof_start_this_core(void);
/* Pause/resume sampling on both cores (e.g. while the menu is open). */
void prof_pause(void);
void prof_resume(void);
/* Mark the calling core as idle (busy-waiting); samples are then counted as idle. */
void prof_set_idle(bool idle);
/* Count an emulated frame. */
void prof_frame(bool rendered);
/* Print the histogram to stdout and reset it. */
void prof_dump(void);

#else

static inline bool prof_init(void) { return true; }
static inline void prof_start_this_core(void) {}
static inline void prof_pause(void) {}
static inline void prof_resume(void) {}
static inline void prof_set_idle(bool idle) { (void) idle; }
static inline void prof_frame(bool rendered) { (void) rendered; }
static inline void prof_dump(void) {}

#endif

#ifdef __cplusplus
}
#endif

#endif
