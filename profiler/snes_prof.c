/*
 * Statistical (PC sampling) profiler for the RP2350. See snes_prof.h.
 */
#include "snes_prof.h"

#if SNES_PROFILE

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/platform.h"
#include "hardware/sync.h"
#include "hardware/clocks.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/xip.h"
#include "hardware/structs/sio.h"
#include "hardware/watchdog.h"

#include "sparkfun_pico/sfe_pico.h"
#include "snes9x/render_core1.h"

#ifndef PROF_SAMPLE_HZ
#define PROF_SAMPLE_HZ 10007   /* prime, so it does not alias with the 50 Hz frame loop */
#endif

#ifndef PROF_BUCKET_SHIFT
#define PROF_BUCKET_SHIFT 3    /* 8 byte buckets (2-4 instructions): ~200 kB PSRAM per core */
#endif

#define PROF_NUM_CORES 2

/* linker symbols (SDK memmap_default.ld) */
extern char __flash_binary_start;
extern char __etext;          /* end of .text/.rodata in flash (load address of .data) */
extern char __data_start__;   /* .data, holds the __not_in_flash code */
extern char __data_end__;
extern char __scratch_x_start__;
extern char __scratch_y_end__;

typedef struct {
    uint32_t base;
    uint32_t size;
    uint32_t first_bucket;
} prof_region_t;

enum { REG_FLASH, REG_RAM, REG_SCRATCH, REG_COUNT };

static prof_region_t regions[REG_COUNT];
static uint32_t num_buckets;
static uint32_t* hist[PROF_NUM_CORES];         /* in PSRAM */

static volatile bool enabled;
static volatile bool idle[PROF_NUM_CORES];
static volatile uint32_t samples[PROF_NUM_CORES];
static volatile uint32_t idle_samples[PROF_NUM_CORES];
static volatile uint32_t other_samples[PROF_NUM_CORES];
static volatile uint32_t last_other_pc[PROF_NUM_CORES];

static uint32_t frames, frames_rendered;
static uint64_t t_start_us, t_accum_us;
static uint64_t xip_hit_accum, xip_acc_accum;

/* Called from the SysTick handler below with a pointer to the exception stack frame. */
void __not_in_flash_func(prof_sample)(uint32_t* frame)
{
    uint32_t core = sio_hw->cpuid;
    if (!enabled)
        return;

    samples[core]++;

    if (idle[core]) {
        idle_samples[core]++;
        return;
    }

    uint32_t pc = frame[6];
    for (int r = 0; r < REG_COUNT; r++) {
        uint32_t off = pc - regions[r].base;
        if (off < regions[r].size) {
            hist[core][regions[r].first_bucket + (off >> PROF_BUCKET_SHIFT)]++;
            return;
        }
    }
    other_samples[core]++;
    last_other_pc[core] = pc;
}

/* SysTick exception entry: pick the active stack pointer and hand the frame to prof_sample.
 * Overrides the SDK's weak isr_systick. Lives in RAM so it does not touch the XIP cache. */
void __attribute__((naked, section(".time_critical.prof_isr"))) isr_systick(void)
{
    __asm volatile(
        "tst lr, #4      \n"
        "ite eq          \n"
        "mrseq r0, msp   \n"
        "mrsne r0, psp   \n"
        "ldr r1, =prof_sample \n"
        "bx r1           \n"
        ".ltorg          \n");
}

static void xip_counters_reset(void)
{
    xip_ctrl_hw->ctr_hit = 0;   /* write-to-clear */
    xip_ctrl_hw->ctr_acc = 0;
}

bool prof_init(void)
{
    regions[REG_FLASH].base = (uint32_t) &__flash_binary_start;
    regions[REG_FLASH].size = (uint32_t) &__etext - regions[REG_FLASH].base;
    regions[REG_RAM].base = (uint32_t) &__data_start__;
    regions[REG_RAM].size = (uint32_t) &__data_end__ - regions[REG_RAM].base;
    regions[REG_SCRATCH].base = (uint32_t) &__scratch_x_start__;
    regions[REG_SCRATCH].size = (uint32_t) &__scratch_y_end__ - regions[REG_SCRATCH].base;

    num_buckets = 0;
    for (int r = 0; r < REG_COUNT; r++) {
        regions[r].first_bucket = num_buckets;
        num_buckets += (regions[r].size + (1u << PROF_BUCKET_SHIFT) - 1) >> PROF_BUCKET_SHIFT;
    }

    for (int c = 0; c < PROF_NUM_CORES; c++) {
        hist[c] = (uint32_t*) sfe_mem_calloc(num_buckets, sizeof(uint32_t));
        if (!hist[c]) {
            printf("#PROF error: cannot allocate %lu bytes of PSRAM\n",
                   (unsigned long) (num_buckets * sizeof(uint32_t)));
            return false;
        }
    }

    printf("#PROF init: %lu buckets per core (%lu bytes PSRAM each), %d Hz\n",
           (unsigned long) num_buckets, (unsigned long) (num_buckets * 4), PROF_SAMPLE_HZ);

    t_accum_us = 0;
    t_start_us = time_us_64();
    xip_counters_reset();
    enabled = true;
    prof_start_this_core();
    return true;
}

void prof_start_this_core(void)
{
    /* SysTick lives in the per-core private peripheral bus, so this only affects the calling core */
    systick_hw->csr = 0;
    systick_hw->rvr = clock_get_hz(clk_sys) / PROF_SAMPLE_HZ - 1;
    systick_hw->cvr = 0;
    systick_hw->csr = M33_SYST_CSR_CLKSOURCE_BITS | M33_SYST_CSR_TICKINT_BITS | M33_SYST_CSR_ENABLE_BITS;
}

void prof_pause(void)
{
    if (!enabled)
        return;
    enabled = false;
    t_accum_us += time_us_64() - t_start_us;
    xip_hit_accum += xip_ctrl_hw->ctr_hit;
    xip_acc_accum += xip_ctrl_hw->ctr_acc;
}

void prof_resume(void)
{
    if (enabled || !hist[0])
        return;
    t_start_us = time_us_64();
    xip_counters_reset();
    enabled = true;
}

void prof_set_idle(bool is_idle)
{
    idle[get_core_num()] = is_idle;
}

void prof_frame(bool rendered)
{
    frames++;
    /* the XIP counters saturate at 2^32, so fold them into 64 bit accumulators every frame */
    if (enabled) {
        xip_hit_accum += xip_ctrl_hw->ctr_hit;
        xip_acc_accum += xip_ctrl_hw->ctr_acc;
        xip_counters_reset();
    }
    if (rendered)
        frames_rendered++;
}

void prof_dump(void)
{
    if (!hist[0])
        return;

    bool was_enabled = enabled;
    prof_pause();

    watchdog_update();
    printf("\n#PROF BEGIN\n");
    printf("#PROF sample_hz %d bucket_shift %d sys_hz %lu elapsed_us %llu\n",
           PROF_SAMPLE_HZ, PROF_BUCKET_SHIFT, (unsigned long) clock_get_hz(clk_sys),
           (unsigned long long) t_accum_us);
    printf("#PROF frames %lu rendered %lu\n", (unsigned long) frames, (unsigned long) frames_rendered);
    printf("#PROF xip hit %llu acc %llu\n", (unsigned long long) xip_hit_accum, (unsigned long long) xip_acc_accum);
#if RENDER_ON_CORE1
    printf("#PROF render_split batches %lu single %lu taken_back %lu share %lu min_us %lu\n",
           (unsigned long) S9xRenderSplitStats.batches, (unsigned long) S9xRenderSplitStats.single,
           (unsigned long) S9xRenderSplitStats.taken_back, (unsigned long) S9xRenderSplitStats.share,
           (unsigned long) S9xRenderSplitStats.min_us);
    S9xRenderSplitStats.batches = S9xRenderSplitStats.single = S9xRenderSplitStats.taken_back = 0;
#endif
    for (int r = 0; r < REG_COUNT; r++)
        printf("#PROF region %d base %08lx size %lu\n", r, (unsigned long) regions[r].base,
               (unsigned long) regions[r].size);
    for (int c = 0; c < PROF_NUM_CORES; c++)
        printf("#PROF core %d samples %lu idle %lu other %lu last_other_pc %08lx\n", c,
               (unsigned long) samples[c], (unsigned long) idle_samples[c],
               (unsigned long) other_samples[c], (unsigned long) last_other_pc[c]);

    for (int c = 0; c < PROF_NUM_CORES; c++) {
        for (int r = 0; r < REG_COUNT; r++) {
            uint32_t n = (regions[r].size + (1u << PROF_BUCKET_SHIFT) - 1) >> PROF_BUCKET_SHIFT;
            uint32_t* h = hist[c] + regions[r].first_bucket;
            for (uint32_t i = 0; i < n; i++) {
                /* the emulator runs a 2 s watchdog that is normally fed on every page flip;
                 * a dump takes longer than that over USB */
                if ((i & 255) == 0)
                    watchdog_update();
                if (h[i])
                    printf("P %d %08lx %lu\n", c,
                           (unsigned long) (regions[r].base + (i << PROF_BUCKET_SHIFT)),
                           (unsigned long) h[i]);
            }
        }
    }
    printf("#PROF END\n");
    stdio_flush();

    /* reset */
    for (int c = 0; c < PROF_NUM_CORES; c++) {
        memset(hist[c], 0, num_buckets * sizeof(uint32_t));
        samples[c] = idle_samples[c] = other_samples[c] = 0;
    }
    frames = frames_rendered = 0;
    t_accum_us = 0;
    xip_hit_accum = xip_acc_accum = 0;

    if (was_enabled)
        prof_resume();
}

#endif /* SNES_PROFILE */
