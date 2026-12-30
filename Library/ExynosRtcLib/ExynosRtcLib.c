/** @file
  Runtime-safe RealTimeClockLib for Samsung Exynos 4210 internal RTC (0x10070000).

  Maps the Exynos 4210 RTC MMIO window as EFI_MEMORY_RUNTIME and converts its
  base pointer on EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE so Windows gRT->GetTime()
  works cleanly after ExitBootServices on both real GT-I9100 and QEMU smdkc210.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/RealTimeClockLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Guid/EventGroup.h>

#define EXYNOS4210_RTC_BASE   0x10070000U
#define EXYNOS4210_RTC_SIZE   0x1000U

#define RTC_RTCCON            0x40
#define RTC_BCDSEC            0x70
#define RTC_BCDMIN            0x74
#define RTC_BCDHOUR           0x78
#define RTC_BCDDAY            0x7C
#define RTC_BCDDAYWEEK        0x80
#define RTC_BCDMON            0x84
#define RTC_BCDYEAR           0x88

#define RTCCON_RTCEN          BIT0

STATIC UINTN      mRtcBase = EXYNOS4210_RTC_BASE;
STATIC EFI_EVENT  mVirtualAddressChangeEvent;

STATIC
UINT8
BcdToDec8 (
  IN UINT32  Raw
  )
{
  UINT8  Lo = (UINT8)(Raw & 0x0F);
  UINT8  Hi = (UINT8)((Raw >> 4) & 0x0F);
  if (Lo > 9 || Hi > 9) {
    return 0xFF;
  }
  return (UINT8)(Hi * 10 + Lo);
}

STATIC
UINT16
BcdToDecYear (
  IN UINT32  Raw
  )
{
  UINT8  D0 = (UINT8)(Raw & 0x0F);
  UINT8  D1 = (UINT8)((Raw >> 4) & 0x0F);
  UINT8  D2 = (UINT8)((Raw >> 8) & 0x0F);
  if (D0 > 9 || D1 > 9 || D2 > 9) {
    return 0xFFFF;
  }
  return (UINT16)(2000 + D2 * 100 + D1 * 10 + D0);
}

STATIC
UINT32
DecToBcd8 (
  IN UINT8  Val
  )
{
  return (UINT32)(((Val / 10) << 4) | (Val % 10));
}

STATIC
UINT32
DecToBcdYear (
  IN UINT16  Year
  )
{
  UINT16  Off = (Year >= 2000) ? (Year - 2000) : 0;
  if (Off > 999) {
    Off = 999;
  }
  return (UINT32)(((Off / 100) << 8) | (((Off / 10) % 10) << 4) | (Off % 10));
}

STATIC
BOOLEAN
IsTimePlausible (
  IN CONST EFI_TIME  *Time
  )
{
  if (Time->Year < 2020 || Time->Year > 2099) {
    return FALSE;
  }
  if (Time->Month < 1 || Time->Month > 12) {
    return FALSE;
  }
  if (Time->Day < 1 || Time->Day > 31) {
    return FALSE;
  }
  if (Time->Hour > 23 || Time->Minute > 59 || Time->Second > 59) {
    return FALSE;
  }
  return TRUE;
}

STATIC
VOID
RtcWriteHw (
  IN CONST EFI_TIME  *Time
  )
{
  UINT32  Con;

  Con = MmioRead32 (mRtcBase + RTC_RTCCON);
  MmioWrite32 (mRtcBase + RTC_RTCCON, Con | RTCCON_RTCEN);

  MmioWrite32 (mRtcBase + RTC_BCDSEC, DecToBcd8 (Time->Second));
  MmioWrite32 (mRtcBase + RTC_BCDMIN, DecToBcd8 (Time->Minute));
  MmioWrite32 (mRtcBase + RTC_BCDHOUR, DecToBcd8 (Time->Hour));
  MmioWrite32 (mRtcBase + RTC_BCDDAY, DecToBcd8 (Time->Day));
  MmioWrite32 (mRtcBase + RTC_BCDMON, DecToBcd8 (Time->Month));
  MmioWrite32 (mRtcBase + RTC_BCDYEAR, DecToBcdYear (Time->Year));

  MmioWrite32 (mRtcBase + RTC_RTCCON, Con & ~RTCCON_RTCEN);
}

STATIC
VOID
RtcReadHw (
  OUT EFI_TIME  *Time
  )
{
  UINT32  Con;
  UINT32  Sec;
  UINT32  Min;
  UINT32  Hour;
  UINT32  Day;
  UINT32  Mon;
  UINT32  Year;

  Con = MmioRead32 (mRtcBase + RTC_RTCCON);
  if ((Con & RTCCON_RTCEN) == 0) {
    MmioWrite32 (mRtcBase + RTC_RTCCON, Con | RTCCON_RTCEN);
  }

  // Re-read if seconds rolled over to 00 between register reads.
  Sec  = MmioRead32 (mRtcBase + RTC_BCDSEC);
  Min  = MmioRead32 (mRtcBase + RTC_BCDMIN);
  Hour = MmioRead32 (mRtcBase + RTC_BCDHOUR);
  Day  = MmioRead32 (mRtcBase + RTC_BCDDAY);
  Mon  = MmioRead32 (mRtcBase + RTC_BCDMON);
  Year = MmioRead32 (mRtcBase + RTC_BCDYEAR);
  if ((Sec & 0x7F) == 0) {
    Sec  = MmioRead32 (mRtcBase + RTC_BCDSEC);
    Min  = MmioRead32 (mRtcBase + RTC_BCDMIN);
    Hour = MmioRead32 (mRtcBase + RTC_BCDHOUR);
    Day  = MmioRead32 (mRtcBase + RTC_BCDDAY);
    Mon  = MmioRead32 (mRtcBase + RTC_BCDMON);
    Year = MmioRead32 (mRtcBase + RTC_BCDYEAR);
  }

  if ((Con & RTCCON_RTCEN) == 0) {
    MmioWrite32 (mRtcBase + RTC_RTCCON, Con);
  }

  Time->Year       = BcdToDecYear (Year & 0xFFF);
  Time->Month      = BcdToDec8 (Mon & 0x1F);
  Time->Day        = BcdToDec8 (Day & 0x3F);
  Time->Hour       = BcdToDec8 (Hour & 0x3F);
  Time->Minute     = BcdToDec8 (Min & 0x7F);
  Time->Second     = BcdToDec8 (Sec & 0x7F);
  Time->Nanosecond = 0;
  Time->TimeZone   = EFI_UNSPECIFIED_TIMEZONE;
  Time->Daylight   = 0;
  Time->Pad1       = 0;
  Time->Pad2       = 0;
}

EFI_STATUS
EFIAPI
LibGetTime (
  OUT EFI_TIME               *Time,
  OUT EFI_TIME_CAPABILITIES  *Capabilities
  )
{
  if (Time == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  RtcReadHw (Time);
  if (!IsTimePlausible (Time)) {
    Time->Year       = 2026;
    Time->Month      = 12;
    Time->Day        = 29;
    Time->Hour       = 12;
    Time->Minute     = 0;
    Time->Second     = 0;
    Time->Nanosecond = 0;
    Time->TimeZone   = EFI_UNSPECIFIED_TIMEZONE;
    Time->Daylight   = 0;
    Time->Pad1       = 0;
    Time->Pad2       = 0;
    RtcWriteHw (Time);
  }

  if (Capabilities != NULL) {
    Capabilities->Resolution = 1;
    Capabilities->Accuracy   = 50000000;
    Capabilities->SetsToZero = FALSE;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
LibSetTime (
  IN EFI_TIME  *Time
  )
{
  if (Time == NULL || !IsTimePlausible (Time)) {
    return EFI_INVALID_PARAMETER;
  }
  RtcWriteHw (Time);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
LibGetWakeupTime (
  OUT BOOLEAN   *Enabled,
  OUT BOOLEAN   *Pending,
  OUT EFI_TIME  *Time
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
LibSetWakeupTime (
  IN BOOLEAN    Enabled,
  OUT EFI_TIME  *Time
  )
{
  return EFI_UNSUPPORTED;
}

STATIC
VOID
EFIAPI
RtcVirtualAddressChangeEvent (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EfiConvertPointer (0x0, (VOID **)&mRtcBase);
}

EFI_STATUS
EFIAPI
LibRtcInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_TIME    Now;

  mRtcBase = EXYNOS4210_RTC_BASE;

  if (gDS != NULL) {
    gDS->AddMemorySpace (
           EfiGcdMemoryTypeMemoryMappedIo,
           mRtcBase,
           EXYNOS4210_RTC_SIZE,
           EFI_MEMORY_UC | EFI_MEMORY_RUNTIME
           );
    gDS->SetMemorySpaceAttributes (
           mRtcBase,
           EXYNOS4210_RTC_SIZE,
           EFI_MEMORY_UC | EFI_MEMORY_RUNTIME
           );
  }

  // Ensure RTC has a valid date at boot so Windows receives a clean time.
  LibGetTime (&Now, NULL);

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  RtcVirtualAddressChangeEvent,
                  NULL,
                  &gEfiEventVirtualAddressChangeGuid,
                  &mVirtualAddressChangeEvent
                  );
  return Status;
}
