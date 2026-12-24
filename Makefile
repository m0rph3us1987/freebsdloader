#
# freebsdloader/Makefile - standalone PS4 FreeBSD loader (FW 12.00)
#
# Builds:
#   module/fbsdloader_module.bin  kernel-resident handover module
#   fbsdloader.elf                userland payload ELF
#   fbsdloader.bin                flat GoldHEN payload (port 9020)
#

PS4_KERNEL_VERSION ?= 0x1200
PS4_IP             ?= $(PS4IP)

.PHONY: all module payload recovery test send clean

all: payload

module:
	$(MAKE) -C module PS4_KERNEL_VERSION=$(PS4_KERNEL_VERSION)

payload: module
	$(MAKE) -C payload PS4_KERNEL_VERSION=$(PS4_KERNEL_VERSION)

recovery: module
	$(MAKE) -C payload PS4_KERNEL_VERSION=$(PS4_KERNEL_VERSION) RECOVERY=1

test:
	$(MAKE) -C tests run

send: payload
	@test -n "$(PS4_IP)" || { echo "Usage: make send PS4_IP=<ps4-ip>"; exit 1; }
	socat TCP:$(PS4_IP):9020 FILE:fbsdloader.bin

clean:
	$(MAKE) -C payload clean
	$(MAKE) -C payload clean RECOVERY=1
	$(MAKE) -C module clean
	$(MAKE) -C tests clean
