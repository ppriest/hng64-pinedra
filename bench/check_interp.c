// SPDX-License-Identifier: GPL-3.0-or-later
// The interpreter against MAME's trace: R1-R31, HI, LO, FCR31 and the FPU registers before every instruction, every device access,
// and at the end RAM, COP0 and the TLB:
//   check_interp <window> <roms> <trace.tr>        writes <window>/events.bin, which replays the window without the trace
//   check_interp <window> <roms>                   replays from events.bin and checks the end alone
#include "replay.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NREG = 66, WIDTH = 17 };
static const char *name(int i) { static char b[8]; if (i < 31) snprintf(b, sizeof b, "R%d", i + 1); else if (i < 34) return (const char *[]){ "HI", "LO", "FCR31" }[i - 31]; else snprintf(b, sizeof b, "F%d", i - 34); return b; }
static int8_t digit[256];
static uint64_t hex(const char *p, int n) { uint64_t v = 0; while (n--) v = v << 4 | (uint64_t)digit[(uint8_t)*p++]; return v; }
static void push(uint32_t **a, uint32_t *n, uint32_t v) { if (!(*n & (*n - 1))) *a = realloc(*a, (*n ? *n * 2 : 1) * 4); (*a)[(*n)++] = v; }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    static replay_t r; replay_open(&r, argv[1], argv[2]);
    mips_t *s = &r.cpu; uint32_t n = 0, repeats = 0, last_i = 0; bool bad = false;
    if (argc < 4) {
        if (!replay_load_events(&r, argv[1])) { fprintf(stderr, "no events.bin\n"); return 1; }
        for (; n < r.insns && !r.fail && !s->stop; n++) {
            if (r.irq_at < r.nirq && r.irq[r.irq_at] == n) { r.irq_at++; mips_set_irq(s, CAUSE_IP2, true); mips_take_irq(s); }
            uint32_t i = mips_fetch(s, s->pc); mips_step(s);
            if (is_fed(i)) { uint32_t v = r.fed[r.fed_at++]; s->r[i >> 16 & 31] = (uint64_t)(int32_t)v; if ((i >> 11 & 31) == CP0_CAUSE) s->cp0[CP0_CAUSE] = v; }
        }
    } else {
        for (int i = 0; i < 256; i++) digit[i] = (int8_t)(i <= '9' ? i - '0' : (i & 15) + 9);
        FILE *f = fopen(argv[3], "rb"); if (!f) { perror(argv[3]); return 1; }
        setvbuf(f, 0, _IOFBF, 1 << 22);
        static char b[4096], was[NREG * WIDTH], text[64] = "", now[64]; static uint64_t m[NREG];
        uint32_t fed = 0, last_pc = 1; memset(was, 0, sizeof was);
        while (fgets(b, sizeof b, f)) {
            if (strlen(b) < NREG * WIDTH + 10 || b[NREG * WIDTH + 8] != ':') continue;
            for (int i = 0; i < NREG; i++) if (memcmp(b + i * WIDTH, was + i * WIDTH, WIDTH)) m[i] = hex(b + i * WIDTH, 16);
            memcpy(was, b, sizeof was);
            uint32_t pc = (uint32_t)hex(b + NREG * WIDTH, 8);
            snprintf(now, sizeof now, "%.40s", b + NREG * WIDTH + 10); now[strcspn(now, "\r\n")] = 0;
            if (fed) {                      // the last instruction's result is known now
                uint32_t rt = fed >> 16 & 31, v = (uint32_t)m[rt - 1]; bool cause = (fed >> 11 & 31) == CP0_CAUSE;
                if (cause && (v ^ s->cp0[CP0_CAUSE]) & ~0xfc00u) { fprintf(stderr, "Cause MAME %08X, here %08X\n", v, s->cp0[CP0_CAUSE]); bad = true; }
                if (cause) s->cp0[CP0_CAUSE] = v;
                s->r[rt] = (uint64_t)(int32_t)v; push(&r.fed, &r.nfed, v); fed = 0;
            }
            if (pc != s->pc && pc == last_pc && !s->in_slot) { repeats++; continue; }
            if (pc != s->pc && (pc == 0x80000180 || pc == 0xbfc00380)) {
                mips_set_irq(s, CAUSE_IP2, true);
                if (!mips_irq_pending(s)) { fprintf(stderr, "MAME is at %08X, but no interrupt is enabled; Status %08X\n", pc, s->cp0[CP0_STATUS]); bad = true; }
                else { mips_take_irq(s); push(&r.irq, &r.nirq, n); }
            }
            bool same = pc == s->pc && !memcmp(m, s->r + 1, 31 * 8) && m[31] == s->hi && m[32] == s->lo && (uint32_t)m[33] == s->fcr31 && !memcmp(m + 34, s->f, 256);
            if (!same || bad || r.fail || s->stop) {
                fprintf(stderr, "DIVERGENCE before instruction %u, after %08X %s (%08X)%s%s\n  MAME %08X %s, here %08X\n", n, last_pc, text, last_i, s->stop ? ": not modelled, " : "", s->stop ? s->stop : "", pc, now, s->pc);
                for (int i = 0; i < NREG; i++) { uint64_t v = i < 31 ? s->r[i + 1] : i == 31 ? s->hi : i == 32 ? s->lo : i == 33 ? s->fcr31 : s->f[i - 34], w = i == 33 ? (uint32_t)m[i] : m[i];
                    if (v != w) fprintf(stderr, "  %-5s MAME %016llX, here %016llX\n", name(i), (unsigned long long)w, (unsigned long long)v); }
                bad = true; break;
            }
            uint32_t i = mips_fetch(s, pc);
            if (is_fed(i)) fed = i;
            mips_step(s); n++;
            last_pc = pc; last_i = i; memcpy(text, now, sizeof text);
        }
        r.insns = n;
        if (fed) { fprintf(stderr, "the trace ends on a read of the time\n"); bad = true; }
    }
    bad = bad || r.fail || s->stop || !replay_end(&r, argv[1]);
    if (!bad && argc > 3) replay_save_events(&r, argv[1]);
    printf("%s: %s, %u instructions, %u of %u device accesses, %u interrupts, %u values fed, %u repeated lines; device reads: %u the board's, %u first, %u of other chips\n", argv[1], bad ? "FAIL" : "MATCH", n, r.io_at, r.nio, r.nirq, r.nfed, repeats, r.checked, r.learnt, r.others);
    return bad;
}
