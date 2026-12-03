/*
 * Crash / hang reporter for the Pico Held 2.
 *
 * The Pico Held 2 holds its own power on through a GPIO (PIN_PWR_EN). Any reset -
 * a watchdog timeout or a lockup - releases it and the machine just switches off.
 * This module catches the situations that would end like that and reports them
 * instead, keeping the power on:
 *
 *  - HardFault on either core (registers + fault status)
 *  - a hang: a timer interrupt notices that the watchdog is about to expire and
 *    records where core 0 is stuck
 *  - core 1 stops responding (reported by S9xAPUSync)
 *  - explicit panics (emu_panic)
 *
 * The report is printed over USB serial every 2 s (if a host is connected) and
 * drawn on the LCD. After CRASH_SHUTDOWN_MS the machine is switched off to save
 * the battery. With a debug probe, the record is in the global `crash_info`.
 */
#ifndef CRASH_H
#define CRASH_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t magic;         /* CRASH_MAGIC when valid */
    uint32_t core;
    const char* reason;
    char     msg[96];
    uint32_t r0, r1, r2, r3, r12, lr, pc, xpsr;
    uint32_t sp, exc_return;
    uint32_t cfsr, hfsr, mmfar, bfar;
    uint32_t uptime_ms;
} crash_info_t;

#define CRASH_MAGIC 0xC0DEDEAD

extern volatile crash_info_t crash_info;

/* Hooks provided by the application (all optional). */
typedef struct {
    /* draw the report on the screen; must not block */
    void (*draw)(const char* text);
    /* append application state (e.g. emulated CPU registers) to the report */
    int  (*context)(char* buf, int len);
    /* switch the machine off */
    void (*shutdown)(void);
    /* true while the user asks to switch off (e.g. a button combination); the report
     * loop polls it every 20 ms and calls shutdown when it stays true for 100 ms */
    bool (*shutdown_requested)(void);
} crash_hooks_t;

/* Call once on core 0 (after stdio_init_all and the watchdog setup). */
void crash_init(const crash_hooks_t* hooks);

/* Report a fatal error from thread mode and never return. */
void crash_panic(const char* msg) __attribute__((noreturn));

/* True if the other core has crashed (e.g. core 1 hit a HardFault). */
bool crash_pending(void);

/* Enter the report loop for a crash that was already recorded. */
void crash_report_loop(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif
