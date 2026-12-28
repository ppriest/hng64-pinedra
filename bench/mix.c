// SPDX-License-Identifier: GPL-3.0-or-later
// What the recompiler has to be good at, counted by the interpreter over a window: mix <window> <roms>
#include "replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t op[64], sp[64], ri[32], c0[64], fp[32][64], area[16][3], wide_reg, wide_n, fr[2], pcs[16], misaligned, nan_in, sreg[32], dreg[32];
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    static replay_t r; replay_open(&r, argv[1], argv[2]); mips_t *s = &r.cpu;
    if (!replay_load_events(&r, argv[1])) return 1;
    uint64_t taken = 0, branches = 0; uint32_t n = 0;
    for (; n < r.insns && !r.fail && !s->stop; n++) {
        if (r.irq_at < r.nirq && r.irq[r.irq_at] == n) { r.irq_at++; mips_set_irq(s, CAUSE_IP2, true); mips_take_irq(s); }
        uint32_t i = mips_fetch(s, s->pc), o = i >> 26; pcs[s->pc >> 28]++; fr[s->cp0[CP0_STATUS] >> 26 & 1]++;
        op[o]++;
        if (o == 0) sp[i & 63]++; else if (o == 1) ri[i >> 16 & 31]++; else if (o == 16) c0[i >> 25 & 1 ? 32 + (i & 31) : i >> 21 & 31]++; else if (o == 17) { uint32_t f = i >> 21 & 31; fp[f][i & 63]++; if (f == 16) sreg[i >> 11 & 31]++, sreg[i >> 6 & 31]++; if (f == 17) dreg[i >> 11 & 31]++, dreg[i >> 6 & 31]++; }
        if (o >= 32 || o == 26 || o == 27) { if (o != 47 && o != 51) {
            uint32_t va = (uint32_t)s->r[i >> 21 & 31] + (uint32_t)(int16_t)i, e = s->page[va >> 12], pa = (e & ~0xfffu) | (va & 0xfff);
            area[va >> 28][!(e & 3) ? 2 : pa >= MIPS_RAM_SIZE]++;
            static const uint8_t al[64] = { [33] = 1, [35] = 3, [37] = 1, [39] = 3, [41] = 1, [43] = 3, [49] = 3, [57] = 3, [53] = 7, [61] = 7, [55] = 7, [63] = 7 };
            misaligned += (va & al[o]) != 0; } }
        bool sl = s->in_slot; mips_step(s); (void)sl;
        if (s->in_slot) taken++;
        if (o == 1 || (o >= 2 && o < 8) || (o >= 20 && o < 24) || (!o && (i & 62) == 8)) branches++;
        if (is_fed(i)) { uint32_t v = r.fed[r.fed_at++]; s->r[i >> 16 & 31] = (uint64_t)(int32_t)v; if ((i >> 11 & 31) == CP0_CAUSE) s->cp0[CP0_CAUSE] = v; }
        if (!(n & 63)) { wide_n++; for (int k = 1; k < 32; k++) if ((uint64_t)(int32_t)s->r[k] != s->r[k]) wide_reg |= 1ull << k, nan_in++; }
    }
    double t = n / 100.0;
    printf("%s: %u instructions; branches %.1f%%, taken %.1f%%; FR=1 %.0f%%; misaligned %llu; wide registers a sample %.2f, mask %08X\n", argv[1], n, branches / t, taken / t, fr[1] / t, (unsigned long long)misaligned, (double)nan_in / wide_n, (uint32_t)wide_reg);
    printf(" code in"); for (int k = 0; k < 16; k++) if (pcs[k]) printf(" %X:%.1f%%", k, pcs[k] / t);
    printf("; data in (RAM/device/unmapped)"); for (int k = 0; k < 16; k++) if (area[k][0] | area[k][1] | area[k][2]) printf(" %X:%.1f/%.1f/%.2f%%", k, area[k][0] / t, area[k][1] / t, area[k][2] / t);
    printf("\n op"); for (int k = 0; k < 64; k++) if (op[k] > t / 50) printf(" %02X:%.2f", k, op[k] / t);
    printf("\n special"); for (int k = 0; k < 64; k++) if (sp[k] > t / 50) printf(" %02X:%.2f", k, sp[k] / t);
    printf("\n cop0"); for (int k = 0; k < 64; k++) if (c0[k]) printf(" %02X:%llu", k, (unsigned long long)c0[k]);
    printf("\n fpu"); for (int f = 0; f < 32; f++) for (int k = 0; k < 64; k++) if (f == 16 || f == 17 || f == 20 || f == 21) { if (fp[f][k] > t / 100) printf(" %s.%02X:%.2f", f == 16 ? "S" : f == 17 ? "D" : f == 20 ? "W" : "L", k, fp[f][k] / t); }
        else if (k == 0) { uint64_t q = 0; for (int j = 0; j < 64; j++) q += fp[f][j]; if (q > t / 100) printf(" %02X:%.2f", f, q / t); }
    printf("\n S registers"); for (int k = 0; k < 32; k++) if (sreg[k]) printf(" %d:%.2f", k, sreg[k] / t);
    printf("\n D registers"); for (int k = 0; k < 32; k++) if (dreg[k]) printf(" %d:%.2f", k, dreg[k] / t);
    printf("\n"); return r.fail || s->stop;
}
