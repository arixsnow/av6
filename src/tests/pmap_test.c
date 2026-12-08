/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Test suite for user page tables and the boot identity map.
 */

#include <arch/arm64.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/pmap.h>
#include <arch/sysreg.h>
#include <sys/types.h>
#include <tests/ktest.h>
#include <vm/kalloc.h>

#define PAR_F 0x1UL /* the address did not translate */

extern char stext[];

/* The L3 entry for va, or 0 if the walk stops early. */
static pte_t leaf_entry(const pte_t *table, uintptr va)
{
    const uint64 index[] = {L0X(va), L1X(va), L2X(va)};

    for (int i = 0; i < 3; i++) {
        if ((table[index[i]] & PTE_VALID) == 0) {
            return 0;
        }
        table = (const pte_t *)PA_TO_KVA(PTE_ADDR(table[index[i]]));
    }

    return table[L3X(va)];
}

static uint64 translate(uintptr va)
{
    asm volatile("at s1e1r, %0" : : "r"(va));
    isb();

    return read_sysreg(par_el1);
}

static void user_pages_are_nonglobal(struct ktest *t)
{
    struct kpage_list free = {NULL};
    pte_t *parent, *child;

    parent = uvmcreate();
    child = uvmcreate();
    KTEST_ASSERT(t, parent != NULL && child != NULL);

    KTEST_EXPECT_EQ(t, uvmalloc(parent, 0, PGSIZE, &free), (uint64)PGSIZE);
    KTEST_EXPECT_EQ(t, uvmcopy(parent, child, PGSIZE), 0);

    KTEST_EXPECT_NE(t, leaf_entry(parent, USER_BASE) & PTE_NG, 0UL);
    KTEST_EXPECT_NE(t, leaf_entry(child, USER_BASE) & PTE_NG, 0UL);

    uvmfree(parent);
    uvmfree(child);
}
KTEST_CASE(user_pages_are_nonglobal);

static void boot_map_is_retired(struct ktest *t)
{
    KTEST_EXPECT_EQ(t, translate((uintptr)stext) & PAR_F, 0UL);
    KTEST_EXPECT_EQ(t, translate(KVA_TO_PA(stext)) & PAR_F, PAR_F);
}
KTEST_CASE(boot_map_is_retired);
