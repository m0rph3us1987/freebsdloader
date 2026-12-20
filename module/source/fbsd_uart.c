/*
 * fbsd_uart.c - the UART of the console
 *
 * The output of the loader goes to the UART directly: it takes no lock, so
 * it can be used from a trap handler and from the shutdown path of the
 * kernel, whatever the state of the console of the kernel is.
 *
 * The registers are reached through the direct map of the kernel: the base
 * of the map is computed by the module when it starts.
 *
 * Copyright (C) 2015-2016 shuffle2 <godisgovernment@gmail.com>
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#include "fbsd_uart.h"
#include "fbsd_orbis.h"

#define UART_REG_DATA	0
#define UART_REG_LSR	5

#define LSR_TXRDY	0x20
#define LSR_TEMT	0x40

#define UART_REG(size, reg) \
	((volatile u##size *)(fbsd_phys_ptr(AEOLIA_UART_BASE + (reg << 2))))

#define UART0_DATA	UART_REG(8, UART_REG_DATA)
#define UART0_LSR	UART_REG(32, UART_REG_LSR)

void fbsd_uart_write_byte(u8 b)
{
	int limit;
	u64 barrier;

	limit = 250000;
	while (!(*UART0_LSR & LSR_TXRDY) && --limit)
		;

	*UART0_DATA = b;

	__sync_fetch_and_add(&barrier, 0);

	limit = 250000;
	while (!(*UART0_LSR & LSR_TEMT) && --limit)
		;
}

void fbsd_uart_write_char(char c)
{
	if (c == '\n')
		fbsd_uart_write_byte('\r');

	fbsd_uart_write_byte(c);
}

void fbsd_uart_write_str(const char *s)
{
	while (*s)
		fbsd_uart_write_char(*s++);
}
