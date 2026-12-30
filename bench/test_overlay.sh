#!/bin/sh
# In WSL: sh bench/test_overlay.sh
cd "$(dirname "$0")/.." && mkdir -p build/x86 && gcc -O1 -g -fsanitize=address,undefined -std=gnu11 -Wall -Wextra -o build/x86/test_overlay bench/test_overlay.c src/port/overlay.c -lpthread && build/x86/test_overlay
