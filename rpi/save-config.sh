#!/bin/bash
# Saves the current buildroot config (after make menuconfig) back to our defconfig

cd "$(dirname "$0")"
set -e

source shared.sh

make -C buildroot savedefconfig BR2_DEFCONFIG=${AESD_MODIFIED_DEFCONFIG_REL_BUILDROOT}
