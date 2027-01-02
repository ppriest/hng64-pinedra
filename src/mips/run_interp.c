// SPDX-License-Identifier: GPL-3.0-or-later
// dynarec.h's dyn_run with the interpreter, for the PC.
#include "dynarec.h"

dyn_stats_t dyn_stats; uint32_t dyn_idle[4]; bool dyn_late, dyn_idle_check;
static uint8_t *ram; extern void *calloc(__SIZE_TYPE__, __SIZE_TYPE__);
uint8_t *dyn_alloc_ram(void) { return ram = calloc(1, MIPS_RAM_SIZE); }
void dyn_init(void) { }
void dyn_reset(void) { }

void dyn_run(mips_t *s, int32_t n) {
    s->budget = s->length = n; s->credit = 0;
    bool end = false;                       // of a block, as MAME ends them: after a jump's slot, or the page
    while (s->budget > 0 && !s->stop) { if (mips_irq_pending(s)) mips_take_irq(s); end = s->in_slot; s->budget -= mips_step_cost(s); }
    if (dyn_late) while (!end && !s->stop) { end = s->in_slot || (s->pc & 0xfff) == 0xffc; s->budget -= mips_step_cost(s); }
}
