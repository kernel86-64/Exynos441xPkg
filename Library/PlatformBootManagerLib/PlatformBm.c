/** @file
  PlatformBootManagerLib for Exynos441xPkg.

  Registers the framebuffer GOP and the text consoles, adds the UEFI Shell
  from FVMAIN as a boot option, shows the platform splash and starts SimpleInit.  Diagnostics go through DEBUG() only: ConOut does not
  exist yet at BeforeConsole time and Print() into it is what killed the
  Shell before.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BootLogoLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FrameBufferConfigLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootManagerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>

#include <Protocol/DevicePath.h>
#include <Protocol/ExynosBacklight.h>
#include <Protocol/ExynosCharger.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/KeypadDevice.h>
#include <Protocol/LoadedImage.h>

#include <ExynosBootParams.h>

//
// Title registered for the Shell boot option.  Also used to find the option
// again after RefreshAllBootOption() so we can boot it directly instead of
// trusting BootOrder.
//
#define SHELL_APP_TITLE       L"UEFI Shell"
#define SIMPLE_INIT_APP_TITLE L"SimpleInit"
STATIC EFI_GUID mSimpleInitFileGuid =
  { 0x6d77b2bb, 0x69eb, 0x42ab, { 0xbe, 0xcf, 0x4f, 0x40, 0xc8, 0x95, 0x68, 0xc3 } };

//
// Implemented in UefiBootManagerLib's BmConsole.c but not exported through
// UefiBootManagerLib.h.  HtcLeoPkg declares it the same way.
//
VOID
EFIAPI
EfiBootManagerConnectAllConsoles (
  VOID
  );

/**
  Locate all handles carrying ProtocolGuid, pass each to Process.
**/
STATIC
VOID
FilterAndProcess (
  IN EFI_GUID  *ProtocolGuid,
  IN VOID      (*Process)(EFI_HANDLE Handle)
  )
{
  EFI_STATUS   Status;
  EFI_HANDLE   *Handles;
  UINTN        NoHandles;
  UINTN        Idx;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol, ProtocolGuid, NULL, &NoHandles, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }

  for (Idx = 0; Idx < NoHandles; Idx++) {
    Process (Handles[Idx]);
  }

  gBS->FreePool (Handles);
}

STATIC
VOID
EFIAPI
AddOutput (
  IN EFI_HANDLE  Handle
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;

  DevicePath = DevicePathFromHandle (Handle);
  if (DevicePath == NULL) {
    return;
  }

  EfiBootManagerUpdateConsoleVariable (ConOut, DevicePath, NULL);
  EfiBootManagerUpdateConsoleVariable (ErrOut, DevicePath, NULL);
}

STATIC
VOID
EFIAPI
AddInput (
  IN EFI_HANDLE  Handle
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;

  DevicePath = DevicePathFromHandle (Handle);
  if (DevicePath == NULL) {
    return;
  }

  EfiBootManagerUpdateConsoleVariable (ConIn, DevicePath, NULL);
}

/**
  Add a boot option pointing at a file inside our own firmware volume.

  @return The boot option number, or 0 if the file was not found.
**/
STATIC
UINTN
AddBootOptionForFile (
  IN CONST CHAR16  *Description,
  IN EFI_GUID      *FileGuid
  )
{
  EFI_STATUS                       Status;
  EFI_LOADED_IMAGE_PROTOCOL        *LoadedImage;
  EFI_DEVICE_PATH_PROTOCOL         *DevicePath;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH FileNode;
  EFI_BOOT_MANAGER_LOAD_OPTION     NewOption;
  EFI_BOOT_MANAGER_LOAD_OPTION     *Options;
  UINTN                            OptionCount;
  INT32                            OptionNumber;

  // The FV that contains this driver (BdsDxe) also contains the Shell.
  Status = gBS->HandleProtocol (
                  gImageHandle, &gEfiLoadedImageProtocolGuid,
                  (VOID **)&LoadedImage);
  if (EFI_ERROR (Status)) {
    return 0;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, FileGuid);
  DevicePath = AppendDevicePathNode (
                 DevicePathFromHandle (LoadedImage->DeviceHandle),
                 (EFI_DEVICE_PATH_PROTOCOL *)&FileNode
                 );
  if (DevicePath == NULL) {
    return 0;
  }

  //
  // Register the option once.  Neither OvmfPkg's nor HtcLeoPkg's
  // PlatformBootManagerLib probes the file with LoadImage() first, and doing
  // so here just made the option silently disappear: the FV definitely holds
  // the Shell (its FILE_GUID is in FVMAIN.Fv), so a failing probe means the
  // probe is wrong, not the file.  What HtcLeoPkg does do is look the option
  // up first (PlatformRegisterBootOption) so a reboot does not stack a second
  // "UEFI Shell" entry onto BootOrder; same idea, inlined here.
  //
  Status = EfiBootManagerInitializeLoadOption (
             &NewOption,
             LoadOptionNumberUnassigned,
             LoadOptionTypeBoot,
             LOAD_OPTION_ACTIVE,
             (CHAR16 *)Description,
             DevicePath,
             NULL,
             0
             );
  FreePool (DevicePath);
  if (EFI_ERROR (Status)) {
    return 0;
  }

  Options = EfiBootManagerGetLoadOptions (&OptionCount, LoadOptionTypeBoot);
  OptionNumber = EfiBootManagerFindLoadOption (&NewOption, Options, OptionCount);
  if (OptionNumber >= 0) {
    DEBUG ((DEBUG_INFO, "%a: '%s' already registered as option %d\n",
            __FUNCTION__, Description, (INT32)OptionNumber));
    EfiBootManagerFreeLoadOptions (Options, OptionCount);
    EfiBootManagerFreeLoadOption (&NewOption);
    return (UINTN)OptionNumber;
  }

  Status = EfiBootManagerAddLoadOptionVariable (&NewOption, 0);
  DEBUG ((DEBUG_INFO, "%a: added %s: %r\n", __FUNCTION__, Description, Status));
  OptionNumber = (INT32)NewOption.OptionNumber;

  EfiBootManagerFreeLoadOptions (Options, OptionCount);
  EfiBootManagerFreeLoadOption (&NewOption);
  return EFI_ERROR (Status) ? 0 : (UINTN)OptionNumber;
}

/**
  Callback invoked each second while BDS counts down the boot timeout.
**/
VOID
EFIAPI
PlatformBootManagerWaitCallback (
  IN UINT16  TimeoutRemain
  )
{
  DEBUG ((DEBUG_INFO, "Boot in %u second(s)...\n", TimeoutRemain));
}

/**
  Called when BDS could not find anything to boot.
**/
VOID
EFIAPI
PlatformBootManagerUnableToBoot (
  VOID
  )
{
  DEBUG ((DEBUG_ERROR, "%a: no boot option succeeded\n", __FUNCTION__));
  //
  // Nothing else to do on this platform (no recovery media yet): spin so the
  // message stays on the screen instead of rebooting into a loop.
  //
  for (;;) {
  }
}

/**
  Platform boot manager before the console is initialized.
**/
VOID
EFIAPI
PlatformBootManagerBeforeConsole (
  VOID
  )
{
  //
  // End of the platform's DXE phase.  Until this is signalled the security
  // handler defers every image that does not come from a firmware volume
  // ("3rd party image ... deferred to load before EndOfDxe"), so nothing on a
  // FAT volume, LinuxBoot.efi included, could be started from the Shell.
  //
  EfiEventGroupSignal (&gEfiEndOfDxeEventGroupGuid);


  //
  // Register the consoles here, not in AfterConsole.  BdsEntry() calls
  // EfiBootManagerConnectAllDefaultConsoles() between BeforeConsole and
  // AfterConsole, and that is what reads the ConOut variable and fills in
  // gST->ConOut.  Registering later leaves gST->ConOut NULL, which kills
  // Print() and leaves the Shell with nothing to draw on -- all output seen
  // before this point is DEBUG going straight to the framebuffer through
  // SerialPortLib, which never uses gST->ConOut.
  //
  // The GOP handle is what gets registered because SimpleFbDxe installs its
  // device path alongside the protocol; connecting that path is what makes
  // GraphicsConsoleDxe bind and install SimpleTextOut in the first place.
  //
  FilterAndProcess (&gEfiGraphicsOutputProtocolGuid, AddOutput);
  FilterAndProcess (&gEfiSimpleTextInProtocolGuid, AddInput);

  //
  // The keypad handle (GenericKeypadDeviceDxe's KEYPAD_DEVICE_PROTOCOL
  // instance) carries a device path, so adding it to ConIn makes
  // ConnectAllDefaultConsoles() connect it -- and KeypadDxe's driver
  // binding then produces SimpleTextIn on it.  Same wiring as HtcLeoPkg.
  //
  FilterAndProcess (&gEFIDroidKeypadDeviceProtocolGuid, AddInput);

  // The Shell has to exist before BDS sorts BootOrder.
  AddBootOptionForFile (SHELL_APP_TITLE, &gUefiShellFileGuid);
  AddBootOptionForFile (SIMPLE_INIT_APP_TITLE, &mSimpleInitFileGuid);
}

/**
  Boot the option registered under Description, directly.

  This deliberately does not consult BootOrder.  RefreshAllBootOption()
  discovers every bootable thing on every filesystem, including
  EFI\BOOT\BOOTARM.EFI on any FAT volume (an SD card, a USB stick), and
  those get sorted ahead of the Shell.  Picking the option by description
  and calling EfiBootManagerBoot() on it sidesteps that ordering entirely.

  @return TRUE if the option was found and EfiBootManagerBoot() returned.
**/
STATIC
BOOLEAN
BootOptionByDescription (
  IN CONST CHAR16  *Description
  )
{
  EFI_BOOT_MANAGER_LOAD_OPTION  *Options;
  UINTN                         Count;
  UINTN                         Index;
  BOOLEAN                       Found;

  Options = EfiBootManagerGetLoadOptions (&Count, LoadOptionTypeBoot);
  if (Options == NULL) {
    return FALSE;
  }

  Found = FALSE;
  for (Index = 0; Index < Count; Index++) {
    if (StrCmp (Options[Index].Description, Description) == 0) {
      EfiBootManagerBoot (&Options[Index]);
      //
      // If we get here the image loaded, started and gave control back,
      // which is a different bug from never being found.
      //
      Found = TRUE;
      break;
    }
  }

  EfiBootManagerFreeLoadOptions (Options, Count);
  return Found;
}

/**
  Check whether the Samsung bootloader requested Low-Power Charging Mode
  (plugged into charger while powered off: ATAG cmdline contains lpm_boot=1
  or androidboot.mode=charger).
**/
#define EXYNOS4_PMU_INFORM2        0x10020808u

STATIC
BOOLEAN
IsOfflineChargingBoot (
  VOID
  )
{
  EXYNOS_BOOT_PARAMS  *Bp;
  ATAG_HEADER         *Tag;
  CHAR8               Cmdline[512];
  UINT32              Inform2;

  // Samsung SBL on GT-I9100 sets PMU INFORM2 = 1 for LPM (offline charging).
  Inform2 = MmioRead32 (EXYNOS4_PMU_INFORM2);
  DEBUG ((DEBUG_INFO, "OfflineCharging: PMU_INFORM2=0x%08x\n", Inform2));
  if (Inform2 == 1) {
    return TRUE;
  }

  Bp = BOOT_PARAMS;
  if ((Bp->Magic != BOOT_PARAMS_MAGIC) || (Bp->AtagsSize == 0)) {
    return FALSE;
  }

  for (Tag = (ATAG_HEADER *)Bp->Atags; Tag->Size != 0; Tag = ATAG_NEXT (Tag)) {
    if (Tag->Tag == ATAG_CMDLINE) {
      AsciiStrnCpyS (
        Cmdline,
        sizeof (Cmdline),
        ((ATAG_CMDLINE_DATA *)Tag)->Cmdline,
        MIN ((Tag->Size - 2) * 4, sizeof (Cmdline) - 1)
        );
      DEBUG ((DEBUG_INFO, "OfflineCharging: cmdline='%a'\n", Cmdline));
      if ((AsciiStrStr (Cmdline, "lpcharge=1") != NULL) ||
          (AsciiStrStr (Cmdline, "lpm_boot=1") != NULL) ||
          (AsciiStrStr (Cmdline, "androidboot.mode=charger") != NULL))
      {
        return TRUE;
      }
      break;
    }
  }

  return FALSE;
}

/**
  Draw a centered battery icon and charging status on the framebuffer.
**/
STATIC
VOID
DrawOfflineChargingScreen (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop,
  IN CONST EXYNOS_CHARGER_STATE    *State,
  IN UINTN                         AnimPhase
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  White  = { 0xE0, 0xE0, 0xE0, 0 };
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black  = { 0x00, 0x00, 0x00, 0 };
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Fill;
  UINT32                         W;
  UINT32                         H;
  UINT32                         BatW;
  UINT32                         BatH;
  UINT32                         BatX;
  UINT32                         BatY;
  UINT32                         CapW;
  UINT32                         CapH;
  UINT32                         InnerW;
  UINT32                         InnerH;
  UINT32                         FillH;
  UINT8                          Pct;
  CONST CHAR16                   *SrcStr;
  UINTN                          Columns, Rows;

  if (Gop != NULL) {
    W    = Gop->Mode->Info->HorizontalResolution;
    H    = Gop->Mode->Info->VerticalResolution;
    BatW = W / 3;
    BatH = H / 3;
    BatX = (W - BatW) / 2;
    BatY = (H - BatH) / 2 - (H / 10);
    CapW = BatW / 3;
    CapH = 14;

    // Clear area around battery
    Gop->Blt (Gop, &Black, EfiBltVideoFill, 0, 0,
              BatX - 8, BatY - CapH - 8, BatW + 16, BatH + CapH + 16, 0);

    // Battery cap + outer border
    Gop->Blt (Gop, &White, EfiBltVideoFill, 0, 0,
              BatX + (BatW - CapW) / 2, BatY - CapH, CapW, CapH, 0);
    Gop->Blt (Gop, &White, EfiBltVideoFill, 0, 0,
              BatX, BatY, BatW, BatH, 0);

    // Inner black cavity
    InnerW = BatW - 12;
    InnerH = BatH - 12;
    Gop->Blt (Gop, &Black, EfiBltVideoFill, 0, 0,
              BatX + 6, BatY + 6, InnerW, InnerH, 0);

    Pct = (State->Percent <= 100) ? State->Percent : 0;
    if (State->Charging && (Pct < 100)) {
      UINT8  Step = (UINT8)((AnimPhase % 4) * 3);
      Pct = (Pct + Step <= 100) ? (Pct + Step) : 100;
    }

    if (Pct <= 15) {
      Fill.Red = 0xE0; Fill.Green = 0x28; Fill.Blue = 0x28; Fill.Reserved = 0;
    } else if (Pct <= 40) {
      Fill.Red = 0xE8; Fill.Green = 0xB8; Fill.Blue = 0x20; Fill.Reserved = 0;
    } else {
      Fill.Red = 0x20; Fill.Green = 0xD0; Fill.Blue = 0x40; Fill.Reserved = 0;
    }

    FillH = ((InnerH - 8) * Pct) / 100;
    if (FillH > 0) {
      Gop->Blt (Gop, &Fill, EfiBltVideoFill, 0, 0,
                BatX + 10, BatY + 6 + (InnerH - 4 - FillH),
                InnerW - 8, FillH, 0);
    }
  }

  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out = gST->ConOut;
  if (Out != NULL && !EFI_ERROR (Out->QueryMode (Out, Out->Mode->Mode, &Columns, &Rows)) &&
      Columns >= 20 && Rows >= 5) {
#ifdef BOARD_I9100
    SrcStr = (State->UsbType == 1) ? L"USB 450 mA" :
             (State->UsbType >= 2 && State->UsbType <= 5) ?
               ((State->Percent >= 90 || State->ThermistorAdc <= 460) ? L" AC 650 mA" : L" AC 950 mA") :
               L"          ";
#else
    // Both N7000 subchargers use the 500 mA fast-charge profile.
    SrcStr = (State->UsbType == 1) ? L"USB 500 mA" :
             (State->UsbType >= 2 && State->UsbType <= 5) ? L" AC 500 mA" : L"          ";
#endif
    Out->SetAttribute (Out, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    Out->SetCursorPosition (Out, (Columns - 13) / 2, Rows - 4);
    if (State->Millivolts != 0) {
      Print (L"%3u%%  %4u mV", State->Percent, State->Millivolts);
    } else {
      Print (L" --%%  ---- mV");
    }
    Out->SetCursorPosition (Out, (Columns - 10) / 2, Rows - 2);
    Print (L"%s", SrcStr);
  }
}

/**
  Offline charging loop: stays in UEFI charging the battery instead of
  booting the OS.  Blanks the AMOLED panel after 15 s idle to save power,
  powers off if the cable is unplugged for 3 s, or boots if Power/Home is
  pressed.
**/
#define EXYNOS4_CLK_DIV_CPU0       0x10044500u
#define EXYNOS4_CLK_DIV_STAT_CPU0  0x10044600u

STATIC
VOID
SetCpuCoreDivider (
  IN UINT32  DivCpu0Value
  )
{
  UINTN  Timeout;

  MmioWrite32 (EXYNOS4_CLK_DIV_CPU0, DivCpu0Value);
  for (Timeout = 0; Timeout < 100000; Timeout++) {
    if ((MmioRead32 (EXYNOS4_CLK_DIV_STAT_CPU0) & 0x7u) == 0) {
      break;
    }
  }
}

/**
  Pre-boot battery protection helpers (GT-I9100 / ChargerDxe).
**/
STATIC
BOOLEAN
BatteryStateNeedsProtectionGate (
  IN CONST EXYNOS_CHARGER_STATE  *State
  )
{
  if (!State->BatteryPresent || !State->VoltageValid) {
    return FALSE;
  }
  if (State->Critical || State->Emergency) {
    return TRUE;
  }
  if (State->Millivolts < EXYNOS_CHARGER_GATE_HOLD_MV) {
    return TRUE;
  }
  if (State->SocValid && (State->Percent <= 5) &&
      (State->Millivolts < EXYNOS_CHARGER_GATE_RELEASE_MV)) {
    return TRUE;
  }
  return FALSE;
}

STATIC
BOOLEAN
BatteryStateRecovered (
  IN CONST EXYNOS_CHARGER_STATE  *State
  )
{
  if (!State->BatteryPresent || !State->VoltageValid) {
    return TRUE;
  }
  if (State->Critical || State->Emergency) {
    return FALSE;
  }
  if (State->Millivolts < EXYNOS_CHARGER_GATE_RELEASE_MV) {
    return FALSE;
  }
  if (State->SocValid && (State->Percent < EXYNOS_CHARGER_GATE_RELEASE_PCT)) {
    return FALSE;
  }
  return TRUE;
}

STATIC
VOID
DrawBatteryProtectionScreen (
  IN CONST EXYNOS_CHARGER_STATE  *State,
  IN UINTN                       AnimPhase
  )
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop = NULL;
  EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *Out;
  UINTN                         Columns;
  UINTN                         Rows;

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status)) {
    Gop = NULL;
  }
  DrawOfflineChargingScreen (Gop, State, AnimPhase);

  Out = gST->ConOut;
  if (Out == NULL) {
    return;
  }
  if (EFI_ERROR (Out->QueryMode (Out, Out->Mode->Mode, &Columns, &Rows)) ||
      Columns < 32 || Rows < 8) {
    return;
  }
  Out->SetAttribute (Out, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
  Out->SetCursorPosition (Out, (Columns - 30) / 2, Rows - 7);
  Print (L"Battery too low - OS boot locked");
  Out->SetCursorPosition (Out, (Columns - 30) / 2, Rows - 6);
  if ((State->UsbType >= 1) && (State->UsbType <= 5)) {
    Print (L"Charging... wait for recovery ");
  } else {
    Print (L"Connect charger / powering off ");
  }
}

/**
  Block OS startup until a critically low battery has recovered above the
  hysteresis release threshold.  If the charger is not connected (or the
  battery is in the emergency range and still not charging), power off using
  the PMIC PS_HOLD path instead of letting the OS boot and deep-discharge the
  cell.  Boards without ChargerDxe (QEMU) silently skip this gate.
**/
STATIC
VOID
RunBatteryProtectionGate (
  VOID
  )
{
  EFI_STATUS                    Status;
  EXYNOS_CHARGER_PROTOCOL       *Charger;
  EXYNOS_CHARGER_STATE          State;
  EFI_EVENT                     TickEvent = NULL;
  UINTN                         EventIdx;
  UINTN                         AnimPhase = 0;
  UINTN                         RecoveredTicks = 0;
  UINTN                         UnpluggedTicks = 0;
  UINTN                         InvalidTicks = 0;
  UINTN                         Wait;
  UINT32                        SavedDivCpu0;
  BOOLEAN                       WasUnplugged = FALSE;

  Status = gBS->LocateProtocol (&gExynosChargerProtocolGuid, NULL, (VOID **)&Charger);
  if (EFI_ERROR (Status)) {
    return;
  }
  //
  // ChargerDxe polls on a 1 s timer.  Make sure its first sample has
  // landed before deciding whether the battery is safe to boot; otherwise
  // BDS could race ahead of the first poll and skip the gate.
  //
  ZeroMem (&State, sizeof (State));
  for (Wait = 0; Wait < 20; Wait++) {
    Status = Charger->GetState (Charger, &State);
    if (EFI_ERROR (Status) || State.Polled || (State.ChipAddress == 0)) {
      break;
    }
    gBS->Stall (100000);  // 100 ms
  }
  if (EFI_ERROR (Status) || !BatteryStateNeedsProtectionGate (&State)) {
    return;
  }

  DEBUG ((DEBUG_ERROR,
          "BatteryGate: LOW battery at boot (%u mV %u%% crit=%u emerg=%u) - holding OS boot\n",
          State.Millivolts, State.Percent, State.Critical, State.Emergency));

  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  gBS->CreateEvent (EVT_TIMER, 0, NULL, NULL, &TickEvent);

  SavedDivCpu0 = MmioRead32 (EXYNOS4_CLK_DIV_CPU0);
  SetCpuCoreDivider ((SavedDivCpu0 & ~0x7u) | 5u);

  for (;;) {
    ZeroMem (&State, sizeof (State));
    if (EFI_ERROR (Charger->GetState (Charger, &State))) {
      break;
    }

    if (State.BatteryPresent && State.VoltageValid) {
      InvalidTicks = 0;
    } else {
      InvalidTicks++;
      if (InvalidTicks >= 20) {
        // Gauge/battery not readable for 10 s: do not brick the device in a
        // permanent pre-boot loop; let the OS driver try to recover it.
        DEBUG ((DEBUG_ERROR, "BatteryGate: invalid battery state, allowing boot\n"));
        break;
      }
    }

    if (State.BatteryPresent && State.VoltageValid && BatteryStateRecovered (&State)) {
      RecoveredTicks++;
      if (RecoveredTicks >= 3) {
        DEBUG ((DEBUG_ERROR,
                "BatteryGate: recovered (%u mV %u%%), allowing OS boot\n",
                State.Millivolts, State.Percent));
        break;
      }
    } else {
      RecoveredTicks = 0;
    }

    if ((State.UsbType >= 1) && (State.UsbType <= 5)) {
      UnpluggedTicks = 0;
      WasUnplugged = FALSE;
    } else {
      UnpluggedTicks++;
      if (!WasUnplugged) {
        WasUnplugged = TRUE;
        DEBUG ((DEBUG_ERROR, "BatteryGate: charger removed while battery low\n"));
      }
    }

    //
    // Native UEFI action: hold and charge when a charger is present; power
    // off instead of booting when there is no charger and the battery is
    // critically/emergency low, or if an emergency battery still cannot
    // charge after 15 s even with a cable attached (bad source/thermal).
    //
    if (((UnpluggedTicks >= 2) &&
         (State.Emergency ||
          (State.SocValid && (State.Percent <= 2)) ||
          (State.VoltageValid && (State.Millivolts <= 3300)))) ||
        ((UnpluggedTicks >= 10) && !State.Charging) ||
        (State.Emergency && !State.Charging && (State.EmergencySeconds >= 15))) {
      DEBUG ((DEBUG_ERROR,
              "BatteryGate: critically low and not charging (%u mV %u%% emerg=%u) - powering off\n",
              State.Millivolts, State.Percent, State.Emergency));
      DrawBatteryProtectionScreen (&State, AnimPhase);
      gBS->Stall (500000);
      if (TickEvent != NULL) {
        gBS->CloseEvent (TickEvent);
      }
      gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
    }

    DrawBatteryProtectionScreen (&State, AnimPhase++);
    if (TickEvent != NULL) {
      gBS->SetTimer (TickEvent, TimerRelative, 5000000);  // 500 ms
      gBS->WaitForEvent (1, &TickEvent, &EventIdx);
    } else {
      gBS->Stall (500000);
    }
  }

  if (TickEvent != NULL) {
    gBS->CloseEvent (TickEvent);
  }
  SetCpuCoreDivider (SavedDivCpu0);
}

STATIC
VOID
RunOfflineCharging (
  VOID
  )
{
  EFI_STATUS                    Status;
  EXYNOS_CHARGER_PROTOCOL       *Charger;
  EXYNOS_BACKLIGHT_PROTOCOL     *Backlight = NULL;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop = NULL;
  EXYNOS_CHARGER_STATE          State;
  EFI_INPUT_KEY                 Key;
  EFI_EVENT                     TickEvent      = NULL;
  UINTN                         EventIdx;
  UINTN                         IdleTicks      = 0;
  UINTN                         UnpluggedTicks = 0;
  UINTN                         AnimPhase      = 0;
  BOOLEAN                       ScreenOn       = TRUE;
  UINT32                        SavedDivCpu0;

  Status = gBS->LocateProtocol (&gExynosChargerProtocolGuid, NULL, (VOID **)&Charger);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "OfflineCharging: ChargerProtocol unavailable (%r), booting normally\n", Status));
    return;
  }

  gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (!EFI_ERROR (gBS->LocateProtocol (&gExynosBacklightProtocolGuid, NULL, (VOID **)&Backlight)) &&
      (Backlight != NULL))
  {
    // Hardware minimum AMOLED brightness (30 cd/m^2) during offline charging
    Backlight->SetBrightness (Backlight, 0);
  }
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  gBS->CreateEvent (EVT_TIMER, 0, NULL, NULL, &TickEvent);

  // Drop Cortex-A9 frequency via CLK_DIV_CPU0 CORE_RATIO=/6 (~200 MHz) to stay cool
  SavedDivCpu0 = MmioRead32 (EXYNOS4_CLK_DIV_CPU0);
  SetCpuCoreDivider ((SavedDivCpu0 & ~0x7u) | 5u);

  PaintScreen (0);
  if (gST->ConOut != NULL) {
    gST->ConOut->EnableCursor (gST->ConOut, FALSE);
  }

  DEBUG ((DEBUG_INFO, "OfflineCharging: entering LPM charging loop\n"));

  for (;;) {
    ZeroMem (&State, sizeof (State));
    Charger->GetState (Charger, &State);

    // Check for key press (Power = SCAN_ESC, Home = CHAR_CARRIAGE_RETURN, Vol = Up/Down)
    if ((gST->ConIn != NULL) &&
        (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key) == EFI_SUCCESS))
    {
      if (!ScreenOn) {
        // Wake screen on first press
        ScreenOn  = TRUE;
        IdleTicks = 0;
        PaintScreen (0);
      } else if ((Key.ScanCode == SCAN_ESC) || (Key.UnicodeChar == CHAR_CARRIAGE_RETURN)) {
        if ((State.ChipAddress != 0) && !State.Polled) {
          DEBUG ((DEBUG_INFO, "OfflineCharging: boot blocked, charger poll pending\n"));
          IdleTicks = 0;
        } else if (!BatteryStateRecovered (&State)) {
          DEBUG ((DEBUG_INFO,
                  "OfflineCharging: boot blocked, battery too low (%u mV %u%% crit=%u emerg=%u)\n",
                  State.Millivolts, State.Percent, State.Critical, State.Emergency));
          IdleTicks = 0;
        } else {
          DEBUG ((DEBUG_INFO, "OfflineCharging: boot requested by user\n"));
          PaintScreen (0);
          if (gST->ConOut != NULL) {
            gST->ConOut->ClearScreen (gST->ConOut);
          }
          if (TickEvent != NULL) {
            gBS->CloseEvent (TickEvent);
          }
          MmioWrite32 (EXYNOS4_PMU_INFORM2, 0);
          SetCpuCoreDivider (SavedDivCpu0);
          if (Backlight != NULL) {
            Backlight->SetBrightness (Backlight, 70);
          }
          return;
        }
      } else {
        IdleTicks = 0;
      }
    }

    // Power off if cable has been unplugged for 3 seconds (6 * 500 ms)
    if (State.UsbType == 0) {
      UnpluggedTicks++;
      if (UnpluggedTicks >= 6) {
        DEBUG ((DEBUG_INFO, "OfflineCharging: charger unplugged, shutting down\n"));
        PaintScreen (0);
        gBS->Stall (200000);
        gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
      }
    } else {
      UnpluggedTicks = 0;
    }

    if (ScreenOn) {
      DrawOfflineChargingScreen (Gop, &State, AnimPhase++);
      IdleTicks++;
      if (IdleTicks >= 30) {
        // 15 s idle: turn AMOLED pixels completely black to minimize power draw
        ScreenOn = FALSE;
        PaintScreen (0);
      }
    }

    // Sleep CPU with WFI via timer event instead of busy-waiting in Stall()
    if (TickEvent != NULL) {
      gBS->SetTimer (TickEvent, TimerRelative, 5000000);  // 500 ms
      gBS->WaitForEvent (1, &TickEvent, &EventIdx);
    } else {
      gBS->Stall (500000);
    }
  }
}

/**
  Platform boot manager after the console is initialized.
**/
VOID
EFIAPI
PlatformBootManagerAfterConsole (
  VOID
  )
{
  EFI_STATUS  Status;

  //
  // Show UEFI boot logo as early as possible (before ConnectAll scans disks),
  // unless this is an offline charging boot.
  //
  EfiBootManagerConnectAllConsoles ();
  if (!IsOfflineChargingBoot ()) {
    Status = BootLogoEnableLogo ();
  }

  //
  // Bind every driver to every handle.
  //
  EfiBootManagerConnectAll ();
  EfiBootManagerConnectAllConsoles ();

  //
  // BmUpdateSystemTableConsole() only accepts a console whose device path
  // LocateDevicePath() can resolve.  If that fails, gST->ConOut stays NULL and
  // the Shell dies on its first Print().  Grab any SimpleTextOut directly so
  // the Shell always has something to draw on.
  //
  if (gST->ConOut == NULL) {
    EFI_STATUS                      S;
    EFI_HANDLE                      *Handles;
    UINTN                           NoHandles;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *TextOut;

    S = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextOutProtocolGuid,
                                 NULL, &NoHandles, &Handles);
    if (!EFI_ERROR (S) && (NoHandles > 0)) {
      S = gBS->HandleProtocol (Handles[0], &gEfiSimpleTextOutProtocolGuid,
                               (VOID **)&TextOut);
      if (!EFI_ERROR (S)) {
        gST->ConsoleOutHandle = Handles[0];
        gST->ConOut            = TextOut;
      }
      gBS->FreePool (Handles);
    }
  }

  //
  // Offline charging (LPM): if the Samsung bootloader signalled lpm_boot=1,
  // stay in UEFI charging the battery instead of booting the OS.
  //
  if (IsOfflineChargingBoot ()) {
    RunOfflineCharging ();
  }

  //
  // Pre-boot battery protection: hold OS boot until a low/critical battery
  // recovers with a charger, or power off when critically low without one.
  // No-op on boards without ChargerDxe (QEMU) or with a healthy battery.
  //
  RunBatteryProtectionGate ();

  //
  // Show the splash.  Must come after ConnectAll(): BootLogoEnableLogo()
  // looks the GOP up on gST->ConsoleOutHandle, and that handle only carries
  // GOP once ConSplitter has adopted our framebuffer's GOP.
  //
  Status = BootLogoEnableLogo ();


  // Re-enumerate boot options from all file systems / firmware volumes.
  EfiBootManagerRefreshAllBootOption ();

  //
  // Keep the Shell available for headless boots and recovery.
  // Re-enter SimpleInit when a launched EFI utility (e.g. UMS or Shell) returns cleanly.
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Graphics;
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Graphics))) {
    while (BootOptionByDescription (SIMPLE_INIT_APP_TITLE)) {
      EfiBootManagerConnectAll ();
    }
  }
  BootOptionByDescription (SHELL_APP_TITLE);

  //
  // The platform watchdog would fire after ~30 s of BDS running with no
  // boot attempt; disable it explicitly so a slow DEBUG build cannot reset
  // the phone mid-boot.
  //
  Status = gBS->SetWatchdogTimer (0, 0, 0, NULL);
  DEBUG ((DEBUG_INFO, "%a: watchdog disarm: %r\n", __FUNCTION__, Status));
}
