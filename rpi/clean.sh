#!/bin/bash
# Removes the buildroot output (the next build.sh starts from scratch and takes hours)

cd "$(dirname "$0")"
set -e

make -C buildroot distclean
