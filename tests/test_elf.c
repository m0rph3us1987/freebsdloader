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

#include "../source/fbsd_boot.h"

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
#define PHYS_SIZE  (32 * 1024 * 1024)

int main(int argc, char **argv)
{
    static u8 image[16 * 1024 * 1024];
    static u8 phys[PHYS_SIZE];
    struct fbsd_elf_info elf;
    FILE *f;
    size_t size;
    u64 first;
    int i;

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

    printf("entry %llx, %d segments, load vaddr %llx, load paddr %llx, "
           "image end %llx\n",
           (unsigned long long)elf.entry, elf.nseg,
           (unsigned long long)elf.load_vaddr,
           (unsigned long long)elf.load_paddr,
           (unsigned long long)elf.image_end);

    /* The kernel image has to start at kernphys (ldscript.amd64:9). */
    CHECK(elf.load_paddr == FBSD_KERNPHYS,
          "the kernel does not load at %llx (got %llx)",
          (unsigned long long)FBSD_KERNPHYS,
          (unsigned long long)elf.load_paddr);

    /* Every segment has to fit into the 4 GiB identity window. */
    for (i = 0; i < elf.nseg; i++) {
        const struct fbsd_segment *s = &elf.seg[i];

        CHECK(s->vaddr >= FBSD_KERNBASE,
              "segment %d is not linked at KERNBASE", i);
        CHECK(s->vaddr - FBSD_KERNBASE == s->paddr,
              "segment %d has a broken physical address", i);
        CHECK(s->paddr + s->memsz < FBSD_IDENTITY_LIMIT,
              "segment %d does not fit into the identity window", i);
        CHECK(s->memsz >= s->filesz, "segment %d has a broken size", i);
    }

    /* The segments have to fit into the memory the loader hands over. */
    first = (elf.image_end + FBSD_PAGE_MASK) & ~FBSD_PAGE_MASK;
    CHECK(first > FBSD_KERNPHYS, "the kernel image is empty");
    CHECK(first <= PHYS_SIZE, "the kernel image does not fit into the "
          "physical memory window");
    for (i = 0; i < elf.nseg; i++)
        CHECK(elf.seg[i].paddr >= FBSD_KERNPHYS &&
              elf.seg[i].paddr + elf.seg[i].memsz <= first,
              "segment %d is outside of [0x1000, first)", i);

    /* The entry point has to be inside the first segment. */
    CHECK(elf.entry >= elf.seg[0].vaddr &&
          elf.entry < elf.seg[0].vaddr + elf.seg[0].memsz,
          "the entry point is not inside the first segment");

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

        CHECK(layout.image_paddr == FBSD_KERNPHYS,
              "the image does not start at kernphys");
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
        /* The kernel stack and the per-CPU data are behind kernend. */
        CHECK(layout.first - layout.kernend >= FBSD_KERNEL_RESERVE,
              "the kernel stack is not reserved");
    }

    if (failures == 0)
        printf("test_elf: OK\n");
    return failures ? 1 : 0;
}
