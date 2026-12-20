/*
 * main.c - entry point of the kernel-resident FreeBSD boot module
 *
 * The userland payload copies this flat PIC module into executable Orbis
 * kernel memory and jumps to main(). This initializes the Orbis kernel symbol
 * table, computes the direct map base, recovers the EAP HDD key, and installs
 * syscall 153 (fbsd_sys_kexec) to accept the FreeBSD kernel image.
 *
 * The actual FreeBSD handover executes later when Orbis initiates shutdown
 * and invokes our hooked icc_query_nowait().
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#include <ps4_fw1200.h>
#include <fbsdloader.h>

#include "fbsd_types.h"
#include "fbsd_log.h"
#include "fbsd_orbis.h"

int main(int argc, char **argv)
{
	void (*kprintf)(const char *fmt, ...) = kdlsym(sym_printf);

	(void)argc;
	(void)argv;

	if (kprintf) {
		kprintf("[fbsdloader] module starting at 0x%llX\n",
			ps4_image_base());
	}

	if (fbsd_orbis_init() < 0) {
		if (kprintf)
			kprintf("[fbsdloader] Orbis symbol resolution failed\n");
		return 1;
	}

	fbsd_step(FBSD_STEP_INIT,
		 "module initialized (kernel=0x%016llx dmap=0x%016llx module=0x%016llx)",
		 ps4_kernel_base(),
		 (unsigned long long)fbsd_dmap_base,
		 ps4_image_base());

	/* Diagnostic scan of kernel memory windows */
	fbsd_log_windows();
	fbsd_log_map(0, "identity map");
	fbsd_log_map(fbsd_dmap_base, "direct map");
	fbsd_log_map(0xffffffff80000000ULL, "kernel map");

	/* Install syscall 153 to receive kernel.image and optional env.txt */
	fbsd_syscall_install(FBSD_LOADER_SYSCALL, (void *)fbsd_sys_kexec,
			     FBSD_LOADER_NARGS);

	fbsd_step(FBSD_STEP_SYSCALL, "syscall %d installed",
		 FBSD_LOADER_SYSCALL);

	if (kprintf)
		kprintf("[fbsdloader] module ready\n");

	return 0;
}
