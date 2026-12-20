/*
 * fbsd_thunk.s - the change of the page tables and the jump into the
 * FreeBSD kernel
 *
 * The loader builds the page tables that the FreeBSD kernel starts with
 * and it has to switch to them before the kernel runs.  The switch itself
 * is the problem: the instruction that follows "mov cr3, ..." is fetched at
 * the address the code runs at, so that address has to be mapped the same
 * way before and after the change.
 *
 * The pages of the module are executable (the example applies the patch
 * PATCH_KMEMALLOC_ALLOW_RWX of the SDK to the allocator of the kernel of
 * the console), but the module is above the 1 GiB that the window of the
 * kernel (KERNBASE) covers, so its address is not mapped after the change.
 *
 * The dead stubs of the text of the kernel of the console are used
 * instead: they are executable, and the loader maps the page of the stub
 * at the same address in the page tables of the loader, so the code that
 * changes the CR3 keeps running.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

.intel_syntax noprefix

.text

/*
 * fbsd_transition - the change of the CR3.
 *
 * It is copied into a dead stub of the text of the kernel of the console.
 *
 *	rdi = the new CR3
 *	rsi = the address of the code that follows
 *
 * The other registers are not touched: the code that follows gets its
 * arguments in them.
 */
.globl fbsd_transition
.hidden fbsd_transition
.globl fbsd_transition_end
.hidden fbsd_transition_end
fbsd_transition:
	mov	cr3, rdi
	jmp	rsi
fbsd_transition_end:

/*
 * fbsd_enter_kernel - the entry into the FreeBSD kernel.
 *
 * It runs in the identity map of the loader (the module runs there after
 * the change of the CR3) and it does the last steps of the handover:
 *
 *   - it loads the GDT of the loader and the data segments,
 *   - it builds the frame the kernel expects (sys/amd64/amd64/locore.S:52),
 *   - it switches to the stack of the loader and returns into the kernel.
 *
 * The arguments are read from the data of the module (they are the values
 * that the module put there before the change of the CR3, see
 * fbsd_orbis.c): the call of the stub of the kernel of the console would
 * clobber the registers.
 */
.globl fbsd_enter_entry
.hidden fbsd_enter_entry
.globl fbsd_enter_gdt
.hidden fbsd_enter_gdt
.globl fbsd_enter_stack
.hidden fbsd_enter_stack
.globl fbsd_enter_modulep
.hidden fbsd_enter_modulep
.globl fbsd_enter_kernend
.hidden fbsd_enter_kernend

.globl fbsd_enter_kernel
.hidden fbsd_enter_kernel
.globl fbsd_enter_kernel_end
.hidden fbsd_enter_kernel_end
fbsd_enter_kernel:
	mov	rdx, [rip + fbsd_enter_entry]
	mov	rcx, [rip + fbsd_enter_gdt]
	mov	r8, [rip + fbsd_enter_stack]
	mov	r9, [rip + fbsd_enter_modulep]
	mov	r10, [rip + fbsd_enter_kernend]

	lgdt	[rcx]

	mov	eax, 0x18
	mov	ds, ax
	mov	ss, ax
	mov	es, ax
	mov	fs, ax
	mov	gs, ax

	/* the frame of the kernel: rip and cs for the lretq */
	mov	r11, r8
	mov	[r11], rdx
	mov	qword ptr [r11 + 8], 0x10

	/* 0(%rsp) = the return address, 4(%rsp) = modulep, 8(%rsp) = kernend */
	mov	dword ptr [r11 + 16], 0
	mov	dword ptr [r11 + 20], r9d
	mov	dword ptr [r11 + 24], r10d

	mov	rsp, r11

	lretq

	.balign 8
fbsd_enter_entry:
	.quad 0
fbsd_enter_gdt:
	.quad 0
fbsd_enter_stack:
	.quad 0
fbsd_enter_modulep:
	.quad 0
fbsd_enter_kernend:
	.quad 0

fbsd_enter_kernel_end:

.att_syntax prefix
