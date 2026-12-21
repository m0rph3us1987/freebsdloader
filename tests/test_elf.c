/*
 * test_elf.c - check the FreeBSD kernel image the loader is given
 *
 * The real kernel.image (built with "KERNCONF=PS4 ./build_kernel.sh") is
 * parsed and the result is checked against the constraints of the
 * FreeBSD boot contract.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fbsd_boot.h"

static int failures;

#define CHECK(cond, ...) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: ", __FILE__, __LINE__); \
        printf(__VA_ARGS__); \
        printf("\n"); \
        failures++; \
    } \
} while (0)

/* The physical memory the loader hands over to the kernel. */
#define PHYS_SIZE  (64 * 1024 * 1024)

int main(int argc, char **argv)
{
    static u8 image[64 * 1024 * 1024];
    static u8 phys[PHYS_SIZE];
    struct fbsd_elf_info elf;
    FILE *f;
    size_t size;
    u64 first;
    int i, entry_ok = 0;

    if (argc < 2) {
        printf("usage: %s <kernel.image>\n", argv[0]);
        return 1;
    }

    f = fopen(argv[1], "rb");
    if (!f) {
        printf("FAIL: cannot open %s\n", argv[1]);
        return 1;
    }
    size = fread(image, 1, sizeof(image), f);
    fclose(f);
    CHECK(size > 0, "the kernel image is empty");
    CHECK(size < sizeof(image), "the kernel image is too big");

    if (fbsd_parse_elf(image, size, &elf) < 0) {
        printf("FAIL: the kernel image is not a valid ELF64 image\n");
        return 1;
    }

    printf("entry %llx, %d segments, load vaddr %llx, load paddr %llx%s, "
           "image end %llx\n",
           (unsigned long long)elf.entry, elf.nseg,
           (unsigned long long)elf.load_vaddr,
           (unsigned long long)elf.load_paddr,
           elf.relocated ? " (relocated from 0x200000)" : "",
           (unsigned long long)elf.image_end);

    /* FreeBSD 9.3 loads at FBSD_KERNPHYS (0x700000); 12+/15+ relocates to 0x800000. */
    CHECK(elf.load_paddr == FBSD_KERNPHYS ||
          (elf.relocated && elf.load_paddr == FBSD_KERNPHYS_RELOC),
          "unsupported kernel load address %llx (expected %llx or %llx)",
          (unsigned long long)elf.load_paddr,
          (unsigned long long)FBSD_KERNPHYS,
          (unsigned long long)FBSD_KERNPHYS_RELOC);

    /* Every segment has to fit into the 4 GiB identity window. */
    for (i = 0; i < elf.nseg; i++) {
        const struct fbsd_segment *s = &elf.seg[i];

        CHECK(s->vaddr >= FBSD_KERNBASE,
              "segment %d is not linked at KERNBASE", i);
        CHECK((s->vaddr - FBSD_KERNBASE) + elf.reloc_delta == s->paddr,
              "segment %d has a broken physical address", i);
        CHECK(s->paddr + s->memsz < FBSD_IDENTITY_LIMIT,
              "segment %d does not fit into the identity window", i);
        CHECK(s->memsz >= s->filesz, "segment %d has a broken size", i);
    }

    /* The segments have to fit into the memory the loader hands over. */
    first = (elf.image_end + FBSD_PAGE_MASK) & ~FBSD_PAGE_MASK;
    CHECK(first > elf.load_paddr, "the kernel image is empty");
    CHECK(first <= PHYS_SIZE, "the kernel image does not fit into the "
          "physical memory window");
    for (i = 0; i < elf.nseg; i++)
        CHECK(elf.seg[i].paddr >= elf.load_paddr &&
              elf.seg[i].paddr + elf.seg[i].memsz <= first,
              "segment %d is outside of [load_paddr, first)", i);

    /* The entry point has to be inside one of the loaded segments. */
    for (i = 0; i < elf.nseg; i++) {
        if (elf.entry >= elf.seg[i].vaddr &&
            elf.entry < elf.seg[i].vaddr + elf.seg[i].memsz)
            entry_ok = 1;
    }
    CHECK(entry_ok, "the entry point is not inside any loaded segment");

    /* Placing the image has to produce the expected bytes. */
    memset(phys, 0xa5, sizeof(phys));
    CHECK(fbsd_place_image(phys, image, size, &elf) == 0,
          "placing the image failed");
    for (i = 0; i < elf.nseg; i++) {
        const struct fbsd_segment *s = &elf.seg[i];

        CHECK(!memcmp(phys + s->paddr, image + s->offset, s->filesz),
              "segment %d was not copied correctly", i);
        if (s->memsz > s->filesz) {
            size_t j;
            for (j = s->filesz; j < s->memsz; j++)
                if (phys[s->paddr + j] != 0) {
                    CHECK(0, "segment %d was not zeroed", i);
                    break;
                }
        }
    }

    /*
     * The layout of the boot state: the image, the scratch page, the
     * environment block and the metadata must not overlap and everything
     * has to stay below "first" so that the kernel does not scribble
     * over it during the memory test.
     */
    {
        struct fbsd_layout layout;
        struct fbsd_bios_smap smap[FBSD_SMAP_MAX];
        size_t smap_count = fbsd_build_smap(smap, FBSD_SMAP_MAX);
        size_t env_size = 64;      /* "kern.timecounter.smp_tsc=1" + NULs */

        CHECK(fbsd_plan_layout(&elf, smap_count, env_size, &layout) == 0,
              "planning the layout failed");

        printf("layout: scratch %llx, stack %llx, env %llx, metadata %llx, "
               "kernend %llx, first %llx\n",
               (unsigned long long)layout.scratch_paddr,
               (unsigned long long)layout.stack_paddr,
               (unsigned long long)layout.env_paddr,
               (unsigned long long)layout.meta_paddr,
               (unsigned long long)layout.kernend,
               (unsigned long long)layout.first);

        CHECK(layout.image_paddr == elf.load_paddr,
              "the image does not start at load_paddr");
        CHECK(layout.scratch_paddr >= layout.image_end,
              "the scratch page overlaps the image");
        CHECK(layout.stack_paddr >= layout.scratch_paddr + FBSD_PAGE_SIZE,
              "the stack overlaps the scratch page");
        CHECK(layout.env_paddr >= layout.stack_paddr + FBSD_PAGE_SIZE,
              "the environment block overlaps the stack page");
        CHECK(layout.env_paddr + env_size <= layout.meta_paddr,
              "the environment block overlaps the metadata");
        CHECK(layout.meta_paddr + fbsd_metadata_size(smap_count) <=
              layout.kernend, "the metadata overlaps the kernel memory");
        CHECK(layout.kernend < layout.first,
              "the kernel memory is not below \"first\"");
        CHECK(layout.first <= FBSD_IDENTITY_LIMIT,
              "the boot state does not fit into the identity window");
        CHECK(layout.first <= PHYS_SIZE,
              "the boot state does not fit into the physical memory window");
        if (elf.relocated) {
            CHECK(layout.kernphys == FBSD_KERNPHYS_RELOC,
                  "relocated kernphys is wrong");
            CHECK(layout.first - layout.kernend >= FBSD_STAGING_SLOP,
                  "relocated staging slop is not reserved");
            CHECK(layout.kernend_arg + layout.kernphys == layout.kernend,
                  "relocated kernend_arg does not resolve to kernend");
            CHECK(layout.modulep_arg - FBSD_KERNLOAD_RELOC + layout.kernphys ==
                  layout.meta_paddr,
                  "relocated modulep_arg does not resolve to meta_paddr");
            CHECK(layout.envp_arg - FBSD_KERNLOAD_RELOC + layout.kernphys ==
                  layout.env_paddr,
                  "relocated envp_arg does not resolve to env_paddr");
            CHECK(layout.modinfo_addr == FBSD_KERNLOAD_RELOC,
                  "relocated modinfo_addr is wrong");
        } else {
            CHECK(layout.kernphys == 0, "legacy kernphys should be 0");
            /* The kernel stack and the per-CPU data are behind kernend. */
            CHECK(layout.first - layout.kernend >= FBSD_KERNEL_RESERVE,
                  "the kernel stack is not reserved");
            CHECK(layout.modulep_arg == layout.meta_paddr,
                  "legacy modulep_arg is wrong");
            CHECK(layout.kernend_arg == layout.kernend,
                  "legacy kernend_arg is wrong");
            CHECK(layout.envp_arg == layout.env_paddr,
                  "legacy envp_arg is wrong");
        }
    }

    if (failures == 0)
        printf("test_elf: OK\n");
    return failures ? 1 : 0;
}
