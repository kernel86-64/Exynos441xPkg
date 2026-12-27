/*
 * PROJECT:     LiberNT N7000 firmware tools
 * LICENSE:     BSD-2-Clause-Patent
 * PURPOSE:     Read Cortex-A9 identification and diagnostic controls
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */
#include <Uefi.h>
#include <Library/UefiLib.h>

EFI_STATUS EFIAPI
UefiMain(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  UINT32 Midr, Actlr, Diagnostic;
  UINT32 DebugId, DebugRom, DebugSelf, DebugStatus;

  __asm__ __volatile__("mrc p15, 0, %0, c0, c0, 0" : "=r"(Midr));
  __asm__ __volatile__("mrc p15, 0, %0, c1, c0, 1" : "=r"(Actlr));
  Print(L"CPUINFO: MIDR=%08x ACTLR=%08x; reading diagnostic control\n", Midr, Actlr);
  __asm__ __volatile__("mrc p15, 0, %0, c15, c0, 1" : "=r"(Diagnostic));
  Print(L"CPUINFO: diagnostic control=%08x\n", Diagnostic);
  __asm__ __volatile__("mrc p14, 0, %0, c0, c0, 0" : "=r"(DebugId));
  __asm__ __volatile__("mrc p14, 0, %0, c1, c0, 0" : "=r"(DebugRom));
  __asm__ __volatile__("mrc p14, 0, %0, c2, c0, 0" : "=r"(DebugSelf));
  __asm__ __volatile__("mrc p14, 0, %0, c0, c1, 0" : "=r"(DebugStatus));
  Print(L"CPUINFO: debug ID=%08x ROM=%08x SELF=%08x STATUS=%08x\n",
        DebugId, DebugRom, DebugSelf, DebugStatus);
  return EFI_SUCCESS;
}
