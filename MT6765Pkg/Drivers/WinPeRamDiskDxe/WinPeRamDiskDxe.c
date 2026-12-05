/** @file
  Load Redmi 9A's WinPE image from the cache partition into a RAM disk.
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/RamDisk.h>
#include <Protocol/SimpleFileSystem.h>
#include <Uefi/UefiGpt.h>

#include <Configuration/WinPeRamDisk.h>

#define WINPE_ERROR_STALL_US       15000000U
#define WINPE_READ_CHUNK_SIZE      0x00100000U
#define WINPE_PROGRESS_INTERVAL    0x04000000U

STATIC BOOLEAN  mUseConsoleOut;
STATIC BOOLEAN  mSummaryOutput;

STATIC
VOID
WinPeWriteDiagnostic16 (
  IN CONST CHAR16  *Message
  )
{
  EFI_STATUS  Status;
  CHAR8       Buffer[256];
  UINTN       Count;

  if (!mSummaryOutput) {
    return;
  }

  if (mUseConsoleOut && (gST->ConOut != NULL)) {
    Status = gST->ConOut->OutputString (gST->ConOut, (CHAR16 *)Message);
    if (!EFI_ERROR (Status)) {
      return;
    }

    mUseConsoleOut = FALSE;
    SerialPortInitialize ();
  }

  while (*Message != L'\0') {
    Count = 0;
    while ((Message[Count] != L'\0') && (Count < (sizeof (Buffer) - 1))) {
      Buffer[Count] = (Message[Count] <= 0x7F) ? (CHAR8)Message[Count] : '?';
      Count++;
    }

    SerialPortWrite ((UINT8 *)Buffer, Count);
    Message += Count;
  }
}

STATIC
VOID
WinPeWriteDiagnostic (
  IN CONST CHAR8  *Message
  )
{
  CHAR16  WideMessage[256];
  UINTN   Index;

  for (Index = 0; (Index < (ARRAY_SIZE (WideMessage) - 1)) && (Message[Index] != '\0'); Index++) {
    WideMessage[Index] = (UINT8)Message[Index];
  }

  WideMessage[Index] = L'\0';
  WinPeWriteDiagnostic16 (WideMessage);
}

STATIC
VOID
WinPePrepareConsole (
  VOID
  )
{
  EFI_STATUS  Status;

  mUseConsoleOut = FALSE;
  if (gST->ConOut != NULL) {
    Status = gST->ConOut->SetMode (gST->ConOut, 0);
    if (!EFI_ERROR (Status)) {
      Status = gST->ConOut->SetAttribute (
                              gST->ConOut,
                              EFI_TEXT_ATTR (EFI_WHITE, EFI_BACKGROUND_BLACK)
                              );
    }

    if (!EFI_ERROR (Status)) {
      Status = gST->ConOut->ClearScreen (gST->ConOut);
    }

    if (!EFI_ERROR (Status)) {
      mUseConsoleOut = TRUE;
      return;
    }
  }

  SerialPortInitialize ();
}

STATIC
VOID
WinPePrintStatusSummary (
  IN CONST EFI_STATUS  *Statuses
  )
{
  CHAR16  Message[96];
  UINTN   Index;

  mSummaryOutput = TRUE;
  for (Index = 0; Index < 5; Index++) {
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[%u] %a: %r\n",
      (UINT32)(Index + 1),
      (Index == 0) ? "Watchdog" :
      (Index == 1) ? "BlockIo enumeration" :
      (Index == 2) ? "Cache GPT/read/MBR" :
      (Index == 3) ? "RAM disk register/connect" :
                     "LoadImage/StartImage",
      Statuses[Index]
      );
    WinPeWriteDiagnostic16 (Message);
  }

  mSummaryOutput = FALSE;
}

STATIC
EFI_STATUS
WinPeConnectRamDiskController (
  IN EFI_DEVICE_PATH_PROTOCOL  *RamDiskDevicePath
  )
{
  EFI_STATUS              Status;
  EFI_HANDLE              *Handles;
  EFI_HANDLE              RamDiskHandle;
  EFI_BLOCK_IO_PROTOCOL   *BlockIo;
  EFI_DEVICE_PATH_PROTOCOL *HandlePath;
  UINTN                   HandleCount;
  UINTN                   Index;
  UINTN                   DevicePathSize;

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

  DevicePathSize = GetDevicePathSize (RamDiskDevicePath);
  Status = EFI_NOT_FOUND;
  for (Index = 0; Index < HandleCount; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (
                         Handles[Index],
                         &gEfiBlockIoProtocolGuid,
                         (VOID **)&BlockIo
                         ))) {
      continue;
    }

    HandlePath = DevicePathFromHandle (Handles[Index]);
    if ((HandlePath == NULL) ||
        (GetDevicePathSize (HandlePath) != DevicePathSize) ||
        (CompareMem (HandlePath, RamDiskDevicePath, DevicePathSize) != 0)) {
      continue;
    }

    RamDiskHandle = Handles[Index];
    Status = gBS->ConnectController (RamDiskHandle, NULL, NULL, TRUE);
    break;
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }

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

  WinPeWriteDiagnostic ("[3] Reading 320 MiB WinPE to 0x6AC50000...\n");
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
WinPeReportBlockIo (
  VOID
  )
{
  EFI_STATUS             Status;
  EFI_STATUS             HandleStatus;
  EFI_HANDLE             *Handles;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  EFI_BLOCK_IO_MEDIA     *Media;
  UINTN                  HandleCount;
  UINTN                  Index;
  UINT64                 SizeMiB;
  CHAR16                 Message[128];

  Handles     = NULL;
  HandleCount = 0;
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiBlockIoProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  UnicodeSPrint (
    Message,
    sizeof (Message),
    L"[1] BlockIo handles found: %u (%r)\n",
    (UINT32)HandleCount,
    Status
    );
  WinPeWriteDiagnostic16 (Message);
  if (EFI_ERROR (Status)) {
    if (Handles != NULL) {
      FreePool (Handles);
    }

    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    HandleStatus = gBS->HandleProtocol (
                          Handles[Index],
                          &gEfiBlockIoProtocolGuid,
                          (VOID **)&BlockIo
                          );
    if (EFI_ERROR (HandleStatus)) {
      UnicodeSPrint (
        Message,
        sizeof (Message),
        L"[1] BlockIo[%u] lookup failed: %r\n",
        (UINT32)Index,
        HandleStatus
        );
      WinPeWriteDiagnostic16 (Message);
      continue;
    }

    Media = BlockIo->Media;
    if ((Media == NULL) || (Media->BlockSize == 0)) {
      UnicodeSPrint (
        Message,
        sizeof (Message),
        L"[1] BlockIo[%u] has no usable media descriptor\n",
        (UINT32)Index
        );
      WinPeWriteDiagnostic16 (Message);
      continue;
    }

    SizeMiB = DivU64x32 (
                MultU64x32 (Media->LastBlock + 1, Media->BlockSize),
                0x00100000
                );
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[1] BlockIo[%u] %s size=%Lu MiB%s\n",
      (UINT32)Index,
      Media->LogicalPartition ? L"partition" : L"disk",
      SizeMiB,
      Media->MediaPresent ? L"" : L" absent"
      );
    WinPeWriteDiagnostic16 (Message);
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }

  return EFI_SUCCESS;
}

STATIC
VOID
WinPeReportCacheLocation (
  IN BOOLEAN  Found,
  IN EFI_LBA  StartingLba
  )
{
  CHAR16  Message[128];

  if (Found) {
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[2] Partition 'cache' (432 MiB): FOUND at LBA %Lu\n",
      (UINT64)StartingLba
      );
  } else {
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[2] Partition 'cache' (432 MiB): NOT FOUND\n"
      );
  }

  WinPeWriteDiagnostic16 (Message);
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
    if (Status == EFI_NOT_FOUND) {
      WinPeReportCacheLocation (FALSE, 0);
    }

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
      if ((CompareMem (
             Entries[EntryIndex].PartitionName,
             L"cache",
             sizeof (L"cache")
             ) == 0) ||
          ((Entries[EntryIndex].EndingLBA >= Entries[EntryIndex].StartingLBA) &&
              ((Entries[EntryIndex].EndingLBA - Entries[EntryIndex].StartingLBA) ==
               (ExpectedBlockCount - 1)))) {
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
      WinPeReportCacheLocation (TRUE, CacheStartingLba);
      Status = WinPeReadImageFromBlockIo (DiskIo, CacheStartingLba);
      break;
    }

    Status = EFI_NOT_FOUND;
  }

  if (HandleCount != 0) {
    FreePool (Handles);
  }

  if (Status == EFI_NOT_FOUND) {
    WinPeReportCacheLocation (FALSE, 0);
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

  WinPeWriteDiagnostic ("[2] Partition 'cache' (432 MiB): searching\n");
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
        ((CompareMem (
            PartitionInfo->Info.Gpt.PartitionName,
            L"cache",
            sizeof (L"cache")
            ) != 0) &&
         ((PartitionInfo->Info.Gpt.EndingLBA < PartitionInfo->Info.Gpt.StartingLBA) ||
          ((PartitionInfo->Info.Gpt.EndingLBA - PartitionInfo->Info.Gpt.StartingLBA) !=
           (ExpectedBlockCount - 1))))) {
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
    WinPeWriteDiagnostic ("[2] cache handle absent; scanning raw GPT\n");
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
    WinPeWriteDiagnostic ("[2] cache has no logical BlockIo; scanning raw GPT\n");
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

  WinPeReportCacheLocation (TRUE, PartitionInfo->Info.Gpt.StartingLBA);
  return WinPeReadImageFromBlockIo (BlockIo, 0);
}

STATIC
EFI_STATUS
WinPeLoadAndStartImage (
  IN EFI_HANDLE                 ParentImageHandle,
  IN EFI_DEVICE_PATH_PROTOCOL  *RamDiskDevicePath
  )
{
  EFI_STATUS                       Status;
  EFI_STATUS                       FileStatus;
  EFI_HANDLE                       *Handles;
  EFI_HANDLE                       LoadedImage;
  UINTN                            HandleCount;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *FileSystem;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *BootFile;
  EFI_DEVICE_PATH_PROTOCOL         *FilePath;
  EFI_DEVICE_PATH_PROTOCOL         *HandlePath;
  UINTN                            RamDiskPathLength;
  UINTN                            ExitDataSize;
  CHAR16                           *ExitData;
  CHAR16                           Message[160];
  EFI_STATUS                       UnloadStatus;

  EfiBootManagerConnectAll ();
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[4] LoadImage & StartImage(\\EFI\\Boot\\bootaa64.efi): %r\n",
      Status
      );
    WinPeWriteDiagnostic16 (Message);
    return Status;
  }

  RamDiskPathLength = GetDevicePathSize (RamDiskDevicePath) -
                      sizeof (EFI_DEVICE_PATH_PROTOCOL);
  Status = EFI_NOT_FOUND;

  for (Index = 0; Index < HandleCount; Index++) {
    FileStatus = gBS->HandleProtocol (
                        Handles[Index],
                        &gEfiSimpleFileSystemProtocolGuid,
                        (VOID **)&FileSystem
                        );
    if (EFI_ERROR (FileStatus)) {
      continue;
    }

    HandlePath = DevicePathFromHandle (Handles[Index]);
    if ((HandlePath == NULL) ||
        (GetDevicePathSize (HandlePath) < RamDiskPathLength) ||
        (CompareMem (HandlePath, RamDiskDevicePath, RamDiskPathLength) != 0)) {
      continue;
    }

    FileStatus = FileSystem->OpenVolume (FileSystem, &Root);
    if (EFI_ERROR (FileStatus)) {
      Status = FileStatus;
      continue;
    }

    BootFile = NULL;
    FileStatus = Root->Open (
                       Root,
                       &BootFile,
                       L"\\EFI\\Boot\\bootaa64.efi",
                       EFI_FILE_MODE_READ,
                       0
                       );
    if (EFI_ERROR (FileStatus)) {
      Root->Close (Root);
      Status = FileStatus;
      continue;
    }

    BootFile->Close (BootFile);
    Root->Close (Root);

    FilePath = FileDevicePath (Handles[Index], L"\\EFI\\Boot\\bootaa64.efi");
    if (FilePath == NULL) {
      Status = EFI_OUT_OF_RESOURCES;
      break;
    }

    Status = gBS->LoadImage (
                    FALSE,
                    ParentImageHandle,
                    FilePath,
                    NULL,
                    0,
                    &LoadedImage
                    );
    FreePool (FilePath);
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[4] LoadImage(\\EFI\\Boot\\bootaa64.efi): %r\n",
      Status
      );
    WinPeWriteDiagnostic16 (Message);
    if (EFI_ERROR (Status)) {
      break;
    }

    ExitData     = NULL;
    ExitDataSize = 0;
    Status = gBS->StartImage (LoadedImage, &ExitDataSize, &ExitData);
    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[4] StartImage(\\EFI\\Boot\\bootaa64.efi): %r\n",
      Status
      );
    WinPeWriteDiagnostic16 (Message);
    if (ExitData != NULL) {
      FreePool (ExitData);
    }

    if (!EFI_ERROR (Status)) {
      Status = EFI_ABORTED;
    }

    UnicodeSPrint (
      Message,
      sizeof (Message),
      L"[4] LoadImage & StartImage(\\EFI\\Boot\\bootaa64.efi): %r\n",
      Status
      );
    WinPeWriteDiagnostic16 (Message);

    UnloadStatus = gBS->UnloadImage (LoadedImage);
    if (EFI_ERROR (UnloadStatus)) {
      Status = UnloadStatus;
    }

    FreePool (Handles);
    return Status;
  }

  FreePool (Handles);
  UnicodeSPrint (
    Message,
    sizeof (Message),
    L"[4] LoadImage & StartImage(\\EFI\\Boot\\bootaa64.efi): %r\n",
    Status
    );
  WinPeWriteDiagnostic16 (Message);

  return Status;
}

EFI_STATUS
EFIAPI
WinPeRamDiskEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                Status;
  EFI_STATUS                Statuses[5];
  EFI_RAM_DISK_PROTOCOL     *RamDisk;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  CONST UINT8               *Image;
  UINT16                    MbrSignature;
  BOOLEAN                   ValidImage;
  UINTN                     Index;

  (VOID)SystemTable;

  MmioWrite32 (0x10007000, 0x22000000);
  RamDisk   = NULL;
  DevicePath = NULL;
  for (Index = 0; Index < ARRAY_SIZE (Statuses); Index++) {
    Statuses[Index] = EFI_NOT_STARTED;
  }

  Statuses[0] = EFI_SUCCESS;
  WinPePrepareConsole ();
  EfiBootManagerConnectAll ();
  Status = WinPeReportBlockIo ();
  Statuses[1] = Status;
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  Status = WinPeReadCacheImage ();
  Image        = (CONST UINT8 *)(UINTN)WINPE_RAM_DISK_BASE;
  if (EFI_ERROR (Status)) {
    Statuses[2] = Status;
    goto Done;
  }

  MbrSignature = (UINT16)Image[510] | ((UINT16)Image[511] << 8);
  ValidImage = WinPeIsValidImage (Image, (UINTN)WINPE_RAM_DISK_SIZE);
  Statuses[2] = ValidImage ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
  if (!ValidImage || (MbrSignature != 0xAA55)) {
    Status = EFI_COMPROMISED_DATA;
    Statuses[2] = EFI_COMPROMISED_DATA;
    goto Done;
  }

  Status = gBS->LocateProtocol (
                  &gEfiRamDiskProtocolGuid,
                  NULL,
                  (VOID **)&RamDisk
                  );
  if (EFI_ERROR (Status)) {
    Statuses[3] = Status;
    goto Done;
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
    Statuses[3] = Status;
    goto Done;
  }

  Status = WinPeConnectRamDiskController (DevicePath);
  if (EFI_ERROR (Status)) {
    Statuses[3] = Status;
    goto Done;
  }

  Statuses[3] = EFI_SUCCESS;
  Status = WinPeLoadAndStartImage (ImageHandle, DevicePath);
  Statuses[4] = Status;
  if (EFI_ERROR (Status)) {
    goto Done;
  }

Done:
  if ((DevicePath != NULL) && (RamDisk != NULL) && EFI_ERROR (Status)) {
    EFI_STATUS  UnregisterStatus;

    UnregisterStatus = RamDisk->Unregister (DevicePath);
    if (EFI_ERROR (UnregisterStatus) && !EFI_ERROR (Statuses[3])) {
      Statuses[3] = UnregisterStatus;
    }
  }

  if (DevicePath != NULL) {
    FreePool (DevicePath);
  }

  WinPePrintStatusSummary (Statuses);
  if (EFI_ERROR (Status)) {
    gBS->Stall (WINPE_ERROR_STALL_US);
  }

  return Status;
}
