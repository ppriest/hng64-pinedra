// SPDX-License-Identifier: GPL-3.0-or-later
#include "machine.h"
#include <string.h>

static inline uint32_t be32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void combine(uint8_t *p, uint32_t v, uint32_t mask) { v = (be32(p) & ~mask) | (v & mask); v = __builtin_bswap32(v); memcpy(p, &v, 4); }

// plain memories
static uint8_t *memory(machine_t *m, uint32_t a, vtarget_t *t, uint32_t *off) {
    const struct { uint32_t base, size; uint8_t *p; vtarget_t t; } map[] = {
        { 0x20100000, sizeof m->tile, m->tile, VT_TILE },            { 0x20000000, sizeof m->sprite, m->sprite, VT_SPRITE },
        { 0x20200000, sizeof m->palette, m->palette, VT_PALETTE },   { 0x20300000, sizeof m->dlist, m->dlist, VT_DLIST },
        { 0x60200000, sizeof m->sound_ram, m->sound_ram, VT_NONE },  { 0x1f808000, sizeof m->dpram, m->dpram, VT_NONE },
        { 0x20190000, sizeof m->video_reg, m->video_reg, VT_VIDEO_REG }, { 0x20208000, sizeof m->tcram, m->tcram, VT_TCRAM },
        { 0x20010000, sizeof m->sprite_reg, m->sprite_reg, VT_SPRITE_REG }, { 0x30000000, sizeof m->ctrl3d, m->ctrl3d, VT_3D_CTRL },
        { 0x1f800000, sizeof m->nvram, m->nvram, VT_NONE },          { 0xc0000000, sizeof m->com, m->com, VT_NONE },
        { 0x30100000, sizeof m->fb3d[0], m->fb3d[0], VT_NONE },      { 0x30200000, sizeof m->fb3d[1], m->fb3d[1], VT_NONE } };
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++) if (a - map[i].base < map[i].size) { *t = map[i].t; *off = a - map[i].base; return map[i].p + *off; }
    return 0;
}

// ------------------------------------------------------------------------------------- interrupts
static void irq_update(machine_t *m) {
    if (m->irq_pending) m->irq_level = (uint32_t)__builtin_ctz(m->irq_pending);
    mips_set_irq(m->cpu, CAUSE_IP2, m->irq_pending != 0);
}
void machine_irq(machine_t *m, uint32_t bits) { m->irq_pending |= bits; irq_update(m); }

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
    if (t == VT_DLIST) return 0;                                                // write only; the status at 0x218 reads 0 too
    if (t == VT_3D_CTRL && off - 4 < 12) return 0;                              // scale, scroll: write only
    if (t == VT_TCRAM && off == 0x48) return m->line >= 448;
    if (a == 0x1f808600 && (mask & 0xff000000) && m->mcu_command != 0x0c) return (be32(p) & 0xffffff) | (uint32_t)m->io_board << 24;    // MAME: a hack
    return be32(p);
}

static void video(machine_t *m, vtarget_t t, uint32_t off, uint32_t v, uint32_t mask) { if (m->video) m->video(m, t, off, v, mask); }

void machine_write(machine_t *m, uint32_t a, uint32_t v, uint32_t mask) {
    uint32_t off; vtarget_t t;
    uint8_t *p = memory(m, a, &t, &off);
    if (p) {
        combine(p, v, mask);
        if (t != VT_NONE) video(m, t, off, v, mask);
        else if (a >> 16 == 0x1f80 && !(a & 0x8000)) m->nvram_dirty = true;
        if (t == VT_DLIST && off == 0x200) m->fifo_left = m->clock == 50000000 ? MACH_FIFO_CLOCKS_50M : (uint32_t)((uint64_t)MACH_FIFO_CLOCKS_50M * m->clock / 50000000);
        return;
    }
    if (a >> 12 == 0x1f700 || a >> 8 == 0x1f7010) {
        combine(m->sysreg + (a & 0x1fff), v, mask);
        if (a == 0x1f70100c) { m->raster[m->raster_half] = v; m->raster_half ^= 1; }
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
        if (v >> 16 == 0x55aa) m->sound_run(m, true); else if (v >> 16 == 0xaa55) m->sound_run(m, false);
    }
}

// ------------------------------------------------------------------------------------------ time
static void line_length(machine_t *m) {                 // MAME: 59.43 Hz, and 61.65 Hz with a picture of 432 lines (fatfurwa)
    uint32_t h = be32(m->tcram + 8) & 0xffff;
    m->line_len = (uint32_t)((uint64_t)m->clock * 256000000 / ((h == 0 || h == 448 ? 59430077ull : 61651673ull) * MACH_LINES));
}
static void line_start(machine_t *m) {
    if (++m->line == MACH_LINES) m->line = 0;
    if (m->line == 448) {
        if (m->vblank) m->vblank(m, m->tcram[0x51] & 1);
        line_length(m);
        machine_irq(m, IRQ_VBLANK);
    } else if (m->line == 480) machine_irq(m, IRQ_NETWORK);
    else if (!(m->line & 1) && m->line < 448 && m->line / 2 == m->raster[0] + 8) machine_irq(m, IRQ_RASTER);
}
uint32_t machine_until_event(const machine_t *m) {
    uint32_t n = (m->line_at + 255) >> 8;
    if (m->fifo_left && m->fifo_left < n) n = m->fifo_left;
    return n ? n : 1;
}
void machine_advance(machine_t *m, uint32_t clocks) {
    if (m->fifo_left) { if (m->fifo_left <= clocks) { m->fifo_left = 0; machine_irq(m, IRQ_FIFO); } else m->fifo_left -= clocks; }
    if (m->com_left) { if (m->com_left <= clocks) { m->com_left = 0; m->com[0x1003] |= 1; } else m->com_left -= clocks; }
    if (m->line_at <= clocks << 8) { m->line_at += m->line_len - (clocks << 8); line_start(m); } else m->line_at -= clocks << 8;
}

static uint32_t cpu_read(mips_t *s, uint32_t a, uint32_t mask) { return machine_read(s->host, a, mask); }
static void cpu_write(mips_t *s, uint32_t a, uint32_t v, uint32_t mask) { machine_write(s->host, a, v, mask); }

void machine_init(machine_t *m, mips_t *cpu, uint32_t clock) {
    memset(m, 0, sizeof *m);
    m->cpu = cpu; m->clock = clock; m->io_board = 1;
    cpu->host = m; cpu->io_read = cpu_read; cpu->io_write = cpu_write;
    m->rtc_reg[1] = 6; m->rtc_reg[2] = 4;
}
void machine_reset(machine_t *m) {
    for (unsigned i = 4; i < sizeof m->video_reg; i += 4) combine(m->video_reg + i, 0xdeadbeef, ~0u);  // MAME's choice
    memset(m->ctrl3d, 0, 16); memset(m->ctrl3d + 16, 8, 32);
    m->irq_pending = m->irq_level = 0; m->raster_half = false; m->raster[0] = m->raster[1] = ~0u;
    m->mcu_command = 0; m->fifo_left = 0;
    m->com_left = (uint64_t)m->clock * 8;                                       // MAME: 8 s
    m->line = 0; line_length(m); m->line_at = m->line_len;
    irq_update(m);
    if (m->sound_run) m->sound_run(m, false);
}
