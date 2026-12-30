// SPDX-License-Identifier: GPL-3.0-or-later
// The controls are those of the core before the CPUs moved here (its README, "Controls").
#include "input.h"
#include "../host/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// what the games are told: directions, then the game's buttons and the cabinet's
enum { RIGHT = 1, LEFT = 2, DOWN = 4, UP = 8, B1 = 0x10, B2 = 0x20, B3 = 0x40, B4 = 0x80, START = 0x100, COIN = 0x200, PAUSE = 0x400, SERVICE = 0x800, TEST = 0x1000, B5 = 0x2000, B6 = 0x4000, B7 = 0x8000, B8 = 0x10000 };
enum { PLAYERS = 3, COIN_POLLS = 6, TEST_POLLS = 10, GUN_STEP = 10 };       // a coin is in for 0.1 s: MAME's one frame can fall between two looks of a game
enum { NONE = 0xffffffffu, COUNT = 0x2000, OPTIONS = 0x2010, PULSED = 0x201c, RING = 0x2800, EVENTS = 256, EDGE = 96, REST = 8 };
static uint32_t next, pads[PLAYERS], keys[PLAYERS], mouse, coin_was[PLAYERS], quit, service; static int coin_left[PLAYERS], test_left, stick[PLAYERS][2], gun[PLAYERS][2], mouse_x, mouse_y; static uint32_t leaned[PLAYERS];
// A pad's bits from 4 on are the core's J line, Pinedra's twelve buttons. What each does; ports/<set>/buttons.txt has its name in the game. Service and test are the
// keyboard's and the OSD's alone
enum { STD_BUTTONS = 12 };                          // A, B, X, Y, L, R, Select, Start, L2, R2, L3, R3
static const uint32_t LAYOUT[4][STD_BUTTONS] = {
    [INPUT_FIGHT] = { B1, B2, B3, B4, PAUSE, 0, COIN, START }, [INPUT_SHOOT] = { B1, B2, B3, PAUSE, 0, 0, COIN, START },
    [INPUT_DRIVE] = { B1, B2, B5, PAUSE, B4, B3, COIN, START, B6, B7, B8 } };    // gas, brake, view 1, pause, shift down and up, coin, start, view 2, BGM 1, BGM 2
static uint32_t told(inputs_t kind, uint32_t pad) { uint32_t v = pad & 15; for (int i = 0; i < STD_BUTTONS; i++) if (pad >> (4 + i) & 1) v |= LAYOUT[kind][i]; return v; }
bool input_used(inputs_t kind, int button) { return button >= 0 && button < STD_BUTTONS && LAYOUT[kind][button]; }
static bool begun, paused, pause_held, overlay, overlay_held;

// PS/2 set 2 codes, bit 8: with the E0 prefix. MAME's default keys
static const struct { uint16_t code; uint8_t player; uint16_t what; } KEYS[] = {
    { 0x175, 0, UP }, { 0x172, 0, DOWN }, { 0x16b, 0, LEFT }, { 0x174, 0, RIGHT }, { 0x14, 0, B1 }, { 0x11, 0, B2 }, { 0x29, 0, B3 }, { 0x12, 0, B4 },
    { 0x16, 0, START }, { 0x2e, 0, COIN }, { 0x4d, 0, PAUSE }, { 0x46, 0, SERVICE }, { 0x06, 0, TEST },
    { 0x2d, 1, UP }, { 0x2b, 1, DOWN }, { 0x23, 1, LEFT }, { 0x34, 1, RIGHT }, { 0x1c, 1, B1 }, { 0x1b, 1, B2 }, { 0x15, 1, B3 }, { 0x1d, 1, B4 }, { 0x1e, 1, START }, { 0x36, 1, COIN },
    { 0x26, 2, START }, { 0x3d, 2, COIN } };

static int clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// The OSD's lines are the game's osd.txt. PND_OSD_MAP says where each is in the option word: name:first bit:bits:choices, with commas
// between them. Without it the menu is the core's own, which has Service Mode at 62
enum { STICK1, STICK2, STICK3, MOUSE, SERVICE_MODE, LINES };
static struct { int bit, bits; } line[LINES];
static void find_lines(void) {
    static const char *const NAMES[LINES] = { "stick1", "stick2", "stick3", "mouse", "service" };
    const char *map = getenv("PND_OSD_MAP"); memset(line, 0, sizeof line);
    if (!map || !*map) line[SERVICE_MODE].bit = 62;
    for (const char *p = map; p; p = strchr(p, ','), p = p ? p + 1 : 0) for (int k = 0; k < LINES; k++) {
        size_t n = strlen(NAMES[k]); int bit, bits;
        if (!strncmp(p, NAMES[k], n) && sscanf(p + n, ":%d:%d", &bit, &bits) == 2 && bit > 0 && bits >= 0 && bits < 8 && bit + bits <= 63) { line[k].bit = bit; line[k].bits = bits; }
    }
}
// the number of the choice; 0, the first one, for a line that is not there
static int option(int k) { uint64_t w = *link_ctrl(OPTIONS) | (uint64_t)*link_ctrl(OPTIONS + 4) << 32; return (int)(w >> line[k].bit & ((1u << line[k].bits) - 1)); }
static uint32_t service_word(void) { int b = line[SERVICE_MODE].bit; return b ? *link_ctrl(b < 32 ? PULSED - 4 : PULSED) >> (b & 31) & 1 : 0; }

// One axis of a gun, as Zombie Raid's in the Seta core. The stick's tilt is a place on the screen; at its end the stick is a d-pad and moves the
// gun on, as arcade sticks give only the ends. The OSD can have it always aim, for a light gun that is a stick, or always be a d-pad
enum { AUTO, AIM, DPAD };
static int axis(int at, int dir, int v, int mode) {
    int far = v < 0 ? -v : v;
    if (!dir && mode != AIM && far >= (mode == DPAD ? (int)REST : (int)EDGE)) dir = v < 0 ? -1 : 1;
    if (dir) at += dir * GUN_STEP; else if (far >= (int)REST) at = 0x80 + v * 128 / 127;
    return clamp(at);
}
// MiSTer presses the D-pad's directions too while a stick is past half its way. leaned: those, until MiSTer lets them go, which can be after the stick has
static uint32_t directions(int p) {
    int x = stick[p][0], y = stick[p][1], far = REST; uint32_t to = (x >= far ? RIGHT : x <= -far ? LEFT : 0) | (y >= far ? DOWN : y <= -far ? UP : 0);
    leaned[p] = (leaned[p] | to) & pads[p]; return ((pads[p] & ~leaned[p]) | keys[p]) & 15;
}
static void event(unsigned type, uint32_t v) {      // 1 a key, 2 the mouse, 3 and 4 the first pad's buttons and sticks, then two for each other one
    if (type == 1) {
        if ((v & 0x1ff) == 0x01) { bool down = v & 0x200; if (down && !overlay_held) overlay = !overlay; overlay_held = down; }     // F9; a held key repeats
        for (unsigned k = 0; k < sizeof KEYS / sizeof *KEYS; k++) if (KEYS[k].code == (v & 0x1ff)) {
            uint32_t *p = &keys[KEYS[k].player]; *p = v & 0x200 ? *p | KEYS[k].what : *p & ~(uint32_t)KEYS[k].what;
        }
    } else if (type == 2) {                     // left, right, middle: buttons 1 to 3. Its y counts up, the picture's down
        mouse = (v & 7) * B1; mouse_x += (int)(v >> 8 & 0xff) - (v & 0x10 ? 256 : 0); mouse_y -= (int)(v >> 16 & 0xff) - (v & 0x20 ? 256 : 0);
    } else if (type >= 3 && type < 3 + 2 * PLAYERS) {
        int p = (int)(type - 3) / 2;
        if (type & 1) pads[p] = v; else if (!p || !(v & 0x10000)) { stick[p][0] = (int8_t)v; stick[p][1] = (int8_t)(v >> 8); }        // the first pad's event has both sticks, the others' one
    }
}

// The core counts its events from 0 after a load, but writes the count only with an event: until then an earlier core's is there. So the
// ring is emptied here, and what is in it at the first new count is ours.
static bool written(uint32_t i) { uint32_t hi = *link_ctrl(RING + 4 + 8 * (i & (EVENTS - 1))); return hi >> 16 == (i & 0xffff) && hi >> 12 & 15; }
void input_open(void) {
    for (uint32_t i = 0; i < EVENTS; i++) *link_ctrl(RING + 4 + 8 * i) = 0;
    static bool opened; if (!opened) { const char *hud = getenv("PND_HUD"); overlay = hud && !strcmp(hud, "1"); opened = true; }
    find_lines(); *link_ctrl(COUNT) = NONE; begun = false; quit = *link_ctrl(PULSED) >> 31; service = service_word(); test_left = 0; mouse = 0; mouse_x = mouse_y = 0; paused = pause_held = overlay_held = false;
    memset(pads, 0, sizeof pads); memset(keys, 0, sizeof keys); memset(stick, 0, sizeof stick); memset(leaned, 0, sizeof leaned); memset(coin_left, 0, sizeof coin_left); memset(coin_was, 0, sizeof coin_was);
    for (int p = 0; p < PLAYERS; p++) gun[p][0] = gun[p][1] = 0x80;
}
bool input_pressed(void) {
    if (*link_ctrl(COUNT) == NONE) return false;
    for (uint32_t i = 0; i < EVENTS; i++) {
        uint32_t type = *link_ctrl(RING + 4 + 8 * i) >> 12 & 15, v = type ? *link_ctrl(RING + 8 * i) : 0;
        if ((type == 1 && v & 0x200) || (type == 2 && v & 7) || (type >= 3 && type & 1 && v & 0xfff0)) return true;
    }
    return false;
}

static uint8_t bits(uint32_t p, const uint32_t what[8]) { uint8_t v = 0; for (int i = 0; i < 8; i++) if (p & what[i]) v |= (uint8_t)(1 << i); return v; }
void input_poll(inputs_t kind, uint8_t in[8], uint8_t analog[8]) {
    uint32_t n = *link_ctrl(COUNT);
    if (!begun) { begun = n != NONE; next = n; if (begun) while (n - next < EVENTS && written(next - 1)) next--; }
    if (n - next > EVENTS) next = n - EVENTS;               // the oldest are lost
    for (; next != n; next++) {
        if (!written(next)) break;                          // not in memory yet
        event(*link_ctrl(RING + 4 + 8 * (next & (EVENTS - 1))) >> 12 & 15, *link_ctrl(RING + 8 * (next & (EVENTS - 1))));
    }
    uint32_t j[PLAYERS], any = 0, coins = 0; int aims = kind == INPUT_SHOOT ? option(MOUSE) : PLAYERS;     // whose gun the mouse is
    for (int p = 0; p < PLAYERS; p++) {
        any |= j[p] = told(kind, pads[p]) | keys[p] | (p == aims ? mouse : 0); uint32_t c = j[p] & COIN;
        if (c && !coin_was[p]) coin_left[p] = COIN_POLLS;
        coin_was[p] = c; if (coin_left[p]) { coin_left[p]--; coins |= 1u << p; }
    }
    bool held = any & PAUSE; if (held && !pause_held) paused = !paused;
    pause_held = held;
    if (service_word() != service) { service ^= 1; test_left = TEST_POLLS; }     // the OSD's Service Mode: the test switch, pressed for a moment
    bool test = any & TEST; if (test_left) { test_left--; test = true; }

    memset(in, 0, 8); memset(analog, 0, 8);                 // a channel that MAME's ports leave empty reads 0
    if (kind == INPUT_SHOOT) {
        static const uint32_t FIRE[8] = { B1, B2, B3 };
        in[0] = (uint8_t)(bits(j[0], FIRE) | bits(j[1], FIRE) << 4); in[1] = bits(j[2], FIRE); in[2] = (uint8_t)(coins | (test ? 0x80 : 0));
        for (int p = 0; p < PLAYERS; p++) {
            if (j[p] & START) in[1] |= (uint8_t)(0x10 << p);
            if (j[p] & SERVICE) in[2] |= (uint8_t)(0x10 << p);
            int m = option(STICK1 + p), *g = gun[p]; uint32_t d = directions(p);
            g[0] = axis(g[0], !!(d & RIGHT) - !!(d & LEFT), stick[p][0], m); g[1] = axis(g[1], !!(d & DOWN) - !!(d & UP), stick[p][1], m);
            if (p == aims) { g[0] = clamp(g[0] + mouse_x); g[1] = clamp(g[1] + mouse_y); }
            analog[2 * p] = (uint8_t)(255 - gun[p][0]); analog[2 * p + 1] = (uint8_t)(255 - gun[p][1]);     // MAME: PORT_REVERSE
        }
    } else {
        in[7] = (uint8_t)((any & SERVICE ? 1 : 0) | (test ? 2 : 0) | (coins & 3) << 2 | (j[0] & START ? 0x40 : 0));
        if (kind == INPUT_DRIVE) {
            static const uint32_t MUSIC[8] = { [5] = B7, [6] = B8 }, SHIFT[8] = { [3] = B5, [4] = B6, [5] = B4, [6] = B3 };
            in[5] = bits(j[0], MUSIC); in[6] = bits(j[0], SHIFT); int x = stick[0][0], y = stick[0][1];
            analog[0] = (uint8_t)(x ? clamp(0x80 + x) : j[0] & LEFT ? 0x40 : j[0] & RIGHT ? 0xc0 : 0x80);   // for a pad without a stick, a quarter of the lock
            analog[1] = (uint8_t)(j[0] & B1 ? 255 : y < 0 ? clamp(-2 * y) : 0); analog[2] = (uint8_t)(j[0] & B2 ? 255 : y > 0 ? 2 * y : 0);
        } else {
            static const uint32_t ONE[8] = { UP, DOWN, LEFT, RIGHT, B1, B2, B3, B4 }, TWO[8] = { 0, UP, DOWN, LEFT, RIGHT, B1, B2, B3 };
            in[4] = bits(j[0], ONE); in[5] = bits(j[1], TWO); in[6] = j[1] & B4 ? 1 : 0; if (j[1] & START) in[7] |= 0x80;
        }
    }
    mouse_x = mouse_y = 0; for (int i = 0; i < 8; i++) in[i] = (uint8_t)~in[i];
}
bool input_paused(void) { return paused; }
bool input_overlay(void) { return overlay; }
bool input_quit(void) { return *link_ctrl(PULSED) >> 31 != quit; }
