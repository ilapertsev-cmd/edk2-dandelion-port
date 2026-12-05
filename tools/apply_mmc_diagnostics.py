#!/usr/bin/env python3
"""Add visible MMC initialization status reporting to the EDK2 checkout."""

from pathlib import Path


MMC_DIR = Path("edk2/EmbeddedPkg/Universal/MmcDxe")


def replace_once(path, old, new, marker):
    data = path.read_bytes()
    if marker in data:
        return

    newline = b"\r\n" if b"\r\n" in data else b"\n"
    old = old.replace(b"\n", newline)
    new = new.replace(b"\n", newline)
    if data.count(old) != 1:
        raise RuntimeError(f"Expected one patch location in {path}")

    path.write_bytes(data.replace(old, new, 1))


def main():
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
        b"          gBS->Stall (5000000);\n"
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
        b"        gBS->Stall (5000000);",
        b"MmcDxe: BlockIo reinstall failed",
    )

    inf = MMC_DIR / "MmcDxe.inf"
    replace_once(
        inf,
        b"  BaseLib\n  UefiLib\n  UefiDriverEntryPoint",
        b"  BaseLib\n  UefiLib\n  DebugLib\n  SerialPortLib\n  UefiDriverEntryPoint",
        b"  SerialPortLib",
    )


if __name__ == "__main__":
    main()
