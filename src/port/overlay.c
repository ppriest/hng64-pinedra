// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "overlay.h"
#include "font.h"
#include "../host/link.h"
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { W = OVERLAY_W, H = OVERLAY_H, N = OVERLAY_FRAMES, GRAPH_TOP = 40, GRAPH_BOTTOM = H - 6, WHITE = 0xffff, YELLOW = 0xffe2, RED = 0xf8e3 };

// ---- the panel ----
static int mix(int from, int to, int a) { return (from * (16 - a) + to * a + 8) / 16; }
static void blend(uint16_t *p, unsigned c, int a)           // a: 0 to 16
{
    *p = (uint16_t)(mix(*p >> 11, (int)(c >> 11), a) << 11 | mix(*p >> 5 & 63, (int)(c >> 5 & 63), a) << 5 | mix(*p & 31, (int)(c & 31), a));
}
static int text(uint16_t *p, const font_t *f, int x, int y, unsigned c, const char *s)
{
    for (; *s; s++) {
        const char *k = strchr(FONT_CHARS, *s); if (!k) continue;
        const uint8_t *a = f->a + (k - FONT_CHARS) * f->w * f->h;
        for (int j = 0; j < f->h; j++) for (int i = 0; i < f->w && x + i < W; i++) if (a[j * f->w + i]) blend(&p[(y + j) * W + x + i], c, a[j * f->w + i]);
        x += f->step[k - FONT_CHARS];
    }
    return x;
}
static int height(float ms, float full) { int y = GRAPH_BOTTOM - 1 - (int)(ms / full * (GRAPH_BOTTOM - GRAPH_TOP)); return y < GRAPH_TOP ? GRAPH_TOP : y; }
static void line(uint16_t *p, const float *v, float full, unsigned c, int a)
{
    for (int i = 0, was = height(v[0], full); i < N; i++) {
        int y = height(v[i], full), lo = y < was ? y : was, hi = y < was ? was : y; was = y;
        for (int j = lo; j <= hi + 1 && j < GRAPH_BOTTOM; j++) blend(&p[j * W + (W - N) / 2 + i], c, a);
    }
}
void overlay_paint(uint16_t *p, const overlay_figures *f)
{
    char b[24]; float full = 24;
    for (int i = 0; i < W * H; i++) blend(&p[i], 0, 10);
    snprintf(b, sizeof b, "%.1f", (double)f->fps); int x = text(p, &LARGE, 6, 5, WHITE, b); text(p, &SMALL, x + 3, 5 + LARGE.h - SMALL.h, WHITE, "FPS");
    snprintf(b, sizeof b, "CPU %.1f", (double)f->cpu_ms); text(p, &SMALL, 6, 26, f->cpu_ms > f->wait_ms ? YELLOW : WHITE, b);
    snprintf(b, sizeof b, "WAIT %.1f", (double)f->wait_ms); text(p, &SMALL, 66, 26, f->cpu_ms > f->wait_ms ? WHITE : YELLOW, b);
    for (int i = 0; i < N; i++) blend(&p[height(f->frame, full) * W + (W - N) / 2 + i], WHITE, 5);
    line(p, f->cpu, full, WHITE, 8); line(p, f->ms, full, YELLOW, 16);
    for (int i = 0; i < N; i++) if (f->late[i]) for (int j = GRAPH_BOTTOM; j < GRAPH_BOTTOM + 3; j++) blend(&p[j * W + (W - N) / 2 + i], RED, 16);
}

// ---- the figures: the game's thread writes them, a frame at a time ----
static const float PERIOD = 16.2f;
static struct { float ms, cpu, wait, real; bool late, shown; } ring[256]; static atomic_uint made;
static atomic_bool shown, ending; static sem_t wake; static pthread_t thread; static bool running;
static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }

void overlay_frame(const port_times *t, bool on)
{
    static int64_t was;
    if (on != atomic_load(&shown)) { atomic_store(&shown, on); if (on) { was = 0; atomic_store(&made, 0); sem_post(&wake); } }
    if (!on) return;
    unsigned n = atomic_load(&made); int64_t a = now();
    if (was) {
        ring[n & 255].cpu = (float)t->cpu / 1e6f; ring[n & 255].wait = (float)t->waited / 1e6f; ring[n & 255].ms = (float)(t->cpu + t->waited) / 1e6f;
        ring[n & 255].real = (float)(a - was) / 1e6f; ring[n & 255].late = t->again || t->unseen; ring[n & 255].shown = !t->unseen; atomic_store(&made, n + 1);
    }
    was = a;
}
static void figures(overlay_figures *f)
{
    enum { HALF = 30 };                                     // frames, about half a second: the text changes so often
    static unsigned at; unsigned n = atomic_load(&made);
    if (n < at) { at = 0; memset(f, 0, sizeof *f); f->frame = PERIOD; }
    for (int i = 0; i < N; i++) {
        unsigned k = n - (unsigned)N + (unsigned)i; bool have = (int)k >= 0;
        f->ms[i] = have ? ring[k & 255].ms : 0; f->cpu[i] = have ? ring[k & 255].cpu : 0; f->late[i] = have && ring[k & 255].late;
    }
    if (n - at < HALF) return;
    float cpu = 0, wait = 0, real = 0, scenes = 0;
    for (unsigned k = n - HALF; k != n; k++) { cpu += ring[k & 255].cpu; wait += ring[k & 255].wait; real += ring[k & 255].real; scenes += ring[k & 255].shown; }
    f->cpu_ms = cpu / HALF; f->wait_ms = wait / HALF; f->frame = real / HALF; f->fps = real > 0 ? scenes * 1000 / real : 0; at = n;
}

// ---- the panel in the core ----
static uint16_t panel[W * H];
// The core takes the address once a frame, before the first line, so a copy may be
// written from the vblank on in which the other one was taken
static void show_panel(overlay_figures *f)
{
    enum { COPY = 0x8000 }; unsigned k = 0;
    for (uint16_t count = link_vblanks(); atomic_load(&shown) && !atomic_load(&ending);) {
        if (link_vblanks() == count) { usleep(500); continue; }
        count = link_vblanks(); figures(f); memset(panel, 0, sizeof panel); overlay_paint(panel, f);
        uint32_t to = LINK_PANEL + (k ^= 1) * COPY; memcpy(link_store(to), panel, sizeof panel); link_flush(); *link_ctrl(0x8010) = to | 1;      // again every time: a reset turns it off
    }
    *link_ctrl(0x8010) = 0; link_flush();
}

static void *run(void *x)
{
    static overlay_figures f; f.frame = PERIOD; (void)x;
    while (!atomic_load(&ending)) { sem_wait(&wake); if (*link_ctrl(0x8014) & 1) show_panel(&f); }      // a core without a panel shows nothing
    return 0;
}
bool overlay_start(int cpu, int priority)
{
    sem_init(&wake, 0, 0); if (pthread_create(&thread, 0, run, 0)) { perror("overlay"); return false; }
    running = true; cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s); pthread_setaffinity_np(thread, sizeof s, &s);
    struct sched_param p = { .sched_priority = priority }; if (pthread_setschedparam(thread, SCHED_FIFO, &p)) fprintf(stderr, "overlay: no priority\n");
    return true;
}
void overlay_stop(void) { if (!running) return; atomic_store(&ending, true); atomic_store(&shown, false); sem_post(&wake); pthread_join(thread, 0); running = false; }
