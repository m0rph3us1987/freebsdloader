/*
 * test_metadata.c - check the preload metadata the loader produces
 *
 * The metadata is parsed with a copy of the kernel's own parser
 * (sys/kern/subr_module.c) so that the format is verified against the
 * code that will read it.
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

/*
 * A copy of the kernel's metadata parser, sys/kern/subr_module.c:76-194.
 */
static const char *preload_search_by_type(const char *type, const char *md)
{
    const char *curp, *lname;
    uint32_t *hdr;
    int next;

    curp = md;
    lname = NULL;
    for (;;) {
        hdr = (uint32_t *)(uintptr_t)curp;
        if (hdr[0] == 0 && hdr[1] == 0)
            break;

        /* remember the start of each record */
        if (hdr[0] == FBSD_MODINFO_NAME)
            lname = curp;

        /* Search for a MODINFO_TYPE field */
        if ((hdr[0] == FBSD_MODINFO_TYPE) &&
            !strcmp(type, curp + sizeof(uint32_t) * 2))
            return lname;

        /* skip to next field */
        next = sizeof(uint32_t) * 2 + hdr[1];
        next = (next + sizeof(unsigned long) - 1) & ~(sizeof(unsigned long) - 1);
        curp += next;
    }
    return NULL;
}

static const char *preload_search_info(const char *mod, int inf)
{
    const char *curp;
    uint32_t *hdr;
    uint32_t type = 0;
    int next;

    curp = mod;
    for (;;) {
        hdr = (uint32_t *)(uintptr_t)curp;
        /* end of module data? */
        if (hdr[0] == 0 && hdr[1] == 0)
            break;
        if (type == 0) {
            type = hdr[0];
        } else {
            if (hdr[0] == type)
                break;
        }

        /* Attribute match? Return pointer to data. */
        if (hdr[0] == (uint32_t)inf)
            return curp + (sizeof(uint32_t) * 2);

        /* skip to next field */
        next = sizeof(uint32_t) * 2 + hdr[1];
        next = (next + sizeof(unsigned long) - 1) & ~(sizeof(unsigned long) - 1);
        curp += next;
    }
    return NULL;
}

/* A copy of MD_FETCH, sys/sys/linker.h:219-223. */
#define MD_FETCH(mdp, info, type) ({ \
    type *__p; \
    __p = (type *)preload_search_info((mdp), FBSD_MODINFO_METADATA | (info)); \
    __p ? *__p : 0; \
})

int main(void)
{
    static char meta[1024];
    static struct fbsd_bios_smap smap[FBSD_SMAP_MAX];
    struct fbsd_buf b;
    const char *kmdp;
    const struct fbsd_bios_smap *kernel_smap;
    uint32_t smap_size;
    uint64_t howto, envp, addr, size;
    size_t smap_count;
    const char *name;

    smap_count = fbsd_build_smap(smap, FBSD_SMAP_MAX);
    CHECK(smap_count > 0, "no smap entries");
    CHECK(smap[0].base == 0, "the first smap entry does not start at 0");

    fbsd_buf_init(&b, meta, sizeof(meta));
    fbsd_build_metadata(&b, 0x1000, 0x640000, 0x700100,
                        FBSD_RB_VERBOSE, smap, smap_count);
    CHECK(!b.error, "the metadata does not fit");
    CHECK(b.used > 0 && b.used <= sizeof(meta), "bad metadata size %zu",
          b.used);

    /* The kernel looks the kernel module up by type ("elf kernel" in 9.3 & 15). */
    kmdp = preload_search_by_type("elf kernel", meta);
    CHECK(kmdp != NULL, "the kernel module was not found");
    if (kmdp == NULL)
        return 1;

    name = preload_search_info(kmdp, FBSD_MODINFO_NAME);
    CHECK(name != NULL && !strcmp(name, "kernel"),
          "the module name is wrong");

    howto = MD_FETCH(kmdp, FBSD_MODINFOMD_HOWTO, uint32_t);
    CHECK(howto == FBSD_RB_VERBOSE, "bad boothowto %llu",
          (unsigned long long)howto);

    envp = MD_FETCH(kmdp, FBSD_MODINFOMD_ENVP, uint64_t);
    CHECK(envp == 0x700100, "bad envp %llx", (unsigned long long)envp);

    addr = *(const uint64_t *)(const void *)
        preload_search_info(kmdp, FBSD_MODINFO_ADDR);
    CHECK(addr == 0x1000, "bad module address %llx",
          (unsigned long long)addr);

    size = *(const uint64_t *)(const void *)
        preload_search_info(kmdp, FBSD_MODINFO_SIZE);
    CHECK(size == 0x640000, "bad module size %llx", (unsigned long long)size);

    kernel_smap = (const struct fbsd_bios_smap *)
        preload_search_info(kmdp, FBSD_MODINFO_METADATA | FBSD_MODINFOMD_SMAP);
    CHECK(kernel_smap != NULL, "the smap was not found");
    if (kernel_smap == NULL)
        return 1;

    /*
     * The kernel reads the size of the smap from the length field that
     * precedes the data, sys/amd64/amd64/machdep.c:1420-1423.
     */
    smap_size = *(const uint32_t *)((const u8 *)kernel_smap - sizeof(uint32_t));
    CHECK(smap_size == smap_count * sizeof(struct fbsd_bios_smap),
          "bad smap size %u (expected %zu)", smap_size,
          smap_count * sizeof(struct fbsd_bios_smap));

    CHECK(kernel_smap[0].base == 0,
          "the smap the kernel sees does not start at 0");
    CHECK(kernel_smap[0].type == FBSD_SMAP_MEMORY,
          "the first smap entry is not memory");
    CHECK(memcmp(kernel_smap, smap, smap_size) == 0,
          "the smap does not match");

    /* The end marker must be there. */
    {
        const u32 *end = (const u32 *)(const void *)(meta + b.used - 8);
        CHECK(end[0] == 0 && end[1] == 0, "the metadata has no end marker");
    }

    /* Verify env.txt ps4.vram_gb parser (defaults, comments, clamping). */
    {
        const char *env_default = "# comment\nvfs.root.mountfrom=ext2fs:/dev/md0\n";
        const char *env_2gb = "# PS4 RAM split\n  ps4.vram_gb=2  \r\n";
        const char *env_clamp_lo = "ps4.vram_gb=0\n";
        const char *env_clamp_hi = "ps4.vram_gb=9\n";
        const char *env_commented = "# ps4.vram_gb=1\n";

        CHECK(fbsd_parse_vram_gb(NULL, 0) == FBSD_DEFAULT_VRAM_GB,
              "NULL env did not default to %d", FBSD_DEFAULT_VRAM_GB);
        CHECK(fbsd_parse_vram_gb(env_default, strlen(env_default)) ==
              FBSD_DEFAULT_VRAM_GB, "missing key did not default");
        CHECK(fbsd_parse_vram_gb(env_2gb, strlen(env_2gb)) == 2,
              "failed to parse ps4.vram_gb=2");
        CHECK(fbsd_parse_vram_gb(env_clamp_lo, strlen(env_clamp_lo)) ==
              FBSD_MIN_VRAM_GB, "failed to clamp low vram_gb");
        CHECK(fbsd_parse_vram_gb(env_clamp_hi, strlen(env_clamp_hi)) ==
              FBSD_MAX_VRAM_GB, "failed to clamp high vram_gb");
        CHECK(fbsd_parse_vram_gb(env_commented, strlen(env_commented)) ==
              FBSD_DEFAULT_VRAM_GB, "commented ps4.vram_gb should be ignored");
    }

    /* Verify 8 GiB GDDR5 SMAP layout across all valid ps4.vram_gb (1..6). */
    for (int vgb = FBSD_MIN_VRAM_GB; vgb <= FBSD_MAX_VRAM_GB; vgb++) {
        struct fbsd_bios_smap vmap[FBSD_SMAP_MAX];
        size_t vn = fbsd_build_smap_vram(vmap, FBSD_SMAP_MAX, vgb);
        u64 expected_vram = fbsd_vram_size_bytes(vgb);
        u64 expected_high = FBSD_HIGH_RAM_TOTAL - expected_vram;
        u64 total_mem = 0;
        int saw_vram = 0;
        int saw_high = 0;

        CHECK(vn >= 15 && vn <= FBSD_SMAP_MAX,
              "unexpected smap count %zu for vram_gb=%d", vn, vgb);

        /* Entries must be strictly non-overlapping and ascending. */
        for (size_t i = 0; i < vn; i++) {
            CHECK(vmap[i].length > 0, "zero-length smap entry %zu", i);
            if (i > 0) {
                CHECK(vmap[i].base >= vmap[i - 1].base + vmap[i - 1].length,
                      "overlapping smap entries %zu and %zu for vram_gb=%d",
                      i - 1, i, vgb);
            }
            if (vmap[i].type == FBSD_SMAP_MEMORY)
                total_mem += vmap[i].length;
            if (vmap[i].base == FBSD_VRAM_BASE &&
                vmap[i].type == FBSD_SMAP_RESERVED &&
                vmap[i].length == expected_vram)
                saw_vram = 1;
            if (expected_high > 0 &&
                vmap[i].base == FBSD_VRAM_BASE + expected_vram &&
                vmap[i].type == FBSD_SMAP_MEMORY &&
                vmap[i].length == expected_high)
                saw_high = 1;
        }

        CHECK(saw_vram, "missing VRAM reservation for vram_gb=%d", vgb);
        if (expected_high > 0) {
            CHECK(saw_high, "missing high RAM entry for vram_gb=%d", vgb);
        } else {
            CHECK(!saw_high, "unexpected high RAM entry for vram_gb=%d", vgb);
        }

        /* Low usable RAM should be ~2046 MiB + expected_high. */
        CHECK(total_mem > (2040ULL << 20) + expected_high &&
              total_mem < (2050ULL << 20) + expected_high,
              "unexpected total RAM 0x%llx for vram_gb=%d",
              (unsigned long long)total_mem, vgb);

        /* Verify metadata encoding fits into the 1024-byte BSS buffer. */
        fbsd_buf_init(&b, meta, sizeof(meta));
        fbsd_build_metadata(&b, 0x700000, 0x900000, 0x1002000,
                            FBSD_RB_VERBOSE, vmap, vn);
        CHECK(!b.error && b.used == fbsd_metadata_size(vn),
              "metadata build failed for vram_gb=%d (used=%zu)", vgb, b.used);
    }

    if (failures == 0)
        printf("test_metadata: OK\n");
    return failures ? 1 : 0;
}
