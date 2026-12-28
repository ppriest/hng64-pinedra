// SPDX-License-Identifier: GPL-3.0-or-later
// Reads qemu's log of executed addresses for bench/trace_dyn.sh; after it, the generated code from the file named: "<address> <word>" lines
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
enum { BASE = 0x60000000, SIZE = 0x1000000 };
typedef struct { uint32_t sets, ways, *tag; uint64_t miss; } cache_t;
static cache_t l1 = { 256, 4, 0, 0 }, l2 = { 2048, 8, 0, 0 }, t1 = { 1, 32, 0, 0 }, t2 = { 64, 2, 0, 0 };
static int touch(cache_t *c, uint32_t line) {           // least recently used goes. Returns 1 if it was not there
    uint32_t *t = c->tag + (line & (c->sets - 1)) * c->ways, k = 0; while (k < c->ways - 1 && t[k] != line + 1) k++;
    int miss = t[k] != line + 1; memmove(t + 1, t, k * 4); t[0] = line + 1; c->miss += (uint64_t)miss; return miss;
}
static uint32_t n[SIZE / 4], m1[SIZE / 4], m2[SIZE / 4], word[SIZE / 4];
static struct { uint32_t at; char n[24]; } name[32]; static int names;
static const char *kind(uint32_t i, uint32_t k, uint32_t stubs) {
    if (k < stubs) { int b = 0; for (int j = 0; j < names; j++) if (name[j].at <= k && name[j].at >= name[b].at) b = j; return name[b].n; }
    uint32_t rn = i >> 16 & 15, rd = i >> 12 & 15;
    if ((i & 0x0e000000) == 0x0a000000) return i >> 24 & 1 ? "calls" : (i >> 28) == 14 ? "branches, always" : "branches, conditional";
    if ((i & 0x0c000000) == 0x04000000 && (i & 0x02000010) != 0x02000010) { if (rn == 11) return i >> 20 & 1 ? "loads of MIPS registers" : (rd == 12 ? "stores to mips_t of r12" : "stores of MIPS registers"); return i >> 20 & 1 ? "loads" : "stores"; }
    if ((i & 0x0ffff000) == 0x0b700000 >> 0 || (i & 0x0fff0000) == 0x03700000 || (i & 0x0ff0f000) == 0x03700000) return "RAM checks";
    if ((i & 0x0fff0fd0) == 0x06bf0f10 || (i & 0x0fff0ff0) == 0x06bf0f30 || (i & 0x0fff0ff0) == 0x06bf0fb0 || (i & 0x0fff0ff0) == 0x06ff0fb0) return "byte swaps";
    if ((i & 0x0fef0ff0) == 0x01a00fc0) return "signs (asr 31)";
    if ((i & 0x0e000000) == 0x02000000 && rn == 9 && rd == 9) return "budget";
    if ((i & 0x0e000000) == 0x0c000000 || (i & 0x0f000000) == 0x0e000000) return "VFP";
    if ((i & 0x0ff00000) == 0x03000000 || (i & 0x0ff00000) == 0x03400000 || (i & 0x0fef0000) == 0x03a00000 || (i & 0x0fef0000) == 0x03e00000) return "constants";
    if ((i & 0x0fef0ff0) == 0x01a00000) return "moves";
    if ((i & 0x0e0000f0) == 0x000000b0 || (i & 0x0e0000f0) == 0x000000d0) return i >> 20 & 1 ? "loads" : "stores";
    return "other arithmetic";
}
int main(int argc, char **argv) {
    static char s[1 << 20]; size_t have = 0, got; int pass = 0; uint64_t total = 0; uint32_t last = ~0u, page = ~0u; (void)argc;
    l1.tag = calloc(l1.sets * l1.ways, 4); l2.tag = calloc(l2.sets * l2.ways, 4); t1.tag = calloc(32, 4); t2.tag = calloc(128, 4);
    while ((got = read(0, s + have, sizeof s - have)) > 0) {
        have += got; char *p = s, *e = s + have, *l;
        for (; (l = memchr(p, '\n', (size_t)(e - p))); p = l + 1) {
            char *q = memchr(p, '/', (size_t)(l - p)); if (!q) continue;                    // Trace 0: 0x.. [cs/pc/flags/cflags]
            uint32_t a = 0; for (q++; *q != '/'; q++) a = a << 4 | (uint32_t)(*q <= '9' ? *q - '0' : (*q | 32) - 'a' + 10);
            a -= BASE; if (a >= SIZE) continue;
            if (!a) { pass++; if (pass == 2) { memset(n, 0, sizeof n); memset(m1, 0, sizeof m1); memset(m2, 0, sizeof m2); total = l1.miss = l2.miss = t1.miss = t2.miss = 0; } continue; }     // the mark: the measured pass starts
            if (pass > 2) continue;
            n[a / 4]++; total++;
            if (a >> 12 != page) { page = a >> 12; if (touch(&t1, page)) touch(&t2, page); }
            if (a >> 5 != last) { last = a >> 5; if (touch(&l1, last)) { m1[a / 4]++; m2[a / 4] += (uint32_t)touch(&l2, last); } }
        }
        have = (size_t)(e - p); memmove(s, p, have);
    }
    FILE *f = fopen(argv[1], "r"); char b[256]; uint32_t stubs = 0, frames = 2; static struct { uint32_t a, b, pc; int wide, len; } B[65536]; int nb = 0; while (fgets(b, sizeof b, f)) { uint32_t a, v; if (sscanf(b, "code %x %x", &a, &v) == 2) word[(a - BASE) / 4] = v; else if (sscanf(b, "name %x %23[^\n]", &a, name[names].n) == 2) name[names++].at = (a - BASE) / 4; else if (sscanf(b, "block %x %x %x %d %d", &B[nb].a, &B[nb].b, &B[nb].pc, &B[nb].wide, &B[nb].len) == 5) nb++; else if (sscanf(b, "stubs %x", &a) == 1) stubs = (a - BASE) / 4; else if (b[0] == '#') fputs(b, stdout); }
    for (int w = 0; w < 2; w++) {
        uint64_t in = 0, runs = 0, guest = 0, miss = 0; uint32_t used = 0, touched = 0;
        for (int j = 0; j < nb; j++) if (B[j].wide == w) {
            uint32_t from = (B[j].a - BASE) / 4, to = (B[j].b - BASE) / 4, x = 0; for (uint32_t i = from; i < to; i++) { in += n[i]; x += n[i] > 0; miss += m1[i]; }
            if (x) { used++; touched += x; runs += n[from]; guest += (uint64_t)n[from] * (uint64_t)B[j].len; }
        }
        printf("%s: %u blocks run, %u KB of their code touched, %.0f K runs a frame, %.0f K ARM instructions, at most %.0f K MIPS, %.1f K first-cache misses\n", w ? "wide" : "narrow", used, touched / 256, (double)runs / frames / 1e3, (double)in / frames / 1e3, (double)guest / frames / 1e3, (double)miss / frames / 1e3);
    }
    for (int r = 0; r < 8; r++) {                       // the blocks that execute most
        static bool shown[65536]; int b = -1; uint64_t most = 0;
        for (int j = 0; j < nb; j++) if (!shown[j]) { uint64_t x = 0; for (uint32_t i = (B[j].a - BASE) / 4; i < (B[j].b - BASE) / 4; i++) x += n[i]; if (x > most) { most = x; b = j; } }
        if (b < 0) break;
        shown[b] = true; uint32_t from = (B[b].a - BASE) / 4, to = (B[b].b - BASE) / 4, top = 0; for (uint32_t i = from; i < to; i++) if (n[i] > top) top = n[i];
        printf("block %08x %s, %d MIPS: %.1f%%, at most %u rounds, %.1f ARM a round\n", B[b].pc, B[b].wide ? "wide" : "narrow", B[b].len, 100.0 * (double)most / (double)total, top, (double)most / top);
        if (r < 3 && getenv("LIST")) for (uint32_t i = from; i < to; i++) printf("  .word 0x%08x @ %u\n", word[i], n[i]);
    }
    printf("entered:"); for (int j = 0; j < names; j++) if (n[name[j].at]) printf(" %s %u", name[j].n, n[name[j].at]); printf("\n");
    struct { const char *k; uint64_t n, m1, m2; } K[32]; int nk = 0; uint64_t cold = 0; uint32_t lines = 0;
    for (uint32_t i = 0; i < SIZE / 4; i++) if (n[i]) {
        const char *k = kind(word[i], i, stubs); int j = 0; while (j < nk && strcmp(K[j].k, k)) j++; if (j == nk) { nk++; K[j].k = k; K[j].n = K[j].m1 = K[j].m2 = 0; }
        K[j].n += n[i]; K[j].m1 += m1[i]; K[j].m2 += m2[i]; if (i >= SIZE / 8) cold += n[i];
    }
    for (uint32_t i = 0; i < SIZE / 4; i += 8) { uint32_t t = 0; for (uint32_t j = 0; j < 8; j++) t |= n[i + j]; lines += t > 0; }
    printf("%.0f K ARM instructions a frame, %.1f%% in the cold half; %u KB of lines used; misses a frame: %.1f K of the first cache, %.1f K of the second\n", (double)total / frames / 1e3, 100.0 * (double)cold / (double)total, lines / 32, (double)l1.miss / frames / 1e3, (double)l2.miss / frames / 1e3);
    printf("address translation, code only: %.1f K misses a frame of 32 entries, %.1f K of 128\n", (double)t1.miss / frames / 1e3, (double)t2.miss / frames / 1e3);
    for (int r = 0; r < nk; r++) { int b = -1; for (int j = 0; j < nk; j++) if (K[j].n && (b < 0 || K[j].n > K[b].n)) b = j; if (K[b].n * 200 > total) printf("   %5.1f%% %s\n", 100.0 * (double)K[b].n / (double)total, K[b].k); K[b].n = 0; }
    return 0;
}
