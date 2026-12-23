/*
 * ps4_syscalls.c - raw x86-64 FreeBSD/Orbis syscall stubs
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

int ps4_errno;

#define DEFINE_SYSCALL(name, number) \
__asm__( \
	".intel_syntax noprefix\n" \
	".global " #name "\n" \
	#name ":\n" \
	"	mov rax, " #number "\n" \
	"	mov r10, rcx\n" \
	"	syscall\n" \
	"	jb " #name "_err\n" \
	"	ret\n" \
	#name "_err:\n" \
	"	lea rcx, [rip + ps4_errno]\n" \
	"	mov [rcx], eax\n" \
	"	mov rax, -1\n" \
	"	ret\n" \
	".att_syntax prefix\n" \
)

DEFINE_SYSCALL(ps4_read, 3);
DEFINE_SYSCALL(ps4_write, 4);
DEFINE_SYSCALL(ps4_open, 5);
DEFINE_SYSCALL(ps4_close, 6);
DEFINE_SYSCALL(ps4_unlink, 10);
DEFINE_SYSCALL(ps4_kexec, 11);
DEFINE_SYSCALL(ps4_kill, 37);
DEFINE_SYSCALL(ps4_rename, 128);
DEFINE_SYSCALL(ps4_mkdir, 136);
DEFINE_SYSCALL(fbsd_kexec_load, 153);
DEFINE_SYSCALL(ps4_nanosleep, 240);
DEFINE_SYSCALL(ps4_mmap, 477);
DEFINE_SYSCALL(ps4_lseek, 478);
DEFINE_SYSCALL(ps4_evf_open, 540);
DEFINE_SYSCALL(ps4_evf_close, 541);
DEFINE_SYSCALL(ps4_evf_cancel, 546);
