/*
 * ph2_app - helpers for apps started by the Pico Held 2 launcher
 *
 * Copyright (C) 2026 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ph2_app.h"
#include "ph2_chain.h"

#include "pico/stdlib.h"
#include "pico/runtime_init.h"
#include "pico/bootrom.h"
#include "hardware/gpio.h"
#include "hardware/structs/qmi.h"
#include "hardware/structs/sio.h"

/* ------------------------------ power latch ------------------------------ */

void ph2_power_latch(void) {
  // Output value and direction first, then hand the pad to SIO (this also clears
  // the pad isolation), so the pin never floats.
  //
  // The SIO registers are written directly: on RP2350 gpio_put()/gpio_set_dir() use
  // the GPIO coprocessor, which the SDK only enables at runtime init step "00200" -
  // using it before (see ph2_power_latch_early) ends in a HardFault.
  // gpio_set_function() only writes the IO/PADS registers and is safe.
#if PH2_PIN_PWR_EN < 32
  sio_hw->gpio_set = 1u << PH2_PIN_PWR_EN;
  sio_hw->gpio_oe_set = 1u << PH2_PIN_PWR_EN;
#else
  sio_hw->gpio_hi_set = 1u << (PH2_PIN_PWR_EN - 32);
  sio_hw->gpio_hi_oe_set = 1u << (PH2_PIN_PWR_EN - 32);
#endif
  gpio_set_function(PH2_PIN_PWR_EN, GPIO_FUNC_SIO);
}

// Runs right after the SDK's early peripheral reset ("00100"), which has just
// released the GPIO that holds the power on.
static void ph2_power_latch_early(void) {
  ph2_power_latch();
}
PICO_RUNTIME_INIT_FUNC_HW(ph2_power_latch_early, "00102");

/* --------------------------- back to launcher ---------------------------- */

bool ph2_started_by_launcher(void) {
  // the boot ROM maps the start of the slot to 0x10000000 using QMI address translation
  return (qmi_hw->atrans[0] & QMI_ATRANS0_BASE_BITS) != 0;
}

int ph2_return_to_launcher(void) {
  return ph2_chain_flash_image(PH2_LAUNCHER_OFFSET, PH2_LAUNCHER_SIZE);
}
