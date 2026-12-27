/** @file
  Exynos4 display panel backlight / brightness control protocol.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef EXYNOS_BACKLIGHT_PROTOCOL_H_
#define EXYNOS_BACKLIGHT_PROTOCOL_H_

#include <Uefi.h>

#define EXYNOS_BACKLIGHT_PROTOCOL_GUID                                         \
  {                                                                            \
    0x8b4a6c12, 0x3e91, 0x4d77,                                                \
    {                                                                          \
      0x9f, 0x15, 0x5c, 0x82, 0x19, 0x04, 0x42, 0x10                           \
    }                                                                          \
  }

typedef struct _EXYNOS_BACKLIGHT_PROTOCOL EXYNOS_BACKLIGHT_PROTOCOL;

/**
  Return the current display brightness percentage (0..100).
**/
typedef
EFI_STATUS
(EFIAPI *EXYNOS_BACKLIGHT_GET)(
  IN  EXYNOS_BACKLIGHT_PROTOCOL  *This,
  OUT UINT8                      *Percent
  );

/**
  Set the hardware display brightness percentage (0..100).
  0 corresponds to the panel's minimum visible luminance (e.g. 30 cd/m^2 on LD9040).
**/
typedef
EFI_STATUS
(EFIAPI *EXYNOS_BACKLIGHT_SET)(
  IN  EXYNOS_BACKLIGHT_PROTOCOL  *This,
  IN  UINT8                      Percent
  );

struct _EXYNOS_BACKLIGHT_PROTOCOL {
  EXYNOS_BACKLIGHT_GET  GetBrightness;
  EXYNOS_BACKLIGHT_SET  SetBrightness;
};

extern EFI_GUID  gExynosBacklightProtocolGuid;

#endif
