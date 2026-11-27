#!/bin/bash
# Builds and runs the host tests for emu_messages (libcheck). Output goes to tests/build/.
# Two builds: the default EMU_FW_VERSION (1) and EMU_FW_VERSION=0x01020304.
set -e
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="$here/build"
mkdir -p "$out"
for variant in default v0x01020304; do
    defs=()
    if [ "$variant" = "v0x01020304" ]; then
        defs=(-DEMU_FW_VERSION=0x01020304U)
    fi
    gcc -std=c11 -Wall -Wextra -Werror "${defs[@]}" \
        -I"$here/../Core/Inc" \
        "$here/test_emu_messages.c" "$here/../Core/Src/emu_messages.c" \
        $(pkg-config --cflags --libs check) -o "$out/test_emu_messages_$variant"
    echo "== variant: $variant"
    "$out/test_emu_messages_$variant"
done
