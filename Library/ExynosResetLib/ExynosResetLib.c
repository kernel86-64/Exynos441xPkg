/** @file
  ResetSystemLib for Samsung Exynos4.

  Uses the PMU software reset register (S5P_SWRESET, PMU base + 0x0400),
  exactly what the kernel's exynos reboot handler uses.  Any reset flavour
  (cold/warm/platform-specific) becomes the same SoC-wide software reset;
  shutdown is not supported (the platform would need to cut power through
  the PMIC over I2C).

  Like the kernel's sec_reboot(), the Samsung bootloader's reboot mode goes
  into PMU INFORM3 first: ResetPlatformSpecific() with ResetData L"download"
  (or L"recovery") reboots straight into that mode.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Guid/EventGroup.h>

#define EXYNOS_PMU_SWRESET          0x0400
#define EXYNOS_PMU_INFORM2          0x0808
#define EXYNOS_PMU_INFORM3          0x080C
#define EXYNOS_PMU_PS_HOLD_CONTROL  0x330C
#define PS_HOLD_DATA_HIGH           BIT8
#define EXYNOS4_DRAM_BASE           0x40000000U

//
// sec-reboot.c: the INFORM2 magic skips the LP charging screen, INFORM3
// carries the reboot mode for the bootloader.
//
#define INFORM2_NO_LPM          0x12345678
#define REBOOT_MODE_PREFIX      0x12345670
#define REBOOT_MODE_NONE        0
#define REBOOT_MODE_DOWNLOAD    1
#define REBOOT_MODE_RECOVERY    4

STATIC UINTN      mPmuBase;
STATIC EFI_EVENT  mVirtualAddressChangeEvent;

STATIC
VOID
EFIAPI
ResetVirtualAddressChangeEvent (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EfiConvertPointer (0x0, (VOID **)&mPmuBase);
}

EFI_STATUS
EFIAPI
ExynosResetLibConstructor (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  mPmuBase = (UINTN)PcdGet32 (PcdPmuBaseAddress);

  if (gDS != NULL) {
    gDS->AddMemorySpace (
           EfiGcdMemoryTypeMemoryMappedIo,
           mPmuBase,
           0x10000,
           EFI_MEMORY_UC | EFI_MEMORY_RUNTIME
           );
    gDS->SetMemorySpaceAttributes (
           mPmuBase,
           0x10000,
           EFI_MEMORY_UC | EFI_MEMORY_RUNTIME
           );
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  ResetVirtualAddressChangeEvent,
                  NULL,
                  &gEfiEventVirtualAddressChangeGuid,
                  &mVirtualAddressChangeEvent
                  );
  return Status;
}

/**
  Record the bootloader reboot mode, then trigger the SoC software reset.
**/
STATIC
VOID
DoSwReset (
  IN UINT32  Mode
  )
{
  UINTN  PmuBase = (mPmuBase != 0) ? mPmuBase : (UINTN)PcdGet32 (PcdPmuBaseAddress);

#ifdef BOARD_I9100
  //
  // GT-I9100 S-Boot v3.1 keeps the reboot/upload magic in the first word of
  // DRAM (0x40000000) and reads it after a software reset.  A normal Linux
  // reboot clears that word in sec_debug_reboot_handler(); if UEFI leaves a
  // non-zero value there (e.g. Windows/UEFI data at DRAM base), S-Boot
  // enters "POWER RESET or UNKNOWN UPLOAD MODE" instead of booting.
  // Clear it before the SoC reset and make sure the store reaches DRAM.
  //
  if ((Mode == REBOOT_MODE_NONE) && !EfiAtRuntime ()) {
    *(volatile UINT32 *)(UINTN)EXYNOS4_DRAM_BASE = 0;
    WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)EXYNOS4_DRAM_BASE, sizeof (UINT32));
  }
#endif
  MmioWrite32 (PmuBase + EXYNOS_PMU_INFORM2, INFORM2_NO_LPM);
#ifdef BOARD_I9100
  // GT-I9100 SBL treats 0x12345670 as UNKNOWN UPLOAD MODE; normal reboot expects 0.
  MmioWrite32 (PmuBase + EXYNOS_PMU_INFORM3, (Mode == REBOOT_MODE_NONE) ? 0 : (REBOOT_MODE_PREFIX | Mode));
#else
  MmioWrite32 (PmuBase + EXYNOS_PMU_INFORM3, REBOOT_MODE_PREFIX | Mode);
#endif

  // The PMU register writes are not buffered on this path in practice, but
  // a short delay keeps the write observable before the reset lands.
  MmioWrite32 (PmuBase + EXYNOS_PMU_SWRESET, 0x1);

  // Should never get here.  Spin without touching physical TimerLib MMIO.
  for (;;) {
    CpuPause ();
  }
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  DoSwReset (REBOOT_MODE_NONE);
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  DoSwReset (REBOOT_MODE_NONE);
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  UINTN  PmuBase = (mPmuBase != 0) ? mPmuBase : (UINTN)PcdGet32 (PcdPmuBaseAddress);

  // Clear INFORM2/INFORM3 so a later charger plug-in enters LPM cleanly.
  MmioWrite32 (PmuBase + EXYNOS_PMU_INFORM2, 0);
  MmioWrite32 (PmuBase + EXYNOS_PMU_INFORM3, 0);

  // Pull PS_HOLD low; MAX8997 cuts system power immediately.
  MmioAnd32 (PmuBase + EXYNOS_PMU_PS_HOLD_CONTROL, ~PS_HOLD_DATA_HIGH);

  for (;;) {
    CpuPause ();
  }
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData
  )
{
  CONST CHAR16  *Mode;
  UINT32        RebootMode;

  //
  // ResetData starts with a NUL-terminated string (UEFI ResetSystem).
  //
  Mode       = (CONST CHAR16 *)ResetData;
  RebootMode = REBOOT_MODE_NONE;
  if ((Mode != NULL) && (DataSize >= sizeof (L"download"))) {
    if (StrnCmp (Mode, L"download", 8) == 0) {
      RebootMode = REBOOT_MODE_DOWNLOAD;
    } else if (StrnCmp (Mode, L"recovery", 8) == 0) {
      RebootMode = REBOOT_MODE_RECOVERY;
    }
  }

  DoSwReset (RebootMode);
}
