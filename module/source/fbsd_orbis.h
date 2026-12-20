/*
 * fbsd_orbis.h - Orbis kernel interface for the FreeBSD boot module
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#ifndef FBSD_ORBIS_H
#define FBSD_ORBIS_H

#include "fbsd_types.h"
#include <fbsdloader.h>

/* System call handler that receives the FreeBSD kernel image from userland */
int fbsd_sys_kexec(void *td, struct fbsd_loader_args *uap);

/* Base virtual address of the Orbis kernel direct physical map */
extern uint64_t fbsd_dmap_base;

void *fbsd_phys_ptr(uint64_t pa);
uint64_t fbsd_phys_addr(void *p);

int fbsd_orbis_init(void);

void *fbsd_alloc_low(uint64_t size, uint64_t low);
void fbsd_free_low(void *addr, uint64_t size);

int fbsd_window_maps(uint64_t base, uint64_t pa);
int fbsd_pick_window(uint64_t *window, uint64_t image_paddr,
		     uint64_t scratch_paddr);

void fbsd_log_map(uint64_t base, const char *name);
void fbsd_log_windows(void);

void fbsd_syscall_install(int num, void *call, int narg);
int fbsd_hook_install(void *target, void *hook);

#endif /* FBSD_ORBIS_H */
