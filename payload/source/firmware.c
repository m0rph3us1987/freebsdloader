/*
 * Extract FW 12.00 Aeolia microcode while Orbis still owns its kernel data.
 * Table layout, image sizes, headers and NOP patches follow the local
 * ps4-kexec-1200/firmware.c implementation.
 */

#include <fbsd_types.h>
#include <ps4_fw1200.h>

#include "firmware.h"
#include "ps4_syscalls.h"

#define FW_COUNT       8
#define FW_HEADER_SIZE 256U
#define FW_SLOT_SIZE   (FW_HEADER_SIZE + 16768U)
#define FW_BUFFER_SIZE (FW_COUNT * FW_SLOT_SIZE)
#define EEXIST         17

struct orbis_fw_header {
	uint64_t size_words;
	const char *ident;
	uint64_t unknown;
	const void *blob;
	uint64_t unknown2;
};

struct orbis_fw_info {
	const struct orbis_fw_header *entry[FW_COUNT];
};

typedef char fw_header_size_check[(sizeof(struct orbis_fw_header) == 40) ? 1 : -1];

/* Order is the order of the Orbis gc_get_fw_info() table. */
static const uint32_t fw_sizes[FW_COUNT] = {
	6144, 4200, 4200, 8576, 16768, 16768, 16768, 16768
};
static uint8_t *fw_buffer;

static int
kernel_copy_liverpool_fw(void *td)
{
	struct orbis_fw_info *(*get_info)(void) = kdlsym(sym_gc_get_fw_info);
	int (*copyout)(const void *, void *, size_t) = kdlsym(sym_copyout);
	const struct orbis_fw_info *info;
	unsigned int i;

	(void)td;
	if (fw_buffer == NULL || get_info == NULL || copyout == NULL)
		return 1;
	info = get_info();
	if (info == NULL)
		return 1;
	for (i = 0; i < FW_COUNT; i++) {
		const struct orbis_fw_header *hdr = info->entry[i];

		/* The first size check also rejects the Gladius/PS4 Pro table. */
		if (hdr == NULL || hdr->size_words != fw_sizes[i] / 4 ||
		    hdr->blob == NULL)
			return 1;
		if (copyout(hdr->blob,
		    fw_buffer + (size_t)i * FW_SLOT_SIZE + FW_HEADER_SIZE,
		    fw_sizes[i]) != 0)
			return 1;
	}
	return 0;
}

static void
put32(uint8_t *p, unsigned int offset, uint32_t value)
{
	p[offset] = (uint8_t)value;
	p[offset + 1] = (uint8_t)(value >> 8);
	p[offset + 2] = (uint8_t)(value >> 16);
	p[offset + 3] = (uint8_t)(value >> 24);
}

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	    ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t
firmware_crc32(const uint8_t *p, size_t size)
{
	uint32_t crc = 0xffffffffU;
	size_t i;
	unsigned int bit;

	for (i = 0; i < size; i++) {
		crc ^= p[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
	}
	return ~crc;
}

static const uint32_t pfp_handler[] = {
	0xdc120000, 0x31144000, 0x95400009, 0xc4200016,
	0xdc030000, 0xcc000049, 0xcc200013, 0xc424007e,
	0x96400000, 0x7c408001, 0x88000000, 0xd440007f,
	0x7c408001, 0x88000000
};
static const uint32_t ce_handler[] = {
	0xdc120000, 0x31144000, 0x95400009, 0xc420000c,
	0xdc030000, 0xcc00002f, 0xcc200012, 0xc424007e,
	0x96400000, 0x7c408001, 0x88000000, 0xd440007f,
	0x7c408001, 0x88000000
};
static const uint32_t mec_handler[] = {
	0xdc120000, 0x31144000, 0x95400009, 0xc43c000c,
	0xdc030000, 0xcc00002b, 0xcc3c000d, 0xc424007e,
	0x96400000, 0x7c408001, 0x88000000, 0xd440007f,
	0x7c408001, 0x88000000
};

static int
patch_commands(uint8_t *payload, uint32_t size, unsigned int index)
{
	const uint32_t *handler;
	uint32_t code_words, nop_start, word;
	unsigned int i, branches;

	if (index == 4)
		handler = pfp_handler;
	else if (index == 3)
		handler = ce_handler;
	else if (index == 6 || index == 7)
		handler = mec_handler;
	else
		return 0;

	code_words = (size & ~0xfffU) / 4;
	if (code_words < 16)
		return -1;
	nop_start = code_words - 16;
	for (i = 0; i < 14; i++)
		put32(payload, (nop_start + i) * 4, handler[i]);
	branches = 0;
	for (i = code_words; i < size / 4; i++) {
		word = get32(payload + (size_t)i * 4);
		if (word >> 16 == 0x10) {
			put32(payload, i * 4, (0x10U << 16) | nop_start);
			branches++;
		}
	}
	return branches == 1 ? 0 : -1;
}

static int
wrap_firmware(uint8_t *slot, unsigned int index)
{
	uint8_t *payload = slot + FW_HEADER_SIZE;
	uint32_t size = fw_sizes[index];
	unsigned int i, header_size;

	if (patch_commands(payload, size, index) != 0)
		return -1;
	for (i = 0; i < FW_HEADER_SIZE; i++)
		slot[i] = 0;
	if (index == 0) {
		header_size = 52;
		put32(slot, 32, 1);
		put32(slot, 36, 0x90);
		put32(slot, 40, 0x3d);
		put32(slot, 44, 0x270);
	} else if (index == 1 || index == 2) {
		header_size = 48;
		put32(slot, 32, index == 1 ? 9 : 0);
		put32(slot, 40, (size & ~0xfffU) >> 2);
		put32(slot, 44, (size & 0xfffU) >> 2);
	} else {
		header_size = 44;
		put32(slot, 32, 21);
		put32(slot, 36, (size & ~0xfffU) >> 2);
		put32(slot, 40, (size & 0xfffU) >> 2);
	}
	put32(slot, 0, FW_HEADER_SIZE + size);
	put32(slot, 4, header_size);
	slot[8] = 1;                 /* common header version 1.0 */
	slot[12] = (index == 1 || index == 2) ? 2 : 7;
	slot[14] = (index == 1 || index == 2) ? 1 : 2;
	put32(slot, 16, 0x10);      /* Orbis microcode version */
	put32(slot, 20, size);
	put32(slot, 24, FW_HEADER_SIZE);
	put32(slot, 28, firmware_crc32(slot + 32, size + FW_HEADER_SIZE - 32));
	return 0;
}

static const char *
firmware_name(unsigned int index)
{
	switch (index) {
	case 0: return "rlc";
	case 1: return "sdma";
	case 2: return "sdma1";
	case 3: return "ce";
	case 4: return "pfp";
	case 5: return "me";
	case 6: return "mec";
	case 7: return "mec2";
	default: return NULL;
	}
}

static int
firmware_path(char *path, size_t capacity, unsigned int index, int temporary)
{
	const char *prefix = "/data/freebsd/firmware/liverpool/liverpool_";
	const char *suffix = firmware_name(index);
	const char *extension = temporary ? ".bin.tmp" : ".bin";
	size_t used = 0;

	if (suffix == NULL)
		return -1;
	while (*prefix && used + 1 < capacity)
		path[used++] = *prefix++;
	while (*suffix && used + 1 < capacity)
		path[used++] = *suffix++;
	while (*extension && used + 1 < capacity)
		path[used++] = *extension++;
	if (*prefix || *suffix || *extension)
		return -1;
	path[used] = '\0';
	return 0;
}

static int
make_directory(const char *path)
{
	if (ps4_mkdir(path, 0755) == 0 || ps4_errno == EEXIST)
		return 0;
	return -1;
}

static int
write_firmware(unsigned int index)
{
	char path[96], temporary[96];
	const uint8_t *p = fw_buffer + (size_t)index * FW_SLOT_SIZE;
	size_t left = FW_HEADER_SIZE + fw_sizes[index];
	int fd;

	if (firmware_path(path, sizeof(path), index, 0) != 0 ||
	    firmware_path(temporary, sizeof(temporary), index, 1) != 0)
		return -1;
	fd = ps4_open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	while (left != 0) {
		ssize_t wrote = ps4_write(fd, p, left);

		if (wrote <= 0) {
			ps4_close(fd);
			ps4_unlink(temporary);
			return -1;
		}
		p += wrote;
		left -= (size_t)wrote;
	}
	if (ps4_close(fd) != 0 || ps4_rename(temporary, path) != 0) {
		ps4_unlink(temporary);
		return -1;
	}
	return 0;
}

int
fbsd_extract_liverpool_firmware(void)
{
	unsigned int i;

	fw_buffer = ps4_mmap(NULL, FW_BUFFER_SIZE, PROT_READ | PROT_WRITE,
	    MAP_PRIVATE | MAP_ANON, -1, 0);
	if (fw_buffer == MAP_FAILED || fw_buffer == NULL) {
		fw_buffer = NULL;
		return -1;
	}
	/* Pre-fault the user buffer before Orbis copyout from the kexec callback. */
	for (i = 0; i < FW_BUFFER_SIZE; i += 4096)
		fw_buffer[i] = 0;
	if (ps4_kexec((void *)kernel_copy_liverpool_fw, NULL) != 0)
		return -1;
	for (i = 0; i < FW_COUNT; i++) {
		if (wrap_firmware(fw_buffer + (size_t)i * FW_SLOT_SIZE, i) != 0)
			return -1;
	}
	if (make_directory("/data/freebsd") != 0 ||
	    make_directory("/data/freebsd/firmware") != 0 ||
	    make_directory("/data/freebsd/firmware/liverpool") != 0)
		return -1;
	for (i = 0; i < FW_COUNT; i++) {
		if (write_firmware(i) != 0)
			return -1;
	}
	return 0;
}
