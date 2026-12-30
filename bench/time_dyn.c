// SPDX-License-Identifier: GPL-3.0-or-later
// Speed on the board:  time_dyn <cpu> <fifo priority, or 0: nice -10> <seconds a window> <window> <roms> [<window> <roms> ...]
// Replays each window over and over. Devices are stubs: reads give MAME's values in order, writes go to a buffer, so the board's logic and the
// link are not in the figures. Between two passes all RAM is compared with what it was, which empties the caches; with KEEP=1 only the pages that a pass
// changes are put back, so that the caches keep what the pass before left there, as in a game. COUNT=1 reads the CPU's counters.
// The simple wait loops are skipped, as in the game; the others (hot.c) are run and counted.
#define _GNU_SOURCE
#include <arm_neon.h>
#include "replay.h"
#include "stub_io.h"
#include "../src/mips/dynarec.h"
#include "../src/machine/games.h"
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "prof.h"
enum { FRAME = 50000000 / 60 };
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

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

// puts the pages of `now_` back that differ from `was`. all: looks at every one and notes the ones that did; else only at those noted
static void restore(uint8_t *now_, const uint8_t *was, uint32_t bytes, uint8_t *changes, bool all) {
    for (uint32_t o = 0; o < bytes; o += 4096) {
        uint32_t n = bytes - o < 4096 ? bytes - o : 4096;
        if ((all || changes[o >> 12]) && memcmp(now_ + o, was + o, n)) { memcpy(now_ + o, was + o, n); changes[o >> 12] = 1; }
    }
}

// the changed tile memory to a buffer, as it will go to the FPGA
static void send_tiles(mips_t *s) {
    static uint32_t out[SHADOW_SIZE / 4 + SHADOW_SIZE / 64] __attribute__((aligned(16))); uint32_t *o = out; uint8_t *d = s->shadow + SHADOW_SIZE;
    if (!(s->tile_pages[0] | s->tile_pages[1] | s->tile_pages[2] | s->tile_pages[3])) return;
    for (uint32_t g = 0; g < SHADOW_SIZE >> 12; g++) if (s->tile_pages[g >> 5] >> (g & 31) & 1) for (uint32_t i = g * 64; i < g * 64 + 64; i += 8) {
        uint64_t any; memcpy(&any, d + i, 8); if (!any) continue;
        memset(d + i, 0, 8);
        for (uint32_t k = 0; k < 8; k++) if (any >> 8 * k & 0xff) { const uint8_t *p = s->shadow + (i + k) * 64; *o++ = i + k; __builtin_prefetch(p + 256); vst1q_u8((uint8_t *)o, vld1q_u8(p)); vst1q_u8((uint8_t *)(o + 4), vld1q_u8(p + 16)); vst1q_u8((uint8_t *)(o + 8), vld1q_u8(p + 32)); vst1q_u8((uint8_t *)(o + 12), vld1q_u8(p + 48)); o += 16; }
    }
    dyn_tiles_taken(s);
    __asm__ volatile("" : : "r"(out) : "memory");
}
// each frame's own time: a window is whole frames, the next one starting with the first interrupt after 0.93 of one (they are 776 K to 866 K instructions)
enum { NEXT = FRAME / 100 * 93, MAXFRAMES = 16, MAXPASSES = 2048 };
static float frame_ms[MAXFRAMES][MAXPASSES]; static uint32_t frame_n; static long pass_n;
static int by_value(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static void pass(replay_t *r) {
    mips_t *s = &r->cpu; stub_at = 0; r->irq_at = r->fed_at = 0; double t0 = now(); uint32_t next = NEXT; frame_n = 0;
    for (uint32_t at = 0, k = 0; at < r->insns;) {
        if (r->irq_at < r->nirq && r->irq[r->irq_at] == at) {
            if (at >= next && frame_n < MAXFRAMES - 1) { double t = now(); frame_ms[frame_n++][pass_n] = (float)((t - t0) * 1e3); t0 = t; next = at + NEXT; }
            r->irq_at++; send_tiles(s); mips_set_irq(s, CAUSE_IP2, true); mips_take_irq(s); }
        uint32_t stop = r->irq_at < r->nirq ? r->irq[r->irq_at] : r->insns;
        if (k < r->nfed && r->fed[2 * k] < stop) stop = r->fed[2 * k];      // just after a read that has to be fed
        while (at < stop) { dyn_run(s, (int32_t)(stop - at)); int32_t k = mips_ran(s); if (k <= 0) break; at += (uint32_t)k; }       // the board ends a run when something comes due
        at = stop;
        if (k < r->nfed && at == r->fed[2 * k]) { uint32_t v = r->fed[2 * k + 1], n = v & 31; k++; if (n) s->r[n] = stub_fed[k - 1]; }
    }
    send_tiles(s); frame_ms[frame_n++][pass_n] = (float)((now() - t0) * 1e3);
}

int main(int argc, char **argv) {
    if (argc < 6) return 2;
    int core = atoi(argv[1]), prio = atoi(argv[2]); double secs = atof(argv[3]);
    cpu_set_t set; CPU_ZERO(&set); CPU_SET(core, &set); if (sched_setaffinity(0, sizeof set, &set)) perror("affinity");
    struct sched_param sp = { .sched_priority = prio };
    if (prio ? sched_setscheduler(0, SCHED_FIFO, &sp) : setpriority(PRIO_PROCESS, 0, -10)) perror("priority");
    alarm(170);                                         // a real-time loop would lock the core
    uint8_t *ram = dyn_alloc_ram(), *ram0 = malloc(MIPS_RAM_SIZE); dyn_init(); bool keep = getenv("KEEP"), count = getenv("COUNT"); if (count) count_open(); bool prof = getenv("PROF"); if (prof) prof_start();
    memcpy(dyn_idle, game_idle, sizeof game_idle);
    for (int w = 4; w + 1 < argc; w += 2) {
        static replay_t r; static mips_t start; static uint32_t page0[1 << 20];
        dyn_reset(); replay_open(&r, argv[w], argv[w + 1]);
        if (!replay_load_events(&r, argv[w])) { fprintf(stderr, "%s: no events.bin\n", argv[w]); return 1; }
        // where each fed value comes: once through with the interpreter
        mips_t *s = &r.cpu; uint32_t *at = malloc(8 * r.nfed + 8), nf = 0; stub_fed = malloc(8 * r.nfed + 8);
        memcpy(ram0, s->ram, MIPS_RAM_SIZE); free(s->ram); memcpy(ram, ram0, MIPS_RAM_SIZE); s->ram = ram;
        // tile memory: what the window reads before it writes there is what it had
        static uint8_t shadow[SHADOW_ALL] __attribute__((aligned(64))), shadow0[SHADOW_ALL], known[SHADOW_SIZE]; memset(shadow0, 0, sizeof shadow0); memset(known, 0, sizeof known); s->shadow = shadow;
        for (uint32_t i = 0; i < r.nio; i++) if (r.io[i].addr - SHADOW_BASE < SHADOW_SIZE) for (int b = 0; b < 4; b++) {
            uint32_t o = r.io[i].addr - SHADOW_BASE + (uint32_t)b; if (known[o] || !(r.io[i].mask >> (24 - 8 * b) & 0xff)) continue;
            known[o] = 1; if (r.io[i].rw == 'R') shadow0[o ^ 3] = (uint8_t)(r.io[i].data >> (24 - 8 * b));
        }
        memcpy(shadow, shadow0, sizeof shadow);
        stub_open(&r); s->io_read = stub_read; s->io_write = stub_write; s->skip_reads = stub_skip; start = *s; memcpy(page0, s->page, sizeof page0);
        for (uint32_t n = 0, seen = 0; n < r.insns; n++) {
            if (r.irq_at < r.nirq && r.irq[r.irq_at] == n) { r.irq_at++; mips_set_irq(s, CAUSE_IP2, true); mips_take_irq(s); }
            uint32_t i = mips_fetch(s, s->pc); mips_step(s);
            if (is_fed(i) && s->r[i >> 16 & 31] == (uint64_t)(int32_t)r.fed[seen++]) continue;     // Cause, as here: no need to stop for it
            if (is_fed(i)) { at[2 * nf] = n + 1; at[2 * nf + 1] = i >> 16 & 31; s->r[i >> 16 & 31] = stub_fed[nf] = (uint64_t)(int32_t)r.fed[seen - 1]; nf++; }
        }
        free(r.fed); r.fed = at; r.nfed = nf; uint32_t endpc = s->pc; uint64_t end[34]; memcpy(end, s->r, sizeof end);

        static uint8_t ram_ch[MIPS_RAM_SIZE >> 12], tile_ch[SHADOW_ALL / 4096 + 1]; memset(ram_ch, 0, sizeof ram_ch); memset(tile_ch, 0, sizeof tile_ch); if (count) count_all(PERF_EVENT_IOC_RESET);
        double used = 0, cold = 0, worst = 0; long passes = 0; uint32_t waited = 0, interp = 0, newblocks = 0, faults = 0, flushes = 0; int warmups = 0; bool warm = false; bool same = true; pass_n = 0;
#ifdef DYN_TRACE
        void dyn_mark(void); void dyn_print(void);
        for (int tried = 0; tried < 10; tried++) { warm |= tried == 8;
#else
        while (used < secs && pass_n < MAXPASSES) {
#endif
            uint32_t *page = s->page; bool all = !keep || !warm, tlb = all || s->tlb_changes != start.tlb_changes; *s = start; restore(shadow, shadow0, sizeof shadow, tile_ch, all);
            restore(ram, ram0, MIPS_RAM_SIZE, ram_ch, all);     // a write to a page of code discards its blocks
            s->page = page; if (tlb) memcpy(page, page0, sizeof page0); mips_set_fcr31(s, s->fcr31);
            dyn_stats.waited = dyn_stats.interpreted = 0; uint32_t blocks0 = dyn_stats.blocks, faults0 = dyn_stats.page_faults, flushes0 = dyn_stats.flushes;
#ifdef DYN_TRACE
            if (warm) { memset(&dyn_stats, 0, sizeof dyn_stats); dyn_mark(); dyn_mark(); pass(&r); dyn_mark(); dyn_print(); return 0; }
#endif
            prof_on = prof && warm; if (count && warm) count_all(PERF_EVENT_IOC_ENABLE);
            double a = now(); pass(&r); a = now() - a; prof_on = false; if (count) count_all(PERF_EVENT_IOC_DISABLE);
            same &= s->pc == endpc && !memcmp(end, s->r, sizeof end);
            if (!cold) cold = a;
            // not counted until a pass translates nothing: the restore writes to pages of code and data, which the first few times discards their blocks
            if (!warm && warmups < 16) { warmups++; warm = dyn_stats.blocks == blocks0; continue; }
            usleep((useconds_t)(a * 1e6 / 8));           // the game sleeps too; without it Linux stops a real-time thread for 50 ms in every second
            used += a; passes++; pass_n++; if (a > worst) worst = a;
            waited = dyn_stats.waited; interp = dyn_stats.interpreted; newblocks = dyn_stats.blocks - blocks0; faults = dyn_stats.page_faults - faults0; flushes = dyn_stats.flushes - flushes0;
        }
        if (prof) prof_report(argv[w]);
        for (uint32_t o = 0; o < MIPS_RAM_SIZE; o += 4096) if (!ram_ch[o >> 12] && memcmp(ram + o, ram0 + o, 4096)) same = false;     // KEEP missed one
        for (uint32_t o = 0; o < sizeof shadow; o += 4096) if (!tile_ch[o >> 12] && memcmp(shadow + o, shadow0 + o, sizeof shadow - o < 4096 ? sizeof shadow - o : 4096)) same = false;
        double frames = (double)r.insns / FRAME, done = r.insns - waited, t = used / (double)passes;
        printf("%-26s %s run %4.0f K a frame, %5.1f M/s, %6.2f ms a frame (worst %6.2f, first time %6.2f) | waits skipped %4.1f%%, interpreted %.2f%%, last pass: %u blocks translated, %u faults, %u flushes, after %d warm-ups\n", argv[w], same ? "ok " : "BAD",
               done / frames / 1e3, done / t / 1e6, t / frames * 1e3, worst / frames * 1e3, cold / frames * 1e3, 100.0 * waited / r.insns, 100.0 * interp / r.insns, newblocks, faults, flushes, warmups);
        printf("    %u interrupts, %u stops to feed a value\n", r.nirq, r.nfed);
        printf("    each frame, median (p95) of %ld passes:", pass_n);
        for (uint32_t f = 0; f < frame_n; f++) { qsort(frame_ms[f], (size_t)pass_n, sizeof(float), by_value); printf(" %.2f (%.2f)", (double)frame_ms[f][pass_n / 2], (double)frame_ms[f][pass_n * 95 / 100]); }
        printf(" ms\n");
        if (count) { printf("    a frame:"); for (int i = 0; i < NCOUNT; i++) { uint64_t v = 0; if (count_fd[i] >= 0 && read(count_fd[i], &v, 8) == 8) printf(" %.1f K %s,", (double)v / (double)passes / frames / 1e3, counters[i].name); } printf("\n"); }
        fflush(stdout); free(s->page); free(r.known); free(r.board); free((void *)(uintptr_t)s->prg); free((void *)(uintptr_t)s->bios); free(r.io); free(at); free(r.irq); free(stub_fed);
    }
    return 0;
}
