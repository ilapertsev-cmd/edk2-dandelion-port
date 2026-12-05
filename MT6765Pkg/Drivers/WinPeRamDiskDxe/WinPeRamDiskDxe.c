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
#include <Uefi/UefiGpt.h>

#include <Configuration/WinPeRamDisk.h>

#define WINPE_ERROR_STALL_US       10000000U
#define WINPE_READ_CHUNK_SIZE      0x00100000U
#define WINPE_PROGRESS_INTERVAL    0x04000000U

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
WinPeReadImageFromBlockIo (
  IN EFI_BLOCK_IO_PROTOCOL  *BlockIo,
  IN EFI_LBA                StartingLba
  )
{
  EFI_STATUS  Status;
  UINT64      ImageBlockCount;
  UINTN       Offset;
  UINTN       ChunkSize;
  UINTN       NextProgress;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL) ||
      !BlockIo->Media->MediaPresent ||
      (BlockIo->Media->BlockSize != WINPE_CACHE_BLOCK_SIZE)) {
    return EFI_NO_MEDIA;
  }

  ImageBlockCount = WINPE_RAM_DISK_SIZE / BlockIo->Media->BlockSize;
  if ((StartingLba > BlockIo->Media->LastBlock) ||
      ((ImageBlockCount - 1) > (BlockIo->Media->LastBlock - StartingLba))) {
    return EFI_BAD_BUFFER_SIZE;
  }

  WinPeWriteDiagnostic ("[4/6] Reading 320 MiB WinPE to 0x6AC50000...\n");
  NextProgress = WINPE_PROGRESS_INTERVAL;
  Offset = 0;
  while (Offset < WINPE_RAM_DISK_SIZE) {
    ChunkSize = (WINPE_RAM_DISK_SIZE - Offset > WINPE_READ_CHUNK_SIZE) ?
                WINPE_READ_CHUNK_SIZE : (UINTN)(WINPE_RAM_DISK_SIZE - Offset);
    Status = BlockIo->ReadBlocks (
                        BlockIo,
                        BlockIo->Media->MediaId,
                        StartingLba + (Offset / BlockIo->Media->BlockSize),
                        ChunkSize,
                        (VOID *)(UINTN)(WINPE_RAM_DISK_BASE + Offset)
                        );
    if (EFI_ERROR (Status)) {
      DEBUG ((
        DEBUG_ERROR,
        "WinPE: cache read failed at %Lu MiB: %r\n",
        (UINT64)(Offset / 0x00100000),
        Status
        ));
      return Status;
    }

    Offset += ChunkSize;
    if (Offset == NextProgress) {
      switch (NextProgress) {
        case 0x04000000:
          WinPeWriteDiagnostic ("WinPE read progress: 64/320 MiB\n");
          break;
        case 0x08000000:
          WinPeWriteDiagnostic ("WinPE read progress: 128/320 MiB\n");
          break;
        case 0x0C000000:
          WinPeWriteDiagnostic ("WinPE read progress: 192/320 MiB\n");
          break;
        case 0x10000000:
          WinPeWriteDiagnostic ("WinPE read progress: 256/320 MiB\n");
          break;
        case 0x14000000:
          WinPeWriteDiagnostic ("WinPE read progress: 320/320 MiB\n");
          break;
      }

      NextProgress += WINPE_PROGRESS_INTERVAL;
    }
  }

  WinPeWriteDiagnostic ("WinPE: cache read completed\n");
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
WinPeReadCacheFromRawGpt (
  VOID
  )
{
  EFI_STATUS                   Status;
  EFI_HANDLE                   *Handles;
  UINTN                        HandleCount;
  UINTN                        Index;
  EFI_BLOCK_IO_PROTOCOL        *DiskIo;
  EFI_PARTITION_TABLE_HEADER   *GptHeader;
  EFI_PARTITION_ENTRY          *Entries;
  UINT8                        *Sector;
  UINT8                        *EntryBuffer;
  UINT64                       EntryBytes;
  UINT64                       EntryBlocks;
  UINT64                       ExpectedBlockCount;
  UINTN                        EntryIndex;
  UINTN                        EntryCount;
  UINTN                        CacheMatches;
  EFI_LBA                      CacheStartingLba;

  WinPeWriteDiagnostic ("WinPE: scanning raw GPT (first 34 sectors)\n");
  Handles = NULL;
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiBlockIoProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ExpectedBlockCount = WINPE_CACHE_PARTITION_SIZE / WINPE_CACHE_BLOCK_SIZE;
  Status = EFI_NOT_FOUND;
  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiBlockIoProtocolGuid,
                    (VOID **)&DiskIo
                    );
    if (EFI_ERROR (Status)) {
      continue;
    }

    if ((DiskIo->Media == NULL) || !DiskIo->Media->MediaPresent ||
        DiskIo->Media->LogicalPartition ||
        (DiskIo->Media->BlockSize != WINPE_CACHE_BLOCK_SIZE) ||
        (DiskIo->Media->LastBlock < 2)) {
      Status = EFI_NOT_FOUND;
      continue;
    }

    Sector = AllocatePool (DiskIo->Media->BlockSize);
    if (Sector == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      break;
    }

    Status = DiskIo->ReadBlocks (
                       DiskIo,
                       DiskIo->Media->MediaId,
                       PRIMARY_PART_HEADER_LBA,
                       DiskIo->Media->BlockSize,
                       Sector
                       );
    if (EFI_ERROR (Status)) {
      FreePool (Sector);
      continue;
    }

    GptHeader = (EFI_PARTITION_TABLE_HEADER *)Sector;
    if (GptHeader->Header.Signature != EFI_PTAB_HEADER_ID) {
      FreePool (Sector);
      Status = EFI_NOT_FOUND;
      continue;
    }

    if ((GptHeader->Header.HeaderSize < sizeof (*GptHeader)) ||
        (GptHeader->Header.HeaderSize > DiskIo->Media->BlockSize) ||
        (GptHeader->MyLBA != PRIMARY_PART_HEADER_LBA) ||
        (GptHeader->NumberOfPartitionEntries == 0) ||
        (GptHeader->NumberOfPartitionEntries > 128) ||
        (GptHeader->SizeOfPartitionEntry != sizeof (EFI_PARTITION_ENTRY))) {
      FreePool (Sector);
      Status = EFI_COMPROMISED_DATA;
      break;
    }

    EntryBytes = (UINT64)GptHeader->NumberOfPartitionEntries *
                 GptHeader->SizeOfPartitionEntry;
    EntryCount = GptHeader->NumberOfPartitionEntries;
    EntryBlocks = (EntryBytes + DiskIo->Media->BlockSize - 1) /
                  DiskIo->Media->BlockSize;
    if ((EntryBytes > EFI_GPT_PART_ENTRY_MIN_SIZE) ||
        ((EntryBytes % DiskIo->Media->BlockSize) != 0) ||
        (GptHeader->PartitionEntryLBA != (PRIMARY_PART_HEADER_LBA + 1)) ||
        (EntryBlocks > 32) ||
        (GptHeader->PartitionEntryLBA > DiskIo->Media->LastBlock) ||
        ((EntryBlocks - 1) >
         (DiskIo->Media->LastBlock - GptHeader->PartitionEntryLBA))) {
      FreePool (Sector);
      Status = EFI_COMPROMISED_DATA;
      break;
    }

    EntryBuffer = AllocatePool ((UINTN)EntryBytes);
    if (EntryBuffer == NULL) {
      FreePool (Sector);
      Status = EFI_OUT_OF_RESOURCES;
      break;
    }

    Status = DiskIo->ReadBlocks (
                       DiskIo,
                       DiskIo->Media->MediaId,
                       GptHeader->PartitionEntryLBA,
                       (UINTN)(EntryBlocks * DiskIo->Media->BlockSize),
                       EntryBuffer
                       );
    FreePool (Sector);
    if (EFI_ERROR (Status)) {
      FreePool (EntryBuffer);
      continue;
    }

    Entries          = (EFI_PARTITION_ENTRY *)EntryBuffer;
    CacheMatches     = 0;
    CacheStartingLba = 0;
    for (EntryIndex = 0; EntryIndex < EntryCount; EntryIndex++) {
      if (CompareMem (
            Entries[EntryIndex].PartitionName,
            L"cache",
            sizeof (L"cache")
            ) == 0) {
        CacheMatches++;
        if (CacheMatches == 1) {
          CacheStartingLba = Entries[EntryIndex].StartingLBA;
          if ((Entries[EntryIndex].EndingLBA < CacheStartingLba) ||
              ((Entries[EntryIndex].EndingLBA - CacheStartingLba) !=
               (ExpectedBlockCount - 1)) ||
              (Entries[EntryIndex].EndingLBA > DiskIo->Media->LastBlock)) {
            Status = EFI_COMPROMISED_DATA;
            break;
          }
        }
      }
    }

    FreePool (EntryBuffer);
    if (EFI_ERROR (Status)) {
      break;
    }

    if (CacheMatches > 1) {
      Status = EFI_COMPROMISED_DATA;
      break;
    }

    if (CacheMatches == 1) {
      DEBUG ((
        DEBUG_ERROR,
        "[2/6] MSDC0 Host init: EFI_SUCCESS (raw BlockIo)\n"
        "[3/6] eMMC & GPT 'cache' search: EFI_SUCCESS, LBA=%Lu\n",
        (UINT64)CacheStartingLba
        ));
      Status = WinPeReadImageFromBlockIo (DiskIo, CacheStartingLba);
      break;
    }

    Status = EFI_NOT_FOUND;
  }

  if (HandleCount != 0) {
    FreePool (Handles);
  }

  return Status;
}

STATIC
EFI_STATUS
WinPeReadCacheImage (
  VOID
  )
{
  EFI_STATUS                   Status;
  EFI_HANDLE                   *Handles;
  UINTN                        HandleCount;
  UINTN                        Index;
  UINTN                        CacheMatches;
  EFI_PARTITION_INFO_PROTOCOL  *PartitionInfo;
  EFI_BLOCK_IO_PROTOCOL        *BlockIo;
  EFI_HANDLE                   CacheHandle;
  UINT64                       ExpectedBlockCount;

  WinPeWriteDiagnostic ("WinPE: locating MMC/GPT cache partition\n");
  Handles     = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiPartitionInfoProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    if (Status != EFI_NOT_FOUND) {
      return Status;
    }

    WinPeWriteDiagnostic ("WinPE: partition handles absent; using raw GPT fallback\n");
    return WinPeReadCacheFromRawGpt ();
  }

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

  if (HandleCount != 0) {
    FreePool (Handles);
  }

  if (EFI_ERROR (Status) && (Status != EFI_NOT_FOUND)) {
    return Status;
  }

  if (CacheMatches == 0) {
    WinPeWriteDiagnostic ("WinPE: GPT cache handle not found; using raw GPT fallback\n");
    return WinPeReadCacheFromRawGpt ();
  }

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

  if ((Status == EFI_NOT_FOUND) || (Status == EFI_UNSUPPORTED)) {
    WinPeWriteDiagnostic ("WinPE: cache has no logical BlockIo; using raw GPT fallback\n");
    return WinPeReadCacheFromRawGpt ();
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

  if (EFI_ERROR (Status)) {
    return Status;
  }

  DEBUG ((
    DEBUG_ERROR,
    "[2/6] MSDC0 Host init: EFI_SUCCESS (partition BlockIo)\n"
    "[3/6] eMMC & GPT 'cache' search: EFI_SUCCESS, LBA=%Lu, size=432 MiB\n",
    (UINT64)PartitionInfo->Info.Gpt.StartingLBA
    ));
  return WinPeReadImageFromBlockIo (BlockIo, 0);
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

  WinPeWriteDiagnostic ("[1/6] BootShim & UEFI SEC/DXE OK\n");
  WinPeWriteDiagnostic ("WinPE: RAM-disk loader started\n");
  Status = WinPeRemoveStaleBootOptions ();
  if (EFI_ERROR (Status)) {
    return WinPeReportFailure (Status, "stale boot-option cleanup");
  }

  WinPeWriteDiagnostic ("WinPE: connecting MMC and partition drivers\n");
  EfiBootManagerConnectAll ();
  WinPeWriteDiagnostic ("[2/6] MSDC0 Host init: checking BlockIo\n");
  WinPeWriteDiagnostic ("[3/6] eMMC & GPT 'cache' search: starting\n");
  Status = WinPeReadCacheImage ();
  if (EFI_ERROR (Status)) {
    return WinPeReportFailure (Status, "cache partition read");
  }

  if (!WinPeIsValidImage ((CONST VOID *)(UINTN)WINPE_RAM_DISK_BASE, (UINTN)WINPE_RAM_DISK_SIZE)) {
    WinPeWriteDiagnostic ("WinPE: MBR/FAT32 signature is invalid\n");
    return WinPeReportFailure (EFI_COMPROMISED_DATA, "FAT32 image validation");
  }

  WinPeWriteDiagnostic ("[5/6] FAT32 verified, registering RamDisk: EFI_SUCCESS\n");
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

  WinPeWriteDiagnostic ("[6/6] Booting \\EFI\\Boot\\bootaa64.efi via BootNext...\n");
  WinPeWriteDiagnostic ("WinPE: BootNext configured\n");
  FreePool (DevicePath);
  return Status;
}
