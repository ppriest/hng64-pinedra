// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "thread.h"
#include "resample.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

// Steps of 8 ms: shorter ones cost more, at 1 ms a sixth of all in the heaviest music, and so does each write to the driver
enum { MS = 32000, STEP = 8 * MS, RING = 1024, BYTES_MS = 192, SPACE = 2 * MS, LOOK = 8, FRAMES = STEP / MS * 48 + 64 };
static snd_event ring[RING]; static atomic_uint head, tail, answers; static _Atomic int64_t emu; static atomic_int quit, hurry;
static pthread_t thread; static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; static bool running;
static thread_stats st, given; static atomic_uint lost;     // given: under the lock
static int fd = -1, target; static resampler rs; static int16_t last[2]; static uint16_t mail[2];
static int64_t offset, seen_t, seen_tick, least; static int turns;

static int64_t clock_ns(clockid_t c) { struct timespec t; clock_gettime(c, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static void nap(int64_t ns) { struct timespec t = { ns / 1000000000, ns % 1000000000 }; nanosleep(&t, 0); }

void thread_post(const snd_event *e) {
    unsigned h = atomic_load_explicit(&head, memory_order_relaxed);
    for (int i = 0; h - atomic_load_explicit(&tail, memory_order_acquire) == RING; i++) { if (i == 100) { atomic_fetch_add(&lost, 1); return; } atomic_store(&hurry, 1); nap(200000); }
    ring[h % RING] = *e; atomic_store_explicit(&head, h + 1, memory_order_release);
    if (e->what == SND_OFF) for (int i = 0; i < 1000 && atomic_load_explicit(&tail, memory_order_acquire) != h + 1; i++) { atomic_store(&hurry, 1); nap(200000); }
}
void thread_time(int64_t t) { atomic_store_explicit(&emu, t, memory_order_release); }
void thread_answer(uint16_t from[2]) { uint32_t v = atomic_load_explicit(&answers, memory_order_acquire); from[0] = (uint16_t)(v >> 16); from[1] = (uint16_t)v; }
static void answer(void) { uint16_t f[2]; snd_mail(mail, f); atomic_store_explicit(&answers, (uint32_t)f[0] << 16 | f[1], memory_order_release); }

// The board runs at the pace of the audio, the machine at its own, a frame at once. offset puts the machine's time on
// the board's clock: far enough behind that a step never passes what the machine has done, and no further than needed
static void follow(int64_t end) {
    int64_t ahead = atomic_load_explicit(&emu, memory_order_acquire) + offset - end;
    if (ahead < 0) { offset -= ahead; ahead = 0; }
    if (ahead < least) least = ahead;
    if (ahead > st.ahead) st.ahead = ahead;
    if (++turns == 64) {                        // half a second
        if (least > 50 * MS) offset -= least; else if (least > MS) offset -= MS;
        turns = 0; least = INT64_MAX;
    }
}
static int step(int16_t *out) {
    int64_t end = snd_time() + STEP; follow(end); bool now_all = atomic_exchange(&hurry, 0);
    unsigned t = atomic_load_explicit(&tail, memory_order_relaxed), h = atomic_load_explicit(&head, memory_order_acquire);
    for (; t != h; t++) {
        snd_event e = ring[t % RING]; int64_t at = e.t + offset, gap = e.t - seen_t, now = snd_time();
        // the mailbox holds one command: events keep the distance they had
        if (gap > SPACE || gap < 0) gap = SPACE;
        if (now_all && gap > SPACE / 8) gap = SPACE / 8;
        if (at < seen_tick + gap || now_all) at = seen_tick + gap;
        if (at >= end && !now_all) break;
        if (at < now) { st.late += at < now - MS; at = now; }
        snd_run(at, false); memcpy(mail, e.mail, sizeof mail); snd_event_now(&e);
        seen_t = e.t; seen_tick = at; atomic_store_explicit(&tail, t + 1, memory_order_release);
    }
    if (end < snd_time()) end = snd_time();
    snd_run(end, true); answer();
    const int32_t *s; int n = snd_take(&s), k = 0;
    for (int i = 0; i < n; i += RS_IN / 2) { int part = n - i < RS_IN / 2 ? n - i : RS_IN / 2; k += rs_run(&rs, s + 2 * i, part, out + 2 * k); if (k + RS_IN * 160 / 147 / 2 + 2 > 8 * FRAMES) break; }
    if (k) memcpy(last, out + 2 * k - 2, 4);
    return k;
}

// bytes the core has still to play, as the kernel's driver reports them; -1: no answer
static int queued(void) {
    char m[96]; const char *p; int f = open("/dev/MrAudio", O_RDONLY | O_CLOEXEC); if (f < 0) return -1;
    ssize_t n = read(f, m, sizeof m - 1); close(f); if (n <= 0) return -1;
    m[n] = 0; p = strstr(m, "len:"); return p ? atoi(p + 4) : -1;
}
static void put(const int16_t *s, int frames) {
    const char *p = (const char *)s; size_t left = (size_t)frames * 4;
    while (fd >= 0 && left) { ssize_t n = write(fd, p, left); if (n < 0 && errno == EINTR) continue; if (n <= 0) { close(fd); fd = -1; } else { p += n; left -= (size_t)n; } }
}
static const thread_stats none = { .queue_min = 1 << 30 };
static void add(thread_stats *a, const thread_stats *b) {
    a->steps += b->steps; a->dry += b->dry; a->late += b->late; if (b->output >= 0) a->output = b->output; a->cpu += b->cpu; a->made += b->made;
    if (b->queue_min < a->queue_min) a->queue_min = b->queue_min;
    if (b->worst > a->worst) a->worst = b->worst;
    if (b->ahead > a->ahead) a->ahead = b->ahead;
}
// The clock paces the steps: due is when the queue will be down to the target. Asking the driver costs CPU, so the
// true level puts due right only every LOOK steps
static void *run(void *a) {
    static int16_t out[2 * 8 * FRAMES]; const int64_t full = target * 1000000LL / BYTES_MS; int64_t due; int was = -1, wrote = 0; (void)a;
    memset(out, 0, sizeof out); put(out, target / 4); due = clock_ns(CLOCK_MONOTONIC); nap(2000000);    // a core that has played nothing skips to the first write it sees
    for (unsigned turn = 0; !atomic_load(&quit); turn++) {
        int64_t c = clock_ns(CLOCK_THREAD_CPUTIME_ID), t = clock_ns(CLOCK_MONOTONIC), s; int n;
        if (turn % LOOK == 0) {
            int q = fd < 0 ? -1 : queued(); t = clock_ns(CLOCK_MONOTONIC);
            // a queue that has only grown is not being played: the clock alone then
            st.output = q >= 0 && (was < 0 || q < was + wrote);
            if (st.output) { int64_t over = (q - target) * 1000000LL / BYTES_MS; due = t + (over < full ? over : full); }
            was = q; wrote = 0;
        } else st.output = -1;
        while (due > t && !atomic_load(&hurry)) { nap(due - t < 1000000 ? due - t : due - t > 2000000 ? due - t - 1000000 : 1000000); t = clock_ns(CLOCK_MONOTONIC); }
        s = clock_ns(CLOCK_MONOTONIC); int left = (int)((full - (s - due)) / 1000);
        if (left <= 0) { left = 0; st.dry++; due = s - full; }
        if (left < st.queue_min) st.queue_min = left;
        n = step(out); put(out, n); wrote += n * 4; st.made += n; due += n * 1000000000LL / 48000;
        s = clock_ns(CLOCK_MONOTONIC) - s; if (s > st.worst) st.worst = s;
        st.steps++; st.cpu += clock_ns(CLOCK_THREAD_CPUTIME_ID) - c;
        pthread_mutex_lock(&lock); add(&given, &st); pthread_mutex_unlock(&lock); st = none;
    }
    // the core holds the last sample
    for (int i = 0; i < 240; i++) { out[2 * i] = (int16_t)(last[0] * (239 - i) / 240); out[2 * i + 1] = (int16_t)(last[1] * (239 - i) / 240); }
    put(out, 240); return 0;
}

void thread_get(thread_stats *s) { pthread_mutex_lock(&lock); *s = given; given = none; pthread_mutex_unlock(&lock); s->lost = atomic_exchange(&lost, 0); }
bool thread_start(int cpu, int priority, int queue_us) {
    pthread_attr_t a; struct sched_param p = { .sched_priority = priority }; int e; (void)cpu;
    atomic_store(&quit, 0); atomic_store(&hurry, 0); atomic_store(&head, 0); atomic_store(&tail, 0); atomic_store(&emu, 0); mail[0] = mail[1] = 0; answer();
    offset = snd_time(); seen_t = 0; seen_tick = snd_time(); least = INT64_MAX; turns = 0; st = given = none; target = queue_us * BYTES_MS / 1000;
    const int32_t *s; snd_take(&s); rs_init(&rs);
#ifdef __linux__
    if ((fd = open("/dev/MrAudio", O_WRONLY | O_CLOEXEC)) < 0) perror("/dev/MrAudio");
#endif
    pthread_attr_init(&a);
#ifdef __linux__
    if (cpu >= 0) { cpu_set_t c; CPU_ZERO(&c); CPU_SET(cpu, &c); pthread_attr_setaffinity_np(&a, sizeof c, &c); }
#endif
    if (priority) { pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED); pthread_attr_setschedpolicy(&a, SCHED_FIFO); pthread_attr_setschedparam(&a, &p); }
    e = pthread_create(&thread, &a, run, 0); pthread_attr_destroy(&a);
    if (e) { fprintf(stderr, "sound: no thread: %s\n", strerror(e)); if (fd >= 0) close(fd); fd = -1; }
    return running = !e;
}
void thread_stop(void) { if (!running) return; atomic_store(&quit, 1); pthread_join(thread, 0); if (fd >= 0) close(fd); fd = -1; running = false; }
