/*
 * pplib - a library for the Pico Held handheld
 *
 * Copyright (C) 2023 Daniel Kammer (daniel.kammer@web.de)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#ifndef SOUND_H
#define SOUND_H

/* ========================== includes ========================== */
#include <typedefs.h>

/* ========================= definitions ========================= */
// error messages
#define SND_SUCCESS           (0)
#define SND_CHAN_INVALID     (-1)
#define SND_NO_RAM           (-2)
#define SND_NOT_INIT         (-3)
#define SND_DMA_ERR          (-4)
#define SND_PIO_ERR          (-5)
#define SND_NO_FREE_BUF      (-6)
#define SND_UNDEFINED_ERR  (-128)

/* ====================== function declarations ====================== */
bool snd_init();

// channel control
void snd_enqueue_buffer_blocking(int16_t* snd_buffer, int len);
// true if snd_enqueue_buffer_blocking() would not block
bool snd_can_enqueue();

// output control
int  snd_set_freq(uint32_t freq);

// (un)muting
void snd_mute();
void snd_unmute();  

#endif //SOUND_H