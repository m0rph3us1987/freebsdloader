#
# tests/Makefile - host-side unit tests for the FreeBSD boot logic
#

TOPDIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
MODSRC := $(TOPDIR)/../module/source

CC     := gcc
CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -DTESTING -I$(MODSRC)

KERNEL_IMAGE ?= $(TOPDIR)/../../freebsd-obj/sys/PS4/kernel.image

TESTS := test_metadata test_elf test_pagetables

all: $(TESTS)

test_metadata: test_metadata.c $(MODSRC)/fbsd_boot.c $(MODSRC)/fbsd_boot.h
	$(CC) $(CFLAGS) -o $@ test_metadata.c $(MODSRC)/fbsd_boot.c

test_elf: test_elf.c $(MODSRC)/fbsd_boot.c $(MODSRC)/fbsd_boot.h
	$(CC) $(CFLAGS) -o $@ test_elf.c $(MODSRC)/fbsd_boot.c

test_pagetables: test_pagetables.c $(MODSRC)/fbsd_boot.c $(MODSRC)/fbsd_boot.h
	$(CC) $(CFLAGS) -o $@ test_pagetables.c $(MODSRC)/fbsd_boot.c

run: all
	./test_metadata
	./test_elf $(KERNEL_IMAGE)
	./test_pagetables

clean:
	rm -f $(TESTS)

.PHONY: all run clean
