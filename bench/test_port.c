// SPDX-License-Identifier: GPL-3.0-or-later
// The port (src/port) on a model of the core, in real time, with 61.65 vblanks a second:
//   test_port inputs                    what pads, sticks, keys and the mouse give at the I/O MCU's ports
//   test_port <set> [frames] [slow|uneven]     the set played with MAME's recorded inputs; slow: with frames of up to 70 ms now and then, and pauses; uneven: every second frame takes 13 ms more. What the ring brings the model has to be what the game wrote; the sound
//                                       is on its thread. Then the OSD's reset, and the game again
#include "../src/port/port.h"
#include "../src/port/input.h"
#include "../src/host/link.h"
#include "../src/host/send.h"
#include "../src/sound/thread.h"
#include "core_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#endif

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static int64_t start; static void tick(int steps) {                    // what was sent before a vblank the core has read before it
    uint32_t v = start ? (uint32_t)((now() - start) / 16220160) & 0xffff : *link_ctrl(0x2008); if (v != *link_ctrl(0x2008)) for (int i = 0; i < 2000; i++) model_step();
    *link_ctrl(0x2008) = v; for (int i = 0; i < steps; i++) model_step();
}
static void idle(void) { tick(400); }

// ---- the inputs
static uint32_t events; static uint8_t in[8], an[8]; static int wrong;
static void event(unsigned type, uint32_t v) { volatile uint32_t *e = link_ctrl(0x2800 + 8 * (events & 255)); e[0] = v; e[1] = (events & 0xffff) << 16 | type << 12; *link_ctrl(0x2000) = ++events; }
static void expect(const char *what, inputs_t kind, int port, int value) {      // port 0-7: IN, 8-15: AN; all others at rest, but for the guns
    input_poll(kind, in, an); int got = port < 8 ? in[port] : an[port - 8]; if (got != value) { wrong++; printf("%s: %s%d is %02x, not %02x\n", what, port < 8 ? "IN" : "AN", port & 7, got, value); }
    for (int i = 0; i < 8; i++) if (i != port && in[i] != 0xff) { wrong++; printf("%s: IN%d is %02x too\n", what, i, in[i]); }
}
enum { A = 0x10, B = 0x20, X = 0x40, Y = 0x80, L = 0x100, R = 0x200, SELECT = 0x400, START = 0x800, L2 = 0x1000, R2 = 0x2000, L3 = 0x4000, R3 = 0x8000 };
// Beast Busters' guns, in the picture's directions, 0x80 the middle. Its lines of the OSD where PND_OSD_MAP says
static int guns;
static void gun(const char *what, int polls, int p, int x, int y) {
    for (int i = 0; i < polls; i++) input_poll(INPUT_SHOOT, in, an);
    guns++; if (an[2 * p] != 255 - x || an[2 * p + 1] != 255 - y) { wrong++; printf("%s: gun %d is at %d %d, not %d %d\n", what, p + 1, 255 - an[2 * p], 255 - an[2 * p + 1], x, y); }
}
static uint32_t at(int x, int y) { return (uint32_t)(x & 255) | (uint32_t)(y & 255) << 8; }
static uint32_t rodent(int b, int x, int y) { return (uint32_t)b | (x < 0 ? 0x10 : 0) | (y < 0 ? 0x20 : 0) | (uint32_t)(x & 255) << 8 | (uint32_t)(y & 255) << 16; }
static void fresh(uint64_t options) { *link_ctrl(0x2010) = (uint32_t)options; *link_ctrl(0x2014) = (uint32_t)(options >> 32); input_open(); events = 0; }
static void guns_test(void) {
    enum { S1 = 25, S2 = 27, S3 = 29, M = 31, SERVICE = 33 }; static const int TYPE[3] = { 4, 6, 8 };
    fresh(0); gun("at the start", 1, 0, 128, 128); gun("at the start", 0, 2, 128, 128);
    for (int p = 0; p < 3; p++) {
        unsigned t = (unsigned)TYPE[p]; fresh(0);
        event(t - 1, 1 | 8); gun("d-pad right and up", 3, p, 158, 98); event(t - 1, 0); gun("let go: stays", 5, p, 158, 98); gun("another gun", 0, (p + 1) % 3, 128, 128);
        event(t, at(64, -32)); gun("stick part way: a place", 9, p, 192, 96); event(t, at(3, -2)); gun("at rest: stays", 9, p, 192, 96);
        event(t, at(95, 0)); gun("just before its end", 1, p, 223, 96); event(t, at(96, 0)); gun("at its end: moves on", 2, p, 243, 96); gun("to the edge", 9, p, 255, 96);
        event(t, at(-128, -128)); gun("the other corner", 60, p, 0, 0);
    }
    fresh(0); event(4, at(70, 0)); event(3, 1); gun("MiSTer's D-pad from the stick", 5, 0, 198, 128); event(4, 0); gun("let go: the stick first", 1, 0, 198, 128); event(3, 0); gun("then its D-pad", 5, 0, 198, 128);
    event(3, 1); gun("the D-pad itself again", 2, 0, 218, 128); event(3, 0); event(4, at(0, -80)); event(3, 8 | 1); gun("the D-pad across the stick", 2, 0, 238, 48); event(3, 0); event(4, 0);
    fresh(0); event(6, 0x10000 | at(90, 90)); gun("the right stick does nothing", 2, 1, 128, 128);
    fresh(0); event(2, rodent(1, 10, 20)); event(2, rodent(1, -4, 5)); gun("mouse: right 6, up 25", 1, 0, 134, 103); gun("its motion counts once", 5, 0, 134, 103);
    if (in[0] != 0xfe) { wrong++; printf("the mouse's trigger: %02x\n", in[0]); }
    event(2, rodent(4, -200, -200)); gun("far left and down", 1, 0, 0, 255); if (in[0] != 0xfb) { wrong++; printf("the mouse's bomb: %02x\n", in[0]); }
    fresh(0); event(2, rodent(1, 50, 0)); input_poll(INPUT_FIGHT, in, an); if (in[4] != 0xff) { wrong++; printf("a mouse in a fight: %02x\n", in[4]); } gun("motion before the guns", 1, 0, 128, 128);
    putenv((char[]){ "PND_OSD_MAP=stick1:25:2:3,stick2:27:2:3,stick3:29:2:3,mouse:31:2:4,service:33:0:0" });
    fresh(1ull << S1); event(4, at(127, 127)); event(6, at(127, 0)); gun("Aim: the end is a place", 1, 0, 255, 255); gun("player 2 is on Auto", 0, 1, 138, 128); event(4, at(-128, -128)); gun("Aim: the other end", 1, 0, 0, 0);
    fresh(2ull << S2); event(6, at(20, 0)); gun("D-pad: any tilt moves", 2, 1, 148, 128);
    fresh(1ull << S3); event(8, at(-128, 0)); gun("Aim for player 3", 1, 2, 0, 128);
    fresh(1ull << M); event(2, rodent(2, 10, 0)); gun("mouse for player 2", 1, 1, 138, 128); gun("not for player 1", 0, 0, 128, 128); if (in[0] != 0xdf) { wrong++; printf("player 2's pump: %02x\n", in[0]); }
    fresh(2ull << M); event(2, rodent(1, 0, 10)); gun("mouse for player 3", 1, 2, 128, 118); if (in[1] != 0xfe) { wrong++; printf("player 3's trigger: %02x\n", in[1]); }
    fresh(3ull << M); event(2, rodent(7, 10, 10)); gun("mouse off", 1, 0, 128, 128); if (in[0] != 0xff) { wrong++; printf("mouse off, buttons: %02x\n", in[0]); }
    fresh(0);
    *link_ctrl(0x201c) ^= 1u << (SERVICE - 32); input_poll(INPUT_SHOOT, in, an); if (in[2] != 0x7f) { wrong++; printf("the title's Service Mode: %02x\n", in[2]); }
    putenv((char[]){ "PND_OSD_MAP=" }); fresh(0);
}
static int inputs_test(void) {
    static const struct { const char *what; unsigned type; uint32_t v, off; inputs_t kind; int port, value; } T[] = {      // MAME's ports, by hand
        { "fight up 1", 3, 8, 0, INPUT_FIGHT, 4, 0xfe }, { "fight down 1", 3, 4, 0, INPUT_FIGHT, 4, 0xfd }, { "fight left 1", 3, 2, 0, INPUT_FIGHT, 4, 0xfb }, { "fight right 1", 3, 1, 0, INPUT_FIGHT, 4, 0xf7 },
        { "fight button 1", 3, A, 0, INPUT_FIGHT, 4, 0xef }, { "fight button 4", 3, Y, 0, INPUT_FIGHT, 4, 0x7f }, { "fight up 2", 5, 8, 0, INPUT_FIGHT, 5, 0xfd }, { "fight right 2", 5, 1, 0, INPUT_FIGHT, 5, 0xef },
        { "fight button 3, 2", 5, X, 0, INPUT_FIGHT, 5, 0x7f }, { "fight button 4, 2", 5, Y, 0, INPUT_FIGHT, 6, 0xfe }, { "fight start 1", 3, START, 0, INPUT_FIGHT, 7, 0xbf }, { "fight start 2", 5, START, 0, INPUT_FIGHT, 7, 0x7f },
        { "fight service key", 1, 0x246, 0x046, INPUT_FIGHT, 7, 0xfe }, { "fight test key", 1, 0x206, 0x006, INPUT_FIGHT, 7, 0xfd }, { "key up", 1, 0x375, 0x175, INPUT_FIGHT, 4, 0xfe }, { "key 2", 1, 0x21e, 0x01e, INPUT_FIGHT, 7, 0x7f },
        { "drive shift up", 3, R, 0, INPUT_DRIVE, 6, 0xbf }, { "drive shift down", 3, L, 0, INPUT_DRIVE, 6, 0xdf }, { "drive view 1", 3, X, 0, INPUT_DRIVE, 6, 0xf7 }, { "drive view 2", 3, L2, 0, INPUT_DRIVE, 6, 0xef },
        { "drive BGM 1", 3, R2, 0, INPUT_DRIVE, 5, 0xdf }, { "drive BGM 2", 3, L3, 0, INPUT_DRIVE, 5, 0xbf }, { "drive left", 3, 2, 0, INPUT_DRIVE, 8, 0x40 }, { "drive right", 3, 1, 0, INPUT_DRIVE, 8, 0xc0 },
        { "drive gas", 3, A, 0, INPUT_DRIVE, 9, 0xff }, { "drive brake", 3, B, 0, INPUT_DRIVE, 10, 0xff }, { "drive stick left", 4, 0x81, 0, INPUT_DRIVE, 8, 0x01 }, { "drive stick right", 4, 0x7f, 0, INPUT_DRIVE, 8, 0xff },
        { "drive stick up", 4, 0x8100, 0, INPUT_DRIVE, 9, 0xfe }, { "drive stick down", 4, 0x7f00, 0, INPUT_DRIVE, 10, 0xfe }, { "drive at rest", 4, 0, 0, INPUT_DRIVE, 8, 0x80 },
        { "shoot trigger 1", 3, A, 0, INPUT_SHOOT, 0, 0xfe }, { "shoot bomb 2", 5, X, 0, INPUT_SHOOT, 0, 0xbf }, { "shoot pump 3", 7, B, 0, INPUT_SHOOT, 1, 0xfd }, { "shoot start 3", 7, START, 0, INPUT_SHOOT, 1, 0xbf },
        { "shoot service key", 1, 0x246, 0x046, INPUT_SHOOT, 2, 0xef }, { "shoot test key", 1, 0x206, 0x006, INPUT_SHOOT, 2, 0x7f }, { "shoot mouse right", 2, 2, 0, INPUT_SHOOT, 0, 0xfd } };
    int n = 0; input_open(); expect("nothing", INPUT_FIGHT, 0, 0xff);
    for (unsigned i = 0; i < sizeof T / sizeof *T; i++, n++) { if (T[i].type == 2) input_open(), events = 0; event(T[i].type, T[i].v); expect(T[i].what, T[i].kind, T[i].port, T[i].value); event(T[i].type, T[i].off); input_poll(T[i].kind, in, an); }
    static const struct { const char *what; unsigned type; inputs_t kind; int port, value; } C[] = { { "coin 1", 3, INPUT_FIGHT, 7, 0xfb }, { "coin 2", 5, INPUT_FIGHT, 7, 0xf7 }, { "coin 3", 7, INPUT_SHOOT, 2, 0xfb } };
    for (int i = 0; i < 3; i++, n++) {
        event(C[i].type, SELECT); expect(C[i].what, C[i].kind, C[i].port, C[i].value); event(C[i].type, 0);
        for (int k = 0; k < 5; k++) expect(C[i].what, C[i].kind, C[i].port, C[i].value);
        expect("a coin has gone", C[i].kind, C[i].port, 0xff); event(C[i].type, SELECT); for (int k = 0; k < 6; k++) input_poll(C[i].kind, in, an);
        expect("a coin held is one coin", C[i].kind, C[i].port, 0xff); event(C[i].type, 0); input_poll(C[i].kind, in, an);
    }
    bool p[4]; p[0] = input_paused(); event(3, L); input_poll(INPUT_FIGHT, in, an); p[1] = input_paused(); event(3, 0); input_poll(INPUT_FIGHT, in, an); p[2] = input_paused(); event(1, 0x24d); input_poll(INPUT_FIGHT, in, an); p[3] = input_paused();
    event(1, 0x4d); input_poll(INPUT_FIGHT, in, an); if (p[0] || !p[1] || !p[2] || p[3]) { wrong++; printf("pause: %d %d %d %d\n", p[0], p[1], p[2], p[3]); }
    *link_ctrl(0x201c) ^= 1u << 30; expect("Service Mode", INPUT_FIGHT, 7, 0xfd); for (int k = 0; k < 9; k++) input_poll(INPUT_FIGHT, in, an); expect("Service Mode is over", INPUT_FIGHT, 7, 0xff);
    bool q = input_quit(); *link_ctrl(0x201c) ^= 1u << 31; if (q || !input_quit()) { wrong++; printf("quit\n"); }
    for (int i = 0; i < 300; i++) event(3, i & 1 ? A : 0);
    expect("more events than the ring has", INPUT_FIGHT, 4, 0xef);
    guns_test();
    static const char *const STD[12] = { "A", "B", "X", "Y", "L", "R", "Select", "Start", "L2", "R2", "L3", "R3" };        // a button has a name if it does something. buriki uses two of the four
    for (unsigned g = 0; g < sizeof GAMES / sizeof *GAMES; g++) {
        char p[200], l[200], b[20], name[40]; int seen = 0; snprintf(p, sizeof p, "ports/%s/buttons.txt", GAMES[g].name); FILE *f = fopen(p, "r"); if (!f) { perror(p); wrong++; continue; }
        while (fgets(l, sizeof l, f)) if (*l != '#' && sscanf(l, "%19s %39[^\r\n]", b, name) == 2) {
            int k = 0; while (k < 12 && strcmp(b, STD[k])) k++;
            bool none = !strcmp(name, "-"), spare = !strcmp(GAMES[g].name, "buriki") && (k == 2 || k == 3);
            if (k == 12 || strlen(name) > 20 || strpbrk(name, ",\"<>&|;") || (!spare && none == input_used(GAMES[g].inputs, k))) { wrong++; printf("%s: %s is %s\n", p, b, name); } else seen |= 1 << k;
        }
        fclose(f); if (seen != 0xfff) { wrong++; printf("%s: buttons %03x have a line\n", p, seen); }
    }
    for (int b = 0; b < 12; b++) if (!input_used(INPUT_FIGHT, b)) { event(3, 0x10u << b); expect("an unused button", INPUT_FIGHT, 0, 0xff); event(3, 0); }
    printf("%s: %d inputs, %d places of the guns, the buttons' names, coins, pause, service mode, quit, a full ring\n", wrong ? "FAIL" : "ok", n, guns); return wrong != 0;
}

// ---- a set
typedef struct { int64_t t; uint8_t kind, n, v; } input_t;
static input_t *input; static size_t ninput, ii; static uint8_t rec_in[8], rec_an[8];
static void *load(const char *p, size_t *size) {
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
#ifdef _WIN32
    _fseeki64(f, 0, SEEK_END); size_t n = (size_t)_ftelli64(f);
#else
    fseeko(f, 0, SEEK_END); size_t n = (size_t)ftello(f);
#endif
    rewind(f); void *b = malloc(n + 4); if (!b || fread(b, 1, n, f) != n) { fprintf(stderr, "%s: short\n", p); exit(1); } fclose(f); if (size) *size = n; return b;
}
static void *image(const char *set, const char *name) { char p[300]; snprintf(p, sizeof p, "work/port/%s/%s", set, name); return load(p, 0); }
static uint8_t *words(uint8_t *p, uint32_t n) { for (uint32_t *w = (uint32_t *)(void *)p; n; n -= 4, w++) *w = __builtin_bswap32(*w); return p; }
static void recorded(const char *set, uint32_t frames) {            // as in free_run: no input changes again within 100 ms
    char p[300]; snprintf(p, sizeof p, "work/ref-%s/ref.bin", set); size_t n; uint32_t (*r)[3] = load(p, &n), f = 0; n /= 12; input = malloc(sizeof *input * 100000);
    for (size_t i = 0; i < n && f < frames; i++) {
        uint32_t a = r[i][0], k = a >> 2 & 63; if ((a & 3) == 3 && k) input[ninput++] = (input_t){ r[i][1] ? ((int64_t)r[i][1] + r[i][2]) / 2 : 0, (uint8_t)k, (uint8_t)(a >> 8), (uint8_t)(a >> 16) }; else if ((a & 0xff) == 3) f = a >> 8;
    }
    free(r); int64_t held[2][256] = { 0 }; for (size_t i = 0; i < ninput; i++) if (input[i].t) { int64_t *h = &held[input[i].kind & 1][input[i].n]; if (*h && input[i].t < *h + 800000) input[i].t = *h + 800000; *h = input[i].t; }
    for (size_t i = 1; i < ninput; i++) { input_t x = input[i]; size_t j = i; for (; j && input[j - 1].t > x.t; j--) input[j] = input[j - 1]; input[j] = x; }
    memset(rec_in, 0xff, 8);
}
static bool slow, uneven; static uint32_t luck = 1, evened; static int pauses;
static void play(void *x, uint64_t to) {
    if (uneven && port_system->m.vblanks & 1 && evened != port_system->m.vblanks) { evened = port_system->m.vblanks; for (int64_t a = now(); now() - a < 13000000;) tick(20); }
    if (slow && (luck = luck * 1664525 + 1013904223) >> 24 == 0 && luck >> 23 & 1) for (int64_t a = now(), d = (int64_t)(luck >> 8 & 0xffff) * 1000; now() - a < d;) tick(20);
    tick(100);                                      // the core goes on beside the game
    system_t *s = port_system; (void)x; int64_t t = (int64_t)(to * 8 / (s->cfg.clock / 1000000));
    for (; ii < ninput && input[ii].t <= t; ii++) if (input[ii].kind == 1) rec_in[input[ii].n & 7] = input[ii].v; else rec_an[input[ii].n & 7] = input[ii].v;
    memcpy(s->io.in, rec_in, 8); memcpy(s->io.analog, rec_an, 8);
}
static void io_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) { uint32_t l = machine_line(s->host); model_write(a, v, mask, l, l < port_system->m.first_blank); machine_write(s->host, a, v, mask); }
static void (*send_vblank)(machine_t *, bool); static uint32_t uploads;
static void vblank(machine_t *m, bool swap) { model_vblank(swap); send_vblank(m, swap); }
static int up(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

int main(int c, char **v) {
    if (c < 2) return 2;
#ifdef _WIN32       // sleeps of a millisecond instead of 16
    { union { FARPROC p; UINT(WINAPI *f)(UINT); } u = { GetProcAddress(LoadLibraryA("winmm.dll"), "timeBeginPeriod") }; if (u.p) u.f(1); }
#endif
    if (!link_attach(model_open(), 0x40000, idle)) return 3;
    if (!strcmp(v[1], "inputs")) return inputs_test();
    const game_t *g = 0; for (unsigned i = 0; i < sizeof GAMES / sizeof *GAMES; i++) if (!strcmp(v[1], GAMES[i].name)) g = &GAMES[i];
    if (!g) return 2;
    int frames = c > 2 ? atoi(v[2]) : 2600; uint8_t *nv = calloc(1, 0x4000); if (!strcmp(g->name, "fatfurwa")) nv = image(g->name, "nvram.bin");
    port_roms r = { words(image(g->name, "prg.bin"), MIPS_PRG_SIZE), words(image(g->name, "bios.bin"), MIPS_BIOS_SIZE), image(g->name, "samples.bin"), image(g->name, "iomcu.bin") }; recorded(g->name, (uint32_t)frames);
    if (!port_open(g, &r) || !port_reset(nv, 100, -1, 0)) return 3;
    system_t *s = port_system; machine_t *m = &s->m; model_timed(); model_skip_tiles(); model_load(VT_VIDEO_REG, m->video_reg); model_load(VT_3D_CTRL, m->ctrl3d);
    send_vblank = m->vblank; m->vblank = vblank; s->cpu.io_write = io_write; s->before_mcu = play; start = now(); double *ms = calloc((size_t)frames, sizeof *ms); int64_t b; uint32_t missed = 0, twice = 0, unseen = 0; slow = c > 3 && *v[3] == 's'; uneven = c > 3 && *v[3] == 'u'; int n = 0; port_times t;
    for (int hold = 0; n < frames; n++) {
        if (slow && hold ? !--hold : n % 150 == 149 && slow) { event(1, 0x24d); if (!input_paused()) { hold = 12; pauses++; } } else if (slow) event(1, 0x4d);
        if (!port_frame(&t)) { printf("%s: ends at frame %d: %s\n", g->name, n, s->cpu.stop ? s->cpu.stop : "no vblank"); break; } ms[n] = (double)t.cpu / 1e6; missed += t.missed; twice += t.again; unseen += t.unseen; }
    uploads = send_stats.uploads; for (b = now(); now() - b < 50000000;) idle(); thread_stats a; thread_get(&a); bool good = n == frames && !model.bad && !a.lost;
    double seconds = (double)(now() - start) / 1e9, played = (double)a.made / 48000; if (!slow && (played < seconds - 0.2 || played > seconds + 0.2)) good = false;
    // the OSD's reset: the frame ends at once, and a new session starts the game again
    model_alone(); *link_ctrl(0x3c) = 0xffffffff; b = now(); bool ends = !port_frame(&t); b = now() - b; s->cpu.io_write = 0; int more = 0; s->before_mcu = 0;
    bool again = link_session() && port_reset(m->nvram, 100, -1, 0); while (again && more < 100 && port_frame(&t)) more++;
    thread_stop(); if (!ends || b > 100000000 || more != 100) good = false;
    qsort(ms, (size_t)n, sizeof *ms, up); int k = n ? n - 1 : 0;
    printf("%s: %s, %d frames in %.1f s, %u vblanks missed; a frame %.1f ms, 1 in 20 over %.1f, %.1f at most; %u uploads; %u lines, %u of an earlier picture; %u pictures again (%u checked), %u not shown, %d pauses; sound %.1f s, %u steps, %u late, %u lost, %.1f ms the longest; a reset ends a frame in %.1f ms, %d of 100 after it%s%s\n", g->name, good ? "ok" : "WRONG",
        n, seconds, missed, ms[k / 2], ms[(int)(k * 0.95)], ms[k], uploads, (unsigned)model.lines, (unsigned)model.late, twice, (unsigned)model.again, unseen, pauses, played, a.steps, a.late, a.lost, (double)a.worst / 1e6, (double)b / 1e6, more, model.bad ? "; " : "", model.what);
    return !good;
}
