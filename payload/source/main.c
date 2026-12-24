/*
 * main.c - standalone userland PS4 FreeBSD loader payload (FW 12.00)
 *
 * Reads kernel.image (and optional env.txt) from /data/freebsd/ (with
 * fallback to /mnt/usb0/ and /mnt/usb1/), copies the embedded kernel-resident
 * boot module into executable Orbis kernel memory, hands over kernel.image
 * via syscall 153, and triggers a clean Orbis shutdown where the FreeBSD
 * handover executes.
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#include <fbsd_types.h>
#include <fbsdloader.h>
#include <ps4_fw1200.h>
#include <module_blob.h>

#include "ps4_syscalls.h"
#include "firmware.h"

#ifndef HDD_BOOT_PATH
#define HDD_BOOT_PATH "/data/freebsd/boot/"
#endif

static void log_str(const char *msg)
{
	size_t len = 0;

	while (msg[len])
		len++;
	ps4_write(1, msg, len);
}

static void log_hex(unsigned long long value)
{
	char buf[32];
	int i = 31;

	buf[i] = '\0';
	do {
		buf[--i] = "0123456789abcdef"[value & 0xf];
		value >>= 4;
	} while (value);
	log_str(&buf[i]);
}

/*
 * Send a PS4 system notification directly via /dev/notification0 (no libkernel
 * or libc required).
 */
static void send_notification(const char *msg)
{
	uint8_t req[0xC30];
	size_t i;
	int fd;

	for (i = 0; i < sizeof(req); i++)
		req[i] = 0;

	/* target_id = -1 at offset 0x10 */
	*(int32_t *)(req + 0x10) = -1;

	/* NUL-terminated notification text at offset 0x2D (max 1023 chars) */
	for (i = 0; i < 1023 && msg[i]; i++)
		req[0x2D + i] = (uint8_t)msg[i];

	fd = ps4_open("/dev/notification0", O_WRONLY, 0);
	if (fd >= 0) {
		ps4_write(fd, req, sizeof(req));
		ps4_close(fd);
	}
}

/*
 * Read an entire file into anonymous mmap memory.
 */
static int read_file(const char *path, void **ptr, uint64_t *sz)
{
	int fd = ps4_open(path, O_RDONLY, 0);
	int64_t size;
	uint64_t left;
	char *base, *p;

	if (fd < 0)
		return -1;

	size = ps4_lseek(fd, 0, SEEK_END);
	if (size <= 0) {
		ps4_close(fd);
		return -1;
	}

	ps4_lseek(fd, 0, SEEK_SET);

	base = (char *)ps4_mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANON, -1, 0);
	if (base == MAP_FAILED || base == NULL) {
		ps4_close(fd);
		return -1;
	}

	p = base;
	left = (uint64_t)size;
	while (left) {
		ssize_t got = ps4_read(fd, p, (size_t)left);

		if (got <= 0) {
			ps4_close(fd);
			return -1;
		}
		p += got;
		left -= (uint64_t)got;
	}

	ps4_close(fd);

	*ptr = base;
	*sz = (uint64_t)size;
	return 0;
}

static int image_exists(const char *path)
{
	int fd = ps4_open(path, O_RDONLY, 0);
	int64_t size;

	if (fd < 0)
		return 0;
	size = ps4_lseek(fd, 0, SEEK_END);
	ps4_close(fd);
	return size > 0;
}

/* Preserve env.txt overrides: the kernel uses the first matching setting. */
static int disable_early_fb(void **env, uint64_t *env_size)
{
	static const char setting[] = "\nhw.ps4fb.disabled=1\n";
	char *dst;
	const char *src = *env;
	uint64_t i, total;

	/* The handover module has a 4096-byte environment block. */
	if (*env_size > 3072)
		return -1;
	total = *env_size + sizeof(setting) - 1;
	dst = ps4_mmap(NULL, (size_t)total, PROT_READ | PROT_WRITE,
	    MAP_PRIVATE | MAP_ANON, -1, 0);
	if (dst == MAP_FAILED || dst == NULL)
		return -1;
	for (i = 0; i < *env_size; i++)
		dst[i] = src[i];
	for (i = 0; i < sizeof(setting) - 1; i++)
		dst[*env_size + i] = setting[i];
	*env = dst;
	*env_size = total;
	return 0;
}

#ifdef PS4_RECOVERY_PAYLOAD
/* Put this first so an existing env.txt cannot turn recovery into a normal boot. */
static int enable_recovery(void **env, uint64_t *env_size)
{
	static const char setting[] = "ps4.recovery=1\n";
	char *dst;
	const char *src = *env;
	uint64_t i, total;

	if (*env_size > 3072)
		return -1;
	total = *env_size + sizeof(setting) - 1;
	dst = ps4_mmap(NULL, (size_t)total, PROT_READ | PROT_WRITE,
	    MAP_PRIVATE | MAP_ANON, -1, 0);
	if (dst == MAP_FAILED || dst == NULL)
		return -1;
	for (i = 0; i < sizeof(setting) - 1; i++)
		dst[i] = setting[i];
	for (i = 0; i < *env_size; i++)
		dst[sizeof(setting) - 1 + i] = src[i];
	*env = dst;
	*env_size = total;
	return 0;
}
#endif

/*
 * Ensure every page of this payload (including the embedded kernel module) is
 * resident in RAM before invoking kexec/copyin from a non-sleepable context.
 */
static void touch_pages(void)
{
	volatile uint8_t *p = (volatile uint8_t *)(uintptr_t)ps4_image_base();
	size_t total = (size_t)(ps4_image_end() - ps4_image_base());
	size_t i;

	for (i = 0; i < total; i += 0x1000)
		(void)p[i];
	if (total > 0)
		(void)p[total - 1];
}

/*
 * Kernel-mode callback (via syscall 11): escalate credentials and escape the
 * sandbox/jail so /data/freebsd/ and /mnt/usb0 are readable.
 *
 * Offsets match PS4 Orbis FW 12.00 (struct thread / proc / ucred / filedesc).
 */
static int kernel_get_root(void *td)
{
	uint8_t *proc = *(uint8_t **)((uint8_t *)td + 0x08);
	uint8_t *cred = *(uint8_t **)(proc + 0x40);
	uint8_t *fd   = *(uint8_t **)(proc + 0x48);
	uint32_t *groups = *(uint32_t **)(cred + 0x118);
	void **prison0 = (void **)kdlsym(sym_prison0);
	void **rootvnode = (void **)kdlsym(sym_rootvnode);

	*(uint32_t *)(cred + 0x04) = 0;                       /* cr_uid */
	*(uint32_t *)(cred + 0x08) = 0;                       /* cr_ruid */
	*(uint32_t *)(cred + 0x14) = 0;                       /* cr_rgid */
	groups[0] = 0;                                        /* cr_groups[0] */
	*(void **)(cred + 0x30) = prison0[0];                 /* cr_prison */
	*(uint64_t *)(cred + 0x58) = 0x3800000000000007ULL;   /* cr_sceAuthID */
	*(uint64_t *)(cred + 0x60) = 0xffffffffffffffffULL;   /* cr_sceCaps[0] */
	*(uint64_t *)(cred + 0x68) = 0xffffffffffffffffULL;   /* cr_sceCaps[1] */
	*(void **)(fd + 0x18) = rootvnode[0];                 /* fd_rdir */
	*(void **)(fd + 0x20) = rootvnode[0];                 /* fd_jdir */

	return 0;
}

/*
 * Kernel-mode callback (via syscall 11): allow RWX pages from kmem_alloc() on
 * FW 12.00 so the kernel-resident boot module can execute from kernel heap.
 */
static int kernel_patch_kmem_rwx(void *td)
{
	void (*critical_enter)(void) = kdlsym(sym_critical_enter);
	void (*critical_exit)(void) = kdlsym(sym_critical_exit);
	uint8_t *p1 = (uint8_t *)kdlsym(sym_kmem_alloc_patch1);
	uint8_t *p2 = (uint8_t *)kdlsym(sym_kmem_alloc_patch2);

	(void)td;

	critical_enter();
	ps4_cpu_disable_wp();
	p1[0] = 0x07;
	p2[0] = 0x07;
	ps4_cpu_enable_wp();
	critical_exit();

	return 0;
}

/*
 * Kernel-mode callback (via syscall 11): allocate executable kernel memory,
 * copy in the embedded kernel boot module, and invoke its entry point.
 */
static int kernel_install_module(void *td)
{
	int (*copyin)(const void *uaddr, void *kaddr, size_t len) =
		kdlsym(sym_copyin);
	void (*kprintf)(const char *fmt, ...) = kdlsym(sym_printf);
	vm_offset_t (*kmem_alloc)(vm_map_t, vm_size_t) = kdlsym(sym_kmem_alloc);
	vm_map_t map = *(vm_map_t *)kdlsym(sym_kernel_map);
	vm_size_t alloc_size = (vm_size_t)((module_size + 0xFFFFULL) & ~0xFFFFULL);
	unsigned char *mem;

	(void)td;

	if (alloc_size < 0x80000)
		alloc_size = 0x80000;

	mem = (unsigned char *)kmem_alloc(map, alloc_size);
	if (mem == NULL) {
		if (kprintf)
			kprintf("[fbsdloader] kmem_alloc(0x%llX) failed\n",
				(unsigned long long)alloc_size);
		return 1;
	}

	if (copyin(module, mem, (size_t)module_size) != 0) {
		if (kprintf)
			kprintf("[fbsdloader] copyin(module, 0x%llX) failed\n",
				(unsigned long long)module_size);
		return 1;
	}

	if (kprintf) {
		kprintf("[fbsdloader] module copied at 0x%llX (size 0x%llX)\n",
			(unsigned long long)(uintptr_t)mem,
			(unsigned long long)module_size);
	}

	if (((int (*)(void))(uintptr_t)mem)() != 0)
		return 1;

	if (kprintf)
		kprintf("[fbsdloader] module initialized\n");

	return 0;
}

int main(int argc, char **argv)
{
	void *image = NULL;
	uint64_t image_size = 0;
	void *env = NULL;
	uint64_t env_size = 0;
	struct ps4_timespec ts;

	(void)argc;
	(void)argv;

	/* Make all payload & embedded module pages resident before kexec */
	touch_pages();

	/* Escape sandbox/jail so /data/freebsd/ and USB are accessible */
	ps4_kexec((void *)kernel_get_root, NULL);
	log_str("[fbsdloader firmware] extracting Liverpool GPU firmware\n");
	if (fbsd_extract_liverpool_firmware() != 0)
		log_str("[fbsdloader firmware] extraction failed; continuing boot\n");
	else
		log_str("[fbsdloader firmware] saved to "
		    "/data/freebsd/firmware/liverpool/\n");

	log_str("[fbsdloader 1] looking for kernel.image\n");
	if (read_file(HDD_BOOT_PATH "kernel.image", &image, &image_size) &&
	    read_file("/mnt/usb0/freebsd/boot/kernel.image", &image, &image_size) &&
	    read_file("/mnt/usb1/freebsd/boot/kernel.image", &image, &image_size)) {
		log_str("[fbsdloader 1] kernel.image not found (" HDD_BOOT_PATH
			", /mnt/usb0/freebsd/boot/, /mnt/usb1/freebsd/boot/)\n");
		send_notification("FreeBSD loader: kernel.image not found");
		return 1;
	}
	log_str("[fbsdloader 2] kernel.image size: 0x");
	log_hex(image_size);
	log_str(" bytes\n");

	log_str("[fbsdloader 3] looking for optional env.txt\n");
	if (read_file(HDD_BOOT_PATH "env.txt", &env, &env_size) &&
	    read_file("/mnt/usb0/freebsd/boot/env.txt", &env, &env_size) &&
	    read_file("/mnt/usb1/freebsd/boot/env.txt", &env, &env_size)) {
		env = NULL;
		env_size = 0;
	}
	if (env) {
		log_str("[fbsdloader 4] env.txt size: 0x");
		log_hex(env_size);
		log_str(" bytes\n");
	}
#ifdef PS4_RECOVERY_PAYLOAD
	if (enable_recovery(&env, &env_size) != 0) {
		log_str("[fbsdloader] failed to set recovery boot variable\n");
		return 1;
	}
	log_str("[fbsdloader] recovery boot requested\n");
#endif
#ifndef PS4_RECOVERY_PAYLOAD
	if (image_exists("/data/freebsd/system.img") ||
	    image_exists("/mnt/usb0/freebsd/system.img") ||
	    image_exists("/mnt/usb1/freebsd/system.img")) {
		if (disable_early_fb(&env, &env_size) != 0) {
			log_str("[fbsdloader 4] failed to disable early framebuffer\n");
			return 1;
		}
		log_str("[fbsdloader 4] system.img present: skipping early framebuffer\n");
	}
#endif

	log_str("[fbsdloader 5] enabling RWX kmem_alloc\n");
	ps4_kexec((void *)kernel_patch_kmem_rwx, NULL);

	log_str("[fbsdloader 6] installing kernel boot module\n");
	if (ps4_kexec((void *)kernel_install_module, NULL) != 0) {
		log_str("[fbsdloader 6] failed to install kernel module\n");
		send_notification("FreeBSD loader: module install failed");
		return 1;
	}

	log_str("[fbsdloader 7] handing kernel.image over to module\n");
	if (fbsd_kexec_load(image, image_size, env, env_size) != 0) {
		log_str("[fbsdloader 7] kernel handover failed\n");
		send_notification("FreeBSD loader: handover failed");
		return 1;
	}

	log_str("[fbsdloader 8] triggering Orbis shutdown for FreeBSD boot\n");
	{
		int evf = ps4_evf_open("SceSysCoreReboot");

		if (evf >= 0) {
			ps4_evf_cancel(evf, 0x4000, 0);
			ps4_evf_close(evf);
		}
	}

	ps4_kill(1, SIGUSR1);

	ts.tv_sec = 1;
	ts.tv_nsec = 0;
	for (;;)
		ps4_nanosleep(&ts, NULL);

	return 0;
}
