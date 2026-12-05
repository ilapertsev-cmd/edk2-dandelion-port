#!/usr/bin/env python3
"""Add visible MMC status and bounded state polling to the EDK2 checkout."""

from pathlib import Path


MMC_DIR = Path("edk2/EmbeddedPkg/Universal/MmcDxe")


def replace_once(path, old, new, marker):
    data = path.read_bytes()
    newline = b"\r\n" if b"\r\n" in data else b"\n"
    marker = marker.replace(b"\n", newline)
    if marker in data:
        return

    old = old.replace(b"\n", newline)
    new = new.replace(b"\n", newline)
    if data.count(old) != 1:
        raise RuntimeError(f"Expected one patch location in {path}")

    path.write_bytes(data.replace(old, new, 1))


def main():
    # Upstream polling while checking the card's status can otherwise wait
    # forever if the controller reports a stuck DATA or PROGRAM state.
    source = MMC_DIR / "Mmc.c"
    replace_once(
        source,
        b'#include <Library/DevicePathLib.h>\n\n#include "Mmc.h"',
        b'#include <Library/DevicePathLib.h>\n'
        b'#include <Library/DebugLib.h>\n'
        b'#include <Library/SerialPortLib.h>\n\n'
        b'#include "Mmc.h"\n\n'
        b'STATIC CONST UINT8  mMmcInitializationSuccess[] =\n'
        b'  "MmcDxe: eMMC initialization status: EFI_SUCCESS\\n";',
        b"mMmcInitializationSuccess",
    )
    replace_once(
        source,
        b"      if (MmcHostInstance->BlockIo.Media->MediaPresent) {\n"
        b"        InitializeMmcDevice (MmcHostInstance);\n"
        b"      }",
        b"      if (MmcHostInstance->BlockIo.Media->MediaPresent) {\n"
        b"        Status = InitializeMmcDevice (MmcHostInstance);\n"
        b"        if (EFI_ERROR (Status)) {\n"
        b'          DEBUG ((DEBUG_ERROR, "MmcDxe: eMMC initialization status: %r\\n", Status));\n'
        b"          MmcHostInstance->BlockIo.Media->MediaPresent = FALSE;\n"
        b"          gBS->Stall (10000000);\n"
        b"        } else {\n"
        b"          SerialPortInitialize ();\n"
        b"          SerialPortWrite ((UINT8 *)mMmcInitializationSuccess, sizeof (mMmcInitializationSuccess) - 1);\n"
        b"        }\n"
        b"      }",
        b"MmcDxe: eMMC initialization status: %r",
    )
    replace_once(
        source,
        b'        Print (L"MMC Card: Error reinstalling BlockIo interface\\n");',
        b'        DEBUG ((DEBUG_ERROR, "MmcDxe: BlockIo reinstall failed: %r\\n", Status));\n'
        b"        gBS->Stall (10000000);",
        b"MmcDxe: BlockIo reinstall failed",
    )

    identification = MMC_DIR / "MmcIdentification.c"
    replace_once(
        identification,
        b"  EFI_MMC_HOST_PROTOCOL  *Host;\n"
        b"  EMMC_DEVICE_STATE      State;\n"
        b"  EFI_STATUS             Status;\n"
        b"  UINT32                 Argument;",
        b"  EFI_MMC_HOST_PROTOCOL  *Host;\n"
        b"  EMMC_DEVICE_STATE      State;\n"
        b"  EFI_STATUS             Status;\n"
        b"  UINT32                 Argument;\n"
        b"  UINT32                 RetryCount;",
        b"Argument;\n  UINT32                 RetryCount;",
    )
    replace_once(
        identification,
        b"  EFI_MMC_HOST_PROTOCOL  *Host;\n"
        b"  EFI_BLOCK_IO_MEDIA     *Media;\n"
        b"  EFI_STATUS             Status;\n"
        b"  EMMC_DEVICE_STATE      State;\n"
        b"  UINT32                 RCA;",
        b"  EFI_MMC_HOST_PROTOCOL  *Host;\n"
        b"  EFI_BLOCK_IO_MEDIA     *Media;\n"
        b"  EFI_STATUS             Status;\n"
        b"  EMMC_DEVICE_STATE      State;\n"
        b"  UINT32                 RCA;\n"
        b"  UINT32                 RetryCount;",
        b"RCA;\n  UINT32                 RetryCount;",
    )
    replace_once(
        identification,
        b"  // Make sure device exiting prog mode\n"
        b"  do {\n"
        b"    Status = EmmcGetDeviceState (MmcHostInstance, &State);\n"
        b"    if (EFI_ERROR (Status)) {\n"
        b'      DEBUG ((DEBUG_ERROR, "EmmcSetEXTCSD(): Failed to get device state, Status=%r.\\n", Status));\n'
        b"      return Status;\n"
        b"    }\n"
        b"  } while (State == EMMC_PRG_STATE);",
        b"  // Make sure device exits programming mode within a bounded interval.\n"
        b"  RetryCount = 0;\n"
        b"  do {\n"
        b"    Status = EmmcGetDeviceState (MmcHostInstance, &State);\n"
        b"    if (EFI_ERROR (Status)) {\n"
        b'      DEBUG ((DEBUG_ERROR, "EmmcSetEXTCSD(): Failed to get device state, Status=%r.\\n", Status));\n'
        b"      return Status;\n"
        b"    }\n"
        b"    if ((State == EMMC_PRG_STATE) && (++RetryCount >= 1000)) {\n"
        b'      DEBUG ((DEBUG_ERROR, "EmmcSetEXTCSD(): Timed out waiting for programming state to clear.\\n"));\n'
        b"      return EFI_TIMEOUT;\n"
        b"    }\n"
        b"    if (State == EMMC_PRG_STATE) {\n"
        b"      MicroSecondDelay (1000);\n"
        b"    }\n"
        b"  } while (State == EMMC_PRG_STATE);",
        b"Timed out waiting for programming state",
    )
    replace_once(
        identification,
        b"  // Make sure device exiting data mode\n"
        b"  do {\n"
        b"    Status = EmmcGetDeviceState (MmcHostInstance, &State);\n"
        b"    if (EFI_ERROR (Status)) {\n"
        b'      DEBUG ((DEBUG_ERROR, "EmmcIdentificationMode(): Failed to get device state, Status=%r.\\n", Status));\n'
        b"      goto FreePageExit;\n"
        b"    }\n"
        b"  } while (State == EMMC_DATA_STATE);",
        b"  // Make sure device exits data mode within a bounded interval.\n"
        b"  RetryCount = 0;\n"
        b"  do {\n"
        b"    Status = EmmcGetDeviceState (MmcHostInstance, &State);\n"
        b"    if (EFI_ERROR (Status)) {\n"
        b'      DEBUG ((DEBUG_ERROR, "EmmcIdentificationMode(): Failed to get device state, Status=%r.\\n", Status));\n'
        b"      goto FreePageExit;\n"
        b"    }\n"
        b"    if ((State == EMMC_DATA_STATE) && (++RetryCount >= 1000)) {\n"
        b'      DEBUG ((DEBUG_ERROR, "EmmcIdentificationMode(): Timed out waiting for data state to clear.\\n"));\n'
        b"      Status = EFI_TIMEOUT;\n"
        b"      goto FreePageExit;\n"
        b"    }\n"
        b"    if (State == EMMC_DATA_STATE) {\n"
        b"      MicroSecondDelay (1000);\n"
        b"    }\n"
        b"  } while (State == EMMC_DATA_STATE);",
        b"Timed out waiting for data state",
    )

    inf = MMC_DIR / "MmcDxe.inf"
    replace_once(
        inf,
        b"  BaseLib\n  UefiLib\n  UefiDriverEntryPoint",
        b"  BaseLib\n  UefiLib\n  DebugLib\n  SerialPortLib\n  UefiDriverEntryPoint",
        b"  SerialPortLib",
    )
    replace_once(
        inf,
        b"  SerialPortLib\n  UefiDriverEntryPoint",
        b"  SerialPortLib\n  TimerLib\n  UefiDriverEntryPoint",
        b"  TimerLib",
    )


if __name__ == "__main__":
    main()
