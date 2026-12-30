// SPDX-License-Identifier: GPL-3.0-or-later
// The sound board on a thread of its own, played through /dev/MrAudio. Start it after snd_open and snd_reset; until thread_stop the board is the thread's, but
// for its RAM. Times are the emulated machine's, in the board's 32 MHz ticks, and may run in bursts.
#pragma once
#include "port.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    unsigned steps, dry, late, lost;            // dry: the queue ran empty; late: events past their time; lost: the ring was full
    int output, queue_min;                      // output 0: nothing plays, the clock alone paces; microseconds queued before a step, at least
    int64_t cpu, worst, ahead, made;            // ns of CPU, and the longest step; ticks the machine was ahead of the board at most; frames of 48 kHz
} thread_stats;
bool thread_start(int cpu, int priority, int queue_us);     // cpu -1: any
void thread_post(const snd_event *e);           // from one thread. SND_OFF returns when the board has stopped: its RAM is the caller's then
void thread_time(int64_t t);                    // from the same: every event before this has been posted
void thread_answer(uint16_t from[2]);           // the mailbox back
void thread_get(thread_stats *s);               // and starts the counts again
void thread_stop(void);
#ifdef __cplusplus
}
#endif
