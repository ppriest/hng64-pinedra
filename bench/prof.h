// SPDX-License-Identifier: GPL-3.0-or-later
// Where the time goes on the board: PROF=1 with time_dyn. Samples the host pc 5,000 times a second; bench/prof.py reads the output.
#pragma once
#include <signal.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>
static uint32_t prof_pc[1 << 17]; static volatile uint32_t prof_n; static volatile bool prof_on; static timer_t prof_timer;
static void prof_hit(int sig, siginfo_t *si, void *u) { (void)sig; (void)si; if (prof_on && prof_n < 1 << 17) prof_pc[prof_n++] = ((ucontext_t *)u)->uc_mcontext.arm_pc; }
static void prof_start(void) {
    struct sigaction sa = { .sa_sigaction = prof_hit, .sa_flags = SA_SIGINFO | SA_RESTART }; sigaction(SIGPROF, &sa, 0);
    struct sigevent e = { .sigev_notify = SIGEV_THREAD_ID, .sigev_signo = SIGPROF }; e._sigev_un._tid = (int)syscall(SYS_gettid);     // this thread's alone
    timer_create(CLOCK_MONOTONIC, &e, &prof_timer);
    struct itimerspec t = { { 0, 200000 }, { 0, 200000 } }; timer_settime(prof_timer, 0, &t, 0);
}
static int prof_cmp(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static void prof_report(const char *name) {
    prof_on = false; uint32_t n = prof_n; qsort(prof_pc, n, 4, prof_cmp); fprintf(stderr, "profile %s %u\n", name, n);
    for (uint32_t i = 0; i < n;) {
        uint32_t *a, *b, pc = dyn_where(prof_pc[i], &a, &b), j = i;
        if (!pc) { uint32_t at = prof_pc[i]; while (j < n && prof_pc[j] == at) j++; fprintf(stderr, "c %08x %u\n", at, j - i); i = j; continue; }
        while (j < n && prof_pc[j] < (uint32_t)(uintptr_t)b) j++;
        fprintf(stderr, "b %08x %u %08x", pc, j - i, (uint32_t)(uintptr_t)a);
        if (j - i > n / 400) for (uint32_t *p = a; p < b; p++) { uint32_t k = 0; for (uint32_t m = i; m < j; m++) k += prof_pc[m] == (uint32_t)(uintptr_t)p; fprintf(stderr, " %08x:%u", *p, k); }
        fprintf(stderr, "\n"); i = j;
    }
    prof_n = 0;
}
