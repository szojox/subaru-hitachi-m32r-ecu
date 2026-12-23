#!/bin/sh
# Builds the emulator inside WSL (gcc). Binary goes to ~/.cache/legacy-emu/emu
# Skipped when the binary is newer than the sources; the new file is moved into place in one step, so that
# several verify_rom.py can run at the same time.
cd "$(dirname "$0")" || exit 1
D=~/.cache/legacy-emu
mkdir -p "$D" || exit 1
[ -x "$D/emu" ] && [ -z "$(find emu.c board.c board.h m32r.c m32r.h build.sh -newer "$D/emu")" ] && exit 0
T="$D/emu.$$"
gcc -O3 -flto -Wall -Wno-misleading-indentation -o "$T" emu.c board.c m32r.c -lm && mv -f "$T" "$D/emu" || { rm -f "$T"; exit 1; }
