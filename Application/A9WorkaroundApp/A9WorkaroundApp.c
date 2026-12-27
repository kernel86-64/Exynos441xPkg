/*
 * PROJECT:     LiberNT N7000 firmware tools
 * LICENSE:     BSD-2-Clause-Patent
 * PURPOSE:     Validate Cortex-A9 r2p1 documented errata controls
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */
#include <Uefi.h>
#include <Library/UefiLib.h>

EFI_STATUS EFIAPI
UefiMain(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  UINT32 Midr, Original, Desired, Actual;

  __asm__ __volatile__("mrc p15, 0, %0, c0, c0, 0" : "=r"(Midr));
  if (Midr != 0x412fc091) return EFI_UNSUPPORTED;
  __asm__ __volatile__("mrc p15, 0, %0, c15, c0, 1" : "=r"(Original));
  Desired = Original | (1U << 4) | (1U << 11);
  Print(L"A9ERRATA: diagnostic %08x -> %08x\n", Original, Desired);
  __asm__ __volatile__("mcr p15, 0, %0, c15, c0, 1\n\tisb" :: "r"(Desired) : "memory");
  __asm__ __volatile__("mrc p15, 0, %0, c15, c0, 1" : "=r"(Actual));
  Print(L"A9ERRATA: readback=%08x\n", Actual);
  return Actual == Desired ? EFI_SUCCESS : EFI_ACCESS_DENIED;
}
