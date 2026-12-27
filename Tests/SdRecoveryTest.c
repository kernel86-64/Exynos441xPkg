/*
 * PROJECT:     LiberNT N7000 firmware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate isolated microSD power reset and failure handling
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */
#include <Uefi.h>
#include <assert.h>
#include <stdio.h>
#include "../Application/SdRecoveryApp/SdRecoveryApp.c"

EFI_BOOT_SERVICES *gBS;
EFI_RUNTIME_SERVICES *gRT;
EFI_GUID gExynosI2cProtocolGuid = EXYNOS_I2C_PROTOCOL_GUID;
EFI_GUID gExynosGpioProtocolGuid = EXYNOS_GPIO_PROTOCOL_GUID;
static UINT8 Rail;
static UINTN Reads, Pins, Writes, Resets, Delay;
static BOOLEAN FailRead, FailWrite, BadReadback;

UINTN EFIAPI Print(CONST CHAR16 *Format, ...) { return 0; }

static EFI_STATUS EFIAPI
Config(EXYNOS_GPIO_PROTOCOL *This, UINTN Pin, UINTN Function, UINTN Pull)
{
  static CONST UINTN Expected[] = {0, 1, 3, 4, 5, 6};
  assert(Pins < 6 && Pin == EXYNOS_GPIO(EXYNOS_GPIO_BANK_GPK2, Expected[Pins]));
  assert(Function == EXYNOS_GPIO_MODE_INPUT && Pull == EXYNOS_GPIO_PULL_NONE);
  assert(Writes == 0);
  Pins++;
  return EFI_SUCCESS;
}

static INTN EFIAPI
Read(EXYNOS_I2C_PROTOCOL *This, UINT32 Bus, UINT16 Chip, UINT8 Reg, UINT8 *Buffer, UINTN Count)
{
  assert(Bus == 5 && Chip == 0x66 && Reg == 0x4b && Count == 1);
  Reads++;
  if (FailRead) return -1;
  *Buffer = BadReadback && Reads == 2 ? 0xff : Rail;
  return 1;
}

static INTN EFIAPI
Write(EXYNOS_I2C_PROTOCOL *This, UINT32 Bus, UINT16 Chip, UINT8 *Buffer, UINTN Count)
{
  assert(Pins == 6 && Bus == 5 && Chip == 0x66 && Count == 2);
  assert(Buffer[0] == 0x4b && Buffer[1] == 0x28);
  Writes++;
  if (FailWrite) return -1;
  Rail = Buffer[1];
  return 2;
}

static EFI_STATUS EFIAPI Stall(UINTN Microseconds)
{
  assert(Rail == 0x28 && Reads == 2 && Writes == 1);
  Delay += Microseconds;
  return EFI_SUCCESS;
}

static VOID EFIAPI Reset(EFI_RESET_TYPE Type, EFI_STATUS Status, UINTN Size, VOID *Data)
{
  assert(Type == EfiResetWarm && Status == EFI_SUCCESS && Size == 0 && Data == NULL);
  assert(Rail == 0x28 && Delay == 100000);
  Resets++;
}

static EFI_STATUS EFIAPI Locate(EFI_GUID *Guid, VOID *Registration, VOID **Interface)
{
  static EXYNOS_I2C_PROTOCOL I2c = {.Read = Read, .Write = Write};
  static EXYNOS_GPIO_PROTOCOL Gpio = {.Config = Config};
  if (Guid == &gExynosI2cProtocolGuid) *Interface = &I2c;
  else { assert(Guid == &gExynosGpioProtocolGuid); *Interface = &Gpio; }
  return EFI_SUCCESS;
}

int main(void)
{
  EFI_BOOT_SERVICES Boot = {.LocateProtocol = Locate, .Stall = Stall};
  EFI_RUNTIME_SERVICES Runtime = {.ResetSystem = Reset};
  gBS = &Boot; gRT = &Runtime;
  for (UINTN Case = 0; Case < 4; Case++) {
    Rail = 0xe8; Reads = Pins = Writes = Resets = Delay = 0;
    FailRead = Case == 1; FailWrite = Case == 2; BadReadback = Case == 3;
    UefiMain(NULL, NULL);
    assert(Resets == (Case == 0 ? 1U : 0U));
    if (Case == 1) assert(Pins == 0 && Writes == 0);
    if (Case == 2) assert(Rail == 0xe8);
  }
  puts("SdRecovery: PASS (rail off, pin isolation, warm reset, I2C failures)");
  return 0;
}
