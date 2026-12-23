/*
 * ps4_fw1200.h - PS4 FW 12.00 Orbis kernel offsets and low-level helpers
 *
 * All offsets are relative to the Orbis kernel ELF base (recovered from
 * IA32_LSTAR MSR 0xC0000082 minus sym_Xfast_syscall).
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#ifndef PS4_FW1200_H
#define PS4_FW1200_H

#ifndef PS4_KERNEL_VERSION
#define PS4_KERNEL_VERSION 0x1200
#endif

#if PS4_KERNEL_VERSION != 0x1200
#error "freebsdloader currently supports PS4 firmware 12.00 (0x1200) only"
#endif

/* FW 12.00 Orbis kernel symbol offsets */
#define sym_Xfast_syscall             0x000001C0ULL
#define sym_pmap_extract              0x000573D0ULL
#define sym_pmap_protect              0x00058570ULL
#define sym_smp_no_rendevous_barrier  0x001AD2F0ULL
#define sym_smp_rendezvous            0x001AD4E0ULL
#define sym_sched_pin                 0x00231600ULL
#define sym_sched_unpin               0x00231620ULL
#define sym_kmem_alloc_contig         0x0024D3D0ULL
#define sym_copyin                    0x002BD670ULL
#define sym_copyout                   0x002BD580ULL
#define sym_printf                    0x002E03E0ULL
#define sym_critical_enter            0x00364830ULL
#define sym_critical_exit             0x00364850ULL
#define sym_trap_trampoline_0         0x0042BFE0ULL
#define sym_icc_query_nowait          0x00447AD0ULL
#define sym_kmem_alloc                0x004659E0ULL
#define sym_kmem_alloc_patch1         0x00465AACULL
#define sym_kmem_alloc_patch2         0x00465AB4ULL
#define sym_kmem_free                 0x00465BB0ULL
#define sym_gc_get_fw_info            0x004BAEF0ULL
#define sym_wlanbt                    0x004789F0ULL
#define sym_sysent                    0x01102B70ULL
#define sym_prison0                   0x0111FA18ULL
#define sym_dmpml4i                   0x01B2C394ULL
#define sym_dmpdpi                    0x01B2C398ULL
#define sym_kernel_pmap_store         0x01B2C3A0ULL
#define sym_rootvnode                 0x02136E90ULL
#define sym_kernel_map                0x022D1D50ULL
#define sym_eap_hdd_key               0x026C4CF0ULL

/* Low-level CPU / MSR helpers (common/ps4_cpu.s) */
extern unsigned long long ps4_rdmsr(unsigned int msr);
extern void ps4_cpu_disable_wp(void);
extern void ps4_cpu_enable_wp(void);

static inline unsigned long long ps4_kernel_base(void)
{
	return ps4_rdmsr(0xC0000082U) - sym_Xfast_syscall;
}

static inline void *ps4_kdlsym(unsigned long long offset)
{
	return (void *)(ps4_kernel_base() + offset);
}

#define kdlsym(sym) ps4_kdlsym(sym)

/* Linker-defined bounds of the flat PIC image (__payload_base .. __payload_end) */
extern unsigned char __payload_base[] __attribute__((visibility("hidden")));
extern unsigned char __payload_end[] __attribute__((visibility("hidden")));

static inline unsigned long long ps4_image_base(void)
{
	return (unsigned long long)(unsigned long)__payload_base;
}

static inline unsigned long long ps4_image_end(void)
{
	return (unsigned long long)(unsigned long)__payload_end;
}

#endif /* PS4_FW1200_H */
