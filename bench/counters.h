// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
// the Cortex-A9's own events, by number
static const struct { uint32_t type, event; const char *name; } counters[] = { { PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, "cycles" }, { PERF_TYPE_RAW, 0x68, "instructions renamed" },
    { PERF_TYPE_RAW, 0x01, "L1I refills" }, { PERF_TYPE_RAW, 0x03, "L1D refills" }, { PERF_TYPE_RAW, 0x60, "cycles stalled on L1I" }, { PERF_TYPE_RAW, 0x61, "cycles stalled on L1D" }, { PERF_TYPE_RAW, 0x62, "cycles stalled on the TLB" } };
enum { NCOUNT = sizeof counters / sizeof *counters }; static int count_fd[NCOUNT];
static void count_open(void) {
    for (int i = 0; i < NCOUNT; i++) {
        struct perf_event_attr a; memset(&a, 0, sizeof a); a.type = counters[i].type; a.size = sizeof a; a.config = counters[i].event; a.disabled = 1;
        count_fd[i] = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0); if (count_fd[i] < 0) perror(counters[i].name);
    }
}
static void count_all(unsigned long what) { for (int i = 0; i < NCOUNT; i++) if (count_fd[i] >= 0) ioctl(count_fd[i], what, 0); }
static void count_print(double frames) { printf("    a frame:"); for (int i = 0; i < NCOUNT; i++) { uint64_t v = 0; if (count_fd[i] >= 0 && read(count_fd[i], &v, 8) == 8) printf(" %.1f K %s,", (double)v / frames / 1e3, counters[i].name); } printf("\n"); }
