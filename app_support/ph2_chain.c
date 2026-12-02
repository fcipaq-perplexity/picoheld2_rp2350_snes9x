/*
 * ph2_chain - start a program image stored somewhere in flash, without a reset
 *
 * Copyright (C) 2026 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ph2_chain.h"

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/bootrom/lock.h"
#include "hardware/sync.h"
#include "hardware/resets.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"
#include "hardware/structs/dma.h"
#include "hardware/structs/psm.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/systick.h"
#include "hardware/regs/m33.h"
#include "hardware/regs/addressmap.h"

// Work area for the boot ROM's chain_image: "The work area size currently required is
// 3264, so 3.25K is a good choice" (pico/bootrom.h). It is only used after core 1, all DMA
// and all interrupts have been stopped. Static by default; an app short of RAM can define
// ph2_chain_workarea() itself (see ph2_chain.h) - the static buffer is then not linked.
__attribute__((weak)) uint8_t* ph2_chain_workarea(uint32_t* size) {
  static uint8_t __attribute__((aligned(16))) chain_workarea[4096];
  *size = sizeof(chain_workarea);
  return chain_workarea;
}

// Runs from RAM: while the address translation is changed, code in flash may move.
static int __no_inline_not_in_flash_func(chain_from_ram)(rom_chain_image_fn chain, uint8_t* workarea,
                                                         uint32_t workarea_size, uint32_t base, uint32_t size) {
  // identity mapping of the whole 16 MB (4 windows of 4 MB) - the state after a reset
  for (int i = 0; i < 4; i++)
    qmi_hw->atrans[i] = ((uint32_t) i * 0x400u) | (0x400u << QMI_ATRANS0_SIZE_LSB);

  // the cache holds lines read through the old mapping
  xip_cache_invalidate_all();

  int ret = chain(workarea, workarea_size, base, size);

  // only get here on failure
  bootrom_acquire_lock_blocking(BOOTROM_LOCK_ENABLE);
  return ret;
}

int ph2_chain_flash_image(uint32_t flash_offset, uint32_t size) {
  rom_chain_image_fn chain = (rom_chain_image_fn) rom_func_lookup(ROM_FUNC_CHAIN_IMAGE);
  if (!chain)
    return BOOTROM_ERROR_NOT_FOUND;

  (void) save_and_disable_interrupts();

  // the boot ROM's chain_image does not reset the system, so get everything quiet
  watchdog_disable();
  systick_hw->csr = 0;

  // core 1 back into the boot ROM
  hw_set_bits(&psm_hw->frce_off, PSM_FRCE_OFF_PROC1_BITS);
  while (!(psm_hw->frce_off & PSM_FRCE_OFF_PROC1_BITS))
    tight_loop_contents();
  hw_clear_bits(&psm_hw->frce_off, PSM_FRCE_OFF_PROC1_BITS);

  // stop all DMA (the LCD scanout keeps reading RAM otherwise)
  for (int i = 0; i < NUM_DMA_IRQS; i++)
    dma_hw->irq_ctrl[i].inte = 0;
  dma_hw->abort = (1u << NUM_DMA_CHANNELS) - 1;
  while (dma_hw->abort)
    tight_loop_contents();

  // GPIOs (IO_BANK0/PADS_BANK0) are NOT reset: PWR_EN must stay high
  reset_block(RESETS_RESET_DMA_BITS |
              RESETS_RESET_PIO0_BITS |
              RESETS_RESET_PIO1_BITS |
              RESETS_RESET_PIO2_BITS |
              RESETS_RESET_PWM_BITS |
              RESETS_RESET_USBCTRL_BITS |
              RESETS_RESET_SPI0_BITS |
              RESETS_RESET_SPI1_BITS);

  // no stale interrupt may fire once the new image enables interrupts
  io_rw_32* nvic_icer = (io_rw_32*) (PPB_BASE + M33_NVIC_ICER0_OFFSET);
  io_rw_32* nvic_icpr = (io_rw_32*) (PPB_BASE + M33_NVIC_ICPR0_OFFSET);
  for (int i = 0; i < (NUM_IRQS + 31) / 32; i++) {
    nvic_icer[i] = 0xffffffffu;
    nvic_icpr[i] = 0xffffffffu;
  }
  __dsb();
  __isb();

  // The SDK turns on the boot ROM's lock checking at start-up (it holds BOOTROM_LOCK_ENABLE).
  // chain_image then fails with BOOTROM_ERROR_LOCK_REQUIRED, as it uses resources (flash,
  // SHA-256) whose locks the caller does not hold. The SDK's own rom_chain_image() releases
  // the lock first, too.
  bootrom_release_lock(BOOTROM_LOCK_ENABLE);

  uint32_t workarea_size;
  uint8_t* workarea = ph2_chain_workarea(&workarea_size);
  return chain_from_ram(chain, workarea, workarea_size, XIP_BASE + flash_offset, size);
}
