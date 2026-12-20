/*
 * fbsdloader.h - userland <-> kernel module ABI for the PS4 FreeBSD loader
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#ifndef FBSDLOADER_H
#define FBSDLOADER_H

/*
 * System call number installed by the kernel module to receive the FreeBSD
 * kernel image and optional environment text from userland.
 */
#define FBSD_LOADER_SYSCALL      153
#define FBSD_LOADER_NARGS        4

struct fbsd_loader_args {
	void *image;         /* FreeBSD kernel image (userland pointer) */
	unsigned long long image_size;
	void *env;           /* Optional env.txt buffer (userland pointer) */
	unsigned long long env_size;
};

/*
 * The FreeBSD kernel image is placed in low physical memory starting at
 * 0x1000. Everything still running during the copy must live above this limit.
 */
#define FBSD_IMAGE_LIMIT         0x1000000ULL

#endif /* FBSDLOADER_H */
