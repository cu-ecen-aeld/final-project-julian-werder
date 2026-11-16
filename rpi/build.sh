#!/bin/bash
# Builds the Raspberry Pi 3 B+ image. Output: buildroot/output/images/sdcard.img

cd "$(dirname "$0")"
set -e

source shared.sh

# GNU configure scripts (e.g. host-tar) refuse to run as root unless this is set
export FORCE_UNSAFE_CONFIGURE=1

EXTERNAL_REL_BUILDROOT=../base_external
git submodule update --init buildroot

if [ ! -e buildroot/.config ]
then
	echo "MISSING BUILDROOT CONFIGURATION FILE, USING ${AESD_MODIFIED_DEFCONFIG}"
	make -C buildroot defconfig BR2_EXTERNAL=${EXTERNAL_REL_BUILDROOT} BR2_DEFCONFIG=${AESD_MODIFIED_DEFCONFIG_REL_BUILDROOT}
fi

make -C buildroot BR2_EXTERNAL=${EXTERNAL_REL_BUILDROOT}
