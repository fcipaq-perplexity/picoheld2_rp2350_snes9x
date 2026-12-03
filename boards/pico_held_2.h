/*
 * Board definition for the Pico Held 2 handheld (RP2350B, 16 MB flash, PSRAM)
 *
 * Use it from a Pico SDK project with
 *
 *   set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
 *   set(PICO_BOARD pico_held_2)
 *
 * before include(pico_sdk_import.cmake).
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

// -----------------------------------------------------
// NOTE: THIS HEADER IS ALSO INCLUDED BY ASSEMBLER SO
//       SHOULD ONLY CONSIST OF PREPROCESSOR DIRECTIVES
// -----------------------------------------------------

#ifndef _BOARDS_PICO_HELD_2_H
#define _BOARDS_PICO_HELD_2_H

// Board settings for CMake. Written in the comment form, which SDK 2.1.x and 2.2.x both
// read (the pico_board_cmake_set(...) form only exists since SDK 2.2.0).
// pico_cmake_set PICO_PLATFORM=rp2350

// For board detection
#define PICO_HELD_2

// --- RP2350 VARIANT ---
// The Pico Held 2 uses the 80 pin RP2350B (48 GPIOs)
#define PICO_RP2350A 0

// --- BOARD SPECIFIC ---
// PSRAM on QMI chip select 1 (the size is detected at runtime, see sparkfun_pico/sfe_psram.c)
#define PICO_HELD_2_PSRAM_CS_PIN 0

// GPIO that keeps the power switched on (must be driven high as early as possible)
#define PICO_HELD_2_PWR_EN_PIN 28

// --- UART ---
// The debug UART shares its pins with the SD card (MISO/CS) - only usable when the SD card is not in use
#ifndef PICO_DEFAULT_UART
#define PICO_DEFAULT_UART 0
#endif
#ifndef PICO_DEFAULT_UART_TX_PIN
#define PICO_DEFAULT_UART_TX_PIN 32
#endif
#ifndef PICO_DEFAULT_UART_RX_PIN
#define PICO_DEFAULT_UART_RX_PIN 33
#endif

// --- LED ---
// no PICO_DEFAULT_LED_PIN
// no PICO_DEFAULT_WS2812_PIN

// --- I2C ---
// no PICO_DEFAULT_I2C

// --- SPI ---
// SD card
#ifndef PICO_DEFAULT_SPI
#define PICO_DEFAULT_SPI 0
#endif
#ifndef PICO_DEFAULT_SPI_SCK_PIN
#define PICO_DEFAULT_SPI_SCK_PIN 34
#endif
#ifndef PICO_DEFAULT_SPI_TX_PIN
#define PICO_DEFAULT_SPI_TX_PIN 35
#endif
#ifndef PICO_DEFAULT_SPI_RX_PIN
#define PICO_DEFAULT_SPI_RX_PIN 32
#endif
#ifndef PICO_DEFAULT_SPI_CSN_PIN
#define PICO_DEFAULT_SPI_CSN_PIN 33
#endif

// --- FLASH ---
#define PICO_BOOT_STAGE2_CHOOSE_W25Q080 1

#ifndef PICO_FLASH_SPI_CLKDIV
#define PICO_FLASH_SPI_CLKDIV 2
#endif

// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

// no PICO_SMPS_MODE_PIN
// no PICO_VBUS_PIN
// no PICO_VSYS_PIN

// pico_cmake_set_default PICO_RP2350_A2_SUPPORTED = 1
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif
