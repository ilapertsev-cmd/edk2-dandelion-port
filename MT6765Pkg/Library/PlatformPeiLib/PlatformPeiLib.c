/** @file
 *
 *  Copyright (c) 2011-2014, ARM Limited.  All rights reserved.
 *  Copyright (c) 2014, Linaro Limited.  All rights reserved.
 *  Copyright (c) 2026, Dandelion UEFI Project.
 *
 *  This program and the accompanying materials are licensed and made
 *  available under the terms and conditions of the BSD License which
 *  accompanies this distribution.  The full text of the license may be
 *  found at http://opensource.org/licenses/bsd-license.php
 *
 **/

#include <PiPei.h>

#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>

/*
 * MediaTek TOP_RGU watchdog (HARDWARE_MAP.md sec.6):
 *   base  0x10007000 (DTB toprgu@10007000)
 *   +0x00 WDT_MODE   : bit31 KEY, bit0 ENABLE, bit1 IRQ, bit2 EXT
 *   +0x04 WDT_LENGTH : timeout ticks (32 kHz)
 *   +0x08 WDT_RESTART: write 0x1971 to apply/kick
 *
 * LK leaves the watchdog armed (it prints "[WDT] wdt init").  If we do not
 * kill it before the DXE phase, the box reboots mid-boot.
 *
 * MTK TOP_RGU uses "write-1-to-KEY" semantics (KEY = bit31).
 * To DISABLE: write KEY=1 + ENABLE=0. LK constant 0x22000000 has KEY=0.
 * Correct disable value = 0xA2000000 (0x80000000 | 0x22000000 with bit0=0).
 * Then kick with 0x1971 to apply.
 */
#define TOPRGU_BASE      0x10007000
#define WDT_MODE_OFFSET  0x00
#define WDT_LENGTH_OFFSET 0x04
#define WDT_RESTART_OFFSET 0x08
#define WDT_MODE_DISABLE 0xA2000000u  /* KEY(bit31)=1 | LK config | ENABLE=0 */
#define WDT_RESTART_MAGIC 0x1971

STATIC
VOID
DandelionWatchdogDisable (
  VOID
  )
{
  UINT32 Mode;

  Mode = MmioRead32 (TOPRGU_BASE + WDT_MODE_OFFSET);
  DEBUG ((
    DEBUG_INFO,
    "PlatformPei: TOP_RGU WDT_MODE was 0x%08x, disabling\n",
    Mode
    ));

  /* KEY(bit31)=1 (write-1-to-key semantics) with ENABLE(bit0)=0. */
  MmioWrite32 (TOPRGU_BASE + WDT_MODE_OFFSET, WDT_MODE_DISABLE);
  MmioWrite32 (TOPRGU_BASE + WDT_LENGTH_OFFSET, 0);
  /* Kick so the new (disabled) mode takes effect. */
  MmioWrite32 (TOPRGU_BASE + WDT_RESTART_OFFSET, WDT_RESTART_MAGIC);
}

EFI_STATUS
EFIAPI
PlatformPeim (
  VOID
  )
{
  DandelionWatchdogDisable ();

  BuildFvHob (PcdGet64 (PcdFvBaseAddress), PcdGet32 (PcdFvSize));

  return EFI_SUCCESS;
}
