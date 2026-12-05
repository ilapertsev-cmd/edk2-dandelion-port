#ifndef MT6765_WINPE_RAMDISK_H
#define MT6765_WINPE_RAMDISK_H

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>

#define WINPE_RAM_DISK_BASE  0x6AC50000ULL
#define WINPE_RAM_DISK_SIZE  0x14000000ULL
#define WINPE_CACHE_PARTITION_SIZE  0x1B000000ULL
#define WINPE_CACHE_BLOCK_SIZE     512

STATIC
BOOLEAN
WinPeIsValidImage (
  IN CONST VOID  *Image,
  IN UINTN       ImageSize
  )
{
  CONST UINT8  *Bytes;
  UINTN        Index;

  if ((Image == NULL) || (ImageSize != WINPE_RAM_DISK_SIZE)) {
    return FALSE;
  }

  Bytes = (CONST UINT8 *)Image;
  if ((Bytes[510] != 0x55) || (Bytes[511] != 0xAA)) {
    return FALSE;
  }

  for (Index = 0; Index < 4; Index++) {
    CONST UINT8  *Partition;
    UINT32       StartLba;
    UINT32       SectorCount;
    UINT64       BootSectorOffset;

    Partition = Bytes + 446 + (Index * 16);
    if ((Partition[4] != 0x0B) && (Partition[4] != 0x0C)) {
      continue;
    }

    StartLba    = (UINT32)Partition[8] |
                  ((UINT32)Partition[9] << 8) |
                  ((UINT32)Partition[10] << 16) |
                  ((UINT32)Partition[11] << 24);
    SectorCount = (UINT32)Partition[12] |
                  ((UINT32)Partition[13] << 8) |
                  ((UINT32)Partition[14] << 16) |
                  ((UINT32)Partition[15] << 24);
    BootSectorOffset = (UINT64)StartLba * 512;
    if ((SectorCount == 0) ||
        (BootSectorOffset > ImageSize - 512) ||
        (BootSectorOffset + ((UINT64)SectorCount * 512) > ImageSize)) {
      continue;
    }

    if ((Bytes[BootSectorOffset + 510] == 0x55) &&
        (Bytes[BootSectorOffset + 511] == 0xAA) &&
        (Bytes[BootSectorOffset + 11] == 0x00) &&
        (Bytes[BootSectorOffset + 12] == 0x02) &&
        (CompareMem ((CONST VOID *)(Bytes + BootSectorOffset + 82), "FAT32   ", 8) == 0)) {
      return TRUE;
    }
  }

  return FALSE;
}

#endif
