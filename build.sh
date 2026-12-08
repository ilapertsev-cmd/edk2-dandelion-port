#!/bin/bash
# based on the instructions from edk2-platform
set -e
. build_common.sh
./build_bootshim.sh
GCC5_AARCH64_PREFIX=aarch64-linux-gnu- build -j$(nproc) -s -n 0 -a AARCH64 -t GCC5 -p MT6765Pkg/Devices/roo.dsc
cat BootShim/BootShim.bin workspace/Build/MT6765Pkg/DEBUG_GCC5/FV/MT6765PKG_UEFI.fd > workspace/UEFI
gzip -f workspace/UEFI
# Stock boot.img (MIUI V12.0.7.0.QCDTRXM) header: page_size=2048,
# kernel_addr=0x40080000, ramdisk_addr=0x51b00000, tags_addr=0x47880000,
# header_version=2, DTB not embedded (dtb_size=0 - the DTB is shipped in
# the separate dtbo partition and/or handed over by the bootloader).
mkbootimg \
	--cmdline "bootopt=64S3,32N2,64N2 buildvariant=user" \
	--kernel workspace/UEFI.gz \
	--ramdisk blobs/initramfs \
	--base 0x40000000 \
	--kernel_offset 0x00080000 \
	--ramdisk_offset 0x11b00000 \
	--second_offset 0x0ff00000 \
	--tags_offset 0x07880000 \
	--header_version 2 \
	--pagesize 2048 \
	-o boot-uefi.img
