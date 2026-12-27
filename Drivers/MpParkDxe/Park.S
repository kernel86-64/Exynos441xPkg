//
// Secondary-core entry and ACPI parking-protocol loop (Exynos4210).
//
// SPDX-License-Identifier: BSD-2-Clause-Patent
//

#define MB_PROCESSOR_ID  0x000
#define MB_JUMP_ADDRESS  0x008
#define FW_STATE         0x800
#define FW_GIC_ID        0x804
#define FW_ACTLR         0x808
#define FW_CPSR          0x80C
#define FW_MPIDR         0x810
#define FW_SCTLR         0x814

#define GICC_CTLR        0x000
#define GICC_PMR         0x004
#define GICC_IAR         0x00C
#define GICC_EOIR        0x010
#define GICD_ISENABLER0  0x100
#define GICD_IPRIORITYR0 0x400

  .text
  .arm
  .align 5

  .global MpParkStart
  .global MpParkLiterals
  .global MpParkEnd

MpParkStart:
  cpsid   aif
  mrc     p15, 0, r4, c0, c0, 5
  and     r5, r4, #0xFF
  adr     r6, MpParkLiterals
  ldr     r7, [r6, #0]
  ldr     r8, [r6, #4]
  ldr     r9, [r6, #8]
  ldr     r11, [r6, #12]
  mla     r8, r5, r11, r8
  add     r7, r7, r5, lsl #12

  mrc     p15, 0, r0, c1, c0, 1
  orr     r0, r0, #(1 << 6)
  mcr     p15, 0, r0, c1, c0, 1
  isb

  str     r4, [r7, #FW_MPIDR]
  mrs     r0, cpsr
  str     r0, [r7, #FW_CPSR]
  mrc     p15, 0, r0, c1, c0, 1
  str     r0, [r7, #FW_ACTLR]
  mrc     p15, 0, r0, c1, c0, 0
  str     r0, [r7, #FW_SCTLR]

  mov     r10, r5
  str     r10, [r7, #FW_GIC_ID]

  mov     r0, #0
  str     r0, [r9, #(GICD_IPRIORITYR0 + 0x0)]
  str     r0, [r9, #(GICD_IPRIORITYR0 + 0x4)]
  str     r0, [r9, #(GICD_IPRIORITYR0 + 0x8)]
  str     r0, [r9, #(GICD_IPRIORITYR0 + 0xC)]
  movw    r0, #0xFFFF
  str     r0, [r9, #GICD_ISENABLER0]
  mov     r0, #0x10
  str     r0, [r8, #GICC_PMR]
  mov     r0, #1
  str     r0, [r8, #GICC_CTLR]

  mov     r0, #1
  str     r0, [r7, #FW_STATE]
  dsb

Park:
  ldr     r0, [r7, #MB_PROCESSOR_ID]
  cmp     r0, r10
  beq     Release
  wfi
  ldr     r0, [r8, #GICC_IAR]
  movw    r1, #0x3FF
  and     r2, r0, r1
  cmp     r2, r1
  strne   r0, [r8, #GICC_EOIR]
  b       Park

Release:
  dmb
  ldr     r11, [r7, #MB_JUMP_ADDRESS]
  cmp     r11, #0
  beq     Park
  mov     r0, #0
  str     r0, [r7, #MB_JUMP_ADDRESS]
  str     r0, [r7, #(MB_JUMP_ADDRESS + 4)]
  mov     r0, #2
  str     r0, [r7, #FW_STATE]
  dsb
  isb
  mov     r0, r7
  bx      r11

  .align 2
MpParkLiterals:
  .long   0
  .long   0
  .long   0
  .long   0
MpParkEnd:
