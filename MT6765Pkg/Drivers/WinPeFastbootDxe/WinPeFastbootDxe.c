/** @file
  Accept a WinPE image over Android Fastboot and launch it from RAM.
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/AndroidFastbootPlatform.h>
#include <Protocol/DevicePath.h>
#include <Protocol/RamDisk.h>
#include <Protocol/SimpleFileSystem.h>

#include <Configuration/WinPeRamDisk.h>

STATIC EFI_EVENT                       mWinPeBootEvent;
STATIC EFI_BOOT_MANAGER_LOAD_OPTION    mWinPeBootOption;
STATIC EFI_DEVICE_PATH_PROTOCOL        *mWinPeRamDiskDevicePath;

STATIC
VOID
WinPeUnregisterRamDisk (
  IN EFI_RAM_DISK_PROTOCOL  *RamDisk
  )
{
  EFI_STATUS  Status;

  if (mWinPeRamDiskDevicePath == NULL) {
    return;
  }

  Status = RamDisk->Unregister (mWinPeRamDiskDevicePath);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "WinPE RAM disk unregister failed: %r\n", Status));
  } else {
    mWinPeRamDiskDevicePath = NULL;
  }
}

STATIC
EFI_STATUS
WinPeFindBootOption (
  IN  EFI_DEVICE_PATH_PROTOCOL      *RamDiskDevicePath,
  OUT EFI_BOOT_MANAGER_LOAD_OPTION  *BootOption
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

  RamDiskPathLength = GetDevicePathSize (RamDiskDevicePath) - sizeof (EFI_DEVICE_PATH_PROTOCOL);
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
               BootOption,
               LoadOptionNumberUnassigned,
               LoadOptionTypeBoot,
               LOAD_OPTION_ACTIVE,
               L"Windows 10 PE ARM64 (RAM disk)",
               FilePath,
               NULL,
               0
               );
    FreePool (FilePath);
    if (!EFI_ERROR (Status)) {
      Found = TRUE;
    }

    break;
  }

  FreePool (Handles);
  if (!Found && !EFI_ERROR (Status)) {
    Status = EFI_NOT_FOUND;
  }

  return Status;
}

STATIC
VOID
EFIAPI
WinPeBootTimer (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gBS->CloseEvent (Event);
  mWinPeBootEvent = NULL;

  EfiBootManagerBoot (&mWinPeBootOption);
  DEBUG ((
    EFI_ERROR (mWinPeBootOption.Status) ? DEBUG_ERROR : DEBUG_INFO,
    "WinPE boot returned: %r\n",
    mWinPeBootOption.Status
    ));

  EfiBootManagerFreeLoadOption (&mWinPeBootOption);
}

STATIC
EFI_STATUS
EFIAPI
WinPeFastbootFlash (
  IN CHAR8  *PartitionName,
  IN UINTN  BufferSize,
  IN VOID   *Buffer
  )
{
  EFI_STATUS             Status;
  EFI_RAM_DISK_PROTOCOL  *RamDisk;
  EFI_DEVICE_PATH        *RamDiskDevicePath;

  if (AsciiStrCmp (PartitionName, "winpe") != 0) {
    return EFI_NOT_FOUND;
  }

  if (((UINTN)Buffer != (UINTN)WINPE_RAM_DISK_BASE) ||
      !WinPeIsValidImage (Buffer, BufferSize)) {
    DEBUG ((DEBUG_ERROR, "Fastboot winpe image has an invalid size or FAT32 layout.\n"));
    return EFI_INVALID_PARAMETER;
  }

  if ((mWinPeBootEvent != NULL) || (mWinPeRamDiskDevicePath != NULL)) {
    return EFI_ALREADY_STARTED;
  }

  Status = gBS->LocateProtocol (
                  &gEfiRamDiskProtocolGuid,
                  NULL,
                  (VOID **)&RamDisk
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  RamDiskDevicePath = NULL;
  Status = RamDisk->Register (
                     WINPE_RAM_DISK_BASE,
                     WINPE_RAM_DISK_SIZE,
                     &gEfiVirtualDiskGuid,
                     NULL,
                     &RamDiskDevicePath
                     );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mWinPeRamDiskDevicePath = RamDiskDevicePath;
  Status = WinPeFindBootOption (RamDiskDevicePath, &mWinPeBootOption);
  if (EFI_ERROR (Status)) {
    WinPeUnregisterRamDisk (RamDisk);
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  WinPeBootTimer,
                  NULL,
                  &mWinPeBootEvent
                  );
  if (EFI_ERROR (Status)) {
    EfiBootManagerFreeLoadOption (&mWinPeBootOption);
    WinPeUnregisterRamDisk (RamDisk);
    return Status;
  }

  Status = gBS->SetTimer (mWinPeBootEvent, TimerRelative, 10000000);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mWinPeBootEvent);
    mWinPeBootEvent = NULL;
    EfiBootManagerFreeLoadOption (&mWinPeBootOption);
    WinPeUnregisterRamDisk (RamDisk);
    return Status;
  }

  DEBUG ((DEBUG_INFO, "WinPE RAM disk registered; boot scheduled in 1 second.\n"));
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
WinPeFastbootGetVar (
  IN  CHAR8  *Name,
  OUT CHAR8  *Value
  )
{
  if (AsciiStrCmp (Name, "product") == 0) {
    return AsciiStrCpyS (Value, 61, "dandelion");
  }

  if (AsciiStrCmp (Name, "max-download-size") == 0) {
    return AsciiStrCpyS (Value, 61, "14000000");
  }

  if (AsciiStrCmp (Name, "partition-type:winpe") == 0) {
    return AsciiStrCpyS (Value, 61, "raw");
  }

  if (AsciiStrCmp (Name, "partition-size:winpe") == 0) {
    return AsciiStrCpyS (Value, 61, "14000000");
  }

  if (AsciiStrCmp (Name, "has-slot:winpe") == 0) {
    return AsciiStrCpyS (Value, 61, "no");
  }

  Value[0] = '\0';
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
WinPeFastbootInit (
  VOID
  )
{
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
WinPeFastbootUnInit (
  VOID
  )
{
}

STATIC
EFI_STATUS
EFIAPI
WinPeFastbootErase (
  IN CHAR8  *PartitionName
  )
{
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
WinPeFastbootOemCommand (
  IN CHAR8  *Command
  )
{
  return EFI_NOT_FOUND;
}

STATIC FASTBOOT_PLATFORM_PROTOCOL mWinPeFastbootProtocol = {
  WinPeFastbootInit,
  WinPeFastbootUnInit,
  WinPeFastbootFlash,
  WinPeFastbootErase,
  WinPeFastbootGetVar,
  WinPeFastbootOemCommand
};

EFI_STATUS
EFIAPI
WinPeFastbootEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_INFO, "WinPeFastbootDxe: installing Android Fastboot platform protocol\n"));
  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gAndroidFastbootPlatformProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mWinPeFastbootProtocol
                  );
  DEBUG ((DEBUG_INFO, "WinPeFastbootDxe: protocol installation returned %r\n", Status));
  return Status;
}
