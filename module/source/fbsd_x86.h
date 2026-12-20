/*
 * fbsd_x86.h - the instructions of the CPU that the loader needs
 *
 * The assembly is in the syntax of AT&T (the one that the compiler uses by
 * default).
 *
 * Copyright (C) 2015-2016 shuffle2 <godisgovernment@gmail.com>
 * Copyright (C) 2015-2016 Hector Martin "marcan" <marcan.st>
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#ifndef FBSD_X86_H
#define FBSD_X86_H

#include "fbsd_types.h"

/* the SDK has the same definitions in machine/specialreg.h */
#ifndef CR0_WP
#define CR0_WP (1 << 16)
#endif
#ifndef CR0_TS
#define CR0_TS (1 << 3)
#endif
#ifndef CR0_NE
#define CR0_NE (1 << 5)
#endif
#ifndef CR0_EM
#define CR0_EM (1 << 2)
#endif
#ifndef CR0_NW
#define CR0_NW (1 << 29)
#endif
#ifndef CR0_CD
#define CR0_CD (1 << 30)
#endif

#define SEG_TYPE_DATA       (0 << 3)
#define SEG_TYPE_READ_WRITE (1 << 1)
#define SEG_TYPE_CODE       (1 << 3)
#define SEG_TYPE_EXEC_READ  (1 << 1)
#define SEG_TYPE_TSS        ((1 << 3) | (1 << 0))

static inline u64 cr0_read(void)
{
	u64 reg;

	asm volatile("movq %%cr0, %0" : "=r"(reg));
	return reg;
}

static inline void cr0_write(u64 val)
{
	asm volatile("movq %0, %%cr0" ::"r"(val) : "memory");
}

/*
 * The write protection of the pages has to be off to write in the text of
 * the kernel (the gates of the IDT, the entry of the shutdown function).
 */
static inline u64 write_protect_disable(void)
{
	u64 cr0 = cr0_read();

	cr0_write(cr0 & ~CR0_WP);
	return cr0;
}

static inline void write_protect_restore(u64 cr0)
{
	cr0_write(cr0_read() | (cr0 & CR0_WP));
}

/*
 * fpu_enable() - make the FPU and the SSE available.
 *
 * The kernel of the console leaves the thread in a state where the FPU can
 * be "busy" (the CR0.TS bit), and the FreeBSD kernel uses the SSE before
 * it initializes the FPU (the compiler turns the copies of the printf into
 * SSE2 code), so an instruction that uses the FPU would raise an exception
 * that is not an exception at all: "device not available".
 */
static inline void fpu_enable(void)
{
	u64 cr0 = cr0_read();

	cr0 |= CR0_NE;		/* the native FPU is enabled */
	cr0 &= ~CR0_TS;		/* the FPU is not busy */
	cr0 &= ~CR0_EM;		/* no emulation of the FPU */
	cr0_write(cr0);
}

static inline u64 cr3_read(void)
{
	u64 reg;

	asm volatile("movq %%cr3, %0" : "=r"(reg));
	return reg;
}

static inline u64 cr3_write(u64 val)
{
	asm volatile("movq %0, %%cr3" ::"r"(val) : "memory");
	return val;
}

static inline void wbinvd(void)
{
	asm volatile("wbinvd" ::: "memory");
}

static inline void cpu_stop(void)
{
	for (;;)
		asm volatile("cli; hlt;" ::: "memory");
}

static inline void wrmsr(u32 msr_id, u64 msr_value)
{
	asm volatile("wrmsr"
		     :
		     : "c"(msr_id), "a"(msr_value & 0xffffffff),
		       "d"(msr_value >> 32));
}

static inline void disable_interrupts(void)
{
	asm volatile("cli" ::: "memory");
}

static inline void enable_interrupts(void)
{
	asm volatile("sti" ::: "memory");
}

static inline u64 read_flags(void)
{
	u64 flags;

	asm volatile("pushfq; popq %0" : "=r"(flags) :: "memory");
	return flags;
}

static inline u64 intr_disable(void)
{
	u64 flags = read_flags();

	disable_interrupts();
	return flags;
}

static inline void intr_restore(u64 flags)
{
	asm volatile("pushq %0; popfq" ::"r"(flags) : "memory");
}

/*
 * The number of the CPU (the field of the per CPU data of the kernel of the
 * console, the offset of the field is the same on every firmware).
 */
static inline int fbsd_curcpu(void)
{
	int cpuid;

	asm volatile("movl %%gs:0x34, %0" : "=r"(cpuid));
	return cpuid;
}

#endif /* FBSD_X86_H */
