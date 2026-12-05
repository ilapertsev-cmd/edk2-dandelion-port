#!/bin/bash
# based on the instructions from edk2-platform
set -e
. build_common.sh

# The v2 "dtb" field is copied by LK to tags_addr and then merged with the
# dconfig-dt overlay read from the boot_para partition.  A foreign or
# truncated DTB makes ufdt_apply_overlay() fail and LK panics with
# "dconfig DT overlay failed, system not bootable" - the phone then reboots
# right after the Redmi logo.  Refuse to package a bad blob.
python3 tools/verify_dtb.py blobs/dtb

# Android Fastboot normally allocates downloaded files from the heap.  For the
# 320 MB WinPE RAM disk it must use the fixed, pre-mapped dandelion address.
python3 - <<'PY'
from pathlib import Path

path = Path("edk2/EmbeddedPkg/Application/AndroidFastboot/AndroidFastbootApp.c")
text = path.read_text()
old_free = """  // Replace any previously downloaded data
  if (mDataBuffer != NULL) {
    FreePool (mDataBuffer);
    mDataBuffer = NULL;
  }
"""
new_free = """  // The downloaded image occupies the fixed WinPE RAM disk until reboot.
  if (mDataBuffer != NULL) {
    SEND_LITERAL ("FAILRAM disk buffer is already in use");
    return;
  }
"""
if old_free not in text:
    raise SystemExit("Fastboot download cleanup pattern not found")
text = text.replace(old_free, new_free)

old_locals = """  CHAR8   Response[13];
  CHAR16  OutputString[FASTBOOT_STRING_MAX_LENGTH];"""
new_locals = """  CHAR8                 Response[13];
  CHAR16                OutputString[FASTBOOT_STRING_MAX_LENGTH];
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  WinPeAddress;"""
if old_locals not in text:
    raise SystemExit("Fastboot download local variables pattern not found")
text = text.replace(old_locals, new_locals)

old = "  mDataBuffer = AllocatePool (mNumDataBytes);"
new = """  if (mNumDataBytes > 0x14000000ULL) {
    SEND_LITERAL ("FAILImage exceeds reserved WinPE RAM disk");
    return;
  }

  WinPeAddress = 0x6AC50000ULL;
  Status = gBS->AllocatePages (
             AllocateAddress,
             EfiBootServicesData,
             EFI_SIZE_TO_PAGES (mNumDataBytes),
             &WinPeAddress
             );
  mDataBuffer = !EFI_ERROR (Status) ? (VOID *)(UINTN)WinPeAddress : NULL;"""
if old not in text:
    raise SystemExit("Fastboot allocation pattern not found")
text = text.replace(old, new)

old_imports = """#include <Protocol/AndroidFastbootTransport.h>
#include <Protocol/AndroidFastbootPlatform.h>
#include <Protocol/SimpleTextOut.h>"""
new_imports = """#include <Protocol/UsbDevice.h>
#include <Protocol/AndroidFastbootTransport.h>
#include <Protocol/AndroidFastbootPlatform.h>
#include <Protocol/SimpleTextOut.h>"""
if old_imports not in text:
    raise SystemExit("Fastboot protocol include pattern not found")
text = text.replace(old_imports, new_imports)

old_locals = """  EFI_INPUT_KEY                   Key;

  mDataBuffer = NULL;"""
new_locals = """  EFI_INPUT_KEY                   Key;
  USB_DEVICE_PROTOCOL             *UsbDevice;
  EFI_STATUS                      UsbDeviceStatus;

  DEBUG ((DEBUG_INFO, "FastbootApp: entry\\n"));
  mDataBuffer = NULL;"""
if old_locals not in text:
    raise SystemExit("Fastboot app entry pattern not found")
text = text.replace(old_locals, new_locals)

old_transport_error = """  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Fastboot: Couldn't open Fastboot Transport Protocol: %r\\n", Status));
    return Status;
  }"""
new_transport_error = """  if (EFI_ERROR (Status)) {
    UsbDeviceStatus = gBS->LocateProtocol (
                            &gUsbDeviceProtocolGuid,
                            NULL,
                            (VOID **)&UsbDevice
                            );
    if (EFI_ERROR (UsbDeviceStatus)) {
      DEBUG ((DEBUG_ERROR, "Fastboot USB unavailable: no USB_DEVICE_PROTOCOL provider (MUSB UDC/UsbDeviceDxe missing): %r\\n", UsbDeviceStatus));
    }

    DEBUG ((DEBUG_ERROR, "Fastboot: Couldn't open Fastboot Transport Protocol: %r\\n", Status));
    return Status;
  }"""
if old_transport_error not in text:
    raise SystemExit("Fastboot transport error pattern not found")
text = text.replace(old_transport_error, new_transport_error)

old_ready = "  // Talk to the user\n"
new_ready = """  DEBUG ((DEBUG_INFO, "UEFI Fastboot ready, waiting for winpe.img...\\n"));

  // Talk to the user
"""
if old_ready not in text:
    raise SystemExit("Fastboot ready message insertion point not found")
text = text.replace(old_ready, new_ready)

path.write_text(text)

inf_path = Path("edk2/EmbeddedPkg/Application/AndroidFastboot/AndroidFastbootApp.inf")
inf_text = inf_path.read_text()
old_protocol = "  gAndroidFastbootPlatformProtocolGuid\n"
new_protocol = old_protocol + "  gUsbDeviceProtocolGuid\n"
if old_protocol not in inf_text:
    raise SystemExit("Fastboot USB protocol INF pattern not found")
inf_path.write_text(inf_text.replace(old_protocol, new_protocol))

old_fv = "  if (mNumDataBytes == 0) {"
if old_fv not in text:
    raise SystemExit("Fastboot source changed unexpectedly")
PY

./build_bootshim.sh
GCC5_AARCH64_PREFIX=aarch64-linux-gnu- build -j$(nproc) -s -n 0 -a AARCH64 -t GCC5 -p MT6765Pkg/Devices/dandelion.dsc
cat BootShim/BootShim.bin workspace/Build/MT6765Pkg/DEBUG_GCC5/FV/MT6765PKG_UEFI.fd > workspace/UEFI
gzip -f workspace/UEFI

# Packaging values below are byte-for-byte identical to the stock Redmi 9A
# (dandelion, V12.5.7.0.RCDRUXM) boot.img v2 header:
#   page_size 2048, base 0x40078000, kernel 0x40080000, ramdisk 0x51B00000,
#   second 0x40F00000, tags/dtb 0x47880000, os_version 11.0.0 / 2022-11.
mkbootimg \
	--cmdline "bootopt=64S3,32N2,64N2 buildvariant=user" \
	--os_version 11.0.0 \
	--os_patch_level 2022-11 \
	--kernel workspace/UEFI.gz \
	--ramdisk blobs/initramfs \
	--base 0x40078000 \
	--kernel_offset 0x00008000 \
	--ramdisk_offset 0x11a88000 \
	--second_offset 0x00e88000 \
	--tags_offset 0x07808000 \
	--dtb_offset 0x07808000 \
	--header_version 2 \
	--dtb blobs/dtb \
	-o boot-uefi.img

python3 tools/verify_bootimg.py boot-uefi.img blobs/dtb
