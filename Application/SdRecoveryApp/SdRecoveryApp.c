/*
 * PROJECT:     LiberNT N7000 firmware tools
 * LICENSE:     BSD-2-Clause-Patent
 * PURPOSE:     Reset microSD power before a warm UEFI restart
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <Uefi.h>
#include <Protocol/ExynosI2c.h>
#include <Protocol/ExynosGpio.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

EFI_STATUS EFIAPI
UefiMain(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EXYNOS_I2C_PROTOCOL *I2c;
  EXYNOS_GPIO_PROTOCOL *Gpio;
  EFI_STATUS Status;
  UINT8 Before, After, Command[2];
  UINTN Pin;

  Status = gBS->LocateProtocol(&gExynosI2cProtocolGuid, NULL, (VOID **)&I2c);
  if (EFI_ERROR(Status)) return Status;
  Status = gBS->LocateProtocol(&gExynosGpioProtocolGuid, NULL, (VOID **)&Gpio);
  if (EFI_ERROR(Status)) return Status;
  if (I2c->Read(I2c, 5, 0x66, 0x4b, &Before, 1) != 1)
    return EFI_DEVICE_ERROR;
  Print(L"microSD LDO17 before: %02x\n", Before);
  for (Pin = 0; Pin <= 6; Pin++) {
    if (Pin == 2) continue;
    Status = Gpio->Config(Gpio, EXYNOS_GPIO(EXYNOS_GPIO_BANK_GPK2, Pin),
                          EXYNOS_GPIO_MODE_INPUT, EXYNOS_GPIO_PULL_NONE);
    if (EFI_ERROR(Status)) return Status;
  }
  Command[0] = 0x4b;
  Command[1] = Before & 0x3f;
  if (I2c->Write(I2c, 5, 0x66, Command, sizeof(Command)) != sizeof(Command))
    return EFI_DEVICE_ERROR;
  if (I2c->Read(I2c, 5, 0x66, 0x4b, &After, 1) != 1 || After != Command[1])
    return EFI_DEVICE_ERROR;
  Print(L"microSD LDO17 off: %02x; restarting UEFI\n", After);
  gBS->Stall(100000);
  gRT->ResetSystem(EfiResetWarm, EFI_SUCCESS, 0, NULL);
  return EFI_DEVICE_ERROR;
}
