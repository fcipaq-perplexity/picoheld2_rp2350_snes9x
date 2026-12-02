/*
 * ph2_app - helpers for apps started by the Pico Held 2 launcher
 *
 * Copyright (C) 2026 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Linking ph2_app.c into an app
 *  - latches the power (PWR_EN) right after the SDK's early peripheral reset,
 *    i.e. long before main(). This is needed because an app started by the
 *    launcher is not powered by a held power button any more.
 *  - provides ph2_return_to_launcher().
 */

#ifndef PH2_APP_H
#define PH2_APP_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ----------------------------- flash layout ----------------------------- */
// (must match partition_table.json)
#define PH2_FLASH_SIZE          (16u * 1024u * 1024u)
#define PH2_LAUNCHER_OFFSET     (0u)
#define PH2_LAUNCHER_SIZE       (1u * 1024u * 1024u)
#define PH2_NUM_APP_SLOTS       (3)
#define PH2_APP_SLOT_SIZE       (5u * 1024u * 1024u)
#define PH2_APP_SLOT_OFFSET(n)  (PH2_LAUNCHER_SIZE + (uint32_t) (n) * PH2_APP_SLOT_SIZE)   // n = 0 .. 2
// The last 4 kB of the flash must stay outside of all partitions (boot ROM erratum RP2350-E10
// workaround for UF2 downloads), so slot 3 is 4 kB shorter. Apps may use this much in any slot:
#define PH2_APP_MAX_SIZE        (PH2_APP_SLOT_SIZE - 4096u)

#ifndef PH2_PIN_PWR_EN
#define PH2_PIN_PWR_EN (28)
#endif

// Drives PWR_EN high. Done automatically before main() when ph2_app.c is linked;
// may be called again any time.
void ph2_power_latch(void);

// Stops everything and chain-loads the launcher (flash offset 0) without a reset
// (a reset would switch the Pico Held 2 off). Only returns if the launcher image
// could not be started; interrupts are disabled then and the caller should power off.
// Stop core 1 / DMA you are using before, or leave it to this function
// (it resets core 1, aborts all DMA channels and disables all interrupts).
int ph2_return_to_launcher(void);

// True if this app runs from a launcher app slot (and not from flash offset 0)
bool ph2_started_by_launcher(void);

#ifdef __cplusplus
}
#endif

#endif // PH2_APP_H
