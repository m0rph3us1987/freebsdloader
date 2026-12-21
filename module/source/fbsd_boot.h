/*
 * fbsd_boot.h - FreeBSD amd64 boot state for the PS4 loader
 *
 * This file is free of any Orbis (PS4 kernel) dependency on purpose: the
 * whole translation unit is compiled both into the kernel module and into
 * the host side unit tests (see ../tests).
 *
 * Every constant below is taken from the FreeBSD tree this loader boots
 * (freebsd-src), the citation is given next to it.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#ifndef FBSD_BOOT_H
#define FBSD_BOOT_H

#include "fbsd_types.h"

/*
 * Memory layout constants.
 *
 *   sys/conf/ldscript.amd64:9        kernphys = CONSTANT(MAXPAGESIZE)
 *                                    -> the kernel image must live at PA 0x1000
 *   sys/amd64/include/vmparam.h:167   KERNBASE = 0xffffffff80000000
 *   sys/amd64/amd64/pmap.c:553-558    pmap_bootstrap() maps [0, first) so that
 *                                    physical == virtual - KERNBASE
 *   sys/amd64/amd64/machdep.c:1540    the memory test skips [kernphys, first)
 */
#define FBSD_KERNBASE            0xffffffff80000000ULL
/*
 * The physical address of the kernel image.
 *
 * It is not MAXPAGESIZE (0x1000): the console does not map the whole low
 * memory (the direct map of the kernel has a hole at [0x680000, 0x700000)
 * and the kernel map stops at 1 MiB), and the loader has to write the
 * image and to zero its bss.  The image goes right after the hole, which
 * the console maps.
 *
 * It has to match the kernphys of the linker script of the kernel
 * (hostbuild/ldscript.gnu of the FreeBSD tree).
 */
#define FBSD_KERNPHYS            0x700000ULL
#define FBSD_KERNLOAD_RELOC      0x200000ULL
#define FBSD_KERNPHYS_RELOC      0x800000ULL
#define FBSD_PAGE_SIZE           0x1000ULL
#define FBSD_PAGE_MASK           (FBSD_PAGE_SIZE - 1)

/* The identity window the loader may use (4 GiB, the DMAP minimum). */
#define FBSD_IDENTITY_LIMIT      0x100000000ULL

/*
 * The FreeBSD kernel image lives in the low memory (at 0x700000 for 9.3 or
 * relocated to 0x800000 for 12+/15+), so everything the loader allocates in
 * Orbis kernel memory has to stay above this address.
 */
#define FBSD_IMAGE_LIMIT         0x4000000ULL
#define FBSD_PT_HIGH_LIMIT       0x7e000000ULL

/*
 * Page table indices, sys/amd64/include/pmap.h:139-144
 *
 *   PML4PML4I = 256   recursive mapping (not needed here)
 *   KPML4I    = 511   kernel virtual address slot (KERNBASE lives here)
 *   DMPML4I   = 508   direct map slot (rounddown(511 - 2, 2))
 *   KPDPI     = 510   PDP index of the kernel slot (kernbase at -2GB)
 */
#define FBSD_PML4_KVA            511
#define FBSD_PML4_DMAP           508
#define FBSD_PML4_DMAP2          509
#define FBSD_PDP_KVA             510

/* Page table entry bits (same values as x86.h). */
#define FBSD_PG_V                (1ULL << 0)
#define FBSD_PG_RW               (1ULL << 1)
#define FBSD_PG_U                (1ULL << 2)
#define FBSD_PG_PS               (1ULL << 7)

/*
 * The kernel reserves room for its boot stack and its per-CPU data right
 * behind the memory the loader hands over:
 *
 *   sys/amd64/amd64/machdep.c:1687-1691  thread0.td_kstack = physfree + KERNBASE
 *   sys/amd64/amd64/machdep.c:1736-1737  dpcpu_init(physfree + KERNBASE)
 *   sys/amd64/include/param.h:121         KSTACK_PAGES = 4
 *
 * "physfree" (the "first" argument of getmemsize()) is kernend + kstack0_sz
 * + DPCPU_SIZE.  DPCPU_SIZE is a build time value (the size of the
 * set_pcpu section rounded up to a page), so a generous constant is used
 * here; the loader simply maps a bit more than it needs.
 */
#define FBSD_KERNEL_RESERVE      0x10000ULL   /* 64 KiB (FreeBSD 9.3) */
#define FBSD_STAGING_SLOP        0x800000ULL  /* 8 MiB (FreeBSD 12+/15+) */

/*
 * Preload metadata, sys/sys/linker.h and sys/amd64/include/metadata.h
 */
#define FBSD_MODINFO_END         0x0000
#define FBSD_MODINFO_NAME        0x0001
#define FBSD_MODINFO_TYPE        0x0002
#define FBSD_MODINFO_ADDR        0x0003
#define FBSD_MODINFO_SIZE        0x0004
#define FBSD_MODINFO_METADATA    0x8000
#define FBSD_MODINFOMD_ENVP      0x0006
#define FBSD_MODINFOMD_HOWTO     0x0007
#define FBSD_MODINFOMD_SMAP      0x1001

/* Boothowto bits, sys/sys/reboot.h:52 */
#define FBSD_RB_VERBOSE          0x800

/*
 * SMAP entry types, sys/amd64/include/pc/bios.h
 */
#define FBSD_SMAP_MEMORY         1
#define FBSD_SMAP_RESERVED       2
#define FBSD_SMAP_ACPI_RECLAIM   3
#define FBSD_SMAP_ACPI_NVS       4

/* struct bios_smap, sys/amd64/include/pc/bios.h (packed). */
struct fbsd_bios_smap {
    u64 base;
    u64 length;
    u32 type;
} __attribute__((packed));

#define FBSD_MAX_SEGMENTS        16
#define FBSD_SMAP_MAX            32

/*
 * PS4 8 GiB unified GDDR5 high-memory split above the 2 GiB PCIe MMIO hole:
 *
 *   [0x0000000000, 0x0080000000)  ~2.0 GiB low GDDR5 (always FreeBSD RAM)
 *   [0x0080000000, 0x0100000000)   2.0 GiB PCIe / MMIO hole (reserved)
 *   [0x0100000000, 0x027f000000)  ~6.0 GiB (6128 MiB) high GDDR5 split between
 *                                 GPU VRAM (at 0x100000000) and optional high
 *                                 FreeBSD RAM above VRAM.
 *
 * Default ps4.vram_gb=6 keeps ~2 GiB usable RAM for FreeBSD and reserves all
 * 6128 MiB of high GDDR5 for the GPU.  Setting ps4.vram_gb=1..5 in env.txt
 * exposes the remaining high GDDR5 as usable FreeBSD system RAM.
 */
#define FBSD_VRAM_BASE           0x0100000000ULL
#define FBSD_HIGH_RAM_TOTAL      0x017f000000ULL   /* 6128 MiB */
#define FBSD_MIN_VRAM_GB         1
#define FBSD_MAX_VRAM_GB         6
#define FBSD_DEFAULT_VRAM_GB     6

struct fbsd_segment {
    u64 vaddr;
    u64 paddr;
    u64 offset;
    u64 filesz;
    u64 memsz;
    u32 flags;
};

struct fbsd_elf_info {
    u64 entry;               /* ELF entry point (virtual address)      */
    u64 load_vaddr;          /* lowest PT_LOAD virtual address         */
    u64 load_paddr;          /* lowest PT_LOAD physical address        */
    u64 image_end;           /* end of the last PT_LOAD (physical)     */
    u64 image_size;          /* ELF file size in bytes                 */
    u64 reloc_delta;         /* PA - (VA - KERNBASE) when relocated    */
    int relocated;           /* 1 if KERNLOAD=2M relocated to 8M       */
    int nseg;
    struct fbsd_segment seg[FBSD_MAX_SEGMENTS];
};

/* Growable output buffer used by the metadata and environment writers. */
struct fbsd_buf {
    u8 *buf;
    size_t size;
    size_t used;
    int error;
};

/* Physical page table description. */
struct fbsd_pagetables {
    u64 base_phys;           /* physical address of the PML4 (CR3)    */
    u64 pml4_phys;
    u64 idpdp_phys;          /* identity PDP, PML4[0] and the DMAP    */
    u64 kpdp_phys;           /* kernel PDP, PML4[511]                  */
    u64 kpd_phys;            /* kernel PD, PDP[510]                   */
    u64 first;               /* physical range covered by the KVA map */
};

/*
 * The physical layout the loader hands to the kernel.
 *
 *   image      the kernel image, at its ELF program header addresses
 *   scratch    one page with the GDT, the thunk and its stack
 *   env        the environment block
 *   meta       the preload metadata
 *   kernend    the physical address the kernel may allocate at
 *   first      kernend plus the room the kernel needs for its boot stack
 *              and its per-CPU data
 */
struct fbsd_layout {
    u64 image_paddr;
    u64 image_end;
    u64 scratch_paddr;
    u64 stack_paddr;
    u64 env_paddr;
    u64 meta_paddr;
    u64 kernend;
    u64 first;
    u64 kernphys;            /* 0 for 1:1 KVA (9.3); 2M-aligned PA for 15 */
    u64 modulep_arg;         /* modulep value passed on btext stack    */
    u64 kernend_arg;         /* physfree value passed on btext stack   */
    u64 envp_arg;            /* MODINFOMD_ENVP value in metadata       */
    u64 modinfo_addr;        /* MODINFO_ADDR value in metadata         */
    u64 modinfo_size;        /* MODINFO_SIZE value in metadata         */
};

/*
 * fbsd_metadata_size() - the size of the metadata block for a memory map
 * with that many entries.
 */
size_t fbsd_metadata_size(size_t smap_count);

/*
 * fbsd_plan_layout() - compute the physical layout of the boot state.
 *
 * The image comes first, then the page with the GDT and the thunk (the
 * loader makes it executable, so it cannot be the page of the stack: the
 * kernel of the console refuses a page that is writable and executable at
 * the same time), then the page of the stack, then the environment block
 * and the metadata.
 */
int fbsd_plan_layout(const struct fbsd_elf_info *elf, size_t smap_count,
                     size_t env_size, struct fbsd_layout *out);

/*
 * fbsd_parse_elf() - validate an ELF64 kernel image and collect its
 * PT_LOAD segments.  Returns 0 on success, -1 on a malformed image.
 */
int fbsd_parse_elf(const void *image, size_t image_size,
                   struct fbsd_elf_info *out);

/*
 * fbsd_place_image() - copy every PT_LOAD of the image to its physical
 * address (p_vaddr - KERNBASE) and zero the bss tail.  "phys" points at
 * physical address 0.
 */
int fbsd_place_image(void *phys, const void *image, size_t image_size,
                     const struct fbsd_elf_info *elf);

/*
 * fbsd_parse_vram_gb() - parse "ps4.vram_gb=<1..6>" from env.txt text,
 * clamping to [FBSD_MIN_VRAM_GB, FBSD_MAX_VRAM_GB] and defaulting to
 * FBSD_DEFAULT_VRAM_GB.
 */
int fbsd_parse_vram_gb(const char *env_text, size_t env_len);

/*
 * fbsd_vram_size_bytes() - return the GPU VRAM carve-out size in bytes for
 * a given vram_gb setting (1..6).
 */
u64 fbsd_vram_size_bytes(int vram_gb);

/*
 * fbsd_build_smap_vram() - fill in the PS4 8 GiB GDDR5 memory map with the
 * requested GPU VRAM reservation (1..6 GiB) and return the entry count.
 */
size_t fbsd_build_smap_vram(struct fbsd_bios_smap *smap, size_t max_entries,
                            int vram_gb);

/*
 * fbsd_build_smap() - fill in the default PS4 memory map (FBSD_DEFAULT_VRAM_GB)
 * and return the number of entries written.
 */
size_t fbsd_build_smap(struct fbsd_bios_smap *smap, size_t max_entries);

/*
 * fbsd_build_env() - the kernel environment block.  NUL separated
 * "name=value" strings terminated by one extra NUL, see
 * sys/kern/kern_environment.c:572 and
 * sys/boot/userboot/userboot/bootinfo.c:172.
 */
void fbsd_buf_init(struct fbsd_buf *b, void *buf, size_t size);
void fbsd_buf_put(struct fbsd_buf *b, const void *data, size_t len);
void fbsd_buf_put_str(struct fbsd_buf *b, const char *s);
void fbsd_env_add(struct fbsd_buf *b, const char *name, const char *value);
void fbsd_env_finish(struct fbsd_buf *b);

/*
 * fbsd_build_metadata() - emit the preload metadata block.
 *
 *   image_phys physical address of the kernel image
 *   image_size size of the kernel image
 *   env_phys   physical address of the environment block
 *   howto      boothowto value
 *   smap       the memory map
 */
void fbsd_build_metadata(struct fbsd_buf *b, u64 image_phys, u64 image_size,
                         u64 env_phys, u32 howto,
                         const struct fbsd_bios_smap *smap, size_t smap_count);

/*
 * fbsd_build_pagetables() - build the page tables the FreeBSD kernel runs
 * on.  "mem" points at the table memory, "base_phys" is its physical
 * address.  "dmap_pml4i" is the PML4 slot the direct map lives in (the
 * loader itself runs from it).  The layout is:
 *
 *   +0x0000  PML4
 *   +0x1000  identity PDP (four 1 GiB pages, PML4[0] and the DMAP slots)
 *   +0x2000  kernel PDP (PML4[511])
 *   +0x3000  kernel PD (PDP[510], 2 MiB pages covering [0, first))
 *   +0x4000  optional PD for the transition stub (when outside PDP[510])
 *   +0x5000  optional PT for the transition stub (4 KiB page)
 */
#define FBSD_PT_PAGES 6
int fbsd_build_pagetables(void *mem, u64 base_phys, u64 first,
                          u64 dmap_pml4i, u64 extra_va, u64 extra_phys,
                          struct fbsd_pagetables *out);
int fbsd_build_pagetables_reloc(void *mem, u64 base_phys, u64 kernphys,
                                u64 first, u64 dmap_pml4i, u64 extra_va,
                                u64 extra_phys, struct fbsd_pagetables *out);

/* Number of 2 MiB pages needed to cover [0, first). */
u64 fbsd_pd_count(u64 first);

#endif /* FBSD_BOOT_H */
