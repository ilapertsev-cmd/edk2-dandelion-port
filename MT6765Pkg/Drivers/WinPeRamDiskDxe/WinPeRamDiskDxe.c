/** @file
  Register Redmi 9A's fixed WinPE FAT32 image in RAM.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/RamDisk.h>
#include <Protocol/SimpleFileSystem.h>

#include <Configuration/WinPeRamDisk.h>

STATIC
EFI_STATUS
WinPeAddBootOption (
  IN EFI_DEVICE_PATH_PROTOCOL  *RamDiskDevicePath
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            HandleCount;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *BootFile;
  EFI_DEVICE_PATH_PROTOCOL         *FilePath;
  EFI_DEVICE_PATH_PROTOCOL         *HandlePath;
  UINTN                            RamDiskPathLength;
  EFI_BOOT_MANAGER_LOAD_OPTION     BootOption;
  BOOLEAN                          Found;

  EfiBootManagerConnectAll ();
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  RamDiskPathLength = GetDevicePathSize (RamDiskDevicePath) -
                      sizeof (EFI_DEVICE_PATH_PROTOCOL);
  Found = FALSE;

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiSimpleFileSystemProtocolGuid,
                    (VOID **)&FileSystem
                    );
    if (EFI_ERROR (Status)) {
      continue;
    }

    HandlePath = DevicePathFromHandle (Handles[Index]);
    if ((HandlePath == NULL) ||
        (GetDevicePathSize (HandlePath) < RamDiskPathLength) ||
        (CompareMem (HandlePath, RamDiskDevicePath, RamDiskPathLength) != 0)) {
      continue;
    }

    Status = FileSystem->OpenVolume (FileSystem, &Root);
    if (EFI_ERROR (Status)) {
      continue;
    }

    BootFile = NULL;
    Status = Root->Open (
                     Root,
                     &BootFile,
                     L"\\EFI\\Boot\\bootaa64.efi",
                     EFI_FILE_MODE_READ,
                     0
                     );
    if (EFI_ERROR (Status)) {
      Root->Close (Root);
      continue;
    }

    BootFile->Close (BootFile);
    Root->Close (Root);

    FilePath = FileDevicePath (Handles[Index], L"\\EFI\\Boot\\bootaa64.efi");
    if (FilePath == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      break;
    }

    Status = EfiBootManagerInitializeLoadOption (
               &BootOption,
               LoadOptionNumberUnassigned,
               LoadOptionTypeBoot,
               LOAD_OPTION_ACTIVE,
               L"Windows 10 PE ARM64 (RAM disk)",
               FilePath,
               NULL,
               0
               );
    FreePool (FilePath);
    if (EFI_ERROR (Status)) {
      break;
    }

    Status = EfiBootManagerAddLoadOptionVariable (&BootOption, 0);

    EfiBootManagerFreeLoadOption (&BootOption);
    Found = !EFI_ERROR (Status);
    break;
  }

  if (HandleCount != 0) {
    FreePool (Handles);
  }
  if (!Found && !EFI_ERROR (Status)) {
    Status = EFI_NOT_FOUND;
  }

  return Status;
}

STATIC
EFI_STATUS
WinPeRemoveStaleBootOptions (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_BOOT_MANAGER_LOAD_OPTION  *BootOptions;
  UINTN                         BootOptionCount;
  UINTN                         Index;

  BootOptions = EfiBootManagerGetLoadOptions (
                  &BootOptionCount,
                  LoadOptionTypeBoot
                  );
  for (Index = 0; Index < BootOptionCount; Index++) {
    if ((BootOptions[Index].Description != NULL) &&
        (StrCmp (BootOptions[Index].Description, L"Windows 10 PE ARM64 (RAM disk)") == 0)) {
      Status = EfiBootManagerDeleteLoadOptionVariable (
                 BootOptions[Index].OptionNumber,
                 LoadOptionTypeBoot
                 );
      if (EFI_ERROR (Status)) {
        EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
        return Status;
      }
    }
  }

  EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
  return EFI_SUCCESS;
}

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

  Status = WinPeRemoveStaleBootOptions ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Removing stale WinPE boot option failed: %r\n", Status));
    return Status;
  }

  if (!WinPeIsValidImage ((CONST VOID *)(UINTN)WINPE_RAM_DISK_BASE, WINPE_RAM_DISK_SIZE)) {
    return EFI_SUCCESS;
  }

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
  if (!EFI_ERROR (Status) && (DevicePath == NULL)) {
    Status = EFI_DEVICE_ERROR;
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "WinPE RAM disk registration failed: %r\n", Status));
    return Status;
  }

  Status = WinPeAddBootOption (DevicePath);
  if (EFI_ERROR (Status)) {
    EFI_STATUS  UnregisterStatus;

    UnregisterStatus = RamDisk->Unregister (DevicePath);
    if (EFI_ERROR (UnregisterStatus)) {
      DEBUG ((DEBUG_ERROR, "WinPE RAM disk cleanup failed: %r\n", UnregisterStatus));
    }

    DEBUG ((DEBUG_ERROR, "WinPE boot option setup failed: %r\n", Status));
  }

  FreePool (DevicePath);
  return Status;
}
