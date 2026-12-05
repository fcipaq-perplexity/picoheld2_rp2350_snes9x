/*
 * Crash / hang reporter. See crash.h.
 */
#include "crash.h"

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/platform.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "hardware/watchdog.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/watchdog.h"
#include "hardware/structs/psm.h"

#define HANG_CHECK_INTERVAL_US  100000   /* timer interrupt period */
#define HANG_MARGIN_MS          300      /* report when the watchdog has less than this left */
#define CRASH_REPORT_PERIOD_MS  2000
#define CRASH_SHUTDOWN_MS       120000
#define SHUTDOWN_POLL_MS        20       /* shutdown_requested() polling */
#define SHUTDOWN_HOLD_POLLS     5        /* ... must stay true this many polls (100 ms) */

/* watchdog scratch registers 0..3 (4..7 belong to the SDK / boot ROM; the launcher
 * uses 0..1 only with its own magic, after a failed app start) */
#define CRUMB_MAGIC             0x57440000u   /* 'WD' + phase */
#define CRUMB_MAGIC_MASK        0xffff0000u
/* the watchdog must not reset these: RESETS (would put IO_BANK0/PADS_BANK0 back into
 * reset) and SIO (GPIO output value) - both hold the power latch */
#define WDSEL_KEEP_POWER        (PSM_WDSEL_RESETS_BITS | PSM_WDSEL_SIO_BITS)

volatile crash_info_t crash_info;

static crash_hooks_t hooks;
static int hang_alarm = -1;
static uint32_t last_remaining_ms = 0xffffffff;
static volatile bool core1_parked;

/* breadcrumbs of the previous run, captured by crash_init */
static uint32_t prev_crumb[4];
static uint32_t prev_reason;

/* fresh stack for the report loop: the crashed context's stack may be broken */
uint32_t crash_stack[512] __attribute__((aligned(8), used));

void crash_report_entry(void);

static void __not_in_flash_func(record)(uint32_t* frame, uint32_t exc_return, const char* reason)
{
    if (crash_info.magic == CRASH_MAGIC)
        return; /* keep the first one */

    crash_info.core = sio_hw->cpuid;
    crash_info.reason = reason;
    crash_info.msg[0] = 0;
    if (frame) {
        crash_info.r0 = frame[0];
        crash_info.r1 = frame[1];
        crash_info.r2 = frame[2];
        crash_info.r3 = frame[3];
        crash_info.r12 = frame[4];
        crash_info.lr = frame[5];
        crash_info.pc = frame[6];
        crash_info.xpsr = frame[7];
        crash_info.sp = (uint32_t) frame + 32;
    }
    crash_info.exc_return = exc_return;
    crash_info.cfsr = scb_hw->cfsr;
    crash_info.hfsr = scb_hw->hfsr;
    crash_info.mmfar = scb_hw->mmfar;
    crash_info.bfar = scb_hw->bfar;
    crash_info.uptime_ms = time_us_32() / 1000;
    __dmb();
    crash_info.magic = CRASH_MAGIC;
    __dmb();
}

/* Make the exception return into crash_report_entry (core 0) or a parking loop (core 1). */
static void __not_in_flash_func(redirect)(uint32_t* frame)
{
    if (sio_hw->cpuid == 0)
        frame[6] = (uint32_t) crash_report_entry & ~1u;
    else {
        extern void crash_park_core1(void);
        frame[6] = (uint32_t) crash_park_core1 & ~1u;
    }
    frame[7] = 0x01000000;  /* xPSR: Thumb, no IT/ICI state, no exception number */
}

/* ------------------------------------------------------------------ HardFault */

void __not_in_flash_func(crash_hardfault_c)(uint32_t* frame, uint32_t exc_return)
{
    record(frame, exc_return, "HardFault");
    redirect(frame);
}

void __attribute__((naked, section(".time_critical.crash_hardfault"))) isr_hardfault(void)
{
    __asm volatile(
        "tst lr, #4      \n"
        "ite eq          \n"
        "mrseq r0, msp   \n"
        "mrsne r0, psp   \n"
        "mov r1, lr      \n"
        "ldr r2, =crash_hardfault_c \n"
        "bx r2           \n"
        ".ltorg          \n");
}

/* --------------------------------------------------------- hang detection */

void __not_in_flash_func(crash_hang_c)(uint32_t* frame, uint32_t exc_return)
{
    timer_hw->intr = 1u << hang_alarm;                       /* ack */
    timer_hw->alarm[hang_alarm] = timer_hw->timerawl + HANG_CHECK_INTERVAL_US;

    /* breadcrumbs for a reset this handler does not get to see */
    watchdog_hw->scratch[1] = time_us_32() / 1000;
    watchdog_hw->scratch[2] = frame[6];   /* pc */
    watchdog_hw->scratch[3] = frame[5];   /* lr */
    /* watchdog_enable() selects everything again; keep the power latch alive */
    if (psm_hw->wdsel & WDSEL_KEEP_POWER)
        hw_clear_bits(&psm_hw->wdsel, WDSEL_KEEP_POWER);

    if (crash_info.magic == CRASH_MAGIC && crash_info.core == 1) {
        /* core 1 crashed: core 0 reports it, wherever it currently is */
        redirect(frame);
        return;
    }

    if (watchdog_hw->ctrl & WATCHDOG_CTRL_ENABLE_BITS) {
        uint32_t remaining = watchdog_get_time_remaining_ms();
        /* only a watchdog that is really counting down (it can be left enabled but
         * stopped, e.g. across a reboot) */
        bool counting = remaining < last_remaining_ms;
        last_remaining_ms = remaining;
        if (counting && remaining < HANG_MARGIN_MS) {
            record(frame, exc_return, "hang (watchdog about to expire), pc = where core 0 is stuck");
            redirect(frame);
        }
    } else
        last_remaining_ms = 0xffffffff;
}

void __attribute__((naked, section(".time_critical.crash_hang"))) crash_hang_isr(void)
{
    __asm volatile(
        "tst lr, #4      \n"
        "ite eq          \n"
        "mrseq r0, msp   \n"
        "mrsne r0, psp   \n"
        "mov r1, lr      \n"
        "ldr r2, =crash_hang_c \n"
        "bx r2           \n"
        ".ltorg          \n");
}

/* ------------------------------------------------------------ report loop */

void __not_in_flash_func(crash_park_core1)(void)
{
    core1_parked = true;
    while (1)
        __wfe();
}

/* thread-mode entry after an exception redirected here: fresh stack, interrupts on */
void __attribute__((naked, noreturn)) crash_report_entry(void)
{
    __asm volatile(
        "ldr r0, =crash_stack + 2048 \n"
        "msr msp, r0     \n"
        "cpsie i         \n"
        "bl crash_report_loop \n"
        "b .             \n"
        ".ltorg          \n");
}

static int format_report(char* buf, int len)
{
    const volatile crash_info_t* c = &crash_info;
    int n = snprintf(buf, len,
        "\n*** CRASH on core %lu after %lu ms: %s\n"
        "%s%s"
        "pc   %08lx  lr   %08lx  sp   %08lx  xpsr %08lx\n"
        "r0   %08lx  r1   %08lx  r2   %08lx  r3   %08lx  r12 %08lx\n"
        "cfsr %08lx  hfsr %08lx  mmfar %08lx  bfar %08lx  exc_ret %08lx\n",
        (unsigned long) c->core, (unsigned long) c->uptime_ms, c->reason ? c->reason : "?",
        c->msg[0] ? (const char*) c->msg : "", c->msg[0] ? "\n" : "",
        (unsigned long) c->pc, (unsigned long) c->lr, (unsigned long) c->sp, (unsigned long) c->xpsr,
        (unsigned long) c->r0, (unsigned long) c->r1, (unsigned long) c->r2, (unsigned long) c->r3,
        (unsigned long) c->r12,
        (unsigned long) c->cfsr, (unsigned long) c->hfsr, (unsigned long) c->mmfar, (unsigned long) c->bfar,
        (unsigned long) c->exc_return);
    if (n < 0 || n >= len)
        return len - 1;
    if (hooks.context)
        n += hooks.context(buf + n, len - n);
    if (n < len - 64)
        n += snprintf(buf + n, len - n,
                      "Look up pc/lr with: arm-none-eabi-addr2line -f -e SNES.elf <addr>\n");
    return n;
}

void crash_report_loop(void)
{
    static char text[1024];
    uint32_t start, last = 0, last_poll = 0, held = 0;
    bool first = true;

    /* keep the power on: no more watchdog resets */
    hw_clear_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_ENABLE_BITS);
    if (hang_alarm >= 0)
        hw_clear_bits(&timer_hw->inte, 1u << hang_alarm);

    if (crash_info.magic != CRASH_MAGIC)
        record(NULL, 0, "unknown");

    format_report(text, sizeof(text));
    start = to_ms_since_boot(get_absolute_time());

    while (1) {
        uint32_t now = to_ms_since_boot(get_absolute_time());
        if (first || now - last >= CRASH_REPORT_PERIOD_MS) {
            last = now;
            printf("%s", text);
            stdio_flush();
            if (hooks.draw)
                hooks.draw(text);
            first = false;
        }
        if (now - start > CRASH_SHUTDOWN_MS && hooks.shutdown)
            hooks.shutdown();
        if (hooks.shutdown && hooks.shutdown_requested && now - last_poll >= SHUTDOWN_POLL_MS) {
            last_poll = now;
            held = hooks.shutdown_requested() ? held + 1 : 0;
            if (held >= SHUTDOWN_HOLD_POLLS)
                hooks.shutdown();
        }
        tight_loop_contents();
    }
}

void crash_panic(const char* msg)
{
    if (crash_info.magic != CRASH_MAGIC) {
        record(NULL, 0, "panic");
        crash_info.pc = (uint32_t) __builtin_return_address(0);
    }
    strncpy((char*) crash_info.msg, msg, sizeof(crash_info.msg) - 1);
    if (sio_hw->cpuid != 0)
        crash_park_core1();   /* core 0 notices crash_pending() and reports */
    crash_report_loop();
}

bool crash_pending(void)
{
    return crash_info.magic == CRASH_MAGIC;
}

void crash_breadcrumb(uint32_t phase)
{
    watchdog_hw->scratch[0] = CRUMB_MAGIC | (phase & 0xff);
}

void crash_breadcrumb_clear(void)
{
    watchdog_hw->scratch[0] = 0;
}

int crash_previous_reset(char* buf, int len)
{
    static const char* const phases[] = { "?", "start-up", "menu", "emulation" };
    if ((prev_crumb[0] & CRUMB_MAGIC_MASK) != CRUMB_MAGIC)
        return 0;
    uint32_t ph = prev_crumb[0] & 0xff;
    prev_crumb[0] = 0;   /* report once */

    const char* cause;
    if (prev_reason & WATCHDOG_REASON_TIMER_BITS)
        cause = "WATCHDOG RESET";
    else if (prev_reason & WATCHDOG_REASON_FORCE_BITS)
        cause = "FORCED WATCHDOG RESET";
    else
        cause = "RESET (not the watchdog)";
    int n = snprintf(buf, len,
        "*** THE LAST SESSION ENDED IN A\n"
        "*** %s\n"
        "after %lu ms, during %s\n"
        "core 0 last seen (every 100 ms) at\n"
        "pc %08lx  lr %08lx\n"
        "\n"
        "The crash handler could not run:\n"
        "core 0 had interrupts off, locked up\n"
        "or stalled on the flash/PSRAM bus.\n",
        cause, (unsigned long) prev_crumb[1], ph < 4 ? phases[ph] : "?",
        (unsigned long) prev_crumb[2], (unsigned long) prev_crumb[3]);
    if (n < 0 || n >= len)
        return len - 1;
    return n;
}

void crash_init(const crash_hooks_t* h)
{
    if (h)
        hooks = *h;

    /* breadcrumbs of the previous run: still there means it neither switched off nor
     * left to the launcher, i.e. it ended in a reset */
    for (int i = 0; i < 4; i++)
        prev_crumb[i] = watchdog_hw->scratch[i];
    prev_reason = watchdog_hw->reason;
    crash_breadcrumb(CRASH_PHASE_STARTUP);
    hw_clear_bits(&psm_hw->wdsel, WDSEL_KEEP_POWER);

    /* A watchdog left enabled from before the last reboot (e.g. the reboot after
     * flashing) must not count as ours; the application enables its own later. */
    hw_clear_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_ENABLE_BITS);

    hang_alarm = hardware_alarm_claim_unused(false);
    if (hang_alarm < 0) {
        printf("crash: no free timer alarm, hang detection disabled\n");
        return;
    }
    uint irq = hardware_alarm_get_irq_num(hang_alarm);
    irq_set_exclusive_handler(irq, crash_hang_isr);
    irq_set_priority(irq, 0x00);  /* above everything else (the LCD DMA IRQ runs at 0x40) */
    timer_hw->alarm[hang_alarm] = timer_hw->timerawl + HANG_CHECK_INTERVAL_US;
    hw_set_bits(&timer_hw->inte, 1u << hang_alarm);
    irq_set_enabled(irq, true);
}
