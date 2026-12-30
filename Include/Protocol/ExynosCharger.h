/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef EXYNOS_CHARGER_PROTOCOL_H_
#define EXYNOS_CHARGER_PROTOCOL_H_

#define EXYNOS_CHARGER_PROTOCOL_GUID \
  { 0xa8e54f12, 0x7e6b, 0x4be0, { 0x98, 0xb4, 0x14, 0x48, 0x70, 0x00, 0x00, 0x01 } }

//
// Pre-boot battery-protection gate thresholds (UEFI ChargerDxe + PlatformBm).
// Enter wait/shutdown protection at/below HOLD; only let the OS boot again
// after recovering above RELEASE for several consecutive samples.
//
#define EXYNOS_CHARGER_GATE_HOLD_MV      3500
#define EXYNOS_CHARGER_GATE_RELEASE_MV   3600
#define EXYNOS_CHARGER_GATE_RELEASE_PCT  8

typedef struct {
  UINT32      Millivolts;
  UINT16      ThermistorAdc;
  UINT8       Percent;
  UINT8       ChipAddress;
  UINT8       UsbType;
  UINT8       Status;
  BOOLEAN     Enabled;
  BOOLEAN     Charging;
  EFI_STATUS  Error;
  //
  // Extended protection/diagnostic state (appended: keep first fields ABI
  // compatible for existing UEFI applications).
  //
  BOOLEAN     BatteryPresent;
  BOOLEAN     VoltageValid;
  BOOLEAN     SocValid;
  BOOLEAN     Low;
  BOOLEAN     Critical;
  BOOLEAN     Emergency;
  BOOLEAN     CurrentValid;
  UINT32      CriticalSeconds;
  UINT32      EmergencySeconds;
  INT16       CurrentMa;       // signed; positive = charging
  BOOLEAN     Polled;          // at least one ChargerPoll completed
} EXYNOS_CHARGER_STATE;

typedef struct _EXYNOS_CHARGER_PROTOCOL EXYNOS_CHARGER_PROTOCOL;
struct _EXYNOS_CHARGER_PROTOCOL {
  EFI_STATUS (EFIAPI *GetState)(EXYNOS_CHARGER_PROTOCOL *This, EXYNOS_CHARGER_STATE *State);
  VOID (EFIAPI *UsbConfigured)(EXYNOS_CHARGER_PROTOCOL *This, BOOLEAN Configured);
};

extern EFI_GUID gExynosChargerProtocolGuid;
#endif
