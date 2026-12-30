# Where MAME differs from the chip and is followed

MAME 0.289 is the reference, so these are in `src/mips/`, `src/machine/` and `src/io/` as MAME has them. "The chip" is NEC's manual, not a test.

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
| The VR4300's time | One clock an instruction but for multiplies, divides and two reads of CP0; no caches, no bus | - |
| Read of Count | Three clocks: its recompiler counts one twice | - |
| The VR4300 after a sound command | Stands still for 5 us, so that the V53 catches up. Only in the checks (`command_wait`): the port runs without | - |
| Interrupt line of an I/O command | On for 1,000 of the VR4300's clocks at 50 MHz | Not known |

The I/O MCU (`src/io/tlcs870/`) has MAME's kludges too. They are listed in the core repository's `docs/MAME_KLUDGES.md`, under "IO MCU (TLCS-870)".

## Seen in MAME and not copied

| What | Why not |
|---|---|
| A write to Status counts twice when a time slice of MAME's ends exactly there, so about 1.5% of the interrupts come a clock late | It depends on every timer in MAME. The checks set the clock to MAME's at each interrupt |
| The 3D's timer starts at the clock of the last finished block, so its interrupt comes up to about 12 clocks early | The same |

## Where the port leaves MAME on purpose

| What | Why |
|---|---|
| 61.65 vblanks a second whatever the picture's height (`one_rate`) | The core's raster always has that rate. MAME gives 59.43 Hz for pictures of 448 lines |
| A coin is on for six vblanks, 0.1 s, however long the button is held | On for one frame, as a key tap in MAME can be, it can fall between two reads of a game |
| The rear speaker and the subwoofer, in `bbust2` the three guns' speakers, go to left and right at half volume each | The MiSTer has two outputs. MAME plays them as speakers of their own |
| The I/O MCU runs 50 us ahead at each command (`mcu_ahead`) | `bbust2` sends its only set-up command, and its vblank handler overwrites the byte. If the vblank comes within about 25 us the MCU never sees it, and the inputs stay off. MAME's timing at 50 MHz misses this; a boot at 100 MHz hit it |
