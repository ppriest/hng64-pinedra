// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's thread on ordinary memory with vblanks from here, in WSL: sh bench/test_overlay.sh. Checks the panel's address, that the copy the core
// may read is not written, and on and off; leaves the last panel in build/overlay.bin, 132 x 70 RGB565
#include "../src/host/link.h"
#include "../src/port/overlay.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static uint32_t ctrl[0x9000 / 4]; static uint8_t store[0x10000]; static int bad;
volatile uint32_t *link_ctrl(uint32_t o) { return &ctrl[o / 4]; }
void *link_store(uint32_t a) { if (a < LINK_PANEL || a >= LINK_PANEL + sizeof store) { printf("a store to %08x\n", (unsigned)a); bad++; return store; } return store + (a - LINK_PANEL); }
void link_flush(void) { }
static void check(const char *what, bool ok) { if (!ok) { printf("%s\n", what); bad++; } }
int main(void)
{
    ctrl[0x8014 / 4] = 1; check("no thread", overlay_start(0, 1)); static uint8_t was[sizeof store]; int moved = 0;
    for (int i = 0; i < 200; i++) {
        bool slow = i % 40 == 0; port_times t = { .cpu = 7000000 + i % 17 * 300000 + (slow ? 9000000 : 0), .waited = i % 5 * 400000, .again = slow, .unseen = i % 80 == 0 };
        uint32_t shown = ctrl[0x8010 / 4]; memcpy(was, store, sizeof was); ctrl[0x2008 / 4]++; overlay_frame(&t, true); usleep(8000);
        uint32_t next = ctrl[0x8010 / 4]; if (shown & 1) { uint32_t o = (shown & ~1u) - LINK_PANEL; check("the copy on the screen was written", !memcmp(was + o, store + o, OVERLAY_W * OVERLAY_H * 2)); }
        moved += next != shown; check("not on, or not 8-aligned", i < 2 || ((next & 7) == 1));
    }
    check("the copies do not change places", moved > 190); FILE *f = fopen("build/overlay.bin", "wb"); if (f) { fwrite(store + ((ctrl[0x8010 / 4] & ~1u) - LINK_PANEL), 2, OVERLAY_W * OVERLAY_H, f); fclose(f); }
    port_times t = { .cpu = 1 }; overlay_frame(&t, false); usleep(20000); check("still on", !(ctrl[0x8010 / 4] & 1));
    overlay_frame(&t, true); usleep(20000); ctrl[0x2008 / 4]++; usleep(20000); check("not on again", ctrl[0x8010 / 4] & 1); overlay_stop(); check("on at the end", !(ctrl[0x8010 / 4] & 1));
    printf("%s: the overlay\n", bad ? "FAIL" : "ok"); return bad != 0;
}
