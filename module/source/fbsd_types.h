/*
 * fbsd_types.h - freestanding types for the PS4 FreeBSD loader
 *
 * Shared between the kernel module (compiled with -nostdinc) and the host-side
 * unit tests (compiled with -DTESTING).
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#ifndef FBSD_TYPES_H
#define FBSD_TYPES_H

#ifdef TESTING
#include <stddef.h>
#include <stdint.h>
#else
typedef signed char int8_t;
typedef signed short int16_t;
typedef signed int int32_t;
typedef signed long long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
typedef unsigned long size_t;
typedef signed long ssize_t;
typedef unsigned long uintptr_t;
typedef signed long intptr_t;

typedef uint64_t vm_offset_t;
typedef uint64_t vm_size_t;
typedef uint64_t vm_paddr_t;
typedef uint8_t vm_memattr_t;
typedef void *vm_map_t;
typedef void *pmap_t;

#define VM_MEMATTR_WRITE_BACK ((vm_memattr_t)0x06)
#define VM_MEMATTR_DEFAULT    VM_MEMATTR_WRITE_BACK
#endif

typedef signed char s8;
typedef signed short s16;
typedef signed int s32;
typedef signed long long s64;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#ifndef NULL
#define NULL ((void *)0)
#endif

#ifndef offsetof
#define offsetof(type, member) __builtin_offsetof(type, member)
#endif

#define ENOENT  2
#define ENOMEM  12
#define EFAULT  14
#define EINVAL  22

#endif /* FBSD_TYPES_H */
