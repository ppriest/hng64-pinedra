# Where this comes from

- `tlcs870/`: MAME 0.289's `src/devices/cpu/tlcs870/` (BSD-3-Clause, David Haywood), without MAME's device classes; the timers and the serial port as
  counts of time. Behaviour as in MAME, its kludges included. `tlcs870_fast.cpp` is written here, GPL-3.0-or-later: the most used instructions, decoded once, and
  waits for a timer left out; `bench/check_mcu_fast.cpp` compares it with MAME's code.
- `iomcu.h`, `iomcu.cpp`: written here, GPL-3.0-or-later; the wiring is what MAME's `src/mame/snk/hng64.cpp` has (LGPL-2.1+; David Haywood, Angelo Salese,
  ElSemi, Andrew Gardner).
