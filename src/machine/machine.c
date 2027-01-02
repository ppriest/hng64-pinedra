// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine.h"
#include <stddef.h>
#include <string.h>

static inline uint32_t be32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void combine(uint8_t *p, uint32_t v, uint32_t mask) { v = (be32(p) & ~mask) | (v & mask); v = __builtin_bswap32(v); memcpy(p, &v, 4); }

// plain memories
static uint8_t *memory(machine_t *m, uint32_t a, vtarget_t *t, uint32_t *off) {
    #define AT(x) offsetof(machine_t, x), sizeof m->x
    static const struct { uint32_t base, at, size; vtarget_t t; } map[] = {     // those asked for most come first
        { 0x20300000, AT(dlist), VT_DLIST },          { 0x20100000, AT(tile), VT_TILE },            { 0x20000000, AT(sprite), VT_SPRITE },
        { 0x20200000, AT(palette), VT_PALETTE },      { 0x20208000, AT(tcram), VT_TCRAM },          { 0x20190000, AT(video_reg), VT_VIDEO_REG },
        { 0x20010000, AT(sprite_reg), VT_SPRITE_REG }, { 0x30000000, AT(ctrl3d), VT_3D_CTRL },      { 0x1f808000, AT(dpram), VT_NONE },
        { 0xc0000000, AT(com), VT_NONE },             { 0x1f800000, AT(nvram), VT_NONE },           { 0x30100000, AT(fb3d[0]), VT_NONE }, { 0x30200000, AT(fb3d[1]), VT_NONE } };
    #undef AT
    if (a - 0x60200000 < 0x200000) { *t = VT_NONE; *off = a - 0x60200000; return m->sound_ram + *off; }
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++) if (a - map[i].base < map[i].size) { *t = map[i].t; *off = a - map[i].base; return (uint8_t *)m + map[i].at + *off; }
    return 0;
}

// ------------------------------------------------------------------------------------- interrupts
static void irq_update(machine_t *m) {
    if (m->irq_pending) m->irq_level = (uint32_t)__builtin_ctz(m->irq_pending);
    if (m->irq_line) m->irq_line(m, m->irq_pending != 0); else mips_set_irq(m->cpu, CAUSE_IP2, m->irq_pending != 0);
}
void machine_irq(machine_t *m, uint32_t bits) { m->irq_pending |= bits; irq_update(m); }

// ------------------------------------------------------------------------------------------ time
uint64_t machine_time(const machine_t *m) { return m->now + (uint64_t)mips_ran(m->cpu); }
uint64_t machine_next(const machine_t *m) {
    uint64_t f = m->vblank_at_f < m->line_at_f ? m->vblank_at_f : m->line_at_f, t = f >> MACH_FRAC;
    if (m->fifo_at && m->fifo_at < t) t = m->fifo_at;
    if (m->com_at && m->com_at < t) t = m->com_at;
    if (m->compare_at && m->compare_at < t) t = m->compare_at;
    return t + 1;
}
// in a callback, after an event was set: the run ends there at the latest
static void sooner(machine_t *m) {
    mips_t *s = m->cpu; int32_t left = s->budget - s->credit; uint64_t t = machine_time(m), at = machine_next(m); int32_t n = at > t ? (at - t < 0x40000000 ? (int32_t)(at - t) : 0x40000000) : 0;
    if (n < left) { s->length -= left - n; s->budget -= left - n; }
}
uint32_t machine_line(const machine_t *m) { return (uint32_t)((m->first_blank + (((machine_time(m) << MACH_FRAC) - m->vblank_f + m->line_f / 1536) / m->line_f)) % MACH_LINES); }
// the first time after t that the beam is at the start of that line
static uint64_t when(const machine_t *m, uint32_t line, uint64_t t) {
    uint64_t at = m->vblank_f + (line + MACH_LINES - m->first_blank) % MACH_LINES * m->line_f;
    while (at <= t + m->line_f / 1536) at += m->frame_f;
    return at;
}
static void next_line(machine_t *m, uint64_t t) {       // of those that ask for an interrupt
    uint32_t lines[3] = { 448, 480, m->raster[0] + 8 < 224 ? 2 * (m->raster[0] + 8) : 448 }; m->line_at_f = ~0ull;
    for (int i = 0; i < 3; i++) { uint64_t at = when(m, lines[i], t); if (at < m->line_at_f) { m->line_at_f = at; m->line_at = lines[i]; } }
}
static void vblank(machine_t *m, uint64_t t) {
    m->vblank_f = t; m->vblank_at_f = t + m->frame_f; m->vblanks++;
    if (m->vblank) m->vblank(m, m->tcram[0x51] & 1);
}
static void frame_length(machine_t *m, uint64_t millionths) {   // of a clock
    m->frame_f = ((millionths << MACH_FRAC) + 500000) / 1000000; m->line_f = m->frame_f / MACH_LINES;
}
// MAME: 59.43 Hz for a picture of 448 lines, 61.65 Hz for any other (fatfurwa has 432). The last vblank stays where it was
static void raster(machine_t *m) {
    uint32_t from = be32(m->tcram + 4) & 0xffff, size = be32(m->tcram + 8); uint64_t t = machine_time(m) << MACH_FRAC;
    if (!(size >> 16) || !(size & 0xffff)) return;              // MAME: the screen is off, nothing else changes
    size &= 0xffff; m->first_line = from; m->first_blank = from + size;
    frame_length(m, (uint64_t)m->clock * 1000000000 / (size == 448 && !m->one_rate ? 59430077 : 61651673) * 1000);
    if (t - m->vblank_f >= m->frame_f) vblank(m, t); else m->vblank_at_f = m->vblank_f + m->frame_f;
    next_line(m, t); sooner(m);
}
void machine_ran(machine_t *m) {
    mips_t *s = m->cpu; m->now += (uint64_t)mips_ran(s); s->length = s->budget = s->credit = 0;
    while (m->vblank_at_f >> MACH_FRAC < m->now) vblank(m, m->vblank_at_f);
    while (m->line_at_f >> MACH_FRAC < m->now) {
        uint32_t l = m->line_at; next_line(m, m->line_at_f);
        machine_irq(m, l == 448 ? IRQ_VBLANK : l == 480 ? IRQ_NETWORK : IRQ_RASTER);
    }
    if (m->fifo_at && m->fifo_at < m->now) { m->fifo_at = 0; machine_irq(m, IRQ_FIFO); }
    if (m->com_at && m->com_at < m->now) { m->com_at = 0; m->com[0x1003] |= 1; }
    if (m->compare_at && m->compare_at < m->now) { m->compare_at = 0; mips_set_irq(s, CAUSE_IP7, true); }
}
// Count goes up every other clock
static uint32_t count(mips_t *s) { machine_t *m = s->host; return (uint32_t)((machine_time(m) + 2 - m->count_zero) >> 1); }      // + 2: MAME reads it before this instruction's last clock
static void timer(mips_t *s) {
    machine_t *m = s->host; uint64_t t = machine_time(m);
    if (s->cp0[CP0_COUNT] != m->count_was) { m->count_zero = t + 1 - 2 * (uint64_t)s->cp0[CP0_COUNT]; m->count_was = s->cp0[CP0_COUNT]; }
    m->compare_at = t + 2 * (uint64_t)(uint32_t)(s->cp0[CP0_COMPARE] - count(s)); sooner(m);
}

// ------------------------------------------------------------------------------- RTC62423, 4 bits
static uint32_t rtc_read(machine_t *m, uint32_t r) {
    int t[7] = { 0, 0, 0, 1, 1, 0, 0 };
    if (r >= 13) return r == 13 ? m->rtc_reg[0] | 0x10u : m->rtc_reg[r - 13];   // bit 4 is the board's: no "system log reader"
    if (m->wall_clock) m->wall_clock(m, t);
    if (r == 12) return (uint32_t)t[6];
    int v = t[r / 2]; uint32_t pm = 0;
    if (r / 2 == 2 && !(m->rtc_reg[2] & 4)) { pm = v >= 12; v = v % 12 ? v % 12 : 12; }
    return r & 1 ? (uint32_t)(v / 10) | (r == 5 ? pm << 2 : 0) : (uint32_t)(v % 10);
}

// --------------------------------------------------------------------------------------- the bus
uint32_t machine_read(machine_t *m, uint32_t a, uint32_t mask) {
    uint32_t off; vtarget_t t;
    if (a >> 12 == 0x1f700 || a >> 8 == 0x1f7010) {
        uint32_t r = a & 0x1fff;
        return r == 0x1c ? 0 : r == 0x1084 ? 2 : be32(m->sysreg + r);
    }
    if (a - 0x1f701100 < 0x20) return a == 0x1f701104 ? m->irq_level : ~0u;
    if (a - 0x1f701200 < 0x80) return a == 0x1f701254 ? 0 : ~0u;                // DMA status: idle
    if (a - 0x1f702100 < 0x80) return a & 4 ? rtc_read(m, a >> 3 & 15) : ~0u;
    if (a == 0x68000000) return (uint32_t)m->to_sound[0] << 16 | m->to_sound[1];
    if (a == 0x68000004) return (uint32_t)m->from_sound[0] << 16 | m->from_sound[1];
    const uint8_t *p = memory(m, a, &t, &off);
    if (!p) return 0;
    if (a >> 12 == 0x1f808 && m->mcu_read) m->mcu_read(m);
    if (t == VT_DLIST) return 0;                                                // write only; the status at 0x218 reads 0 too
    if (t == VT_3D_CTRL && off - 4 < 12) return 0;                              // scale, scroll: write only
    if (t == VT_TCRAM && off == 0x48) { uint32_t l = machine_line(m); return l >= m->first_blank || l < m->first_line ? ~0u : 0; }
    if (a == 0x1f808600 && (mask & 0xff000000) && m->mcu_command != 0x0c) return (be32(p) & 0xffffff) | (uint32_t)m->io_board << 24;    // MAME: a hack
    return be32(p);
}

static void video(machine_t *m, vtarget_t t, uint32_t off, uint32_t v, uint32_t mask) { if (m->video) m->video(m, t, off, v, mask); }

void machine_write(machine_t *m, uint32_t a, uint32_t v, uint32_t mask) {
    uint32_t off; vtarget_t t;
    uint8_t *p = memory(m, a, &t, &off);
    if (p) {
        if (t != VT_NONE) video(m, t, off, v, mask);
        combine(p, v, mask);
        if (t != VT_NONE) { if (t == VT_TCRAM && off == 8 && m->resized) m->resized(m); }
        else if (a >> 16 == 0x1f80 && !(a & 0x8000)) m->nvram_dirty = true;
        else if (a >> 28 == 6 && m->sound_on && m->sound_wrote) m->sound_wrote(m);
        if (t == VT_DLIST && off == 0x200) { m->fifo_at = machine_time(m) + m->fifo_clocks; sooner(m); }
        if (t == VT_TCRAM && off == 8) raster(m);
        return;
    }
    if (a >> 12 == 0x1f700 || a >> 8 == 0x1f7010) {
        combine(m->sysreg + (a & 0x1fff), v, mask);
        if (a == 0x1f70100c) { m->raster[m->raster_half] = v; m->raster_half ^= 1; next_line(m, machine_time(m) << MACH_FRAC); sooner(m); }
        if (a == 0x1f701084) m->mcu_command = (uint8_t)v;
    } else if (a == 0x1f70111c) { m->irq_pending &= ~(v & mask); irq_update(m); }
    else if (a == 0x1f701204 || a == 0x1f701214 || a == 0x1f701224) {
        uint32_t *d = &m->dma[(a >> 4 & 15)]; *d = (*d & ~mask) | (v & mask);
        if (a == 0x1f701224) for (; (int32_t)m->dma[2] >= 0; m->dma[2]--, m->dma[0] += 4, m->dma[1] += 4) mips_phys_wr32(m->cpu, m->dma[1], mips_phys_rd32(m->cpu, m->dma[0]));
    } else if (a - 0x1f702100 < 0x80) { if ((a & 4) && (a >> 3 & 15) >= 13) m->rtc_reg[(a >> 3 & 15) - 13] = v & 15; }
    else if (a == 0x1f7021c4) { if ((mask >> 16) && m->mcu_irq) m->mcu_irq(m); }
    else if (a - 0x2000d800 < 0x1800) {                                         // clears words of two sprites
        static const uint8_t word[2][4] = { { 0, 8, 0x10, 0x18 }, { 4, 0x14, 0x1c, 0x1c } };
        uint32_t odd = a >= 0x2000e400, spr = 0x20000000 + (a - (odd ? 0x2000e400 : 0x2000d800)) * 16;
        for (uint32_t h = 0; h < 2; h++) if (mask & (h ? (odd ? 0xffff : 0xff00) : 0xffff0000))
            for (uint32_t i = 0; i < 4 - odd; i++) mips_phys_wr32(m->cpu, spr + h * 0x20 + word[odd][i], 0);
    } else if (a == 0x68000000) {
        if (mask >> 16) m->to_sound[0] = (uint16_t)((m->to_sound[0] & ~(mask >> 16)) | (v & mask) >> 16);
        if (mask & 0xffff) m->to_sound[1] = (uint16_t)((m->to_sound[1] & ~mask) | (v & mask & 0xffff));
    } else if (a == 0x68000008) { if ((mask >> 16) && (v >> 16 & 1) && m->sound_irq) m->sound_irq(m); }
    else if (a == 0x6f000000 && (mask >> 16) && m->sound_run) {
        if (v >> 16 == 0x55aa) { m->sound_on = true; m->sound_run(m, true); } else if (v >> 16 == 0xaa55) { m->sound_on = false; m->sound_run(m, false); }
    }
}

static uint32_t cpu_read(mips_t *s, uint32_t a, uint32_t mask) { return machine_read(s->host, a, mask); }
static void cpu_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) { machine_write(s->host, a, v, mask); }

// Within a run every read gives the same again, but for the beam's place and the clock chip
static bool cpu_skip(mips_t *s, const uint32_t *a, uint32_t n, uint32_t times) {
    (void)s; (void)times; for (uint32_t i = 0; i < n; i++) if ((a[i] & ~3u) == 0x20208048 || a[i] - 0x1f702100 < 0x80) return false;
    return true;
}
static bool cpu_same(mips_t *s, const uint32_t *a, const uint32_t *mask, const uint32_t *v, uint32_t n) {
    if (!cpu_skip(s, a, n, 0)) return false;
    for (uint32_t i = 0; i < n; i++) if ((machine_read(s->host, a[i], mask[i]) ^ v[i]) & mask[i]) return false;
    return true;
}
void machine_init(machine_t *m, mips_t *cpu, uint32_t clock, uint8_t *sound_ram) {
    memset(m, 0, sizeof *m); m->sound_ram = sound_ram;
    m->cpu = cpu; m->clock = clock; m->io_board = 1;
    cpu->host = m; cpu->io_read = cpu_read; cpu->io_write = cpu_write; cpu->count = count; cpu->timer_changed = timer; cpu->skip_reads = cpu_skip; cpu->same_reads = cpu_same;
    m->rtc_reg[1] = 6; m->rtc_reg[2] = 4;
}
void machine_reset(machine_t *m) {
    for (unsigned i = 4; i < sizeof m->video_reg; i += 4) combine(m->video_reg + i, 0xdeadbeef, ~0u);  // MAME's choice
    memset(m->ctrl3d, 0, 16); memset(m->ctrl3d + 16, 8, 32);
    m->irq_pending = m->irq_level = 0; m->raster_half = false; m->raster[0] = m->raster[1] = ~0u;
    m->mcu_command = 0; m->now = m->fifo_at = m->compare_at = m->count_zero = 0; m->cpu->length = m->cpu->budget = m->cpu->credit = 0;
    m->fifo_clocks = (uint32_t)((uint64_t)MACH_FIFO_CLOCKS_50M * (m->clock / 1000000) / 50);
    m->com_at = (uint64_t)m->clock * 8;                                         // MAME: 8 s
    // MAME: a vblank starts at power-on, and until the game sets the picture's size a line is 1,536 clocks of 50 MHz
    m->first_line = 0; m->first_blank = 448; m->vblanks = 0; m->vblank_f = 0; frame_length(m, (uint64_t)MACH_LINES * 1536 * 1000000 * (m->clock / 1000000) / 50); m->vblank_at_f = m->frame_f; next_line(m, 0);
    irq_update(m); m->sound_on = false;
    if (m->sound_run) m->sound_run(m, false);
}
