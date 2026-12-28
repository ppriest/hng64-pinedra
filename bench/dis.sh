#!/bin/sh
# In WSL: the ARM code of the first failure of a fuzz run: sh bench/dis.sh <cases> <seed>
cd "$(dirname "$0")/.."
DUMP=1 qemu-arm build/arm/check_dyn fuzz $1 $2 > build/dis.txt 2>&1
grep -v '^\.word\|^block' build/dis.txt; grep '^\.word\|^block' build/dis.txt | sed 's/^block/@ block/' > build/dis.s
arm-linux-gnueabihf-as -mcpu=cortex-a9 -mfpu=neon -o build/dis.o build/dis.s
grep '^@' build/dis.s
sed 's/^@.*/nop/' build/dis.s | arm-linux-gnueabihf-as -mcpu=cortex-a9 -mfpu=neon -o build/dis.o -
arm-linux-gnueabihf-objcopy -O binary build/dis.o build/dis.bin && arm-linux-gnueabihf-objdump -D -b binary -marm -M reg-names-raw build/dis.bin | tail -n +8 | cut -f1,3- 
