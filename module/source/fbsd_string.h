/*
 * fbsd_string.h - the string helpers of the loader
 *
 * The module runs in the kernel, where the libc of the SDK is not there (its
 * pointers are NULL), so the loader has its own helpers. They are static
 * inline functions of a header: the compiler inlines them and the image
 * holds no call of a libc.
 *
 * They are not named memcpy and memset: the audit of the modules of the SDK
 * (tools/audit_module_libc.py) looks for the calls of the libc of the SDK,
 * and a function of the image that has the name of one of them is a false
 * positive.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#ifndef FBSD_STRING_H
#define FBSD_STRING_H

#include "fbsd_types.h"

static inline void *fbsd_memset(void *b, int c, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++)
		((unsigned char *)b)[i] = (unsigned char)c;

	return b;
}

static inline void *fbsd_memcpy(void *dst, const void *src, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++)
		((unsigned char *)dst)[i] = ((const unsigned char *)src)[i];

	return dst;
}

static inline int fbsd_memcmp(const void *s1, const void *s2, size_t len)
{
	const unsigned char *p1 = (const unsigned char *)s1;
	const unsigned char *p2 = (const unsigned char *)s2;
	size_t i;

	for (i = 0; i < len; i++)
		if (p1[i] != p2[i])
			return (int)p1[i] - (int)p2[i];

	return 0;
}

static inline size_t fbsd_strlen(const char *s)
{
	size_t len;

	for (len = 0; s[len]; len++)
		;

	return len;
}

static inline int fbsd_strcmp(const char *s1, const char *s2)
{
	size_t i;

	for (i = 0; s1[i] && s1[i] == s2[i]; i++)
		;

	return (int)(unsigned char)s1[i] - (int)(unsigned char)s2[i];
}

#endif /* FBSD_STRING_H */
