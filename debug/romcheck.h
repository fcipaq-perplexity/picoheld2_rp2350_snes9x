/*
 * ROM integrity check for the Pico Held 2.
 *
 * The ROM sits in PSRAM (or flash) and is never written while the game runs. This
 * module checks it continuously to find PSRAM problems:
 *
 *  - the ROM is split into 64 kB blocks; the first pass after (re)starting records a
 *    CRC32 per block, every following pass compares against it
 *  - a pass is read by DMA in the background, 16 kB per call of romcheck_step()
 *    (once per frame), through the uncached XIP alias - so it really reads the chip
 *    and does not evict the emulator's code from the XIP cache. The DMA sniffer
 *    computes the CRC, the CPU does nothing. A new pass starts every 30 s.
 *  - on a mismatch the block is read twice more:
 *      one of them matches the recorded CRC -> a READ error (wrong data on the bus,
 *                                               the memory itself is fine)
 *      both agree with each other, but not  -> the data CHANGED (corrupted copy, a
 *      with the recorded CRC                   stray write - or a read error while
 *                                              recording); the new CRC is recorded
 *
 * The counters are kept from power on (not reset when a new ROM is loaded).
 */
#ifndef ROMCHECK_H
#define ROMCHECK_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t passes;       /* complete comparison passes (the recording pass not counted) */
    uint32_t read_errors;  /* blocks that read wrong once but right again */
    uint32_t changed;      /* blocks whose contents changed */
    uint32_t last_addr;    /* offset in the ROM of the last bad block (0xffffffff: none) */
} romcheck_stats_t;

/* (Re)start checking `size` bytes at `rom` (cached XIP address of the ROM); the next
 * pass records the CRCs. Call after a ROM was loaded and whenever the menu was open
 * (it may have loaded another ROM). Returns false if no DMA channel or memory. */
bool romcheck_start(const uint8_t* rom, uint32_t size);

/* Stop checking (waits for a running DMA transfer). Call before the menu opens. */
void romcheck_stop(void);

/* Advance the check by one chunk. Cheap; call once per frame. */
void romcheck_step(void);

void romcheck_get_stats(romcheck_stats_t* s);

/* Short status line, e.g. "ROM OK 3" or "ROM R1 C0 3"; returns the length */
int romcheck_status(char* buf, int len);

#ifdef __cplusplus
}
#endif

#endif
