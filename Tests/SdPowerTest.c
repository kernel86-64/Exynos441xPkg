/*
 * PROJECT:     LiberNT N7000 firmware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate microSD rail reset before card identification
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */
#include <Uefi.h>
#include <assert.h>
#include <stdio.h>
#ifndef SD_POWER_SOURCE
#define SD_POWER_SOURCE "../Drivers/SdCardDxe/SdCardDxe.c"
#endif
#include SD_POWER_SOURCE

EFI_BOOT_SERVICES *gBS;
EFI_GUID gExynosI2cProtocolGuid = EXYNOS_I2C_PROTOCOL_GUID;
static UINT8 Rail;
static UINTN Pins, Writes, Delays;
static INTN FailWrite;

static EFI_STATUS EFIAPI
Config(EXYNOS_GPIO_PROTOCOL *This, UINTN Pin, UINTN Function, UINTN Pull)
{
  static CONST UINTN Expected[] = {0, 1, 3, 4, 5, 6};
  if (Pin == EXYNOS_GPIO(EXYNOS_GPIO_BANK_GPB, 6) ||
      Pin == EXYNOS_GPIO(EXYNOS_GPIO_BANK_GPB, 7)) {
    assert(Function == 3 && Pull == EXYNOS_GPIO_PULL_UP);
    return EFI_SUCCESS;
  }
  assert(Pins < 6 && Pin == EXYNOS_GPIO(EXYNOS_GPIO_BANK_GPK2, Expected[Pins]));
  assert(Function == EXYNOS_GPIO_MODE_INPUT && Pull == EXYNOS_GPIO_PULL_NONE);
  assert(Writes == 0);
  Pins++;
  return EFI_SUCCESS;
}

static INTN EFIAPI
Read(EXYNOS_I2C_PROTOCOL *This, UINT32 Bus, UINT16 Chip, UINT8 Reg, UINT8 *Buffer, UINTN Count)
{
  assert(Bus == 5 && Chip == 0x66 && Count == 1);
  assert(Reg == 0 || Reg == 0x4b);
  *Buffer = Reg == 0 ? 0x77 : Rail;
  return 1;
}

static INTN EFIAPI
Write(EXYNOS_I2C_PROTOCOL *This, UINT32 Bus, UINT16 Chip, UINT8 *Buffer, UINTN Count)
{
  assert(Pins == 6 && Bus == 5 && Chip == 0x66 && Count == 2);
  assert(Buffer[0] == 0x4b && Buffer[1] == (Writes == 0 ? 0x28 : 0xe8));
  if ((INTN)Writes++ == FailWrite) return -1;
  Rail = Buffer[1];
  return 2;
}

static EFI_STATUS EFIAPI Stall(UINTN Microseconds)
{
  assert(Delays < 2);
  assert(Microseconds == (Delays == 0 ? 100000U : 20000U));
  assert(Rail == (Delays == 0 ? 0x28 : 0xe8));
  Delays++;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI Locate(EFI_GUID *Guid, VOID *Registration, VOID **Interface)
{
  static EXYNOS_I2C_PROTOCOL I2c = {.Read = Read, .Write = Write};
  assert(Guid == &gExynosI2cProtocolGuid);
  *Interface = &I2c;
  return EFI_SUCCESS;
}

int main(void)
{
  EFI_BOOT_SERVICES Boot = {.LocateProtocol = Locate, .Stall = Stall};
  EXYNOS_GPIO_PROTOCOL Gpio = {.Config = Config};
  gBS = &Boot;
  for (INTN Case = -1; Case < 2; Case++) {
    Rail = 0xe8; Pins = Writes = Delays = 0; FailWrite = Case;
    EFI_STATUS Status = SdPowerOn(&Gpio);
    assert(Status == (Case == -1 ? EFI_SUCCESS : EFI_DEVICE_ERROR));
    if (Case == -1) assert(Rail == 0xe8 && Writes == 2 && Delays == 2);
    else assert(Delays == (Case == 0 ? 0U : 1U));
  }
  puts("SdPowerOn: PASS (live card power cycle, pin isolation, I2C failures)");
  return 0;
}
