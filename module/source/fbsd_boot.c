/*
 * fbsd_boot.c - FreeBSD amd64 boot state for the PS4 loader
 *
 * Free of any Orbis dependency: this translation unit is compiled both
 * into the kernel module and into the host side unit tests.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#include "fbsd_boot.h"
#include "fbsd_string.h"

#define EI_NIDENT       16
#define ET_EXEC         2
#define EM_X86_64       62
#define PT_LOAD         1

#define ELFCLASS64      2
#define ELFDATA2LSB     1
#define EV_CURRENT      1

struct fbsd_elf64_ehdr {
    u8 e_ident[EI_NIDENT];
    u16 e_type;
    u16 e_machine;
    u32 e_version;
    u64 e_entry;
    u64 e_phoff;
    u64 e_shoff;
    u32 e_flags;
    u16 e_ehsize;
    u16 e_phentsize;
    u16 e_phnum;
    u16 e_shentsize;
    u16 e_shnum;
    u16 e_shstrndx;
};

struct fbsd_elf64_phdr {
    u32 p_type;
    u32 p_flags;
    u64 p_offset;
    u64 p_vaddr;
    u64 p_paddr;
    u64 p_filesz;
    u64 p_memsz;
    u64 p_align;
};

__attribute__((unused))
static u64 roundup_u64(u64 v, u64 align)
{
    return (v + align - 1) & ~(align - 1);
}

/*
 * fbsd_parse_elf()
 *
 * The FreeBSD kernel is an ET_EXEC image linked at KERNBASE, so every
 * PT_LOAD has to live at KERNBASE + <physical address>.  The kernel maps
 * [0, first) itself at KERNBASE + <physical address>
 * (sys/amd64/amd64/pmap.c:553-558), so the physical address of a segment
 * is simply p_vaddr - KERNBASE and it has to fit into the 4 GiB window
 * the loader identity maps.
 */
int fbsd_parse_elf(const void *image, size_t image_size,
                   struct fbsd_elf_info *out)
{
    const struct fbsd_elf64_ehdr *ehdr = image;
    const struct fbsd_elf64_phdr *phdr;
    u64 load_vaddr = ~0ULL;
    u64 load_paddr = ~0ULL;
    u64 image_end = 0;
    int nseg = 0;
    int i;

    if (image == NULL || out == NULL)
        return -1;
    if (image_size < sizeof(*ehdr))
        return -1;

    if (ehdr->e_ident[0] != 0x7f || ehdr->e_ident[1] != 'E' ||
        ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F')
        return -1;
    if (ehdr->e_ident[4] != ELFCLASS64 || ehdr->e_ident[5] != ELFDATA2LSB)
        return -1;
    if (ehdr->e_ident[6] != EV_CURRENT)
        return -1;
    if (ehdr->e_type != ET_EXEC || ehdr->e_machine != EM_X86_64)
        return -1;
    if (ehdr->e_phentsize != sizeof(struct fbsd_elf64_phdr))
        return -1;
    if (ehdr->e_phnum == 0 || ehdr->e_phnum > FBSD_MAX_SEGMENTS)
        return -1;
    if (ehdr->e_phoff > image_size ||
        ehdr->e_phnum > (image_size - ehdr->e_phoff) / ehdr->e_phentsize)
        return -1;

    fbsd_memset(out, 0, sizeof(*out));

    phdr = (const void *)((const u8 *)image + ehdr->e_phoff);
    for (i = 0; i < ehdr->e_phnum; i++) {
        u64 paddr;

        if (phdr[i].p_type != PT_LOAD)
            continue;
        if (phdr[i].p_memsz == 0)
            continue;
        if (phdr[i].p_vaddr < FBSD_KERNBASE)
            return -1;
        paddr = phdr[i].p_vaddr - FBSD_KERNBASE;
        /* The whole segment has to fit into the identity window. */
        if (paddr > FBSD_IDENTITY_LIMIT ||
            phdr[i].p_memsz > FBSD_IDENTITY_LIMIT - paddr)
            return -1;
        if (phdr[i].p_filesz > phdr[i].p_memsz)
            return -1;
        if (phdr[i].p_offset > image_size ||
            phdr[i].p_filesz > image_size - phdr[i].p_offset)
            return -1;

        out->seg[nseg].vaddr = phdr[i].p_vaddr;
        out->seg[nseg].paddr = paddr;
        out->seg[nseg].offset = phdr[i].p_offset;
        out->seg[nseg].filesz = phdr[i].p_filesz;
        out->seg[nseg].memsz = phdr[i].p_memsz;
        out->seg[nseg].flags = phdr[i].p_flags;
        nseg++;

        if (phdr[i].p_vaddr < load_vaddr)
            load_vaddr = phdr[i].p_vaddr;
        if (paddr < load_paddr)
            load_paddr = paddr;
        if (paddr + phdr[i].p_memsz > image_end)
            image_end = paddr + phdr[i].p_memsz;
    }

    if (nseg == 0)
        return -1;

    out->entry = ehdr->e_entry;
    out->load_vaddr = load_vaddr;
    out->load_paddr = load_paddr;
    out->image_end = image_end;
    out->image_size = image_size;
    out->nseg = nseg;

    /*
     * Modern FreeBSD amd64 kernels (12+/15+) link at KERNLOAD = 2 MiB and
     * support arbitrary 2 MiB-aligned physical relocation via amd64_loadaddr().
     * Relocate them to FBSD_KERNPHYS_RELOC (8 MiB) so they sit cleanly above
     * the PS4 Orbis DMAP holes at [0x400000, 0x480000) and [0x680000, 0x700000).
     */
    if (load_paddr == FBSD_KERNLOAD_RELOC) {
        u64 delta = FBSD_KERNPHYS_RELOC - FBSD_KERNLOAD_RELOC;

        if (image_end > FBSD_IDENTITY_LIMIT - delta)
            return -1;
        for (i = 0; i < nseg; i++)
            out->seg[i].paddr += delta;
        out->load_paddr = FBSD_KERNPHYS_RELOC;
        out->image_end = image_end + delta;
        out->reloc_delta = delta;
        out->relocated = 1;
    }

    /* The entry point has to be inside one of the loaded segments. */
    for (i = 0; i < nseg; i++) {
        if (out->entry >= out->seg[i].vaddr &&
            out->entry < out->seg[i].vaddr + out->seg[i].memsz)
            return 0;
    }

    return -1;
}

/*
 * fbsd_place_image()
 *
 * Copy the file part of every segment to its physical address and zero
 * the rest of the segment (the bss tail).
 */
int fbsd_place_image(void *phys, const void *image, size_t image_size,
                     const struct fbsd_elf_info *elf)
{
    u8 *base = phys;
    int i;

    if (phys == NULL || image == NULL || elf == NULL)
        return -1;
    if (elf->image_size != image_size)
        return -1;

    for (i = 0; i < elf->nseg; i++) {
        const struct fbsd_segment *s = &elf->seg[i];

        if (s->paddr + s->memsz > FBSD_IDENTITY_LIMIT)
            return -1;
        if (s->offset + s->filesz > image_size)
            return -1;
        fbsd_memcpy(base + s->paddr, (const u8 *)image + s->offset, s->filesz);
        if (s->memsz > s->filesz)
            fbsd_memset(base + s->paddr + s->filesz, 0, s->memsz - s->filesz);
    }

    return 0;
}

/*
 * fbsd_vram_size_bytes() - return the GPU VRAM reservation size in bytes for
 * vram_gb (clamped to 1..6).  vram_gb == 6 reserves the entire 6128 MiB high
 * GDDR5 region (leaving ~2 GiB low RAM for FreeBSD).
 */
u64 fbsd_vram_size_bytes(int vram_gb)
{
    if (vram_gb < FBSD_MIN_VRAM_GB)
        vram_gb = FBSD_MIN_VRAM_GB;
    if (vram_gb >= FBSD_MAX_VRAM_GB)
        return FBSD_HIGH_RAM_TOTAL;
    return ((u64)vram_gb) << 30;
}

/*
 * fbsd_parse_vram_gb() - extract "ps4.vram_gb=<N>" from env.txt text.
 */
int fbsd_parse_vram_gb(const char *env_text, size_t env_len)
{
    static const char key[] = "ps4.vram_gb=";
    const size_t key_len = sizeof(key) - 1;
    const char *p = env_text;
    size_t left = env_len;
    int result = FBSD_DEFAULT_VRAM_GB;

    while (p != NULL && left > 0) {
        size_t linelen = 0;
        size_t consumed;
        size_t start = 0;

        while (linelen < left && p[linelen] != '\n')
            linelen++;
        consumed = (linelen < left) ? linelen + 1 : left;

        while (linelen > 0 && (p[linelen - 1] == '\r' ||
                               p[linelen - 1] == ' ' ||
                               p[linelen - 1] == '\t'))
            linelen--;
        while (start < linelen && (p[start] == ' ' || p[start] == '\t'))
            start++;

        if (linelen - start > key_len &&
            fbsd_memcmp(p + start, key, key_len) == 0) {
            size_t pos = start + key_len;
            int val = 0;
            int digits = 0;

            while (pos < linelen && p[pos] >= '0' && p[pos] <= '9') {
                if (val < 100)
                    val = val * 10 + (p[pos] - '0');
                digits++;
                pos++;
            }
            if (digits > 0 && pos == linelen) {
                if (val < FBSD_MIN_VRAM_GB)
                    val = FBSD_MIN_VRAM_GB;
                if (val > FBSD_MAX_VRAM_GB)
                    val = FBSD_MAX_VRAM_GB;
                result = val;
            }
        }

        p += consumed;
        left -= consumed;
    }

    return result;
}

/*
 * fbsd_build_smap_vram()
 *
 * Full PS4 8 GiB unified GDDR5 memory map (matching ps4-kexec's hardware map):
 *
 *  - Low 2 GiB [0x0000000000, 0x0080000000): ~2046 MiB usable FreeBSD RAM,
 *    preserving the console firmware / Orbis DMAP holes ([0x400000, 0x480000),
 *    [0x680000, 0x700000)) and ACPI tables, and reclaiming [0x7f000000,
 *    0x80000000) (16 MiB) once the GPU aperture is moved to 0x100000000.
 *  - PCIe / MMIO hole [0x0080000000, 0x0100000000): 2 GiB RESERVED.
 *  - High GDDR5 [0x0100000000, 0x027f000000) (6128 MiB):
 *      - [0x0100000000, 0x0100000000 + vram_size): RESERVED for GPU VRAM
 *      - [0x0100000000 + vram_size, 0x027f000000): usable FreeBSD RAM
 *        (empty when vram_gb == 6).
 */
size_t fbsd_build_smap_vram(struct fbsd_bios_smap *smap, size_t max_entries,
                            int vram_gb)
{
    static const struct {
        u64 base;
        u64 length;
        u32 type;
    } low_map[] = {
        { 0x0000000000ULL, 0x0000008000ULL, FBSD_SMAP_MEMORY       },
        { 0x0000008000ULL, 0x0000078000ULL, FBSD_SMAP_RESERVED     },
        { 0x0000080000ULL, 0x000001a000ULL, FBSD_SMAP_MEMORY       },
        { 0x000009a000ULL, 0x0000026000ULL, FBSD_SMAP_RESERVED     },
        { 0x00000e0000ULL, 0x0000010000ULL, FBSD_SMAP_ACPI_RECLAIM },
        { 0x0000100000ULL, 0x0000300000ULL, FBSD_SMAP_MEMORY       },
        { 0x0000400000ULL, 0x0000080000ULL, FBSD_SMAP_RESERVED     },
        { 0x0000480000ULL, 0x0000200000ULL, FBSD_SMAP_MEMORY       },
        { 0x0000680000ULL, 0x0000080000ULL, FBSD_SMAP_RESERVED     },
        { 0x0000700000ULL, 0x007e8e8000ULL, FBSD_SMAP_MEMORY       },
        { 0x007efe8000ULL, 0x0000008000ULL, FBSD_SMAP_ACPI_NVS     },
        { 0x007eff0000ULL, 0x0000010000ULL, FBSD_SMAP_ACPI_RECLAIM },
        { 0x007f000000ULL, 0x0001000000ULL, FBSD_SMAP_MEMORY       },
        { 0x0080000000ULL, 0x0080000000ULL, FBSD_SMAP_RESERVED     },
    };
    size_t low_n = sizeof(low_map) / sizeof(low_map[0]);
    size_t n = 0;
    size_t i;
    u64 vram_size;

    if (smap == NULL)
        return 0;

    for (i = 0; i < low_n && n < max_entries; i++) {
        smap[n].base = low_map[i].base;
        smap[n].length = low_map[i].length;
        smap[n].type = low_map[i].type;
        n++;
    }

    vram_size = fbsd_vram_size_bytes(vram_gb);
    if (n < max_entries) {
        smap[n].base = FBSD_VRAM_BASE;
        smap[n].length = vram_size;
        smap[n].type = FBSD_SMAP_RESERVED;
        n++;
    }

    if (vram_size < FBSD_HIGH_RAM_TOTAL && n < max_entries) {
        smap[n].base = FBSD_VRAM_BASE + vram_size;
        smap[n].length = FBSD_HIGH_RAM_TOTAL - vram_size;
        smap[n].type = FBSD_SMAP_MEMORY;
        n++;
    }

    return n;
}

size_t fbsd_build_smap(struct fbsd_bios_smap *smap, size_t max_entries)
{
    return fbsd_build_smap_vram(smap, max_entries, FBSD_DEFAULT_VRAM_GB);
}

/*
 * Buffer helpers.
 */
void fbsd_buf_init(struct fbsd_buf *b, void *buf, size_t size)
{
    b->buf = buf;
    b->size = size;
    b->used = 0;
    b->error = 0;
}

void fbsd_buf_put(struct fbsd_buf *b, const void *data, size_t len)
{
    if (b->error)
        return;
    if (b->used + len > b->size) {
        b->error = 1;
        return;
    }
    if (len)
        fbsd_memcpy(b->buf + b->used, data, len);
    b->used += len;
}

/*
 * A metadata field is {u32 type, u32 len, data[len]} and the next field
 * starts at roundup(8 + len, 8), see sys/kern/subr_module.c:76-194 and
 * the MOD_* macros in sys/boot/sparc64/loader/metadata.c:218-262.
 */
static void md_field(struct fbsd_buf *b, u32 type, const void *data, u32 len)
{
    u32 hdr[2];

    hdr[0] = type;
    hdr[1] = len;
    fbsd_buf_put(b, hdr, sizeof(hdr));
    fbsd_buf_put(b, data, len);
    /* pad the field out to an 8 byte boundary */
    while (b->used & 7)
        fbsd_buf_put(b, "\0", 1);
}

static void md_str(struct fbsd_buf *b, u32 type, const char *s)
{
    md_field(b, type, s, (u32)fbsd_strlen(s) + 1);
}

static void md_u32(struct fbsd_buf *b, u32 type, u32 v)
{
    md_field(b, type, &v, sizeof(v));
}

static void md_u64(struct fbsd_buf *b, u32 type, u64 v)
{
    md_field(b, type, &v, sizeof(v));
}

void fbsd_env_add(struct fbsd_buf *b, const char *name, const char *value)
{
    fbsd_buf_put_str(b, name);
    fbsd_buf_put(b, "=", 1);
    if (value != NULL)
        fbsd_buf_put_str(b, value);
    fbsd_buf_put(b, "\0", 1);
}

void fbsd_env_finish(struct fbsd_buf *b)
{
    /* the environment is terminated by one extra NUL */
    fbsd_buf_put(b, "\0", 1);
}

void fbsd_buf_put_str(struct fbsd_buf *b, const char *s)
{
    fbsd_buf_put(b, s, fbsd_strlen(s));
}

/*
 * fbsd_build_metadata()
 *
 * The field order matters: MODINFO_NAME has to come first and
 * MODINFO_TYPE has to follow it, because the kernel looks the module up
 * by type (sys/amd64/amd64/machdep.c:1701-1703) and preload_search_info()
 * stops at the next MODINFO_NAME field.
 */
void fbsd_build_metadata(struct fbsd_buf *b, u64 image_phys, u64 image_size,
                         u64 env_phys, u32 howto,
                         const struct fbsd_bios_smap *smap, size_t smap_count)
{
    u32 end[2];

    md_str(b, FBSD_MODINFO_NAME, "kernel");
    md_str(b, FBSD_MODINFO_TYPE, "elf kernel");
    md_u64(b, FBSD_MODINFO_ADDR, image_phys);
    md_u64(b, FBSD_MODINFO_SIZE, image_size);
    md_u32(b, FBSD_MODINFO_METADATA | FBSD_MODINFOMD_HOWTO, howto);
    md_u64(b, FBSD_MODINFO_METADATA | FBSD_MODINFOMD_ENVP, env_phys);
    md_field(b, FBSD_MODINFO_METADATA | FBSD_MODINFOMD_SMAP, smap,
             (u32)(smap_count * sizeof(struct fbsd_bios_smap)));

    end[0] = FBSD_MODINFO_END;
    end[1] = 0;
    fbsd_buf_put(b, end, sizeof(end));
}

/*
 * fbsd_pd_count() - number of 2 MiB pages needed to cover [0, first).
 */
u64 fbsd_pd_count(u64 first)
{
    return (first + 0x1fffffULL) >> 21;
}

/*
 * fbsd_metadata_size() - the size of the metadata block.
 *
 * Every field is {u32 type, u32 len, data[len]} and the next field starts
 * at roundup(8 + len, 8), see sys/kern/subr_module.c:76-194.
 */
size_t fbsd_metadata_size(size_t smap_count)
{
    size_t size = 0;

    /* MODINFO_NAME "kernel" */
    size += 8 + roundup_u64(fbsd_strlen("kernel") + 1, 8);
    /* MODINFO_TYPE "elf kernel" */
    size += 8 + roundup_u64(fbsd_strlen("elf kernel") + 1, 8);
    /* MODINFO_ADDR */
    size += 8 + roundup_u64(sizeof(u64), 8);
    /* MODINFO_SIZE */
    size += 8 + roundup_u64(sizeof(u64), 8);
    /* MODINFOMD_HOWTO */
    size += 8 + roundup_u64(sizeof(u32), 8);
    /* MODINFOMD_ENVP */
    size += 8 + roundup_u64(sizeof(u64), 8);
    /* MODINFOMD_SMAP */
    size += 8 + roundup_u64(smap_count * sizeof(struct fbsd_bios_smap), 8);
    /* the end marker */
    size += 8;

    return size;
}

/*
 * fbsd_plan_layout() - the physical layout of the boot state.
 *
 * The image comes first (it has to be at kernphys), then one scratch page
 * with the GDT, the thunk and its stack, then the environment block and
 * the metadata.  Everything stays below "first" so that the kernel does
 * not scribble over it during the memory test
 * (sys/amd64/amd64/machdep.c:1540).
 */
int fbsd_plan_layout(const struct fbsd_elf_info *elf, size_t smap_count,
                     size_t env_size, struct fbsd_layout *out)
{
    u64 scratch, stack, env, meta, kernend;

    if (elf == NULL || out == NULL)
        return -1;

    scratch = (elf->image_end + FBSD_PAGE_MASK) & ~FBSD_PAGE_MASK;
    stack = scratch + FBSD_PAGE_SIZE;
    env = stack + FBSD_PAGE_SIZE;
    meta = (env + env_size + FBSD_PAGE_MASK) & ~FBSD_PAGE_MASK;
    kernend = (meta + fbsd_metadata_size(smap_count) + FBSD_PAGE_MASK) &
              ~FBSD_PAGE_MASK;

    out->image_paddr = elf->load_paddr;
    out->image_end = elf->image_end;
    out->scratch_paddr = scratch;
    out->stack_paddr = stack;
    out->env_paddr = env;
    out->meta_paddr = meta;
    out->kernend = kernend;

    if (elf->relocated) {
        out->first = kernend + FBSD_STAGING_SLOP;
        out->kernphys = elf->load_paddr;
        out->modulep_arg = (meta - elf->load_paddr) + FBSD_KERNLOAD_RELOC;
        out->kernend_arg = kernend - elf->load_paddr;
        out->envp_arg = (env - elf->load_paddr) + FBSD_KERNLOAD_RELOC;
        out->modinfo_addr = FBSD_KERNLOAD_RELOC;
        out->modinfo_size = elf->image_end - elf->load_paddr;
    } else {
        out->first = kernend + FBSD_KERNEL_RESERVE;
        out->kernphys = 0;
        out->modulep_arg = meta;
        out->kernend_arg = kernend;
        out->envp_arg = env;
        out->modinfo_addr = elf->load_paddr;
        out->modinfo_size = elf->image_size;
    }

    if (out->first > FBSD_IDENTITY_LIMIT)
        return -1;

    return 0;
}

/*
 * fbsd_build_pagetables()
 *
 * The FreeBSD kernel expects three things from the loader:
 *
 *  - the kernel image, the metadata and the environment to be reachable
 *    at KERNBASE + <physical address>, which is what the KVA slot
 *    (PML4[511] -> PDP[510] -> PD) provides with 2 MiB pages,
 *  - physical memory to be writable by physical address while
 *    pmap_bootstrap() builds its own tables (the identity slot PML4[0]),
 *  - the direct map (PML4[508]) to stay usable, the loader itself runs
 *    from it.
 */
int fbsd_build_pagetables_reloc(void *mem, u64 base_phys, u64 kernphys,
                                u64 first, u64 dmap_pml4i, u64 extra_va,
                                u64 extra_phys, struct fbsd_pagetables *out)
{
    u8 *base = mem;
    u64 *pml4;
    u64 *idpdp;
    u64 *kpdp;
    u64 *kpd;
    u64 *extra_pd;
    u64 *extra_pt;
    u64 extra_pd_phys;
    u64 extra_pt_phys;
    u64 npd;
    u64 i;

    if (mem == NULL || out == NULL)
        return -1;

    pml4 = (u64 *)(base + 0x0000);
    idpdp = (u64 *)(base + 0x1000);
    kpdp = (u64 *)(base + 0x2000);
    kpd = (u64 *)(base + 0x3000);
    extra_pd = (u64 *)(base + 0x4000);
    extra_pt = (u64 *)(base + 0x5000);

    extra_pd_phys = base_phys + 0x4000;
    extra_pt_phys = base_phys + 0x5000;

    fbsd_memset(base, 0, FBSD_PT_PAGES * FBSD_PAGE_SIZE);

    out->base_phys = base_phys;
    out->pml4_phys = base_phys;
    out->idpdp_phys = base_phys + 0x1000;
    out->kpdp_phys = base_phys + 0x2000;
    out->kpd_phys = base_phys + 0x3000;
    out->first = first;

    /* PML4[0]: identity map of the low 4 GiB. */
    pml4[0] = out->idpdp_phys | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U;
    /*
     * PML4[508]/[509]: the FreeBSD direct map (DMAP_MIN_ADDRESS is
     * KVADDR(508, 0, 0, 0), sys/amd64/include/vmparam.h:168).  The
     * loader runs from the direct map, so it has to keep working after
     * the CR3 switch; the slot the loader actually runs from is mapped
     * as well.
     */
    pml4[FBSD_PML4_DMAP] = out->idpdp_phys | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U;
    pml4[FBSD_PML4_DMAP2] = out->idpdp_phys | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U;
    if (dmap_pml4i < 512 && dmap_pml4i != FBSD_PML4_KVA)
        pml4[dmap_pml4i] = out->idpdp_phys | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U;
    /* PML4[511]: the kernel virtual address slot. */
    pml4[FBSD_PML4_KVA] = out->kpdp_phys | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U;

    /* Four 1 GiB identity pages. */
    for (i = 0; i < 4; i++)
        idpdp[i] = (i << 30) | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U | FBSD_PG_PS;

    /* PDP[510] is the kernel slot: KERNBASE == KVADDR(511, 510, 0, 0). */
    kpdp[FBSD_PDP_KVA] = out->kpd_phys | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_U;

    if (kernphys != 0) {
        /*
         * FreeBSD 12+/15+ relocated KVA mapping (matches loader.efi):
         *   kpd[0] maps PA 0 (compat hole at KERNBASE)
         *   kpd[1..] maps [kernphys, first) starting at KERNSTART (KERNBASE+2M)
         * amd64_loadaddr() reads kpd[1] to discover kernphys.
         */
        if ((kernphys & 0x1fffffULL) != 0 || first <= kernphys)
            return -1;
        npd = 1 + fbsd_pd_count(first - kernphys);
        if (npd > 512)
            return -1;
        kpd[0] = FBSD_PG_RW | FBSD_PG_V | FBSD_PG_PS;
        for (i = 1; i < npd; i++)
            kpd[i] = (kernphys + ((i - 1) << 21)) |
                     FBSD_PG_RW | FBSD_PG_V | FBSD_PG_PS;
    } else {
        /* 2 MiB identity pages covering [0, first) for FreeBSD 9.3. */
        npd = fbsd_pd_count(first);
        if (npd > 512)
            return -1;
        for (i = 0; i < npd; i++)
            kpd[i] = (i << 21) | FBSD_PG_RW | FBSD_PG_V | FBSD_PG_PS;
    }

    /*
     * One more page for the stub of the text of the kernel of the console
     * that changes the CR3: it has to be mapped at the same virtual address
     * before and after the change, so that the instruction following
     * "mov cr3, rdi" can be fetched.
     *
     * Because the Orbis kernel is KASLR-relocated (e.g. into PDP[511] at
     * 0xffffffffc8xxxxxx on FW 12.00), we map extra_va -> extra_phys using a
     * 4 KiB PT (and an extra PD when extra_va is outside PDP[510]).
     */
    if (extra_va && extra_phys) {
        u64 pml4i = (extra_va >> 39) & 511;
        u64 pdpi = (extra_va >> 30) & 511;
        u64 pdi = (extra_va >> 21) & 511;
        u64 pti = (extra_va >> 12) & 511;

        if (pml4i != FBSD_PML4_KVA)
            return -1;

        if (pdpi == FBSD_PDP_KVA) {
            if (pdi < npd)
                return -1;   /* it would collide with the boot state */
            kpd[pdi] = extra_pt_phys | FBSD_PG_RW | FBSD_PG_V;
        } else {
            kpdp[pdpi] = extra_pd_phys | FBSD_PG_RW | FBSD_PG_V;
            extra_pd[pdi] = extra_pt_phys | FBSD_PG_RW | FBSD_PG_V;
        }

        extra_pt[pti] = (extra_phys & ~((u64)0xFFF)) | FBSD_PG_RW | FBSD_PG_V;
    }

    return 0;
}

int fbsd_build_pagetables(void *mem, u64 base_phys, u64 first,
                          u64 dmap_pml4i, u64 extra_va, u64 extra_phys,
                          struct fbsd_pagetables *out)
{
    return fbsd_build_pagetables_reloc(mem, base_phys, 0, first, dmap_pml4i,
                                       extra_va, extra_phys, out);
}
