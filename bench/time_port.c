// SPDX-License-Identifier: GPL-3.0-or-later
// The port's time on the board, without the core:
//   time_port <set> <folder: prg, bios, samples, iomcu, nvram, inputs.bin> [frames] [cgroup of the isolated CPU 0]
// It runs as src/port/main.c has it, in real time, with MAME's recorded inputs, and what stands in for the core takes every command at once. The ring is in ordinary memory, so
// writing it costs less here, or more, than the core's. PROF=<frame>: samples of the pc from that frame on, for bench/prof.py, on stderr.
// FROM=<frame>: the figures from there on only, with the CPU's counters. FRAMES=<file>: a line a frame, ms
#define _GNU_SOURCE
#include "../src/port/port.h"
#include "../src/host/link.h"
#include "../src/host/send.h"
#include "../src/mips/dynarec.h"
#include "../src/sound/thread.h"
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#ifdef __arm__
#include "prof.h"
#include "counters.h"
#endif

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static uint8_t *window; static int64_t start;
static void core(void) {
    uint32_t *c = (uint32_t *)(void *)(window + LINK_CTRL - LINK_BASE), t = c[0x30 / 4]; c[0x38 / 4] = t & 0xfffff; c[0x3c / 4] = t >> 20; c[0x1000 / 4] = 0x7fffffff;
    uint32_t v = port_system ? port_system->m.vblanks : 0; c[0x8000 / 4] = (v & 0xffff) * 0x10001u; c[0x8004 / 4] = v & 0xffff;
    if (start) c[0x2008 / 4] = (uint32_t)((now() - start) / 16220160) & 0xffff;
}
static void *load(const char *dir, const char *name, size_t want, size_t *size) {
    char p[400]; snprintf(p, sizeof p, "%s/%s", dir, name); FILE *f = fopen(p, "rb"); if (!f) { if (!want) return calloc(1, 0x4000); perror(p); exit(1); }
    fseek(f, 0, SEEK_END); size_t n = (size_t)ftell(f); rewind(f); void *b = malloc(n + 16); if (!b || fread(b, 1, n, f) != n || (want > 1 && n != want)) { fprintf(stderr, "%s: %zu bytes\n", p, n); exit(1); } fclose(f); if (size) *size = n; return b;
}
static uint8_t *words(uint8_t *p, uint32_t n) { for (uint32_t *w = (uint32_t *)(void *)p; n; n -= 4, w++) *w = __builtin_bswap32(*w); return p; }
typedef struct { int64_t t; uint8_t kind, n, v, no[5]; } input_t; static input_t *input; static size_t ninput, ii; static uint8_t in[8], an[8];
static void play(void *x, uint64_t to) {
    system_t *s = port_system; (void)x; int64_t t = (int64_t)(to * 8 / (s->cfg.clock / 1000000));
    for (; ii < ninput && input[ii].t <= t; ii++) if (input[ii].kind == 1) in[input[ii].n & 7] = input[ii].v; else an[input[ii].n & 7] = input[ii].v;
    memcpy(s->io.in, in, 8); memcpy(s->io.analog, an, 8);
}
static int up(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }

int main(int c, char **v) {
    if (c < 3) return 2;
    const game_t *g = 0; for (unsigned i = 0; i < sizeof GAMES / sizeof *GAMES; i++) if (!strcmp(v[1], GAMES[i].name)) g = &GAMES[i];
    if (!g) return 2;
    const char *d = v[2]; int frames = c > 3 ? atoi(v[3]) : 3600; size_t n;
    port_roms r = { words(load(d, "prg.bin", MIPS_PRG_SIZE, 0), MIPS_PRG_SIZE), words(load(d, "bios.bin", MIPS_BIOS_SIZE, 0), MIPS_BIOS_SIZE), load(d, "samples.bin", 0x1000000, 0), load(d, "iomcu.bin", 0x10000, 0) };
    uint8_t *nv = load(d, "nvram.bin", 0, 0); input = load(d, "inputs.bin", 1, &n); ninput = n / sizeof *input; memset(in, 0xff, 8);
    window = calloc(1, LINK_DATA + LINK_DATA_SIZE - LINK_BASE); uint32_t *k = (uint32_t *)(void *)(window + LINK_CTRL - LINK_BASE); k[0x10 / 4] = k[0xc4 / 4] = LINK_TAG; k[0x14 / 4] = 1;
    memset(window + LINK_RING - LINK_BASE, 0, 0x100000); memset(window + LINK_DATA - LINK_BASE, 0, LINK_DATA_SIZE);
    cpu_set_t s; CPU_ZERO(&s); CPU_SET(1, &s); sched_setaffinity(0, sizeof s, &s);
    if (!link_attach(window, 0x40000, core) || !port_open(g, &r) || !port_reset(nv, 100, 1, 5)) return 3;
    port_system->before_mcu = play;
    if (c > 4) { char p[400]; snprintf(p, sizeof p, "%s/cgroup.threads", v[4]); FILE *f = fopen(p, "w"); if (!f || fprintf(f, "%ld", syscall(SYS_gettid)) < 0 || fclose(f)) perror(p); }
    CPU_ZERO(&s); CPU_SET(0, &s); if (sched_setaffinity(0, sizeof s, &s)) perror("affinity");
    struct sched_param sp = { .sched_priority = 10 }; if (sched_setscheduler(0, SCHED_FIFO, &sp)) perror("priority");
    mlockall(MCL_CURRENT); float *ms = calloc((size_t)frames, sizeof *ms), *all = calloc((size_t)frames, sizeof *all); uint32_t missed = 0; int f = 0; port_times t; start = now(); int from = getenv("FROM") ? atoi(getenv("FROM")) : 0; uint32_t blocks0 = 0, faults0 = 0, interp0 = 0, entries0 = 0;
#ifdef __arm__
    if (from) count_open();
#endif
    for (; f < frames; f++) {
#ifdef __arm__
        if (getenv("PROF") && f == atoi(getenv("PROF"))) { prof_start(); prof_on = true; }
        if (from && f == from) { count_all(PERF_EVENT_IOC_ENABLE); missed = 0; blocks0 = dyn_stats.blocks; faults0 = dyn_stats.page_faults; interp0 = dyn_stats.interpreted; entries0 = dyn_stats.entries; }
#endif
        if (!port_frame(&t)) { printf("%s: ends at %d: %s\n", g->name, f, port_system->cpu.stop ? port_system->cpu.stop : "?"); break; } ms[f] = (float)t.cpu / 1e6f; missed += t.missed; }
#ifdef __arm__
    if (from) count_all(PERF_EVENT_IOC_DISABLE);
    if (getenv("PROF")) { prof_report(g->name); fprintf(stderr, "\n"); }
    printf("    %u entries, %u interpreted, %u blocks, %u idles, %u faults\n", dyn_stats.entries - entries0, dyn_stats.interpreted - interp0, dyn_stats.blocks - blocks0, dyn_stats.idles, dyn_stats.page_faults - faults0);
    if (from) count_print(f - from);
#endif
    double secs = (double)(now() - start) / 1e9; thread_stats a; thread_get(&a); thread_stop();
    if (getenv("FRAMES")) { FILE *o = fopen(getenv("FRAMES"), "w"); if (o) { for (int i = 0; i < f; i++) fprintf(o, "%.3f\n", (double)ms[i]); fclose(o); } }
    if (from) { ms += from; f -= from; double sum = 0; for (int i = 0; i < f; i++) sum += (double)ms[i]; printf("    from frame %d: mean %.3f ms a frame\n", from, sum / f); }
    memcpy(all, ms, (size_t)f * sizeof *ms); int over = 0; for (int i = 0; i < f; i++) over += ms[i] > 16.2f;
    qsort(all, (size_t)f, sizeof *all, up); int e = f ? f - 1 : 0;
    printf("%s: %d frames in %.1f s, %u vblanks missed; ms a frame: p50 %.2f p95 %.2f p99 %.2f max %.2f, %d over a frame; %u uploads\n    sound %.1f%% of CPU 1, %.2f ms the longest step, %u dry, %u late, %u lost, least queued %d us, output %d\n    each 300 frames, p50/max:",
        g->name, f, secs, missed, all[e / 2], all[(int)(e * .95)], all[(int)(e * .99)], all[e], over, send_stats.uploads, a.made ? (double)a.cpu * 48000 / 1e7 / (double)a.made : 0, (double)a.worst / 1e6, a.dry, a.late, a.lost, a.queue_min, a.output);
    for (int i = 0; i + 300 <= f; i += 300) { memcpy(all, ms + i, 300 * sizeof *ms); qsort(all, 300, sizeof *all, up); printf(" %.1f/%.0f", all[150], all[299]); }
    printf("\n"); return f + from != frames;
}
