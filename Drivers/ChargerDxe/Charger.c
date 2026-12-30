/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Charger.h"
#include <Library/DebugLib.h>

STATIC EFI_STATUS
WriteChecked(CHARGER *C, UINT8 Reg, UINT8 Value)
{
  EFI_STATUS Status;
  UINT8 Readback;

  Status = C->Io.Write(C->State.ChipAddress, Reg, Value);
  if (!EFI_ERROR(Status)) {
    Status = C->Io.Read(C->State.ChipAddress, Reg, &Readback, 1);
    if (!EFI_ERROR(Status) && Readback != Value) {
      Status = EFI_DEVICE_ERROR;
    }
  }
  return Status;
}

#ifdef BOARD_I9100
STATIC EFI_STATUS
UpdateChecked(CHARGER *C, UINT8 Reg, UINT8 Mask, UINT8 Value)
{
  EFI_STATUS Status;
  UINT8 Cur;
  UINT8 Next;
  UINT8 Readback;

  Status = C->Io.Read(C->State.ChipAddress, Reg, &Cur, 1);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  Next = (UINT8)((Cur & ~Mask) | (Value & Mask));
  Status = C->Io.Write(C->State.ChipAddress, Reg, Next);
  if (!EFI_ERROR(Status)) {
    Status = C->Io.Read(C->State.ChipAddress, Reg, &Readback, 1);
    if (!EFI_ERROR(Status) && (Readback & Mask) != (Value & Mask)) {
      Status = EFI_DEVICE_ERROR;
    }
  }
  return Status;
}
#endif

EFI_STATUS
ChargerStop(CHARGER *C)
{
  EFI_STATUS Status;

  if (C->State.ChipAddress == CHARGER_SMB136) {
    Status = C->Io.Gate(FALSE);
  } else if (C->State.ChipAddress == CHARGER_SMB328) {
    Status = WriteChecked(C, 0x31, 0x98);
  } else if (C->State.ChipAddress == CHARGER_MAX8997) {
#ifdef BOARD_I9100
    Status = UpdateChecked(C, 0x51, 0xC0, 0x00);
#else
    UINT8 Value;
    Status = C->Io.Read(CHARGER_MAX8997, 0x51, &Value, 1);
    if (!EFI_ERROR(Status)) {
      Status = WriteChecked(C, 0x51, (UINT8)(Value & ~0xC0));
    }
#endif
  } else {
    Status = EFI_UNSUPPORTED;
  }
  if (!EFI_ERROR(Status)) {
    C->State.Enabled = FALSE;
    C->State.Charging = FALSE;
    Status = C->Io.Watchdog(FALSE);
  }
  return Status;
}

EFI_STATUS
ChargerDetect(CHARGER *C)
{
  UINT8 Value;
#ifndef BOARD_I9100
  BOOLEAN Smb136;
  BOOLEAN Smb328;
#endif
  EFI_STATUS Status;

#ifdef BOARD_I9100
  //
  // GT-I9100 (U1) uses the MAX8997 built-in charger directly (I2C5 0x66).
  // Configure safe defaults: timer disabled (0x50), 4.20V float (0x52),
  // 200 mA top-off (0x54), autostop disabled (0x55), charging off (0x51).
  //
  Status = C->Io.Read(CHARGER_MAX8997, 0x51, &Value, 1);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  C->State.ChipAddress = CHARGER_MAX8997;
  Status = ChargerStop(C);
  if (!EFI_ERROR(Status)) {
    Status = UpdateChecked(C, 0x50, 0x70, 0x70);
  }
  if (!EFI_ERROR(Status)) {
    Status = UpdateChecked(C, 0x52, 0x0F, 0x00);
  }
  if (!EFI_ERROR(Status)) {
    Status = UpdateChecked(C, 0x54, 0x0F, 0x0F);
  }
  if (!EFI_ERROR(Status)) {
    Status = UpdateChecked(C, 0x55, 0x20, 0x00);
  }
  return Status;
#else
  Smb136 = !EFI_ERROR(C->Io.Read(CHARGER_SMB136, 0x31, &Value, 1));
  Smb328 = !EFI_ERROR(C->Io.Read(CHARGER_SMB328, 0x31, &Value, 1));
  if (Smb136 == Smb328) {
    if (Smb136) {
      C->Io.Gate(FALSE);
      C->Io.Write(CHARGER_SMB328, 0x31, 0x98);
    }
    return EFI_UNSUPPORTED;
  }
  C->State.ChipAddress = Smb136 ? CHARGER_SMB136 : CHARGER_SMB328;
  Status = ChargerStop(C);
  if (!EFI_ERROR(Status)) {
    Status = C->Io.Read(0x66, 0x51, &Value, 1);
  }
  if (!EFI_ERROR(Status)) {
    Status = C->Io.Write(0x66, 0x51, Value & ~0xC0);
  }
  if (!EFI_ERROR(Status)) {
    Status = C->Io.Read(0x66, 0x51, &Value, 1);
    if (!EFI_ERROR(Status) && (Value & 0xC0) != 0) {
      Status = EFI_DEVICE_ERROR;
    }
  }
  return Status;
#endif
}

//
// Battery protection thresholds (same policy as exynosbatt on Windows).
// VCELL is accepted down to 2000 mV so a deeply discharged battery is
// reported critical and gently precharged instead of being rejected as a
// gauge fault.
//
#define CHG_VALID_MIN_MV       2000
#define CHG_VALID_MAX_MV       4500
#define CHG_PRECHARGE_MV       3000
#define CHG_LOW_MV             3550
#define CHG_LOW_RELEASE_MV     3650
#define CHG_LOW_PERCENT        15
#define CHG_LOW_RELEASE_PCT    20
#define CHG_CRIT_MV            3400
#define CHG_CRIT_RELEASE_MV    3550
#define CHG_CRIT_PERCENT       3
#define CHG_CRIT_RELEASE_PCT   8
#define CHG_EMERG_MV           3250
#define CHG_EMERG_RELEASE_MV   3450
#define CHG_EMERG_PERCENT      1
#define CHG_EMERG_RELEASE_PCT  5
#define CHG_CRIT_DEBOUNCE      3
#define CHG_EMERG_DEBOUNCE     2
#define CHG_RELEASE_DEBOUNCE   3
#define CHG_CURRENT_ABS_MAX_MA 5000

STATIC UINT8
DesiredMax8997CurrentCode(CHARGER *C)
{
#ifdef BOARD_I9100
  if (C->State.VoltageValid) {
    if (C->State.Millivolts < CHG_PRECHARGE_MV) {
      return 0; // 200 mA precharge for a deeply discharged cell
    }
    if (C->State.Millivolts < CHG_CRIT_MV) {
      return 5; // 450 mA cap while critically low
    }
  }
#endif
  if (!(C->State.UsbType >= 2 && C->State.UsbType <= 5)) {
    return 5; // USB: 450 mA
  }
#ifdef BOARD_I9100
  // Smart AC charging on GT-I9100 (MAX8997 linear charger):
  //   950 mA (code 15) when cool and < 90%,
  //   650 mA (code 9) when warm (NTC ADC <= 460, release >= 500) or >= 90%.
  if (C->State.ThermistorAdc <= 460) {
    C->WarmThrottle = TRUE;
  } else if (C->State.ThermistorAdc >= 500) {
    C->WarmThrottle = FALSE;
  }
  if (C->WarmThrottle || C->State.Percent >= 90) {
    return 9;  // 650 mA
  }
  return 15;   // 950 mA
#else
  return 9;    // 650 mA
#endif
}

STATIC EFI_STATUS
EnableCharging(CHARGER *C)
{
  STATIC CONST UINT8 Smb136[][2] = {
    {0x31, 0x88}, {0x05, 0x08}, {0x00, 0x14}, {0x01, 0x60},
    {0x02, 0x4A}, {0x03, 0x8C}, {0x04, 0x28}, {0x06, 0x28}, {0x09, 0x4B}
  };
  STATIC CONST UINT8 Smb328[][2] = {
    {0x31, 0x98}, {0x00, 0x17}, {0x01, 0x14}, {0x02, 0xCA},
    {0x03, 0x9A}, {0x04, 0x4E}, {0x05, 0x00}, {0x06, 0xCD},
    {0x07, 0xF6}, {0x08, 0x00}
  };
  CONST UINT8 (*Profile)[2];
  UINTN Count;
  UINTN Index;
  EFI_STATUS Status;

  Status = C->Io.Watchdog(TRUE);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  if (C->State.ChipAddress == CHARGER_MAX8997) {
    // MBCCTRL4 (0x53): 200 + val*50 mA -> 15 (950 mA) / 9 (650 mA) for AC, 5 (450 mA) for USB.
    UINT8 CurrentCode = DesiredMax8997CurrentCode(C);
#ifdef BOARD_I9100
    Status = UpdateChecked(C, 0x53, 0x0F, CurrentCode);
    if (!EFI_ERROR(Status)) {
      Status = UpdateChecked(C, 0x51, 0xC0, 0xC0);
    }
#else
    UINT8 Ctrl2;
    Status = WriteChecked(C, 0x53, CurrentCode);
    if (!EFI_ERROR(Status)) {
      Status = C->Io.Read(CHARGER_MAX8997, 0x51, &Ctrl2, 1);
    }
    if (!EFI_ERROR(Status)) {
      Status = WriteChecked(C, 0x51, (UINT8)((Ctrl2 & ~0xC0) | 0xC0));
    }
#endif
    if (!EFI_ERROR(Status)) {
      C->CurrentCode = CurrentCode;
      C->State.Enabled = TRUE;
    }
    return Status;
  }
  Profile = C->State.ChipAddress == CHARGER_SMB136 ? Smb136 : Smb328;
  Count = C->State.ChipAddress == CHARGER_SMB136 ? ARRAY_SIZE(Smb136) : ARRAY_SIZE(Smb328);
  for (Index = 0; Index < Count; ++Index) {
    Status = WriteChecked(C, Profile[Index][0], Profile[Index][1]);
    if (EFI_ERROR(Status)) {
      return Status;
    }
  }
  if (C->State.ChipAddress == CHARGER_SMB136) {
    Status = C->Io.Gate(TRUE);
  } else {
    Status = C->Io.Write(CHARGER_SMB328, 0x30, 0xAA);
    if (!EFI_ERROR(Status)) {
      Status = WriteChecked(C, 0x31, 0x88);
    }
  }
  if (!EFI_ERROR(Status)) {
    C->State.Enabled = TRUE;
  }
  return Status;
}

STATIC VOID
ReadCurrentReg(CHARGER *C, UINT8 Reg)
{
  UINT8 Data[2];
  UINT16 Raw;
  INT16 Signed;
  INT32 Ma;

  C->State.CurrentValid = FALSE;
  C->State.CurrentMa = 0;
  if (EFI_ERROR(C->Io.Read(0x36, Reg, Data, 2))) {
    return;
  }
  Raw = (UINT16)(Data[0] | ((UINT16)Data[1] << 8));
  if (Raw == 0x8000 || Raw == 0xFFFF) {
    return;
  }
  Signed = (INT16)Raw;
  Ma = ((INT32)Signed * 5) / 32; // 10 mOhm, 1.5625 uV LSB
  if (Ma > -CHG_CURRENT_ABS_MAX_MA && Ma < CHG_CURRENT_ABS_MAX_MA) {
    C->State.CurrentValid = TRUE;
    C->State.CurrentMa = (INT16)Ma;
  }
}

STATIC VOID
UpdateProtection(CHARGER *C)
{
  BOOLEAN UnderLoad;
  BOOLEAN LowCond;
  BOOLEAN LowRel;
  BOOLEAN CritCond;
  BOOLEAN CritRel;
  BOOLEAN EmergCond;
  BOOLEAN EmergRel;

  if (!C->State.BatteryPresent) {
    C->State.Low = FALSE;
    C->State.Critical = FALSE;
    C->State.Emergency = FALSE;
    C->State.CriticalSeconds = 0;
    C->State.EmergencySeconds = 0;
    C->LowTicks = C->LowReleaseTicks = 0;
    C->CriticalTicks = C->CriticalReleaseTicks = 0;
    C->EmergencyTicks = C->EmergencyReleaseTicks = 0;
    return;
  }

  UnderLoad = !C->State.Charging;

  if (C->State.VoltageValid) {
    LowCond = (C->State.Millivolts <= CHG_LOW_MV) ||
              (C->State.SocValid && C->State.Percent <= CHG_LOW_PERCENT &&
               C->State.Millivolts < CHG_LOW_RELEASE_MV);
    LowRel = (C->State.Millivolts >= CHG_LOW_RELEASE_MV) &&
             (!C->State.SocValid || C->State.Percent >= CHG_LOW_RELEASE_PCT);

    CritCond = UnderLoad &&
               ((C->State.Millivolts <= CHG_CRIT_MV) ||
                (C->State.SocValid && C->State.Percent <= CHG_CRIT_PERCENT));
    CritRel = (C->State.Millivolts >= CHG_CRIT_RELEASE_MV) &&
              (!C->State.SocValid || C->State.Percent >= CHG_CRIT_RELEASE_PCT);

    EmergCond = UnderLoad &&
                ((C->State.Millivolts <= CHG_EMERG_MV) ||
                 (C->State.SocValid && C->State.Percent <= CHG_EMERG_PERCENT));
    EmergRel = (C->State.Millivolts >= CHG_EMERG_RELEASE_MV) &&
               (!C->State.SocValid || C->State.Percent >= CHG_EMERG_RELEASE_PCT);

    if (LowCond) {
      if (C->LowTicks < 0xFFFF) C->LowTicks++;
      C->LowReleaseTicks = 0;
      if (!C->State.Low && C->LowTicks >= 2) {
        C->State.Low = TRUE;
        DEBUG((DEBUG_INFO, "Charger: LOW battery %u mV %u%%\n",
               C->State.Millivolts, C->State.Percent));
      }
    } else if (LowRel) {
      if (C->LowReleaseTicks < 0xFFFF) C->LowReleaseTicks++;
      C->LowTicks = 0;
      if (C->State.Low && C->LowReleaseTicks >= CHG_RELEASE_DEBOUNCE) {
        C->State.Low = FALSE;
      }
    } else {
      C->LowTicks = C->LowReleaseTicks = 0;
    }

    if (CritCond) {
      if (C->CriticalTicks < 0xFFFF) C->CriticalTicks++;
      C->CriticalReleaseTicks = 0;
      if (!C->State.Critical && C->CriticalTicks >= CHG_CRIT_DEBOUNCE) {
        C->State.Critical = TRUE;
        C->State.CriticalSeconds = 0;
        DEBUG((DEBUG_ERROR,
               "Charger: CRITICAL battery %u mV %u%% ac=%u chg=%u\n",
               C->State.Millivolts, C->State.Percent,
               C->State.UsbType != 0, C->State.Charging));
      }
    } else if (CritRel) {
      if (C->CriticalReleaseTicks < 0xFFFF) C->CriticalReleaseTicks++;
      C->CriticalTicks = 0;
      if (C->State.Critical &&
          C->CriticalReleaseTicks >= CHG_RELEASE_DEBOUNCE) {
        C->State.Critical = FALSE;
        C->State.CriticalSeconds = 0;
      }
    } else {
      C->CriticalTicks = C->CriticalReleaseTicks = 0;
    }

    if (EmergCond) {
      if (C->EmergencyTicks < 0xFFFF) C->EmergencyTicks++;
      C->EmergencyReleaseTicks = 0;
      if (!C->State.Emergency && C->EmergencyTicks >= CHG_EMERG_DEBOUNCE) {
        C->State.Emergency = TRUE;
        C->State.EmergencySeconds = 0;
        DEBUG((DEBUG_ERROR,
               "Charger: EMERGENCY battery %u mV %u%%\n",
               C->State.Millivolts, C->State.Percent));
      }
    } else if (EmergRel) {
      if (C->EmergencyReleaseTicks < 0xFFFF) C->EmergencyReleaseTicks++;
      C->EmergencyTicks = 0;
      if (C->State.Emergency &&
          C->EmergencyReleaseTicks >= CHG_RELEASE_DEBOUNCE) {
        C->State.Emergency = FALSE;
        C->State.EmergencySeconds = 0;
      }
    } else {
      C->EmergencyTicks = C->EmergencyReleaseTicks = 0;
    }
  }

  if (C->State.Critical && UnderLoad) {
    if (C->State.CriticalSeconds != MAX_UINT32) C->State.CriticalSeconds++;
  } else {
    C->State.CriticalSeconds = 0;
  }
  if (C->State.Emergency && UnderLoad) {
    if (C->State.EmergencySeconds != MAX_UINT32) C->State.EmergencySeconds++;
  } else {
    C->State.EmergencySeconds = 0;
  }
}

STATIC EFI_STATUS
ReadBattery(CHARGER *C, BOOLEAN *Allowed)
{
  UINT8 Presence;
  UINT8 Source;
  UINT8 Data[2];
  EFI_STATUS Status;
  UINT16 Voltage;
  UINT32 Millivolts;

  *Allowed = FALSE;
  C->ChargeSourceOk = FALSE;
  C->State.VoltageValid = FALSE;
  C->State.SocValid = FALSE;
  C->State.CurrentValid = FALSE;
  C->State.CurrentMa = 0;

  Status = C->Io.Read(0x66, 0x10, &Presence, 1);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  Status = C->Io.Read(0x25, 0x05, &Source, 1);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  C->State.UsbType = Source & 7;
  if ((Source & BIT6) == 0) {
    C->State.UsbType = 0;
    C->Full = FALSE;
    C->ChargeSeconds = 0;
  }
  if ((Presence & BIT2) != 0) {
    C->State.BatteryPresent = FALSE;
    C->State.Millivolts = 0;
    C->State.Percent = 0;
    C->Full = FALSE;
    C->ChargeSeconds = 0;
    return EFI_SUCCESS;
  }
  C->State.BatteryPresent = TRUE;

  Status = C->Io.Read(0x36, 0x09, Data, 2);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  Voltage = (UINT16)(Data[0] | (Data[1] << 8));
  if (Voltage == 0 || Voltage == MAX_UINT16) {
    return EFI_DEVICE_ERROR;
  }
  Millivolts = ((UINT32)Voltage * 5) / 64;
  if (Millivolts < CHG_VALID_MIN_MV || Millivolts > CHG_VALID_MAX_MV) {
    return EFI_DEVICE_ERROR;
  }
  C->State.Millivolts = (UINT32)Millivolts;
  C->State.VoltageValid = TRUE;

  Status = C->Io.Read(0x36, 0xFF, Data, 2);
  if (!EFI_ERROR(Status) && Data[1] <= 100) {
    C->State.Percent = Data[1];
    C->State.SocValid = TRUE;
  }
  // A SOC read failure must not stop charging/recovery while VCELL is valid.
  ReadCurrentReg(C, 0x0A);

  // The menu still needs the fuel gauge on battery power.
  if ((Source & BIT6) == 0) {
    return EFI_SUCCESS;
  }
  Status = C->Io.Adc(&C->State.ThermistorAdc);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  if (C->State.Millivolts >= 4200) {
    C->Full = TRUE;
  } else if (C->State.Millivolts < 4130) {
    C->Full = FALSE;
  }
#ifdef BOARD_I9100
  C->ChargeSourceOk = C->State.ThermistorAdc >= 350 &&
                      C->State.ThermistorAdc <= 1800 && (Source & BIT3) == 0 &&
                      ((C->State.UsbType == 1 && C->UsbConfigured) ||
                       (C->State.UsbType >= 2 && C->State.UsbType <= 5));
  if (C->State.UsbType == 1 && !C->UsbConfigured &&
      (C->State.Critical || C->State.Emergency ||
       C->State.Millivolts <= CHG_CRIT_MV)) {
    // Allow emergency SDP recovery on a PC port even before USB configuration.
    C->ChargeSourceOk = C->State.ThermistorAdc >= 350 &&
                        C->State.ThermistorAdc <= 1800 && (Source & BIT3) == 0;
  }
  *Allowed = !C->Full && C->ChargeSourceOk;
#else
  C->ChargeSourceOk = C->State.ThermistorAdc >= 630 &&
                      C->State.ThermistorAdc <= 1557 && (Source & BIT3) == 0 &&
                      ((C->State.UsbType == 1 && C->UsbConfigured) ||
                       (C->State.UsbType >= 2 && C->State.UsbType <= 5));
  *Allowed = !C->Full && C->ChargeSourceOk;
#endif
  return EFI_SUCCESS;
}

VOID
ChargerPoll(CHARGER *C)
{
  EFI_STATUS Status;
  EFI_STATUS StopStatus;
  BOOLEAN Allowed;
  UINT8 Extra;
  UINT8 PreviousSource = C->State.UsbType;

  if (C->Stopped) {
    return;
  }
  C->ChargeAllowed = FALSE;
  Status = ReadBattery(C, &Allowed);
  if (EFI_ERROR(Status) || !Allowed || C->Fault || C->ChargeSeconds >= 4 * 60 * 60) {
    StopStatus = ChargerStop(C);
    // A completed cycle gets a fresh budget for the next top-up. Never
    // restart a timed-out cycle on voltage noise or a transient I/O error.
    if (!EFI_ERROR(Status) && !EFI_ERROR(StopStatus) && C->Full &&
        !C->Fault && C->ChargeSeconds < 4 * 60 * 60) {
      C->ChargeSeconds = 0;
    }
    C->State.Charging = FALSE;
    C->State.Error = EFI_ERROR(Status) ? Status : StopStatus;
    UpdateProtection(C);
    return;
  }
  // Reapply the source-specific current limit on a live AC/USB change.
  if (C->State.Enabled && PreviousSource != C->State.UsbType) {
    Status = ChargerStop(C);
    if (EFI_ERROR(Status)) {
      C->Fault = TRUE;
      C->State.Charging = FALSE;
      C->State.Error = Status;
      UpdateProtection(C);
      return;
    }
  }
  C->ChargeAllowed = TRUE;
  if (!C->State.Enabled) {
    Status = EnableCharging(C);
  } else if (C->State.ChipAddress == CHARGER_MAX8997) {
    UINT8 Desired = DesiredMax8997CurrentCode(C);
    if (Desired != C->CurrentCode) {
#ifdef BOARD_I9100
      Status = UpdateChecked(C, 0x53, 0x0F, Desired);
#else
      Status = WriteChecked(C, 0x53, Desired);
#endif
      if (!EFI_ERROR(Status)) {
        C->CurrentCode = Desired;
      }
    }
  }
  if (!EFI_ERROR(Status)) {
    if (C->State.ChipAddress == CHARGER_MAX8997) {
      Status = C->Io.Read(CHARGER_MAX8997, 0x10, &C->State.Status, 1);
      if (!EFI_ERROR(Status)) {
        // MAX8997 STATUS4: BIT1 = DCINOK, BIT2 = DETBAT (1 = absent)
        C->State.Charging = (C->State.Status & BIT1) != 0 && (C->State.Status & BIT2) == 0;
      }
    } else {
      Status = C->Io.Read(C->State.ChipAddress, 0x36, &C->State.Status, 1);
    }
  }
  if (!EFI_ERROR(Status) && C->State.ChipAddress != CHARGER_MAX8997) {
    if (C->State.ChipAddress == CHARGER_SMB136) {
      Status = C->Io.Read(CHARGER_SMB136, 0x39, &Extra, 1);
      C->State.Charging = !EFI_ERROR(Status) && (Extra & BIT0) != 0;
      if (!EFI_ERROR(Status) && (C->State.Status & BIT3) != 0) {
        Status = EFI_DEVICE_ERROR;
      }
    } else if ((C->State.Status & 0x30) == 0x10 || (C->State.Status & 0x30) == 0x20) {
      Status = EFI_DEVICE_ERROR;
    } else {
      C->State.Charging = (C->State.Status & BIT0) != 0 &&
                          (C->State.Status & 0x30) == 0 && (C->State.Status & 0x06) != 0;
      Status = C->Io.Write(CHARGER_SMB328, 0x30, 0xAA);
    }
  }
  if (!EFI_ERROR(Status) && C->State.ChipAddress != CHARGER_MAX8997 && (C->State.Status & 0xC0) == 0xC0) {
    C->Full = TRUE;
    Status = ChargerStop(C);
    if (!EFI_ERROR(Status)) {
      C->ChargeSeconds = 0;
    }
  } else if (!EFI_ERROR(Status)) {
    Status = C->Io.Watchdog(TRUE);
    ++C->ChargeSeconds;
  }
  if (EFI_ERROR(Status)) {
    C->Fault = TRUE;
    C->ChargeAllowed = FALSE;
    C->State.Charging = FALSE;
    ChargerStop(C);
  }
  C->State.Error = Status;
  UpdateProtection(C);
}

/**
  ExitBootServices handoff for BOARD_I9100/MAX8997.

  Old code called ChargerStop() here, leaving charging disabled while the OS
  booted (and if the OS failed to load, the battery could not recharge).
  Instead leave the MAX8997 in a safe autonomous profile when AC is present
  and the battery/source/thermistor state is valid:
    4.20 V CV float, 200 mA top-off, autostop off, 7 h chip safety timer,
    650 mA on AC / 450 mA on USB (200 mA precharge under 3.0 V).
  The Windows exynosbatt driver re-applies its own policy once it loads.
  Other chargers (N7000 SMB136/SMB328) still rely on the Exynos watchdog for
  their safety timer, so they are stopped as before.
**/
EFI_STATUS
ChargerPrepareForOsHandoff(CHARGER *C)
{
  EFI_STATUS Status;
#ifdef BOARD_I9100
  UINT8 Code;
  BOOLEAN Allowed;
#endif

  C->Io.Watchdog(FALSE);
  C->Stopped = TRUE;
  C->State.Charging = FALSE;
#ifdef BOARD_I9100
  if (C->State.ChipAddress == CHARGER_MAX8997) {
    Status = UpdateChecked(C, 0x50, 0x70, 0x40); // 7 h hardware safety timer
    if (!EFI_ERROR(Status)) {
      Status = UpdateChecked(C, 0x52, 0x0F, 0x00); // 4.20 V float
    }
    if (!EFI_ERROR(Status)) {
      Status = UpdateChecked(C, 0x54, 0x0F, 0x0F); // 200 mA top-off
    }
    if (!EFI_ERROR(Status)) {
      Status = UpdateChecked(C, 0x55, 0x20, 0x00); // autostop off
    }
    Allowed = C->ChargeSourceOk && C->State.BatteryPresent &&
              C->State.VoltageValid && !C->Fault;
    if (!EFI_ERROR(Status)) {
      if (Allowed) {
        if (C->State.Millivolts < CHG_PRECHARGE_MV) {
          Code = 0;
        } else if (C->State.Millivolts < CHG_CRIT_MV) {
          Code = 5;
        } else if (C->State.UsbType >= 2 && C->State.UsbType <= 5) {
          Code = 9;
        } else {
          Code = 5;
        }
        Status = UpdateChecked(C, 0x53, 0x0F, Code);
        if (!EFI_ERROR(Status)) {
          Status = UpdateChecked(C, 0x51, 0xC0, 0xC0);
        }
        if (!EFI_ERROR(Status)) {
          C->CurrentCode = Code;
          C->State.Enabled = TRUE;
          C->State.Error = Status;
          DEBUG((DEBUG_ERROR,
                 "Charger: ExitBootServices autonomous profile code=%u timer=7h\n",
                 Code));
          return Status;
        }
      } else {
        Status = ChargerStop(C);
        C->State.Error = Status;
        DEBUG((DEBUG_ERROR,
               "Charger: ExitBootServices charger stopped (no valid source)\n"));
        return Status;
      }
    }
    ChargerStop(C);
    C->State.Error = Status;
    DEBUG((DEBUG_ERROR,
           "Charger: ExitBootServices handoff error %r, charger stopped\n",
           Status));
    return Status;
  }
#endif
  Status = ChargerStop(C);
  C->State.Error = Status;
  DEBUG((DEBUG_ERROR, "Charger: ExitBootServices shutdown %r\n", Status));
  return Status;
}
