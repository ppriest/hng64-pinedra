// SPDX-License-Identifier: GPL-3.0-or-later
// Where a window's instructions go, by loop: hot <window> <roms>   (basic blocks by start address)
#include "replay.h"
#include <stdio.h>
#include <stdlib.h>
static uint32_t cnt[MIPS_RAM_SIZE >> 2], len[MIPS_RAM_SIZE >> 2];
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    static replay_t r; replay_open(&r, argv[1], argv[2]); mips_t *s = &r.cpu; if (!replay_load_events(&r, argv[1])) return 1;
    uint32_t start = s->pc, n = 0, run = 0;
    for (; n < r.insns && !r.fail && !s->stop; n++) {
        if (r.irq_at < r.nirq && r.irq[r.irq_at] == n) { r.irq_at++; mips_set_irq(s, CAUSE_IP2, true); mips_take_irq(s); start = s->pc; run = 0; }
        uint32_t pc = s->pc, i = mips_fetch(s, pc); bool slot = s->in_slot; mips_step(s); run++;
        if (is_fed(i)) { uint32_t v = r.fed[r.fed_at++]; s->r[i >> 16 & 31] = (uint64_t)(int32_t)v; if ((i >> 11 & 31) == CP0_CAUSE) s->cp0[CP0_CAUSE] = v; }
        if (slot || (s->pc != pc + 4 && !s->in_slot)) { uint32_t a = (start & 0xffffff) >> 2; if (start >> 28 == 8) { cnt[a]++; len[a] += run; } start = s->pc; run = 0; }
    }
    printf("%s\n", argv[1]);
    for (int k = 0; k < 8; k++) { uint32_t m = 0; for (uint32_t a = 0; a < MIPS_RAM_SIZE >> 2; a++) if (len[a] > len[m]) m = a;
        printf("  %08X %5.1f%% runs %u, %u long:", 0x80000000 | m << 2, 100.0 * len[m] / n, cnt[m], len[m] / (cnt[m] ? cnt[m] : 1));
        for (uint32_t j = 0; j < len[m] / (cnt[m] ? cnt[m] : 1) && j < 12; j++) printf(" %08X", mips_fetch(s, (0x80000000 | m << 2) + 4 * j)); printf("\n"); len[m] = 0; }
    return 0;
}
