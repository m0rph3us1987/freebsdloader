/*
 * ps4-kexec - a kexec() implementation for Orbis OS / FreeBSD
 *
 * Copyright (C) 2015-2016 shuffle2 <godisgovernment@gmail.com>
 * Copyright (C) 2015-2016 Hector Martin "marcan" <marcan@marcan.st>
 *
 * This code is licensed to you under the 2-clause BSD license. See the LICENSE
 * file for more information.
 */

#ifndef FBSD_ACPI_H
#define FBSD_ACPI_H

#include "fbsd_types.h"

void fbsd_fix_acpi_tables(void *map_base, u64 phys_base);

#endif /* FBSD_ACPI_H */
