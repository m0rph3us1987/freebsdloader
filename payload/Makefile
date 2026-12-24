#
# payload/Makefile - standalone userland GoldHEN payload (PS4 FW 12.00)
#

ROOT   := $(abspath $(CURDIR)/..)
COMMON := $(ROOT)/common
MODDIR := $(ROOT)/module
TOOLS  := $(ROOT)/tools

CC      := gcc
AS      := gcc
OBJCOPY := objcopy

ODIR := build
SDIR := source

ifeq ($(RECOVERY),1)
ODIR := build-recovery
endif

PS4_KERNEL_VERSION ?= 0x1200

IDIRS  := -I$(COMMON) -I$(MODDIR)/source -I$(SDIR)
CFLAGS := $(IDIRS) -DPS4_KERNEL_VERSION=$(PS4_KERNEL_VERSION) \
	-mno-red-zone -mgeneral-regs-only -fcommon -fno-builtin \
	-nostartfiles -nostdlib -nostdinc -Wall -m64 -fPIC \
	-Wno-unused-function -Werror=implicit-function-declaration \
	-ffreestanding -fno-strict-aliasing -fno-exceptions \
	-fno-asynchronous-unwind-tables -g -O3
ifeq ($(RECOVERY),1)
CFLAGS += -DPS4_RECOVERY_PAYLOAD
endif
SFLAGS := -nostartfiles -nostdlib -fPIC
LFLAGS := -nostartfiles -nostdlib -nodefaultlibs \
	-Xlinker -T $(COMMON)/linker.x -Wl,--build-id=none

CFILES := $(wildcard $(SDIR)/*.c)
OBJS   := $(patsubst $(SDIR)/%.c,$(ODIR)/%.o,$(CFILES)) $(ODIR)/ps4_cpu.o

BLOB_H := $(COMMON)/module_blob.h
ELF    := $(ROOT)/fbsdloader.elf
TARGET := $(ROOT)/fbsdloader.bin
ifeq ($(RECOVERY),1)
ELF    := $(ROOT)/fbsdloader-recovery.elf
TARGET := $(ROOT)/fbsdloader-recovery.bin
endif

.DEFAULT_GOAL := $(TARGET)

$(TARGET): $(ELF)
	@python3 $(TOOLS)/audit_module_pointers.py $(ELF)
	$(OBJCOPY) -O binary $(ELF) $(TARGET)

$(ELF): $(ODIR) $(OBJS)
	$(CC) $(COMMON)/crt0.s $(OBJS) -o $(ELF) $(CFLAGS) $(LFLAGS)

$(ODIR)/%.o: $(SDIR)/%.c Makefile $(BLOB_H) $(COMMON)/ps4_fw1200.h $(COMMON)/fbsdloader.h
	$(CC) -c -o $@ $< $(CFLAGS)

$(ODIR)/ps4_cpu.o: $(COMMON)/ps4_cpu.s Makefile
	$(AS) -c -o $@ $< $(SFLAGS)

$(ODIR):
	@mkdir -p $(ODIR)

.PHONY: clean
clean:
	rm -rf $(ODIR) $(ELF) $(TARGET)
