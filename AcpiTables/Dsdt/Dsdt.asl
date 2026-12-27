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

#ifdef BOARD_I9100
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
    // GPIO part 2 (0x11000000): GPX0 (EINT0..7, SPI 16..23 -> GIC 48..55).
    //
    Device (GPI0)
    {
      Name (_HID, "EXYN0003")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x11000000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 48 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 49 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 50 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 51 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 52 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 53 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 54 }
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 55 }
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
