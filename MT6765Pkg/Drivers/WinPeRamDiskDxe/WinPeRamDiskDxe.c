/** @file
  Register Redmi 9A's fixed WinPE FAT32 image in RAM.
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/RamDisk.h>

#define WINPE_RAM_DISK_BASE  0x6AC50000ULL
#define WINPE_RAM_DISK_SIZE  0x14000000ULL

EFI_STATUS
EFIAPI
WinPeRamDiskEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                Status;
  EFI_RAM_DISK_PROTOCOL     *RamDisk;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;

  Status = gBS->LocateProtocol (
                  &gEfiRamDiskProtocolGuid,
                  NULL,
                  (VOID **)&RamDisk
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DevicePath = NULL;
  Status = RamDisk->Register (
                     WINPE_RAM_DISK_BASE,
                     WINPE_RAM_DISK_SIZE,
                     &gEfiVirtualDiskGuid,
                     NULL,
                     &DevicePath
                     );
  if (!EFI_ERROR (Status)) {
    DEBUG ((
      DEBUG_INFO,
      "WinPE RAM disk registered at 0x%LX, size 0x%LX\n",
      WINPE_RAM_DISK_BASE,
      WINPE_RAM_DISK_SIZE
      ));
  } else {
    DEBUG ((DEBUG_ERROR, "WinPE RAM disk registration failed: %r\n", Status));
  }

  if (DevicePath != NULL) {
    FreePool (DevicePath);
  }

  return EFI_SUCCESS;
}
