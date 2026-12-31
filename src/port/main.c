// SPDX-License-Identifier: GPL-3.0-or-later
//   hng64 <set> <folder of its ROM images> [options]          with the core loaded. The set by MAME's name, the images from tools/rom_images.py
// -t <s>: end after so many seconds. -l <file>: a line a frame, ns: running, waiting for the 3D, for the vblank; vblanks missed; uploads, vblanks and late 3D pictures so far
// -c <MHz>: the VR4300's clock, 100 (the board's, unless given) or 50 (MAME's, to compare with it)
// -g <cgroup>: the game's thread goes there, a threaded cpuset partition that has CPU 0 alone (bench/port_on_board.sh)
// PND_SPLASH=0: without the start animation, 1: with it every time. Otherwise it plays once after a core load, unless Pinedra Collection's setting is off
// PND_TV_GAME=0: the TV is not asked for its game mode. Without it Pinedra Collection's setting counts
// PND_HUD=1: with the performance overlay from the start. F9 turns it on and off
// Ends with 0 for Quit or a signal, 75 when another core was loaded.
#define _GNU_SOURCE
#include "input.h"
#include "overlay.h"
#include "port.h"
#include "version.h"
#include "../host/link.h"
#include "../host/send.h"
#include "../host/tv.h"
#include "../mips/dynarec.h"
#include "../sound/thread.h"
#include "../splash/play.h"
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

enum { GAME_CPU = 0, SOUND_CPU = 1, GAME_PRIORITY = 10, SOUND_PRIORITY = 5, OVERLAY_PRIORITY = 1, NVRAM = 0x4000, MB = 1 << 20 };
static volatile sig_atomic_t stop; static void on_signal(int s) { (void)s; stop = 1; }
static char dir[400]; static const game_t *game;

// ---- the ROM images, read by a thread while the animation plays ----
static uint8_t *file(const char *name, size_t want, uint8_t *to) {      // to 0: into memory of its own
    char p[512]; snprintf(p, sizeof p, "%s/%s", dir, name); int f = open(p, O_RDONLY | O_CLOEXEC); struct stat st;
    if (f < 0 || fstat(f, &st)) { perror(p); if (f >= 0) close(f); return 0; }
    if ((size_t)st.st_size != want) { fprintf(stderr, "%s: %ld bytes, not %zu\n", p, (long)st.st_size, want); close(f); return 0; }
    if (!to && !(to = aligned_alloc(4096, (want + 4095) & ~(size_t)4095))) { perror(p); close(f); return 0; }
    posix_fadvise(f, 0, 0, POSIX_FADV_SEQUENTIAL);
    for (size_t k = 0; k < want;) { size_t part = want - k < MB ? want - k : MB; ssize_t n = stop ? -1 : read(f, to + k, part); if (n <= 0) { if (!stop) perror(p); close(f); return 0; } k += (size_t)n; }
    posix_fadvise(f, 0, 0, POSIX_FADV_DONTNEED); close(f); return to;
}
static uint8_t *swapped(uint8_t *p, size_t n) { if (p) for (uint32_t *w = (uint32_t *)(void *)p, *e = w + n / 4; w < e; w++) *w = __builtin_bswap32(*w); return p; }
static port_roms roms; static bool loaded;
static void *load(void *x) {
    (void)x; struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
    roms = (port_roms){ swapped(file("prg.bin", MIPS_PRG_SIZE, 0), MIPS_PRG_SIZE), swapped(file("bios.bin", MIPS_BIOS_SIZE, 0), MIPS_BIOS_SIZE), file("samples.bin", 16 * MB, 0), file("iomcu.bin", 0x10000, 0) };
    size_t n = (size_t)(game->scrtile + game->sprtile + game->textures + game->verts) * MB;
    loaded = roms.prg && roms.bios && roms.samples && roms.mcu && file("video.bin", n, link_store(LINK_ROMS)); link_flush(); clock_gettime(CLOCK_MONOTONIC, &b);
    if (loaded) printf("ROM images: %zu MB in %.1f s\n", (n + MIPS_PRG_SIZE) / MB + 16, (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9);
    return 0;
}

// ---- NVRAM: written by a thread of its own, as the card can take long ----
static uint8_t saved[NVRAM], going[NVRAM]; static atomic_int save, saving = 1; static pthread_t saver;
static void write_nvram(void) {
    char p[512], q[520]; snprintf(p, sizeof p, "%s/nvram.sav", dir); snprintf(q, sizeof q, "%s.new", p);
    int f = open(q, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (f < 0) { perror(q); return; }
    bool ok = write(f, going, sizeof going) == sizeof going && !fsync(f); close(f); if (!ok || rename(q, p)) perror(p);
}
static void *save_thread(void *x) { (void)x; while (atomic_load(&saving)) { usleep(200000); if (atomic_load(&save)) { write_nvram(); atomic_store(&save, 0); } } return 0; }
static void check_nvram(void) {
    machine_t *m = &port_system->m; if (!m->nvram_dirty || atomic_load(&save)) return;
    m->nvram_dirty = false; if (!memcmp(saved, m->nvram, sizeof saved)) return;
    memcpy(saved, m->nvram, sizeof saved); memcpy(going, saved, sizeof going); atomic_store(&save, 1);
}
static void load_nvram(void) {
    static const char *const NAMES[] = { "nvram.sav", "nvram.bin" };    // the second: what a new board has. Without it, zeros
    for (int i = 0; i < 2; i++) {
        char p[512]; snprintf(p, sizeof p, "%s/%s", dir, NAMES[i]); FILE *f = fopen(p, "rb"); if (!f) continue;
        bool ok = fread(saved, 1, sizeof saved, f) == sizeof saved; fclose(f); if (ok) return;
        fprintf(stderr, "%s: short\n", p); memset(saved, 0, sizeof saved);
    }
}

static void place(int cpu) { cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s); if (sched_setaffinity(0, sizeof s, &s)) perror("affinity"); }
static void join(const char *group) {
    char p[512]; snprintf(p, sizeof p, "%s/cgroup.threads", group); FILE *f = fopen(p, "w");
    if (!f || fprintf(f, "%ld", syscall(SYS_gettid)) < 0 || fclose(f)) perror(p);
}
// The TV's game mode is asked for beside the game: that takes some frames' time. Main may still be at the video in the first second
static pthread_t tv; static int64_t started;
static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static void *tv_thread(void *x) {
    while (!stop && now() - started < 1500000000) usleep(50000);
    if (!stop && tv_game_wanted() && tv_game()) printf("the TV is asked for its game mode\n");
    return x;
}
static void tv_start(void) {
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 0x10000);       // mlockall takes all of a stack
    if (pthread_create(&tv, &a, tv_thread, 0)) tv = 0;
    pthread_attr_destroy(&a);
}
static void tv_end(bool ours) { stop = 1; if (tv) pthread_join(tv, 0); if (ours) tv_restore(); }     // without our core the packet is the next program's
static int up(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
static void show(const char *what, const port_times *t, int all, int k) {
    double *v = malloc((size_t)all * sizeof *v); int n = 0; if (!v) return;
    for (int i = 0; i < all; i++) if (k < 3 || !t[i].again) v[n++] = (double)(k == 0 ? t[i].cpu : k == 1 ? t[i].waited : k == 2 ? t[i].vblank : t[i].answer) / 1e6;
    if (!n) { free(v); return; }
    qsort(v, (size_t)n, sizeof *v, up); printf("%-24s p50 %6.2f  p95 %6.2f  p99 %6.2f  p99.9 %6.2f  max %6.2f ms\n", what, v[n / 2], v[(int)(n * 0.95)], v[(int)(n * 0.99)], v[(int)(n * 0.999)], v[n - 1]); free(v);
}

int main(int c, char **v) {
    for (unsigned i = 0; c > 1 && i < sizeof GAMES / sizeof *GAMES; i++) if (!strcmp(v[1], GAMES[i].name)) game = &GAMES[i];
    if (!game || c < 3) {
        if (c > 1 && !game) fprintf(stderr, "%s: not a set this runs\n", v[1]);
        fprintf(stderr, "usage: %s <set> <folder of its ROM images> [options]\nsets:", v[0]);
        for (unsigned i = 0; i < sizeof GAMES / sizeof *GAMES; i++) fprintf(stderr, " %s", GAMES[i].name);
        fprintf(stderr, "\n"); return 2;
    }
    started = now(); snprintf(dir, sizeof dir, "%s", v[2]); int secs = 0, code = 0; uint32_t mhz = 100; const char *log = 0, *group = 0;
    for (int i = 3; i + 1 < c; i += 2) { if (!strcmp(v[i], "-t")) secs = atoi(v[i + 1]); else if (!strcmp(v[i], "-l")) log = v[i + 1]; else if (!strcmp(v[i], "-g")) group = v[i + 1]; else if (!strcmp(v[i], "-c")) mhz = (uint32_t)atoi(v[i + 1]); }
    if (mhz != 50 && mhz != 100) { fprintf(stderr, "-c: 50 or 100\n"); return 2; }
    setvbuf(stdout, 0, _IOLBF, 0); signal(SIGTERM, on_signal); signal(SIGINT, on_signal); signal(SIGHUP, on_signal); port_stop = &stop;
    load_nvram(); place(SOUND_CPU); if (!link_open(0x40000)) return 1;
    pthread_t loader; if (pthread_create(&saver, 0, save_thread, 0) || pthread_create(&loader, 0, load, 0)) { perror("thread"); return 1; }
    if (group) join(group);     // CPU 0 is the group's alone; out again after it, for the threads made below inherit the group
    place(GAME_CPU); int end = splash_play(&stop); if (end >= 0) stop = 1;
    if (group) { char out[512]; snprintf(out, sizeof out, "%s/..", group); join(out); }
    place(SOUND_CPU); pthread_join(loader, 0); if (end >= 0 || stop) { link_close(); return end > 0 ? end : 0; }
    if (!loaded || !port_open(game, &roms)) { link_close(); return 1; }
    tv_start();
    if (!port_reset(saved, mhz, SOUND_CPU, SOUND_PRIORITY) || !overlay_start(SOUND_CPU, OVERLAY_PRIORITY)) { tv_end(true); return 1; }
    if (group) join(group);
    place(GAME_CPU); struct sched_param sp = { .sched_priority = GAME_PRIORITY }; if (sched_setscheduler(0, SCHED_FIFO, &sp)) perror("priority");
    mlockall(MCL_CURRENT);
    int room = secs ? secs * 62 + 62 : 10 * 60 * 62, n = 0, resets = 0, good = -1; uint32_t missed = 0, passes = 0, due = 0, skipped = 0; port_times *t = calloc((size_t)room, sizeof *t); struct { uint32_t uploads, late; } *more = calloc((size_t)room, sizeof *more);
    while (!stop && !(secs && n >= secs * 61)) {
        port_times *x = &t[n % room];
        if (!port_frame(x)) {
            if (stop) break;
            if (port_system->cpu.stop) { fprintf(stderr, "the program stopped at %08X: %s\n", (unsigned)port_system->cpu.pc, port_system->cpu.stop); code = 1; break; }
            if (!link_session() || n == good) { code = 75; break; }     // not our core any more, or one that shows nothing
            memcpy(saved, port_system->m.nvram, sizeof saved);
            struct sched_param no = { 0 }; sched_setscheduler(0, SCHED_OTHER, &no);
            if (!port_reset(saved, mhz, SOUND_CPU, SOUND_PRIORITY)) { code = 1; break; }
            sched_setscheduler(0, SCHED_FIFO, &sp); resets++; good = n; continue;
        }
        more[n % room].uploads = send_stats.uploads; more[n % room].late = *link_ctrl(0x8008); missed += x->missed;
        uint32_t p = *link_ctrl(0x800c); if (n) { due += (uint16_t)(p - passes); skipped += (uint16_t)((p >> 16) - (passes >> 16)); } passes = p; n++;
        overlay_frame(x, input_overlay()); if (input_quit()) break;
        if (n % 60 == 0) check_nvram();
    }
    struct sched_param no = { 0 }; sched_setscheduler(0, SCHED_OTHER, &no);
    tv_end(code != 75 && !link_lost()); thread_stats s; thread_get(&s); thread_stop(); overlay_stop(); while (atomic_load(&save)) usleep(10000);
    check_nvram(); while (atomic_load(&save)) usleep(10000);
    atomic_store(&saving, 0); pthread_join(saver, 0);
    int k = n < room ? n : room; printf("runtime " PORT_VERSION ", %s at %u MHz: %d frames, %u vblanks missed, %d resets\n", game->name, (unsigned)(port_system->cfg.clock / 1000000), n, (unsigned)missed, resets);
    if (k) { show("running", t, k, 0); show("waiting for the 3D", t, k, 1); show("waiting for the vblank", t, k, 2); show("vblank to answer", t, k, 3);
        int again = 0, unseen = 0; for (int i = 1; i < k; i++) { again += (int)t[i].again; unseen += t[i].unseen; }
        printf("%d pictures shown again, %d came too late to be shown\n", again, unseen); }
    printf("sound: %u steps of 8 ms, %.1f%% of a CPU, %.2f ms at most, %u dry, %u late, %u lost, least queued %d us, output %s\n", s.steps, s.made ? (double)s.cpu * 48000 / 1e7 / (double)s.made : 0, (double)s.worst / 1e6, s.dry, s.late, s.lost, s.queue_min, s.output ? "plays" : "DOES NOT PLAY");
    printf("sent: %u uploads, %u lines, %u copies of %u words, %u writes, %u waits\n", (unsigned)send_stats.uploads, (unsigned)send_stats.lines, (unsigned)send_stats.copies, (unsigned)send_stats.copied, (unsigned)send_stats.writes, (unsigned)send_stats.waits);
    printf("core: status %016llx, %u vblanks with the 3D late, %u lines late, unknown command %s\ncore's picture lines (from f43a939 on, 0 before): %u begun late, %u not drawn\n", (unsigned long long)link_status(), (unsigned)(*link_ctrl(0x8008) & 0xffff), (unsigned)(*link_ctrl(0x8008) >> 16), *link_ctrl(0x1c) & 2 ? "YES" : "no", (unsigned)due, (unsigned)skipped);
    if (log) { FILE *o = fopen(log, "w"); if (o) { for (int i = 0; i < k; i++) fprintf(o, "%lld %lld %lld %u %u %u %u\n", (long long)t[i].cpu, (long long)t[i].waited, (long long)t[i].vblank, (unsigned)t[i].missed, (unsigned)more[i].uploads, (unsigned)(more[i].late & 0xffff), (unsigned)(more[i].late >> 16)); fclose(o); } }
    link_close(); return code;
}
