/* ROM integrity check, see romcheck.h */
#include "romcheck.h"

#include <stdio.h>
#include <stddef.h>
#include "hardware/dma.h"
#include "hardware/regs/addressmap.h"
#include "pico/time.h"

void* sfe_mem_malloc(size_t size);   /* sparkfun_pico/sfe_pico_alloc.h (PSRAM heap) */

#define RC_BLOCK        (64 * 1024)
#define RC_CHUNK        (16 * 1024)              /* per romcheck_step(): ~0.5-1 ms of DMA */
#define RC_MAX_BLOCKS   ((5 * 1024 * 1024 + 512 + RC_BLOCK - 1) / RC_BLOCK)   /* MAX_ROM_SIZE */
#define RC_INTERVAL_US  (30 * 1000 * 1000)       /* from pass start to pass start */
#define RC_SEED         0xffffffffu

/* state and CRC table live in PSRAM: internal RAM is full, and only a few words are
 * touched per frame */
typedef struct {
    uint32_t base[RC_MAX_BLOCKS];
    const uint8_t* rd;       /* uncached alias of the ROM */
    uint32_t size;           /* bytes checked (multiple of 4) */
    uint32_t pos;            /* next byte to read in the current pass */
    uint32_t chunk;          /* bytes of the chunk the DMA is reading */
    bool busy;               /* DMA running */
    bool in_pass;
    bool recording;          /* this pass records the CRCs */
    uint64_t pass_start;
    romcheck_stats_t stats;
} rc_state_t;

static rc_state_t* rc;
static int rc_chan = -1;
static volatile uint32_t rc_sink;  /* DMA destination (not incremented) */

static void rc_dma_start(const uint8_t* src, uint32_t bytes, uint32_t seed)
{
    dma_channel_config c = dma_channel_get_default_config(rc_chan);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_sniff_enable(&c, true);
    dma_sniffer_enable(rc_chan, DMA_SNIFF_CTRL_CALC_VALUE_CRC32, true);
    dma_sniffer_set_data_accumulator(seed);
    dma_channel_configure(rc_chan, &c, &rc_sink, src, bytes / 4, true);
}

static uint32_t rc_block_crc_blocking(uint32_t block)
{
    uint32_t start = block * RC_BLOCK;
    uint32_t bytes = rc->size - start < RC_BLOCK ? rc->size - start : RC_BLOCK;
    rc_dma_start(rc->rd + start, bytes, RC_SEED);
    dma_channel_wait_for_finish_blocking(rc_chan);
    return dma_sniffer_get_data_accumulator();
}

static void rc_block_done(uint32_t block, uint32_t crc)
{
    if (rc->recording) {
        rc->base[block] = crc;
        return;
    }
    if (crc == rc->base[block])
        return;

    /* mismatch: read the block twice more (a few ms, only on errors) */
    uint32_t crc1 = rc_block_crc_blocking(block);
    uint32_t crc2 = rc_block_crc_blocking(block);
    uint32_t addr = block * RC_BLOCK;
    rc->stats.last_addr = addr;
    if (crc1 == rc->base[block] || crc2 == rc->base[block]) {
        uint32_t n = 1 + (crc1 != rc->base[block]) + (crc2 != rc->base[block]);
        rc->stats.read_errors += n;
        printf("romcheck: %lu READ error(s) in block %06lx (re-read ok)\n", (unsigned long) n, (unsigned long) addr);
    } else if (crc1 == crc2) {
        rc->stats.changed++;
        printf("romcheck: block %06lx CHANGED (crc %08lx -> %08lx)\n", (unsigned long) addr,
               (unsigned long) rc->base[block], (unsigned long) crc1);
        rc->base[block] = crc1;   /* report it once */
    } else {
        rc->stats.read_errors += 3;   /* three different results: nothing to trust */
        printf("romcheck: block %06lx reads differently every time\n", (unsigned long) addr);
    }
}

bool romcheck_start(const uint8_t* rom, uint32_t size)
{
    romcheck_stop();
    if (!rc) {
        rc = (rc_state_t*) sfe_mem_malloc(sizeof(rc_state_t));
        if (!rc)
            return false;
        rc->stats.passes = rc->stats.read_errors = rc->stats.changed = 0;
        rc->stats.last_addr = 0xffffffffu;
    }
    if (rc_chan < 0) {
        rc_chan = dma_claim_unused_channel(false);
        if (rc_chan < 0)
            return false;
    }
    uintptr_t a = (uintptr_t) rom;
    if (a >= XIP_BASE && a < XIP_NOCACHE_NOALLOC_BASE)
        a = a - XIP_BASE + XIP_NOCACHE_NOALLOC_BASE;   /* bypass the XIP cache */
    if (size > RC_MAX_BLOCKS * RC_BLOCK)
        size = RC_MAX_BLOCKS * RC_BLOCK;
    rc->rd = (const uint8_t*) a;
    rc->size = size & ~3u;
    rc->pos = 0;
    rc->busy = false;
    rc->in_pass = false;
    rc->recording = true;
    rc->pass_start = 0;
    return true;
}

void romcheck_stop(void)
{
    if (rc && rc->busy) {
        dma_channel_wait_for_finish_blocking(rc_chan);
        rc->busy = false;
    }
    if (rc)
        rc->size = 0;
}

void romcheck_step(void)
{
    if (!rc || !rc->size)
        return;

    if (rc->busy) {
        if (dma_channel_is_busy(rc_chan))
            return;   /* not finished yet: try again next frame */
        rc->busy = false;
        rc->pos += rc->chunk;
        if (rc->pos % RC_BLOCK == 0 || rc->pos >= rc->size)
            rc_block_done((rc->pos - 1) / RC_BLOCK, dma_sniffer_get_data_accumulator());
        if (rc->pos >= rc->size) {
            rc->in_pass = false;
            if (rc->recording)
                rc->recording = false;
            else
                rc->stats.passes++;
            return;
        }
    }

    if (!rc->in_pass) {
        uint64_t now = time_us_64();
        if (!rc->recording && now - rc->pass_start < RC_INTERVAL_US)
            return;
        rc->in_pass = true;
        rc->pass_start = now;
        rc->pos = 0;
    }

    uint32_t block_end = (rc->pos / RC_BLOCK + 1) * RC_BLOCK;
    if (block_end > rc->size)
        block_end = rc->size;
    rc->chunk = block_end - rc->pos < RC_CHUNK ? block_end - rc->pos : RC_CHUNK;
    /* a new block starts with the seed, a block's later chunks continue its CRC */
    uint32_t seed = rc->pos % RC_BLOCK ? dma_sniffer_get_data_accumulator() : RC_SEED;
    rc_dma_start(rc->rd + rc->pos, rc->chunk, seed);
    rc->busy = true;
}

void romcheck_get_stats(romcheck_stats_t* s)
{
    if (rc)
        *s = rc->stats;
    else {
        s->passes = s->read_errors = s->changed = 0;
        s->last_addr = 0xffffffffu;
    }
}

int romcheck_status(char* buf, int len)
{
    romcheck_stats_t s;
    romcheck_get_stats(&s);
    if (!s.read_errors && !s.changed)
        return snprintf(buf, len, "ROM OK %lu", (unsigned long) s.passes);
    return snprintf(buf, len, "ROM R%lu C%lu %lu", (unsigned long) s.read_errors,
                    (unsigned long) s.changed, (unsigned long) s.passes);
}
