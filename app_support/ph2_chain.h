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

#ifndef PH2_CHAIN_H
#define PH2_CHAIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Shuts down core 1, DMA, PIO, PWM, USB and all interrupts, then asks the boot ROM
// to start the image found at the given flash storage offset (4 kB aligned).
// The boot ROM sets up the QMI address translation, so the image runs at
// 0x10000000 no matter where it is stored.
// Only returns (with a negative BOOTROM_ERROR_* code) if the image cannot be launched.
// Interrupts stay disabled then - the system is in an undefined state and should be
// switched off.
int ph2_chain_flash_image(uint32_t flash_offset, uint32_t size);

// Optional: RAM for the boot ROM while it starts the image (at least 3.25 kB, 16 byte
// aligned, in SRAM). It is only used after core 1, all DMA and all interrupts have been
// stopped, so an app short of RAM can return memory it no longer needs then, e.g. part
// of a frame buffer. By default a static 4 kB buffer is used.
uint8_t* ph2_chain_workarea(uint32_t* size);

#ifdef __cplusplus
}
#endif

#endif // PH2_CHAIN_H
