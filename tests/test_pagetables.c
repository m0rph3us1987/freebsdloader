/*
 * test_pagetables.c - check the page tables the loader builds
 *
 * The FreeBSD kernel expects:
 *   - the kernel image, the metadata and the environment to be reachable
 *     at KERNBASE + <physical address>,
 *   - physical memory to be writable by physical address while
 *     pmap_bootstrap() builds its own tables,
 *   - the direct map to stay usable.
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

#define PML4_ENT(addr)  (*(u64 *)((u8 *)(addr) + 8 * FBSD_PML4_KVA))
#define PDP_ENT(addr)  (*(u64 *)((u8 *)(addr) + 8 * FBSD_PDP_KVA))

int main(void)
{
    static u8 tables[FBSD_PT_PAGES * FBSD_PAGE_SIZE];
    struct fbsd_pagetables pt;
    const u64 *pml4 = (const u64 *)tables;
    const u64 *idpdp = (const u64 *)(tables + 0x1000);
    const u64 *kpdp = (const u64 *)(tables + 0x2000);
    const u64 *kpd = (const u64 *)(tables + 0x3000);
    const u64 base = 0x10000000;      /* an arbitrary physical address */
    const u64 kernend = 0x800000;     /* 8 MiB, the usual kernel size */
    const u64 first = kernend + FBSD_KERNEL_RESERVE;
    u64 npd;
    u64 i;

    memset(tables, 0xff, sizeof(tables));

    if (fbsd_build_pagetables(tables, base, first, FBSD_PML4_DMAP, 0, 0, &pt) < 0) {
        printf("FAIL: building the page tables failed\n");
        return 1;
    }

    CHECK(pt.base_phys == base, "the pml4 is at the wrong address");
    CHECK(pt.pml4_phys == base, "the pml4 is at the wrong address");
    CHECK(pt.idpdp_phys == base + 0x1000, "the identity pdp is wrong");
    CHECK(pt.kpdp_phys == base + 0x2000, "the kernel pdp is wrong");
    CHECK(pt.kpd_phys == base + 0x3000, "the kernel pd is wrong");

    /* PML4[0]: the identity map of the low 4 GiB. */
    CHECK((pml4[0] & 0xffffffffff000ULL) == pt.idpdp_phys,
          "PML4[0] is wrong");
    CHECK((pml4[0] & FBSD_PG_V) && (pml4[0] & FBSD_PG_RW) &&
          (pml4[0] & FBSD_PG_U), "PML4[0] is not usable");

    /* PML4[508]: the FreeBSD direct map. */
    CHECK((pml4[FBSD_PML4_DMAP] & 0xffffffffff000ULL) == pt.idpdp_phys,
          "PML4[%d] is wrong", FBSD_PML4_DMAP);

    /* PML4[511]: the kernel virtual address slot. */
    CHECK((pml4[FBSD_PML4_KVA] & 0xffffffffff000ULL) == pt.kpdp_phys,
          "PML4[%d] is wrong", FBSD_PML4_KVA);

    /* The identity pdp: four 1 GiB pages. */
    for (i = 0; i < 4; i++) {
        CHECK((idpdp[i] & 0xfffffffc0000000ULL) == (i << 30),
              "the identity pdp entry %llu is wrong", (unsigned long long)i);
        CHECK((idpdp[i] & FBSD_PG_PS) && (idpdp[i] & FBSD_PG_V) &&
              (idpdp[i] & FBSD_PG_RW), "the identity pdp entry %llu is not "
              "usable", (unsigned long long)i);
    }

    /* PDP[510] is the kernel slot: KERNBASE == KVADDR(511, 510, 0, 0). */
    CHECK((kpdp[FBSD_PDP_KVA] & 0xffffffffff000ULL) == pt.kpd_phys,
          "PDP[%d] is wrong", FBSD_PDP_KVA);
    CHECK(kpdp[FBSD_PDP_KVA] & FBSD_PG_V, "PDP[%d] is not valid",
          FBSD_PDP_KVA);

    /* The kernel pd: 2 MiB pages covering [0, first). */
    npd = fbsd_pd_count(first);
    CHECK(npd == 5, "the number of pd entries is wrong (%llu)",
          (unsigned long long)npd);
    for (i = 0; i < npd; i++) {
        CHECK((kpd[i] & 0xfffffffe00000ULL) == (i << 21),
              "the kernel pd entry %llu is wrong", (unsigned long long)i);
        CHECK((kpd[i] & FBSD_PG_PS) && (kpd[i] & FBSD_PG_V) &&
              (kpd[i] & FBSD_PG_RW), "the kernel pd entry %llu is not usable",
              (unsigned long long)i);
    }
    /* Nothing beyond "first" may be mapped. */
    CHECK((kpd[npd] & FBSD_PG_V) == 0,
          "the kernel pd maps more than [0, first)");

    /*
     * The kernel stack and the per-CPU data live behind the memory the
     * loader hands over, so they have to be covered as well.
     */
    CHECK(npd * 0x200000 >= first, "the kernel pd does not cover [0, first)");
    CHECK(kernend + FBSD_KERNEL_RESERVE <= npd * 0x200000,
          "the kernel pd does not cover the kernel stack");

    /*
     * Check that a KASLR-relocated transition stub in PDP[511]
     * (e.g. 0xffffffffc91e7fe0 on FW 12.00) is mapped at the exact 4 KiB
     * page.
     */
    {
        const u64 stub_va = 0xffffffffc91e7fe0ULL;
        const u64 stub_pa = 0x0242bfe0ULL;
        const u64 *extra_pd = (const u64 *)(tables + 0x4000);
        const u64 *extra_pt = (const u64 *)(tables + 0x5000);
        u64 pdpi = (stub_va >> 30) & 511;
        u64 pdi = (stub_va >> 21) & 511;
        u64 pti = (stub_va >> 12) & 511;

        memset(tables, 0xff, sizeof(tables));
        CHECK(fbsd_build_pagetables(tables, base, first, FBSD_PML4_DMAP,
                                    stub_va, stub_pa, &pt) == 0,
              "KASLR stub pagetable build failed");
        CHECK((kpdp[pdpi] & 0xffffffffff000ULL) == base + 0x4000 &&
              (kpdp[pdpi] & FBSD_PG_V),
              "PDP[%llu] for KASLR stub is wrong", (unsigned long long)pdpi);
        CHECK((extra_pd[pdi] & 0xffffffffff000ULL) == base + 0x5000 &&
              (extra_pd[pdi] & FBSD_PG_V),
              "PD[%llu] for KASLR stub is wrong", (unsigned long long)pdi);
        CHECK((extra_pt[pti] & 0xffffffffff000ULL) == (stub_pa & ~0xfffULL) &&
              (extra_pt[pti] & FBSD_PG_V),
              "PT[%llu] for KASLR stub is wrong", (unsigned long long)pti);
    }

    if (failures == 0)
        printf("test_pagetables: OK\n");
    return failures ? 1 : 0;
}
