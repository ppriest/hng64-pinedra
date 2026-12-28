# Where MAME differs from the chip and is followed

MAME 0.289 is the reference, so these are in `src/mips/interp.c` and `src/machine/machine.c` as MAME has them. "The chip" is NEC's manual, not a test.

| What | MAME | The chip |
|---|---|---|
| NEG.S, NEG.D of a zero | Always -0 | The sign flips |
| ADD, ADDI, SUB, DADD with overflow | No exception | Overflow exception |
| DIV, DIVU, DDIV, DDIVU by zero | HI and LO keep their values | Undefined |
| Address that is not aligned | Low bits dropped | Address error exception |
| COP1 with Status.CU1 clear | Works | Coprocessor unusable exception |
| FP exceptions | Only a division by +0 with its enable bit set | All, and the cause and flag bits |
| Conversion to an integer out of range | The most negative integer | Unimplemented operation exception |
| Random | From Count, and as if there were 48 entries | Counts down from 31 to Wired |
| I/O board number at 0x1F808600 | From the driver, by set | From the I/O MCU |
| Network at 0xC0001000 | Bit 0 is set 8 s after reset | Another cabinet, or a looped plug |
