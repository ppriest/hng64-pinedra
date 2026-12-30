// SPDX-License-Identifier: GPL-3.0-or-later
// The I/O board: the TMP87PH40AN with its program between the pads and the dual-port RAM. The wiring is that of MAME's src/mame/snk/hng64.cpp.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *dpram;                         // 2 KB, shared with the VR4300; byte n at n ^ dpram_xor
    uint32_t dpram_xor;
    uint8_t  in[8], analog[8];              // MAME's IN0-IN7 and AN0-AN7. Inputs are 0 when pressed
    uint8_t  out[8];                        // lamps, coin counters, the wheel's motor (5, drive sets)
    void     *host;
    void     (*irq)(void *host);            // the program asks for the VR4300's interrupt 17
} iomcu_io;

void    iomcu_init(const uint8_t *rom, iomcu_io *io);   // rom: 64 KB, the program in the last 16
void    iomcu_reset(void);
void    iomcu_run(int64_t t);               // to that count of its 8 MHz clock
void    iomcu_command(bool on);             // the VR4300's interrupt line to it
int64_t iomcu_time(void);
void    iomcu_state(uint16_t s[8]);         // pc, sp, WA, BC, DE, HL, bank, flags

#ifdef __cplusplus
}
#endif
