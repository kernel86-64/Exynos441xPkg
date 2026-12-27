/** @file
  Park the secondary Cortex-A9 and publish the MADT for ACPI parking.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <IndustryStandard/Acpi.h>
#include <Library/AcpiLib.h>
#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include <Protocol/AcpiTable.h>

#include "../../AcpiTables/Platform.h"

#define MAX_CORES                 2
#define EXYNOS4210_REV_1_1        0x11

#define EXYNOS_CHIPID_BASE        0x10000000
#define EXYNOS_SYSRAM_BASE        0x02020000
#define EXYNOS_SYSRAM_BOOT_VECTOR (EXYNOS_SYSRAM_BASE + 0x1C)
#define PMU_INFORM5               0x0814
#define PMU_CORE_CONFIGURATION    0x2000
#define PMU_CORE_STRIDE           0x80
#define PMU_CORE_STATUS           0x04
#define CORE_LOCAL_PWR_EN         0x3
#define EXYNOS_SCU_BASE           0x10500000
#define EXYNOS_SCU_CONTROL        0x0000
#define EXYNOS_SCU_ENABLE         0x1
#define EXYNOS_GICC_STRIDE        0x8000

#define MB_SIZE                   0x1000
#define MB_PROCESSOR_ID           0x000
#define MB_JUMP_ADDRESS           0x008
#define FW_STATE                  0x800
#define FW_GIC_ID                 0x804
#define FW_ACTLR                  0x808
#define FW_CPSR                   0x80C
#define FW_MPIDR                  0x810
#define FW_SCTLR                  0x814
#define FW_STATE_PARKED           1

extern UINT8 MpParkStart[];
extern UINT8 MpParkLiterals[];
extern UINT8 MpParkEnd[];

#pragma pack (1)
typedef struct {
  EFI_ACPI_6_0_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER  Header;
  EFI_ACPI_6_0_GIC_STRUCTURE                           Gicc[MAX_CORES];
  EFI_ACPI_6_0_GIC_DISTRIBUTOR_STRUCTURE               Gicd;
} EXYNOS_MADT;
#pragma pack ()

STATIC
UINT32
MbRead (
  IN UINTN  Mailbox,
  IN UINTN  Offset
  )
{
  InvalidateDataCacheRange ((VOID *)(Mailbox + Offset), sizeof (UINT32));
  return MmioRead32 (Mailbox + Offset);
}

STATIC
UINT32
ReadRevision (
  VOID
  )
{
  UINT32  Product;

  Product = MmioRead32 (EXYNOS_CHIPID_BASE);
  return ((Product >> 4) & 0xF) << 4 | (Product & 0xF);
}

STATIC
UINTN
BootVector (
  VOID
  )
{
  if (ReadRevision () == EXYNOS4210_REV_1_1) {
    return FixedPcdGet32 (PcdPmuBaseAddress) + PMU_INFORM5;
  }
  return EXYNOS_SYSRAM_BOOT_VECTOR;
}

STATIC
VOID
EnableScu (
  VOID
  )
{
  UINT32  Control;

  Control = MmioRead32 (EXYNOS_SCU_BASE + EXYNOS_SCU_CONTROL);
  if ((Control & EXYNOS_SCU_ENABLE) == 0) {
    MmioWrite32 (EXYNOS_SCU_BASE + EXYNOS_SCU_CONTROL, Control | EXYNOS_SCU_ENABLE);
    ArmDataSynchronizationBarrier ();
  }
}

STATIC
BOOLEAN
StartCore (
  IN UINTN  Core,
  IN UINTN  Code,
  IN UINTN  BootAddress,
  IN UINTN  Mailbox
  )
{
  UINTN   Retry;
  UINT32  Status;
  UINTN   Config = FixedPcdGet32 (PcdPmuBaseAddress) +
                   PMU_CORE_CONFIGURATION + Core * PMU_CORE_STRIDE;
  UINTN   State = Config + PMU_CORE_STATUS;

  Status = MmioRead32 (State);
  if ((Status & CORE_LOCAL_PWR_EN) != CORE_LOCAL_PWR_EN) {
    MmioWrite32 (Config, CORE_LOCAL_PWR_EN);
    for (Retry = 0; (MmioRead32 (State) & CORE_LOCAL_PWR_EN) != CORE_LOCAL_PWR_EN; Retry++) {
      if (Retry > 100) {
        DEBUG ((DEBUG_ERROR, "MpPark: core %u power-up timed out: status 0x%x\n", Core, MmioRead32 (State)));
        return FALSE;
      }
      gBS->Stall (100);
    }
  }

  MmioWrite32 (BootAddress, (UINT32)Code);
  ArmDataSynchronizationBarrier ();
  MmioWrite32 (EXYNOS_GICD_BASE + 0xF00, 1 | (1U << (16 + Core)));
  ArmDataSynchronizationBarrier ();
  __asm__ volatile ("sev" ::: "memory");

  for (Retry = 0; Retry < 1000; Retry++) {
    ArmDataSynchronizationBarrier ();
    __asm__ volatile ("sev" ::: "memory");
    if (MbRead (Mailbox, FW_STATE) == FW_STATE_PARKED) {
      DEBUG ((DEBUG_INFO,
              "MpPark: core %u parked: MPIDR 0x%08x GIC id %u CPSR 0x%x SCTLR 0x%08x ACTLR 0x%08x\n",
              Core,
              MbRead (Mailbox, FW_MPIDR),
              MbRead (Mailbox, FW_GIC_ID),
              MbRead (Mailbox, FW_CPSR),
              MbRead (Mailbox, FW_SCTLR),
              MbRead (Mailbox, FW_ACTLR)));
      return TRUE;
    }
    gBS->Stall (100);
  }

  DEBUG ((DEBUG_ERROR, "MpPark: core %u did not enter the parking loop: status 0x%x\n",
          Core, MmioRead32 (State)));
  return FALSE;
}

STATIC
VOID
SetGicc (
  OUT EFI_ACPI_6_0_GIC_STRUCTURE  *Gicc,
  IN  UINT32                      GicId,
  IN  UINT64                      BootMpidr,
  IN  UINTN                       Core,
  IN  UINTN                       MailboxBase
  )
{
  EFI_ACPI_6_0_GIC_STRUCTURE  Init = EFI_ACPI_6_0_GICC_STRUCTURE_INIT (
                                       GicId,
                                       GicId,
                                       (BootMpidr & 0xFFFFFF00ULL) | Core,
                                       EFI_ACPI_6_0_GIC_ENABLED,
                                       0,
                                       EXYNOS_GICC_BASE + Core * EXYNOS_GICC_STRIDE,
                                       0, 0, 0, 0,
                                       0
                                       );

  CopyMem (Gicc, &Init, sizeof (Init));
  if (MailboxBase != 0) {
    Gicc->ParkingProtocolVersion = 1;
    Gicc->ParkedAddress          = MailboxBase + Core * MB_SIZE;
  }
}

STATIC
EFI_STATUS
InstallMadt (
  IN UINT64   Mpidr,
  IN UINT32   BootGicId,
  IN UINTN    MailboxBase,
  IN BOOLEAN  *Parked
  )
{
  EFI_ACPI_TABLE_PROTOCOL  *AcpiTable;
  EXYNOS_MADT              Madt;
  UINTN                    Core;
  UINTN                    Count;
  UINTN                    TableKey;
  EFI_STATUS               Status;

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&AcpiTable);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ZeroMem (&Madt, sizeof (Madt));
  Madt.Header.Header.Signature       = EFI_ACPI_6_0_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE;
  Madt.Header.Header.Revision        = EFI_ACPI_6_0_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION;
  CopyMem (Madt.Header.Header.OemId, (UINT8[6])EFI_ACPI_OEM_ID, sizeof (Madt.Header.Header.OemId));
  Madt.Header.Header.OemTableId      = EFI_ACPI_OEM_TABLE_ID;
  Madt.Header.Header.OemRevision     = EFI_ACPI_OEM_REVISION;
  Madt.Header.Header.CreatorId       = EFI_ACPI_CREATOR_ID;
  Madt.Header.Header.CreatorRevision = EFI_ACPI_CREATOR_REVISION;
  Madt.Header.LocalApicAddress       = EXYNOS_GICC_BASE + (UINT32)(Mpidr & 0xFF) * EXYNOS_GICC_STRIDE;

  Count = 0;
  SetGicc (&Madt.Gicc[Count++], BootGicId, Mpidr, Mpidr & 0xFF, 0);
  for (Core = 0; Core < MAX_CORES; Core++) {
    if (Parked[Core]) {
      SetGicc (&Madt.Gicc[Count++], (UINT32)Core, Mpidr, Core, MailboxBase);
    }
  }

  {
    EFI_ACPI_6_0_GIC_DISTRIBUTOR_STRUCTURE  Gicd =
      EFI_ACPI_6_0_GIC_DISTRIBUTOR_INIT (0, EXYNOS_GICD_BASE, 0, EFI_ACPI_6_0_GIC_V2);
    CopyMem (&Madt.Gicc[Count], &Gicd, sizeof (Gicd));
  }
  Madt.Header.Header.Length = (UINT32)(sizeof (Madt.Header) +
                                       Count * sizeof (EFI_ACPI_6_0_GIC_STRUCTURE) +
                                       sizeof (EFI_ACPI_6_0_GIC_DISTRIBUTOR_STRUCTURE));

  DEBUG ((DEBUG_INFO, "MpPark: MADT with %u CPU(s)\n", Count));
  return AcpiTable->InstallAcpiTable (AcpiTable, &Madt, Madt.Header.Header.Length, &TableKey);
}

EFI_STATUS
EFIAPI
MpParkDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_PHYSICAL_ADDRESS  Pages;
  UINTN                 MailboxBase;
  UINTN                 Code;
  UINT64                Mpidr;
  UINTN                 BootCore;
  UINTN                 Address;
  UINT32                BootGicId;
  UINT32                *Literals;
  BOOLEAN               Parked[MAX_CORES];
  UINTN                 Core;
  EFI_STATUS            Status;

  ZeroMem (Parked, sizeof (Parked));

  Mpidr     = ArmReadMpidr ();
  BootCore  = (UINTN)(Mpidr & 0xFF);
  BootGicId = (UINT32)BootCore;
  Address = BootVector ();
  DEBUG ((DEBUG_INFO,
          "MpPark: boot CPU MPIDR 0x%08x, GIC id %u, revision 0x%x, boot vector 0x%x\n",
          (UINT32)Mpidr, BootGicId, ReadRevision (), Address));

  EnableScu ();

  Pages  = MAX_UINT32;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiReservedMemoryType,
                               1 + MAX_CORES, &Pages);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MpPark: no memory for the mailboxes: %r\n", Status));
    return InstallMadt (Mpidr, BootGicId, 0, Parked);
  }

  Code        = (UINTN)Pages;
  MailboxBase = Code + MB_SIZE;
  ZeroMem ((VOID *)Code, MB_SIZE * (1 + MAX_CORES));
  CopyMem ((VOID *)Code, MpParkStart, (UINTN)(MpParkEnd - MpParkStart));
  Literals    = (UINT32 *)(Code + (UINTN)(MpParkLiterals - MpParkStart));
  Literals[0] = (UINT32)MailboxBase;
  Literals[1] = EXYNOS_GICC_BASE;
  Literals[2] = EXYNOS_GICD_BASE;
  Literals[3] = EXYNOS_GICC_STRIDE;

  WriteBackInvalidateDataCacheRange ((VOID *)Code, MB_SIZE * (1 + MAX_CORES));
  InvalidateInstructionCacheRange ((VOID *)Code, MB_SIZE);

  for (Core = 0; Core < MAX_CORES; Core++) {
    if (Core == BootCore) {
      continue;
    }
    Parked[Core] = StartCore (Core, Code, Address, MailboxBase + Core * MB_SIZE);
  }

  return InstallMadt (Mpidr, BootGicId, MailboxBase, Parked);
}
