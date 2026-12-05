/** @file
  Load Redmi 9A's WinPE image from the cache partition into a RAM disk.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/DebugLib.h>
#include <Guid/GlobalVariable.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/RamDisk.h>
#include <Protocol/SimpleFileSystem.h>

#include <Configuration/WinPeRamDisk.h>

#define WINPE_ERROR_STALL_US  5000000U

STATIC
VOID
WinPeWriteDiagnostic (
  IN CONST CHAR8  *Message
  )
{
  SerialPortInitialize ();
  SerialPortWrite ((UINT8 *)(UINTN)Message, AsciiStrLen (Message));
}

STATIC
EFI_STATUS
WinPeReportFailure (
  IN EFI_STATUS   Status,
  IN CONST CHAR8  *Stage
  )
{
  WinPeWriteDiagnostic ("WinPE: ERROR; details follow\n");
  DEBUG ((DEBUG_ERROR, "WinPE: %a failed: %r\n", Stage, Status));
  gBS->Stall (WINPE_ERROR_STALL_US);
  return Status;
}

STATIC
EFI_STATUS
WinPeReadCacheImage (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_HANDLE                    *Handles;
  UINTN                         HandleCount;
  UINTN                         Index;
  UINTN                         CacheMatches;
  EFI_PARTITION_INFO_PROTOCOL   *PartitionInfo;
  EFI_BLOCK_IO_PROTOCOL         *BlockIo;
  EFI_HANDLE                    CacheHandle;
  UINT64                        ExpectedBlockCount;

  WinPeWriteDiagnostic ("WinPE: locating MMC/GPT cache partition\n");
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiPartitionInfoProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    if (Status == EFI_NOT_FOUND) {
      WinPeWriteDiagnostic ("WinPE: MmcDxe/PartitionDxe published no GPT partitions\n");
    }

    return Status;
  }

  WinPeWriteDiagnostic ("WinPE: partition handles available\n");
  ExpectedBlockCount = WINPE_CACHE_PARTITION_SIZE / WINPE_CACHE_BLOCK_SIZE;
  CacheMatches       = 0;
  CacheHandle        = NULL;
  Status             = EFI_NOT_FOUND;

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiPartitionInfoProtocolGuid,
                    (VOID **)&PartitionInfo
                    );
    if (EFI_ERROR (Status)) {
      break;
    }

    if ((PartitionInfo->Type != PARTITION_TYPE_GPT) ||
        (CompareMem (
           PartitionInfo->Info.Gpt.PartitionName,
           L"cache",
           sizeof (L"cache")
           ) != 0)) {
      continue;
    }

    CacheMatches++;
    if (CacheMatches > 1) {
      Status = EFI_COMPROMISED_DATA;
      break;
    }

    CacheHandle = Handles[Index];
  }

  if (!EFI_ERROR (Status) && (CacheMatches == 0)) {
    WinPeWriteDiagnostic ("WinPE: GPT cache partition not found\n");
    Status = EFI_NOT_FOUND;
  }

  if (!EFI_ERROR (Status) && (CacheMatches == 1)) {
    Status = gBS->HandleProtocol (
                    CacheHandle,
                    &gEfiPartitionInfoProtocolGuid,
                    (VOID **)&PartitionInfo
                    );
    if (!EFI_ERROR (Status) &&
        (PartitionInfo->Revision != EFI_PARTITION_INFO_PROTOCOL_REVISION)) {
      Status = EFI_COMPROMISED_DATA;
    }

    if (!EFI_ERROR (Status)) {
      Status = gBS->HandleProtocol (
                      CacheHandle,
                      &gEfiBlockIoProtocolGuid,
                      (VOID **)&BlockIo
                      );
    }

    if (!EFI_ERROR (Status) &&
        ((BlockIo->Media == NULL) ||
         !BlockIo->Media->MediaPresent ||
         !BlockIo->Media->LogicalPartition ||
         (BlockIo->Media->BlockSize != WINPE_CACHE_BLOCK_SIZE) ||
         (PartitionInfo->Info.Gpt.EndingLBA < PartitionInfo->Info.Gpt.StartingLBA) ||
         ((PartitionInfo->Info.Gpt.EndingLBA - PartitionInfo->Info.Gpt.StartingLBA) !=
          (ExpectedBlockCount - 1)) ||
         (BlockIo->Media->LastBlock != (ExpectedBlockCount - 1)))) {
      Status = EFI_COMPROMISED_DATA;
    }

    if (!EFI_ERROR (Status)) {
      WinPeWriteDiagnostic ("WinPE: GPT cache is 432 MiB; size check passed\n");
      SetMem (
        (VOID *)(UINTN)WINPE_RAM_DISK_BASE,
        (UINTN)WINPE_RAM_DISK_SIZE,
        0
        );
      WinPeWriteDiagnostic ("WinPE: reading 320 MiB to 0x6AC50000\n");
      Status = BlockIo->ReadBlocks (
                          BlockIo,
                          BlockIo->Media->MediaId,
                          0,
                          (UINTN)WINPE_RAM_DISK_SIZE,
                          (VOID *)(UINTN)WINPE_RAM_DISK_BASE
                          );
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "Reading WinPE image from cache failed: %r\n", Status));
      } else {
        WinPeWriteDiagnostic ("WinPE: cache read completed\n");
      }
    }
  }

  if (HandleCount != 0) {
    FreePool (Handles);
  }

  return Status;
}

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
  UINT16                           BootNext;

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
    if (!EFI_ERROR (Status)) {
      BootNext = (UINT16)BootOption.OptionNumber;
      Status = gRT->SetVariable (
                      EFI_BOOT_NEXT_VARIABLE_NAME,
                      &gEfiGlobalVariableGuid,
                      EFI_VARIABLE_NON_VOLATILE |
                      EFI_VARIABLE_BOOTSERVICE_ACCESS |
                      EFI_VARIABLE_RUNTIME_ACCESS,
                      sizeof (BootNext),
                      &BootNext
                      );
      if (EFI_ERROR (Status)) {
        EFI_STATUS  DeleteStatus;

        DeleteStatus = EfiBootManagerDeleteLoadOptionVariable (
                         BootOption.OptionNumber,
                         LoadOptionTypeBoot
                         );
        if (EFI_ERROR (DeleteStatus)) {
          DEBUG ((DEBUG_ERROR, "Removing failed WinPE boot option failed: %r\n", DeleteStatus));
        }
      }
    }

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

  (VOID)ImageHandle;
  (VOID)SystemTable;

  WinPeWriteDiagnostic ("WinPE: RAM-disk loader started\n");
  Status = WinPeRemoveStaleBootOptions ();
  if (EFI_ERROR (Status)) {
    return WinPeReportFailure (Status, "stale boot-option cleanup");
  }

  WinPeWriteDiagnostic ("WinPE: connecting MMC and partition drivers\n");
  EfiBootManagerConnectAll ();
  Status = WinPeReadCacheImage ();
  if (EFI_ERROR (Status)) {
    return WinPeReportFailure (Status, "cache partition read");
  }

  if (!WinPeIsValidImage ((CONST VOID *)(UINTN)WINPE_RAM_DISK_BASE, (UINTN)WINPE_RAM_DISK_SIZE)) {
    WinPeWriteDiagnostic ("WinPE: MBR/FAT32 signature is invalid\n");
    return WinPeReportFailure (EFI_COMPROMISED_DATA, "FAT32 image validation");
  }

  WinPeWriteDiagnostic ("WinPE: MBR/FAT32 signature is valid\n");
  Status = gBS->LocateProtocol (
                  &gEfiRamDiskProtocolGuid,
                  NULL,
                  (VOID **)&RamDisk
                  );
  if (EFI_ERROR (Status)) {
    return WinPeReportFailure (Status, "RamDiskDxe protocol lookup");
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
    return WinPeReportFailure (Status, "RAM-disk registration");
  }

  WinPeWriteDiagnostic ("WinPE: RAM disk registered; creating boot option\n");
  Status = WinPeAddBootOption (DevicePath);
  if (EFI_ERROR (Status)) {
    EFI_STATUS  UnregisterStatus;

    UnregisterStatus = RamDisk->Unregister (DevicePath);
    if (EFI_ERROR (UnregisterStatus)) {
      DEBUG ((DEBUG_ERROR, "WinPE RAM disk cleanup failed: %r\n", UnregisterStatus));
    }

    DEBUG ((DEBUG_ERROR, "WinPE boot option setup failed: %r\n", Status));
    FreePool (DevicePath);
    return WinPeReportFailure (Status, "boot option setup");
  }

  WinPeWriteDiagnostic ("WinPE: BootNext configured\n");
  FreePool (DevicePath);
  return Status;
}
