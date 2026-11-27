#!/bin/bash
# Builds and runs the host tests for blproto + bl_core (libcheck). Output goes to tests/build/.
set -e
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="$here/build"
mkdir -p "$out"
gcc -std=c11 -Wall -Wextra -Werror \
    -I"$here/.." \
    "$here/test_blproto.c" "$here/../blproto.c" "$here/../bl_core.c" \
    $(pkg-config --cflags --libs check) -o "$out/test_blproto"
"$out/test_blproto"
