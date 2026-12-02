/*
 * ph2_settings - settings shared between all Pico Held 2 apps
 *
 * Copyright (C) 2026 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * The settings live in a plain text file on the SD card (PH2_SETTINGS_FILE),
 * one "key=value" pair per line. Lines starting with ';' or '#' are comments.
 * Keys this code does not know are kept when the file is rewritten, so every
 * app may add its own keys (use a prefix, e.g. "snes.region=1").
 *
 * All functions need a mounted FatFs volume (f_mount done by the caller).
 */

#ifndef PH2_SETTINGS_H
#define PH2_SETTINGS_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PH2_SETTINGS_DIR      "/config"
#define PH2_SETTINGS_FILE     "/config/settings.ini"
#define PH2_SETTINGS_TMP_FILE "/config/settings.tmp"
#define PH2_SETTINGS_MAX_SIZE (4096)   // larger files are ignored

// keys known by the launcher
#define PH2_KEY_BRIGHTNESS "brightness"   // LCD backlight in percent, 1 .. 100
#define PH2_KEY_VOLUME     "volume"       // 0 (silent) .. 10 (loudest)

#define PH2_BRIGHTNESS_MIN     (1)
#define PH2_BRIGHTNESS_MAX     (100)
#define PH2_BRIGHTNESS_DEFAULT (40)
#define PH2_VOLUME_MIN         (0)
#define PH2_VOLUME_MAX         (10)
#define PH2_VOLUME_DEFAULT     (2)

typedef struct {
  int brightness;
  int volume;
} ph2_settings_t;

// fills in the defaults
void ph2_settings_defaults(ph2_settings_t* s);

// reads the settings file; missing/invalid values keep their defaults
// returns false if the file could not be read (s then holds the defaults)
bool ph2_settings_load(ph2_settings_t* s);

// writes brightness and volume, all other lines of the file are kept
bool ph2_settings_save(const ph2_settings_t* s);

// generic access to any key
int  ph2_settings_get_int(const char* key, int default_value);
bool ph2_settings_set_int(const char* key, int value);

// Optional: the functions above need two work buffers of PH2_SETTINGS_MAX_SIZE + 1
// and PH2_SETTINGS_MAX_SIZE + 256 bytes. By default they are static (about 8.5 kB of
// RAM). An app short of RAM can define this function and return other memory, e.g.
// PSRAM; it must stay valid while a ph2_settings_* function runs.
void ph2_settings_get_buffers(char** file_buffer, char** out_buffer);

#ifdef __cplusplus
}
#endif

#endif // PH2_SETTINGS_H
