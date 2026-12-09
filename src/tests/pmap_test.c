/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Test suite for the kernel and user translation tables.
 */

#include <arch/arm64.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/platform.h>
#include <arch/pmap.h>
#include <arch/sysreg.h>
#include <sys/types.h>
#include <tests/ktest.h>
#include <vm/kalloc.h>

#define PAR_F         0x1UL /* the address did not translate */
#define PAR_PA(par)   ((par) & 0x0000FFFFFFFFF000UL)
#define PAR_ATTR(par) ((par) >> 56)

extern char _head[], stext[], etext[], erodata[];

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

static uint64 translate_write(uintptr va)
{
    asm volatile("at s1e1w, %0" : : "r"(va));
    isb();

    return read_sysreg(par_el1);
}

/* The block or page entry TTBR1 uses for va, and its level; 0 if none. */
static pte_t kernel_leaf(uintptr va, int *level)
{
    const int shift[] = {L0_SHIFT, L1_SHIFT, L2_SHIFT, L3_SHIFT};
    const pte_t *table;
    pte_t e;

    table = (const pte_t *)PA_TO_KVA(PTE_ADDR(read_sysreg(ttbr1_el1)));

    for (int i = 0; i < 4; i++) {
        e = table[(va >> shift[i]) & (TABLE_ENTRIES - 1)];
        if ((e & PTE_VALID) == 0) {
            return 0;
        }

        if (i == 3 || (e & PTE_TABLE) == 0) {
            *level = i;
            return e;
        }

        table = (const pte_t *)PA_TO_KVA(PTE_ADDR(e));
    }

    return 0;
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
    KTEST_EXPECT_EQ(t, translate(IMAGE_TO_PA(stext)) & PAR_F, PAR_F);
}
KTEST_CASE(boot_map_is_retired);

static void image_window_maps_the_load_address(struct ktest *t)
{
    uint64 par = translate((uintptr)_head);

    KTEST_EXPECT_EQ(t, (uintptr)_head, IMAGE_BASE);
    KTEST_EXPECT_EQ(t, image_phys & (BLOCK_SIZE_2M - 1), 0UL);
    KTEST_EXPECT_EQ(t, par & PAR_F, 0UL);
    KTEST_EXPECT_EQ(t, PAR_PA(par), image_phys);
    KTEST_EXPECT_EQ(t, PAR_PA(translate((uintptr)erodata)),
        IMAGE_TO_PA(erodata));
}
KTEST_CASE(image_window_maps_the_load_address);

static void image_sections_have_their_permissions(struct ktest *t)
{
    int level = -1;

    KTEST_EXPECT_EQ(t, translate_write((uintptr)stext) & PAR_F, PAR_F);
    KTEST_EXPECT_EQ(t, translate_write((uintptr)etext) & PAR_F, PAR_F);
    KTEST_EXPECT_EQ(t, translate_write((uintptr)erodata) & PAR_F, 0UL);

    KTEST_EXPECT_EQ(t, kernel_leaf((uintptr)stext, &level) & PTE_PXN, 0UL);
    KTEST_EXPECT_EQ(t, level, 3);
    KTEST_EXPECT_NE(t, kernel_leaf((uintptr)etext, &level) & PTE_PXN, 0UL);
    KTEST_EXPECT_NE(t, kernel_leaf((uintptr)erodata, &level) & PTE_PXN, 0UL);
}
KTEST_CASE(image_sections_have_their_permissions);

static void direct_map_is_not_executable(struct ktest *t)
{
    int level = -1;
    pte_t e = kernel_leaf(PA_TO_KVA(image_phys), &level);

    KTEST_ASSERT(t, e != 0);
    KTEST_EXPECT_EQ(t, level, 3);
    KTEST_EXPECT_NE(t, e & PTE_PXN, 0UL);
}
KTEST_CASE(direct_map_is_not_executable);

static void mapro_is_read_only(struct ktest *t)
{
    uintptr va = (uintptr)mapro(image_phys + 0x18, 4);
    int level = -1;

    KTEST_EXPECT_EQ(t, va & (PGSIZE - 1), 0x18UL);
    KTEST_EXPECT_EQ(t, PAR_PA(translate(va)), image_phys);
    KTEST_EXPECT_EQ(t, translate_write(va) & PAR_F, PAR_F);
    KTEST_EXPECT_NE(t, kernel_leaf(va, &level) & PTE_PXN, 0UL);
}
KTEST_CASE(mapro_is_read_only);

static void mapdev_keeps_the_page_offset(struct ktest *t)
{
    uintptr pa = platform.uart_base + 0x18;
    uintptr va = (uintptr)mapdev(pa, 4);
    uint64 par = translate_write(va);

    KTEST_EXPECT_EQ(t, va & (PGSIZE - 1), pa & (PGSIZE - 1));
    KTEST_EXPECT_EQ(t, par & PAR_F, 0UL);
    KTEST_EXPECT_EQ(t, PAR_PA(par), PGROUNDDW(pa));
    KTEST_EXPECT_EQ(t, PAR_ATTR(par), (uint64)MAIR_DEVICE_nGnRnE);
}
KTEST_CASE(mapdev_keeps_the_page_offset);
