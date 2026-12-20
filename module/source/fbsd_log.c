/*
 * fbsd_log.c - the output of the loader
 *
 * The output goes to the UART of the console directly: it takes no lock,
 * so it can be used from a trap handler, and it does not depend on the
 * state of the console of the kernel.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#include "fbsd_log.h"
#include "fbsd_uart.h"

/* the size of the buffer of a line */
#define FBSD_LOG_SIZE 1024

static char fbsd_log_buf[FBSD_LOG_SIZE];
static size_t fbsd_log_len;
static char fbsd_log_last;

static void log_char(char c)
{
	fbsd_log_last = c;
	if (fbsd_log_len + 1 < sizeof(fbsd_log_buf))
		fbsd_log_buf[fbsd_log_len++] = c;
}

static void log_str(const char *s)
{
	while (*s)
		log_char(*s++);
}

static void log_hex(u64 value, int digits, int upper)
{
	char tmp[16];
	int i = 0;

	if (digits > 16)
		digits = 16;

	/*
	 * When there is no width, every significant digit is printed (the
	 * "0x%llx" of the C library), and not only the last one.
	 */
	if (!digits) {
		u64 v = value;

		digits = 1;
		while (digits < 16 && (v >>= 4))
			digits++;
	}

	do {
		tmp[i++] = upper ? "0123456789ABCDEF"[value & 0xf] :
				   "0123456789abcdef"[value & 0xf];
		value >>= 4;
	} while (i < digits);
	while (i--)
		log_char(tmp[i]);
}

static void log_dec(u64 value)
{
	char tmp[24];
	int i = 0;

	if (value == 0) {
		log_char('0');
		return;
	}
	while (value) {
		tmp[i++] = (char)('0' + (value % 10));
		value /= 10;
	}
	while (i--)
		log_char(tmp[i]);
}

static void log_flush(void)
{
	fbsd_log_buf[fbsd_log_len] = '\0';
	fbsd_uart_write_str(fbsd_log_buf);
	fbsd_log_len = 0;
}

/*
 * The variable arguments: the module is built without the headers of the
 * system, so the builtins of the compiler are used.
 */
typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

/*
 * The core of the printing: the format is read and the output is put in
 * the buffer.  It is used by fbsd_log() and by fbsd_step().
 */
static void log_vprintf(const char *fmt, va_list ap)
{
	const char *p;

	for (p = fmt; *p; p++) {
		int width = 0;
		int longlong = 0;

		if (*p != '%') {
			log_char(*p);
			continue;
		}
		p++;
		while (*p >= '0' && *p <= '9') {
			width = width * 10 + (*p - '0');
			p++;
		}
		if (*p == 'l') {
			longlong = 1;
			p++;
			if (*p == 'l')
				p++;
		}

		switch (*p) {
		case 's': {
			const char *s = va_arg(ap, const char *);
			log_str(s ? s : "(null)");
			break;
		}
		case 'c':
			log_char((char)va_arg(ap, int));
			break;
		case 'd':
		case 'i': {
			s64 v = longlong ? va_arg(ap, s64) : (s64)va_arg(ap, int);
			if (v < 0) {
				log_char('-');
				log_dec((u64)(-v));
			} else {
				log_dec((u64)v);
			}
			break;
		}
		case 'u':
			log_dec(longlong ? va_arg(ap, u64) :
				(u64)va_arg(ap, unsigned int));
			break;
		case 'p':
			log_str("0x");
			log_hex((u64)(uintptr_t)va_arg(ap, void *), 16, 0);
			break;
		case 'x':
		case 'X': {
			u64 v = longlong ? va_arg(ap, u64) :
				(u64)va_arg(ap, unsigned int);
			int digits = width > 16 ? 16 : width;

			log_hex(v, digits, *p == 'X');
			break;
		}
		case '%':
			log_char('%');
			break;
		default:
			log_char('%');
			log_char(*p);
			break;
		}
	}
}

void fbsd_log(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	log_vprintf(fmt, ap);
	va_end(ap);
	log_flush();
}

/*
 * fbsd_step() - the marker of a step of the chain.
 *
 * The step is printed with its number, so that the output of the console
 * says where the loader was when it stopped.
 */
void fbsd_step(u32 step, const char *fmt, ...)
{
	va_list ap;

	log_str("[fbsd ");
	log_dec(step);
	log_str("] ");

	va_start(ap, fmt);
	log_vprintf(fmt, ap);
	va_end(ap);

	/* the step is always on its own line */
	if (fbsd_log_last != '\n')
		log_char('\n');

	log_flush();
}
