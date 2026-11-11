#!/bin/bash
# Builds and runs the host tests for emu_messages (libcheck). Output goes to tests/build/.
set -e
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="$here/build"
mkdir -p "$out"
gcc -std=c11 -Wall -Wextra -Werror \
    -I"$here/../Core/Inc" \
    "$here/test_emu_messages.c" "$here/../Core/Src/emu_messages.c" \
    $(pkg-config --cflags --libs check) -o "$out/test_emu_messages"
"$out/test_emu_messages"
