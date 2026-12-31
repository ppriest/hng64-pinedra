// SPDX-License-Identifier: GPL-3.0-or-later
// The start animation (src/splash) on a model of the core:
//   test_splash times [step]            the CPU's part of a frame, over the whole animation
//   test_splash play <ppm prefix>       the picture that the core's memories, registers and tiles give, MAME's way, has to be the one drawn, over the whole
//                                       animation; then it is played in real time. Writes each half second's picture
#include "../src/splash/play.c"
#include "core_model.h"
#ifdef _WIN32
#define setenv(n, v, o) _putenv_s(n, v)
#endif

static int64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
static uint32_t shown(int x, int y) {                           // xRGB: MAME's get_tile_info, its reordered region and its 8x8x8 layout; 0 where nothing is
    const uint32_t *v = model_memory(VT_VIDEO_REG), *tc = model_memory(VT_TCRAM); uint32_t size = model_setup[1], c = 0;
    if (v[0] != 0x10000 || tc[1] || tc[2] != 0x020001c0 || model_memory(VT_3D_CTRL)[0] != 0x01000000 || size & (size - 1) || model_setup[0] & 0xfffff) return 0xff00ff;
    for (int tm = 1; tm >= 0; tm--) {
        uint32_t regs = v[2] >> (tm ? 0 : 16) & 0xffff; if (regs != 0xc40) { if (regs) return 0xff00ff; continue; }
        uint32_t t = model_memory(VT_TILE)[tm * 0x4000 + y / 8 * 128 + x / 8], n = (t & 0x1fffff) >> 1, from = n * 64 + (uint32_t)(x & 4 ? 32 : 0) + (uint32_t)(y & 7) * 4 + (uint32_t[]){ 3, 1, 2, 0 }[x & 3];
        uint32_t raw = from / 64 * 32 + from % 32 + (from & 32 ? 0 : size / 2); uint8_t pen = ((const uint8_t *)link_store(model_setup[0]))[raw];
        if (pen) c = model_memory(VT_PALETTE)[(t >> 28) << 8 | pen];
    }
    return c;
}
static void ppm(const char *name) {
    FILE *f = fopen(name, "wb"); if (!f) return; fprintf(f, "P6 %d %d 255\n", GL_WIDTH, GL_HEIGHT);
    for (int y = 0; y < GL_HEIGHT; y++) for (int x = 0; x < GL_WIDTH; x++) { uint32_t v = shown(x, y); uint8_t c[3] = { (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; fwrite(c, 3, 1, f); }
    fclose(f);
}
static int differ(void) {                                       // by more than a step of the palette and its dither
    int n = 0;
    for (int y = 0; y < GL_HEIGHT; y++) for (int x = 0; x < GL_WIDTH; x++) {
        uint32_t v = shown(x, y); int r = v >> 16 & 255, b = v & 255; gl_pixel p = gl_pixels[y][x]; n += abs(r - (p.r >> 6)) > 14 || abs(b - (p.b >> 6)) > 55;
    }
    return n;
}
static int64_t began; static bool fast; static uint32_t turns;
static void idle(void) { model_step(); *link_ctrl(0x2008) = fast ? ++turns / 16 & 0xffff : (uint32_t)((now() - began) / 16826500) & 0xffff; }

int main(int c, char **v) {
    began = now(); if (!link_attach(model_open(), 0x40000, idle)) return 3;
    model_alone();
    if (c > 1 && !strcmp(v[1], "times")) {
        static uint8_t region[HALF * 2]; static uint32_t map[CELLS]; scene();
        float step = c > 2 ? (float)atof(v[2]) : 0.05f; int64_t draw = 0, make = 0, worst = 0; uint32_t most = 0; int n = 0;
        for (float t = 0; t < DURATION; t += step, n++) {
            int64_t a = now(); splash_frame(t); int64_t b = now(); uint32_t u = tiles(region, map, 1); int64_t e = now();
            draw += b - a; make += e - b; if (e - a > worst) worst = e - a; if (u > most) most = u;
        }
        printf("%d frames: %.2f ms to draw, %.2f as tiles, %.2f at most; %u tiles at most\n", n, (double)draw / 1e6 / n, (double)make / 1e6 / n, (double)worst / 1e6, (unsigned)most); return 0;
    }
    if (c < 3) return 2;
    *link_ctrl(0x58) = 3 << 16 | 1; *link_ctrl(0x5c) = 0;
    fast = true; input_open(); scene(); if (!start()) return 3;
    int wrong = 0, n = 0;
    bool lines = ver_n == 3 && !strcmp(ver_line[0][0], "core") && !strcmp(ver_line[0][1], "hng64 0.3.1") && !strcmp(ver_line[1][0], "clock") && !strcmp(ver_line[1][1], "100 MHz") &&
                 !strcmp(ver_line[2][0], "runtime") && !strcmp(ver_line[2][1], PORT_VERSION);
    for (float t = 0; t < DURATION; t += 0.1f, n++) {
        splash_frame(t); if (!show_picture(n & 1)) return 3; int d = differ(); wrong += d; if (d) printf("%.1f s: %d pixels differ\n", (double)t, d);
        if (n % 5 == 0) { char p[300]; snprintf(p, sizeof p, "%s%03d.ppm", v[2], n); ppm(p); }
    }
    fast = false; began = now() - (int64_t)turns / 16 * 16826500;
    volatile sig_atomic_t stop = 0; setenv("PND_SPLASH", "0", 1); uint64_t before = model.frames; bool off = splash_play(&stop) == -1 && model.frames == before;
    setenv("PND_SPLASH", "1", 1); int64_t p = now(); int all = splash_play(&stop); double took = (double)(now() - p) / 1e9; bool clean = !model_memory(VT_VIDEO_REG)[2], real = took > DURATION && took < DURATION + 2;
    int64_t a = now(); stop = 1; bool stops = splash_play(&stop) == 0, ok = !wrong && lines && off && all == -1 && clean && stops && real && !model.bad;
    printf("%s: %d frames, %d pixels differ; the versions %s; PND_SPLASH=0 %s; played whole %d in %.1f s, left clean %s; a signal ends it %s in %.0f ms%s%s\n", ok ? "ok" : "FAIL", n, wrong, lines ? "right" : "WRONG", off ? "nothing" : "PLAYS", all, took, clean ? "yes" : "NO", stops ? "yes" : "NO", (double)(now() - a) / 1e6, model.bad ? "; model: " : "", model.what);
    return !ok;
}
