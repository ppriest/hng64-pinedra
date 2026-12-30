// SPDX-License-Identifier: GPL-3.0-or-later
#include "system.h"
#include "../sound/thread.h"

// The callbacks only note what was asked and end the run: they are reached from recompiled code
static void asked_mcu(machine_t *m) { system_t *s = (system_t *)m; s->mcu_asked = true; mips_stop(m->cpu); }
static void read_mcu(machine_t *m) { system_t *s = (system_t *)m; uint64_t t = machine_time(m); if (t >= s->mcu_fine) mips_stop(m->cpu); if (t + s->cfg.clock / 1000 > s->mcu_fine) s->mcu_fine = t + s->cfg.clock / 1000; }
static void asked_sound(machine_t *m) { ((system_t *)m)->sound_asked |= 1u << SND_COMMAND; mips_stop(m->cpu); }
static void sound_wrote(machine_t *m) { ((system_t *)m)->sound_asked |= 1u << SND_RAM; }
static void sound_run(machine_t *m, bool on) { system_t *s = (system_t *)m; s->sound_asked = (s->sound_asked & ~(1u << SND_ON | 1u << SND_OFF)) | 1u << (on ? SND_ON : SND_OFF); mips_stop(m->cpu); }
static void mcu_irq(void *host) { machine_irq(host, IRQ_MCU); }

void system_init(system_t *s, const system_config *c) {
    s->cfg = *c;
    machine_init(&s->m, &s->cpu, c->clock, snd_open(c->samples, c->sound_div));
    s->m.mcu_irq = asked_mcu; if (c->mcu_idle) s->m.mcu_read = read_mcu; s->m.sound_irq = asked_sound; s->m.sound_run = sound_run; s->m.sound_wrote = sound_wrote;
    s->io.dpram = s->m.dpram; s->io.dpram_xor = 0; s->io.host = &s->m; s->io.irq = mcu_irq;
    for (int i = 0; i < 8; i++) s->io.in[i] = 0xff;
    iomcu_init(c->mcu_rom, &s->io);
}
void system_reset(system_t *s) {
    mips_reset(&s->cpu); machine_reset(&s->m); iomcu_reset(); snd_reset();
    s->mcu_at = s->cfg.mcu_step; s->mcu_fine = 0; s->sound_at = s->cfg.sound_step; s->mcu_off = 0; s->mcu_asked = false; s->sound_asked = 0;
}

static void mcu_to(system_t *s, uint64_t t) {
    if (s->before_mcu) s->before_mcu(s->host, t);
    iomcu_run((int64_t)(t * 8000000 / s->cfg.clock));
}
static void level_mcu(system_t *s) {
    uint64_t now = s->m.now;
    if (s->mcu_off && s->mcu_off <= now) { mcu_to(s, s->mcu_off); iomcu_command(false); s->mcu_off = 0; }
    if (s->mcu_asked && now + s->cfg.clock / 500 > s->mcu_fine) s->mcu_fine = now + s->cfg.clock / 500;
    mcu_to(s, now); s->mcu_at = now + (now >= s->mcu_fine && s->cfg.mcu_idle ? s->cfg.mcu_idle : s->cfg.mcu_step);
    if (s->mcu_asked) { s->mcu_asked = false; iomcu_command(true); if (s->cfg.mcu_ahead) iomcu_run((int64_t)((now + s->cfg.mcu_ahead) * 8000000 / s->cfg.clock)); s->mcu_off = now + s->cfg.clock / 50000; }     // MAME: for 1,000 of the VR4300's clocks at 50 MHz
}
static void level_sound(system_t *s) {
    machine_t *m = &s->m; int64_t t = (int64_t)(m->now * 32 / (s->cfg.clock / 1000000));
    s->sound_at = m->now + s->cfg.sound_step;
    if (s->cfg.sound_apart) {
        for (uint32_t i = 0; i < 4; i++) if (s->sound_asked >> i & 1) thread_post(&(snd_event){ t, i, { m->to_sound[0], m->to_sound[1] } });
        s->sound_asked = 0; thread_time(t); thread_answer(m->from_sound); return;
    }
    snd_run(t, true);
    for (uint32_t i = 0; i < 4; i++) if (s->sound_asked >> i & 1) snd_event_now(&(snd_event){ t, i, { m->to_sound[0], m->to_sound[1] } });
    if (s->sound_asked >> SND_COMMAND & 1) { m->now += s->cfg.command_wait; machine_ran(m); }
    s->sound_asked = 0;
    snd_mail(m->to_sound, m->from_sound);
}
void system_level(system_t *s) { level_mcu(s); level_sound(s); }

void system_slice(system_t *s, uint64_t until) {
    machine_t *m = &s->m; uint64_t t = machine_next(m);
    if (until < t) t = until;
    if (s->mcu_at < t) t = s->mcu_at;
    if (s->sound_at < t) t = s->sound_at;
    if (t > m->now) s->run(&s->cpu, t - m->now < 0x40000000 ? (int32_t)(t - m->now) : 0x40000000);
    machine_ran(m);
    // MAME's order: the others see all that the VR4300 did in its run, and it sees in the next what they did
    if (s->mcu_asked || m->now >= s->mcu_at || (s->mcu_fine > m->now && s->mcu_at > m->now + s->cfg.mcu_step) || (s->mcu_off && s->mcu_off <= m->now)) level_mcu(s);
    if (s->sound_asked || m->now >= s->sound_at) level_sound(s);
}
