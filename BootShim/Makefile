
ARCH              = arm
TARGET            = arm-none-eabi
CROSS_COMPILE     = $(TARGET)-
ifeq ($(shell which $(CROSS_COMPILE)gcc 2>/dev/null),)
CC                = clang -target $(TARGET)
OBJCOPY           = llvm-objcopy
else
CC                = $(CROSS_COMPILE)gcc
OBJCOPY           = $(CROSS_COMPILE)objcopy
endif

all: BootShim.elf BootShim.bin

BootShim.bin: BootShim.elf
	$(OBJCOPY) -O binary $< $@

EXTRA_FLAGS       = $(if $(RECOVERY_ZIMAGE_SIZE),-DRECOVERY_ZIMAGE_SIZE=$(RECOVERY_ZIMAGE_SIZE),)

BootShim.elf: BootShim.S
	$(CC) -c $< -o $@ -march=armv7-a -DUEFI_BASE=$(UEFI_BASE) -DUEFI_SIZE=$(UEFI_SIZE) $(EXTRA_FLAGS)
