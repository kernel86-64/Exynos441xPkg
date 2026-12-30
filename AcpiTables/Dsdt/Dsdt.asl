/** @file
  Boot-critical USB and microSD devices for the GT-N7000.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

DefinitionBlock ("DSDT.aml", "DSDT", 2, "SAMSNG", "EXY4210 ", 1)
{
  Scope (\_SB)
  {
    //
    // DWC2 USB device controller (peripheral mode only), KDNET debug port.
    //
    Device (UFN0)
    {
      Name (_HID, "EXYN0001")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x12480000, 0x00020000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 103 }   // SPI 71
      })
    }

#ifdef SMDKC210_QEMU
    // QEMU-only emulated mobile buttons (qemubtn.sys, HID PDC collection).
    Device (BTNQ)
    {
      Name (_HID, "EXYN000B")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
    }

    Device (EHC0)
    {
      Name (_HID, "PNP0D20")
      Name (_UID, 0)
      Name (_CCA, 1)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x12580000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 102 }
      })
    }
#endif

    Device (SDC2)
    {
      Name (_HID, "EXYN0006")
      Name (_UID, 2)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x12530000, 0x00000100)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 107 }
      })
    }

#if defined(BOARD_I9100) || defined(SMDKC210_QEMU)
    //
    // Clock Management Unit (CMU): gate/rate service for Windows drivers.
    //
    Device (CLK0)
    {
      Name (_HID, "EXYN0005")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x10030000, 0x00018000)
      })
    }

    //
    // Battery / charger miniclass (exynosbatt.sys): MAX8997 on I2C5,
    // MAX17042 on GPY4[0:1], ADC thermistor channel 6.  The driver maps
    // the fixed Exynos4210 windows itself; no _CRS to avoid overlapping
    // CLK0/GPIO2 resource claims.
    //
    Device (BAT0)
    {
      Name (_HID, "EXYN0009")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
    }

    //
    // Native Windows PPM Processor Devices (matching MADT GICC UIDs 0 and 1)
    // and Exynos 4210 Power Engine Plugin (exynospep.sys: C1 WFI + APLL DVFS).
    //
    Device (CPU0)
    {
      Name (_HID, "ACPI0007")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
    }

    Device (CPU1)
    {
      Name (_HID, "ACPI0007")
      Name (_UID, 1)
      Method (_STA) { Return (0xF) }
    }

    Device (PEP0)
    {
      Name (_HID, "EXYN000A")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
    }

    //
    // FIMD0 + Mali-400 MP4 (EXYN0007).
    // Phase 1 KMDOD consumes FIMD0, Combiner and VSync GSI 43.  Phase 2 also
    // consumes the G3D PMU, the ten Utgard IRQs and the MAX8997 BUCK3 link on
    // I2C5 (see drivers/exynosgpu/docs/phase2.md).  Phase 1 tolerates the
    // additional descriptors and ignores them.
    //
    Device (GPU0)
    {
      Name (_HID, "EXYN0007")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x11C00000, 0x00020000)
        Memory32Fixed (ReadWrite, 0x13000000, 0x00010000)
        Memory32Fixed (ReadWrite, 0x10440000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 43 }
#ifdef BOARD_I9100
        // PMU G3D (0x10023c60..0x10023c7f); do not touch MFC 0x10023c40.
        Memory32Fixed (ReadWrite, 0x10023C60, 0x00000020)
        // GP, GP MMU, PP0, PP0 MMU, PP1, PP1 MMU, PP2, PP2 MMU, PP3, PP3 MMU.
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 159 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 154 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 155 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 150 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 156 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 151 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 157 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 152 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 158 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 153 }
        I2cSerialBus (0x0066, ControllerInitiated, 100000,
                      AddressingMode7Bit, "\\_SB.I2C5", 0, ResourceConsumer, , )
#endif
      })
    }
#endif

#ifdef BOARD_I9100
    //
    // GPIO part 2 (0x11000000), 2 banks x 16 pins:
    //   Bank 0 (pins  0..15, GIC 52 / EINT4):     pins 0..7 = GPX0[0..7] (TCH0 = pin 4)
    //   Bank 1 (pins 16..31, GIC 64 / EINT16_31): pins 16..23 = GPX2[0..7], pins 24..31 = GPX3[0..7]
    //
    Device (GPI0)
    {
      Name (_HID, "EXYN0003")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x11000000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 52 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 64 }
      })
    }

    //
    // Windows 10 Mobile Hardware Button Array (hidinterrupt.sys -> buttonconverter.sys):
    //   Power    = GPX2[7] (pin 23)
    //   Home     = GPX3[5] (pin 29)
    //   Vol Up   = GPX2[0] (pin 16)
    //   Vol Down = GPX2[1] (pin 17)
    //
    Device (BTNS)
    {
      Name (_HID, "ACPI0011")
      Name (_UID, 0)
      // Disabled: all 6 buttons (Power/Home/Vol+/Vol-/Back/Menu) are reported
      // cleanly through mxt540e's Portable Device Control HID collection
      // (buttonconverter.sys) with 20ms debouncing and zero Bank-1 IRQ storms.
      Method (_STA) { Return (0) }
      Name (_CRS, ResourceTemplate () {
        GpioInt (Edge, ActiveBoth, Exclusive, PullUp, 0, "\\_SB.GPI0", 0, ResourceConsumer, , ) { 23 }
        GpioInt (Edge, ActiveBoth, Exclusive, PullUp, 0, "\\_SB.GPI0", 0, ResourceConsumer, , ) { 29 }
        GpioInt (Edge, ActiveBoth, Exclusive, PullUp, 0, "\\_SB.GPI0", 0, ResourceConsumer, , ) { 16 }
        GpioInt (Edge, ActiveBoth, Exclusive, PullUp, 0, "\\_SB.GPI0", 0, ResourceConsumer, , ) { 17 }
      })
      Name (_DSD, Package () {
        ToUUID ("fa6bd625-9ce8-470d-a2c7-b3ca36c4282e"),
        Package () {
          Package (5) { 0, 1, 0, 0x01, 0x0D },
          Package (5) { 1, 0, 1, 0x01, 0x81 },
          Package (5) { 1, 1, 1, 0x07, 0xE3 },
          Package (5) { 1, 2, 1, 0x0C, 0xE9 },
          Package (5) { 1, 3, 1, 0x0C, 0xEA }
        }
      })
    }

    //
    // I2C5 (0x138B0000, SPI 63 -> GIC 95): MAX8997 PMIC @0x66/0x25.
    // Phase 2 opens the 0x66 target through SPB to verify BUCK3; exynosbatt
    // remains the charger/MUIC owner of the same bus.
    //
    Device (I2C5)
    {
      Name (_HID, "EXYN0002")
      Name (_UID, 5)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x138B0000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 95 }
      })
    }

    //
    // I2C3 (GPA1[2:3], 0x13890000, SPI 61 -> GIC 93): maXTouch bus.
    //
    Device (I2C3)
    {
      Name (_HID, "EXYN0002")
      Name (_UID, 3)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x13890000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 93 }
      })
    }

    //
    // Atmel maXTouch mXT224/mXT224E touchscreen on GT-I9100 (I2C3 @ 0x4A,
    // CHG interrupt on GPX0(4) / EINT4).
    //
    Device (TCH0)
    {
      Name (_HID, "EXYN0004")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        I2cSerialBus (0x004A, ControllerInitiated, 100000,
                      AddressingMode7Bit, "\\_SB.I2C3", 0, ResourceConsumer, , )
        GpioInt (Level, ActiveLow, Exclusive, PullUp, 0,
                 "\\_SB.GPI0", 0, ResourceConsumer, , ) { 4 }
      })
    }
#endif
  }
}
