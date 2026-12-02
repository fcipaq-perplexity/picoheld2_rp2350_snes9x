/*
 * ph2_settings - settings shared between all Pico Held 2 apps
 *
 * Copyright (C) 2026 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "ph2_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"

#define FILE_BUF_SIZE (PH2_SETTINGS_MAX_SIZE + 1)
#define OUT_BUF_SIZE  (PH2_SETTINGS_MAX_SIZE + 256)

// Work buffers (about 8.5 kB), only used while a function of this file runs.
// Static by default; an app short of RAM can define ph2_settings_get_buffers()
// itself (see ph2_settings.h) - the static buffers are then not linked.
__attribute__((weak)) void ph2_settings_get_buffers(char** file_buffer, char** out_buffer) {
  static char file_buf_static[FILE_BUF_SIZE];
  static char out_buf_static[OUT_BUF_SIZE];
  *file_buffer = file_buf_static;
  *out_buffer = out_buf_static;
}

static char* file_buf;
static char* out_buf;

static void get_buffers(void) {
  ph2_settings_get_buffers(&file_buf, &out_buf);
}

// reads the whole file into file_buf (zero terminated), returns the length or -1
static int read_file(void) {
  FIL fil;
  get_buffers();
  const char* names[] = { PH2_SETTINGS_FILE, PH2_SETTINGS_TMP_FILE };  // tmp: an interrupted save

  for (int n = 0; n < 2; n++) {
    if (f_open(&fil, names[n], FA_READ) != FR_OK)
      continue;

    UINT br = 0;
    FSIZE_t size = f_size(&fil);
    FRESULT fr = FR_INT_ERR;
    if (size <= PH2_SETTINGS_MAX_SIZE)
      fr = f_read(&fil, file_buf, (UINT) size, &br);
    f_close(&fil);

    if (fr != FR_OK || br != size)
      continue;

    file_buf[br] = 0;
    return (int) br;
  }

  file_buf[0] = 0;
  return -1;
}

// finds "key" at the start of a line; returns a pointer to the value or NULL
static const char* find_value(const char* buf, const char* key) {
  size_t key_len = strlen(key);
  const char* line = buf;

  while (*line) {
    const char* p = line;
    while (*p == ' ' || *p == '\t')
      p++;

    if (*p != ';' && *p != '#' && !strncmp(p, key, key_len)) {
      const char* q = p + key_len;
      while (*q == ' ' || *q == '\t')
        q++;
      if (*q == '=') {
        q++;
        while (*q == ' ' || *q == '\t')
          q++;
        return q;
      }
    }

    // next line
    while (*line && *line != '\n')
      line++;
    if (*line == '\n')
      line++;
  }

  return NULL;
}

// returns the index of the key the line sets, or -1
static int line_sets_key(const char* line, const char* const* keys, int num_keys) {
  while (*line == ' ' || *line == '\t')
    line++;
  if (*line == ';' || *line == '#')
    return -1;

  for (int k = 0; k < num_keys; k++) {
    size_t key_len = strlen(keys[k]);
    if (strncmp(line, keys[k], key_len))
      continue;
    const char* q = line + key_len;
    while (*q == ' ' || *q == '\t')
      q++;
    if (*q == '=')
      return k;
  }

  return -1;
}

static bool write_file(const char* data, UINT len) {
  FIL fil;
  UINT bw = 0;
  FRESULT fr;

  fr = f_mkdir(PH2_SETTINGS_DIR);
  if (fr != FR_OK && fr != FR_EXIST)
    return false;

  // write a temporary file first, so a power loss never leaves a half written settings file
  if (f_open(&fil, PH2_SETTINGS_TMP_FILE, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK)
    return false;
  fr = f_write(&fil, data, len, &bw);
  if (f_close(&fil) != FR_OK || fr != FR_OK || bw != len)
    return false;

  f_unlink(PH2_SETTINGS_FILE);
  return f_rename(PH2_SETTINGS_TMP_FILE, PH2_SETTINGS_FILE) == FR_OK;
}

static bool set_ints(const char* const* keys, const int* values, int num_keys) {
  bool written[8] = { false };
  if (num_keys > 8)
    return false;

  if (read_file() < 0)
    strcpy(file_buf, "; Pico Held 2 - settings shared by all apps (see the launcher's README)\n");

  int out = 0;
  const char* line = file_buf;

  while (*line) {
    const char* end = line;
    while (*end && *end != '\n')
      end++;
    int len = (int) (end - line) + (*end == '\n' ? 1 : 0);

    int k = line_sets_key(line, keys, num_keys);
    if (k >= 0) {
      if (!written[k])
        out += snprintf(&out_buf[out], OUT_BUF_SIZE - out, "%s=%d\n", keys[k], values[k]);
      written[k] = true;  // drop duplicates
    } else {
      if (out + len + 1 >= (int) OUT_BUF_SIZE)
        return false;
      memcpy(&out_buf[out], line, len);
      out += len;
      if (line[len - 1] != '\n')
        out_buf[out++] = '\n';
    }

    if (out >= (int) OUT_BUF_SIZE - 64)
      return false;

    line += len;
  }

  for (int k = 0; k < num_keys; k++)
    if (!written[k])
      out += snprintf(&out_buf[out], OUT_BUF_SIZE - out, "%s=%d\n", keys[k], values[k]);

  if (out >= (int) OUT_BUF_SIZE)
    return false;

  return write_file(out_buf, (UINT) out);
}

static int clamp(int v, int lo, int hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

void ph2_settings_defaults(ph2_settings_t* s) {
  s->brightness = PH2_BRIGHTNESS_DEFAULT;
  s->volume = PH2_VOLUME_DEFAULT;
}

int ph2_settings_get_int(const char* key, int default_value) {
  if (read_file() < 0)
    return default_value;

  const char* v = find_value(file_buf, key);
  if (!v)
    return default_value;

  char* end;
  long l = strtol(v, &end, 10);
  if (end == v)
    return default_value;

  return (int) l;
}

bool ph2_settings_set_int(const char* key, int value) {
  const char* keys[1] = { key };
  return set_ints(keys, &value, 1);
}

bool ph2_settings_load(ph2_settings_t* s) {
  ph2_settings_defaults(s);

  if (read_file() < 0)
    return false;

  const char* v;
  char* end;

  v = find_value(file_buf, PH2_KEY_BRIGHTNESS);
  if (v) {
    long l = strtol(v, &end, 10);
    if (end != v)
      s->brightness = clamp((int) l, PH2_BRIGHTNESS_MIN, PH2_BRIGHTNESS_MAX);
  }

  v = find_value(file_buf, PH2_KEY_VOLUME);
  if (v) {
    long l = strtol(v, &end, 10);
    if (end != v)
      s->volume = clamp((int) l, PH2_VOLUME_MIN, PH2_VOLUME_MAX);
  }

  return true;
}

bool ph2_settings_save(const ph2_settings_t* s) {
  const char* keys[2] = { PH2_KEY_BRIGHTNESS, PH2_KEY_VOLUME };
  int values[2] = { clamp(s->brightness, PH2_BRIGHTNESS_MIN, PH2_BRIGHTNESS_MAX),
                    clamp(s->volume, PH2_VOLUME_MIN, PH2_VOLUME_MAX) };
  return set_ints(keys, values, 2);
}
