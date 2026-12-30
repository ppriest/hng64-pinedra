// SPDX-License-Identifier: GPL-3.0-or-later
// The sound board for the rest of the program. Times are in its 32 MHz ticks since power-on.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { SND_OFF, SND_ON, SND_COMMAND, SND_RAM };     // the CPU's reset, a command in the mailbox, its RAM was written
typedef struct { int64_t t; uint32_t what; uint16_t mail[2]; } snd_event;

uint8_t *snd_open(const uint8_t *samples, uint32_t rate_div);   // the 16 MB of samples; the V33's clock is 32 MHz over rate_div, 1 or 2. Returns the 2 MB RAM
void     snd_guns(bool on);                          // bbust2: the third gun's speaker is there too
void     snd_reset(void);
void     snd_run(int64_t t, bool mix);
void     snd_event_now(const snd_event *e);         // at the time it has come to
void     snd_mail(const uint16_t to[2], uint16_t from[2]);      // the mailbox, both ways
int64_t  snd_time(void);
int      snd_take(const int32_t **s);              // the stereo frames made since the last time, 44.1 kHz; they stay until the next run. More than 16 bits where it is loud

#ifdef __cplusplus
}
#endif
