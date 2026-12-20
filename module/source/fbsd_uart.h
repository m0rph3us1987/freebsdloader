/*
 * fbsd_uart.h - the UART of the console
 *
 * Copyright (C) 2015-2016 shuffle2 <godisgovernment@gmail.com>
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#ifndef FBSD_UART_H
#define FBSD_UART_H

#include "fbsd_types.h"

/*
 * The base of the UART of the console.  It is a physical address: the
 * registers are reached through the direct map of the kernel.
 *
 * AEOLIA is the PS4, BAIKAL is the PS4 Pro.  Only AEOLIA is supported.
 */
#define AEOLIA_UART_BASE 0xD0340000

void fbsd_uart_write_byte(u8 b);
void fbsd_uart_write_char(char c);
void fbsd_uart_write_str(const char *s);

#endif /* FBSD_UART_H */
