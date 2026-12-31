// SPDX-License-Identifier: GPL-3.0-or-later
#define _GNU_SOURCE
#include "play.h"
#include "../host/link.h"
#include "../machine/machine.h"
#include "../port/input.h"
#include "../port/version.h"
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
#ifdef _WIN32
#define st_mtim_of(s) (struct timespec){ (s).st_mtime, 0 }
#else
#define st_mtim_of(s) (s).st_mtim
#endif
static unsigned core_mhz(void) { unsigned mhz = *link_ctrl(0x5c) >> 16; return mhz ? mhz : 100; }       // a core of 100 MHz leaves it 0
#define SPLASH_STANDALONE
#define SPLASH_CORE_KIND "hng64"
#define SPLASH_CORE_MHZ core_mhz()
#define SPLASH_DRIVER PORT_VERSION
#include "splash.c"

int pnd_gl_core_version(char *buf, int n) { uint32_t lo = *link_ctrl(0x58), hi = *link_ctrl(0x5c); return snprintf(buf, (size_t)n, "%u.%u.%u", (unsigned)(hi & 0xffff), (unsigned)(lo >> 16), (unsigned)(lo & 0xffff)); }

// ---- the picture as tiles ----
// Pens: 32 steps of brightness by 8 from yellow to white. Pen 0 is transparent, and black is under it.
// Tilemap 0 or 1 has the picture on screen while the other one's is made; a register changes them at a vblank. The core reads the tiles from DDR3 as it
// draws, so they are not copied. A tile of 8 x 8 bytes lies as in the ROMs: the left half of tile n at n * 32 in the region's second half, the right one in
// its first, and pixels 0 to 3 of a line in bytes 3, 1, 2 and 0. Tile 0 is empty.
enum { COLUMNS = GL_WIDTH / 8, ROWS = GL_HEIGHT / 8, CELLS = COLUMNS * ROWS, MAP_WIDTH = 128, MAP_WORDS = 0x4000, HALF = 0x40000, NO_SPRITES = LINK_DATA + 0x100000, MAPS = LINK_DATA + 0x200000,
       LAYOUT_W = GL_HEIGHT * 4 / 3, SHOWN = 0xc40 };           // SHOWN: enabled, 8 bits a pixel, not line by line
static void palette(uint32_t *w) {
    for (int i = 0; i < 256; i++) {
        float r = (float)(i >> 3) / 31, white = (float)(i & 7) / 7, g = r * (0.945f + 0.055f * white);
        w[i] = (uint32_t)(r * 255 + 0.5f) << 16 | (uint32_t)(g * 255 + 0.5f) << 8 | (uint32_t)(r * white * 255 + 0.5f);
    }
}
static const uint8_t DITHER[4][8] = { { 0, 8, 2, 10, 0, 8, 2, 10 }, { 12, 4, 14, 6, 12, 4, 14, 6 }, { 3, 11, 1, 9, 3, 11, 1, 9 }, { 15, 7, 13, 5, 15, 7, 13, 5 } };
static uint64_t pens(const gl_pixel *p, const uint8_t *dither) {        // of 8 pixels, the first in the lowest byte
#ifdef __ARM_NEON
    int16x8x2_t c = vld2q_s16(&p->r); uint16x8_t r = vreinterpretq_u16_s16(vshrq_n_s16(c.val[0], 6)), b = vreinterpretq_u16_s16(vshrq_n_s16(c.val[1], 6)), d = vmovl_u8(vld1_u8(dither)); uint16x4_t l[2], w[2];
    for (int i = 0; i < 2; i++) {
        uint16x4_t rr = i ? vget_high_u16(r) : vget_low_u16(r), bb = i ? vget_high_u16(b) : vget_low_u16(b), dd = i ? vget_high_u16(d) : vget_low_u16(d);
        l[i] = vshrn_n_u32(vaddq_u32(vmull_n_u16(rr, 506), vaddq_u32(vshll_n_u16(dd, 8), vdupq_n_u32(128))), 12);
        float32x4_t f = vcvtq_f32_u32(vmaxq_u32(vmovl_u16(rr), vdupq_n_u32(1))), e = vrecpeq_f32(f); e = vmulq_f32(e, vrecpsq_f32(f, e));
        w[i] = vmovn_u32(vcvtq_u32_f32(vmlaq_f32(vcvtq_n_f32_u32(vaddq_u32(vshll_n_u16(dd, 1), vdupq_n_u32(1)), 5), vmulq_n_f32(vcvtq_f32_u32(vmovl_u16(bb)), 7), e)));
    }
    uint8x8_t light = vmin_u8(vqmovn_u16(vcombine_u16(l[0], l[1])), vdup_n_u8(31)), white = vmin_u8(vqmovn_u16(vcombine_u16(w[0], w[1])), vdup_n_u8(7));
    return vget_lane_u64(vreinterpret_u64_u8(vand_u8(vsli_n_u8(white, light, 3), vtst_u8(light, light))), 0);
#else
    uint64_t v = 0;
    for (int x = 0; x < 8; x++) {
        unsigned r = (unsigned)p[x].r >> 6, b = (unsigned)p[x].b >> 6, d = dither[x], l = (r * 506 + d * 256 + 128) >> 12, w = r ? (b * 7 * 32 + (2 * d + 1) * r) / (32 * r) : 0;      // 506: 31.5 * 16 * 256 / 255
        if (l) v |= (uint64_t)((l > 31 ? 31 : l) << 3 | (w > 7 ? 7 : w)) << 8 * x;
    }
    return v;
#endif
}
static uint32_t as_rom(uint32_t v) { v = __builtin_bswap32(v); return (v & 0xff0000ff) | (v >> 8 & 0xff00) | (v << 8 & 0xff0000); }
static uint32_t tiles(uint8_t *region, uint32_t *map, uint32_t first) { // the tiles used
    uint32_t used = 0;
    for (int ty = 0; ty < ROWS; ty++) for (int tx = 0; tx < COLUMNS; tx++) {
        uint64_t pen[8], any = 0; for (int y = 0; y < 8; y++) any |= pen[y] = pens(&gl_pixels[ty * 8 + y][tx * 8], DITHER[y & 3]);
        uint32_t n = any ? first + used++ : 0; map[ty * COLUMNS + tx] = n << 1; if (!any) continue;
        uint32_t *left = (uint32_t *)(void *)(region + HALF + n * 32), *right = (uint32_t *)(void *)(region + n * 32);
        for (int y = 0; y < 8; y++) { left[y] = as_rom((uint32_t)pen[y]); right[y] = as_rom((uint32_t)(pen[y] >> 32)); }
    }
    return used;
}

// ---- to the core ----
static bool start(void) {
    const uint32_t setup[9] = { LINK_DATA, HALF * 2, NO_SPRITES, 0x100000, LINK_ROMS, 0x1000000, LINK_ROMS, 0x1000000, 0 }; uint32_t w[256];
    memset(link_store(LINK_DATA), 0, HALF * 2); memset(link_store(NO_SPRITES), 0, 0x100000); memset(link_store(MAPS), 0, 0x20000); palette(w);
    for (uint32_t i = 0; i < 9; i++) link_write(LINK_SETUP, 15, i * 4, setup[i]);
    link_write(LINK_SETUP, 15, 0x3c, 1);
    link_write(VT_VIDEO_REG, 15, 0, 0x10000); for (uint32_t i = 1; i < 14; i++) link_write(VT_VIDEO_REG, 15, i * 4, 0);    // no zoom and no scroll
    link_write(VT_3D_CTRL, 15, 0, 0x01000000); for (uint32_t i = 1; i < 12; i++) link_write(VT_3D_CTRL, 15, i * 4, 0);      // the 3D's layer is off, and pen 0 is under all
    for (uint32_t i = 0; i < 5; i++) link_write(VT_SPRITE_REG, 15, i * 4, 0);
    for (uint32_t i = 0; i < 24; i++) if (i != 2) link_write(VT_TCRAM, 15, i * 4, 0);
    link_write(VT_TCRAM, 15, 8, GL_WIDTH << 16 | GL_HEIGHT);
    for (uint32_t i = 0; i < 256; i++) link_write(VT_PALETTE, 15, i * 4, w[i]);
    link_copy(VT_SPRITE, 0, MAPS, 0x3000); link_copy(VT_TILE, 0, MAPS, 2 * MAP_WORDS);
    uint32_t f = link_fence(); link_send(); return link_wait(f, 500);
}
static bool show_picture(unsigned k) {                          // 0 or 1. Returns when it is on screen, and the other one is not
    uint32_t map = MAPS + k * CELLS * 4; tiles(link_store(LINK_DATA), link_store(map), k * CELLS + 1);
    for (uint32_t y = 0; y < ROWS; y++) link_copy(VT_TILE, (k * MAP_WORDS + y * MAP_WIDTH) * 4, map + y * COLUMNS * 4, COLUMNS);
    link_vblank((uint16_t)(link_vblanks() + 1), false); link_write(VT_VIDEO_REG, 15, 8, k ? SHOWN : SHOWN << 16);
    uint32_t f = link_fence(); link_send(); return link_wait(f, 500);
}

// ---- when ----
static void scene(void) {       // the corner: core, clock and runtime, as on Pinedra's other arcade cores. There is no driver here
    splash_turn(0); splash_init(LAYOUT_W, GL_HEIGHT);
    for (int i = 0; i < ver_n; i++) if (!strcmp(ver_line[i][0], "driver")) strcpy(ver_line[i][0], "runtime");
}
static bool wanted(void) {
    const char *e = getenv("PND_SPLASH"); if (e && (*e == '0' || *e == '1')) return *e == '1';
    char line[96], now[48], seen[48] = ""; bool off = false; FILE *f = fopen("/media/fat/pinedra/settings/all.cfg", "r");
    if (f) { while (fgets(line, sizeof line, f)) if (!strncmp(line, "splash=", 7)) off = !atoi(line + 7); fclose(f); }
    struct stat st; if (off || stat("/tmp/CORENAME", &st)) return false;        // written at every core load
    snprintf(now, sizeof now, "%lld.%09ld", (long long)st_mtim_of(st).tv_sec, (long)st_mtim_of(st).tv_nsec);
    if ((f = fopen("/tmp/pinedra_splash", "r"))) { if (!fgets(seen, sizeof seen, f)) *seen = 0; fclose(f); }        // the driver's mark too
    if (!strcmp(now, seen)) return false;
    if ((f = fopen("/tmp/pinedra_splash", "w"))) { fputs(now, f); fclose(f); }
    return true;
}
static float seconds(void) { static struct timespec a; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); if (!a.tv_sec) a = t; return (float)(t.tv_sec - a.tv_sec) + (float)(t.tv_nsec - a.tv_nsec) / 1e9f; }

int splash_play(const volatile sig_atomic_t *stop) {
    if (!wanted()) return -1;
    input_open(); scene(); float began = seconds(), t = 0, skipped = -1; unsigned frames = 0; bool ok = start(), quit = false;
    while (ok && t < DURATION && !(skipped >= 0 && t - skipped >= 0.35f)) {
        splash_frame(t); ok = show_picture(frames++ & 1); if (!ok || (quit = *stop || input_quit())) break;
        t = seconds() - began; if (skipped < 0 && input_pressed()) skipped = t;
        if (skipped >= 0) skip_dim = sat(1 - (t - skipped) / 0.35f);
    }
    if (ok) { uint32_t f; link_write(VT_VIDEO_REG, 15, 8, 0); f = link_fence(); link_send(); ok = link_wait(f, 500); }
    free(vb); vb = 0; printf("start animation: %u frames in %.1f s%s\n", frames, (double)(seconds() - began), skipped >= 0 ? ", skipped" : "");
    if (quit) return 0;
    return link_session() ? -1 : 75;
}
