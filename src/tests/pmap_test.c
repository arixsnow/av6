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
#include <vm/physmem.h>

SYSREG_READER(par_el1)
SYSREG_READER(ttbr1_el1)

#define PAR_F         0x1UL /* the address did not translate */
#define PAR_PA(par)   ((par) & 0x0000FFFFFFFFF000UL)
#define PAR_ATTR(par) ((par) >> 56)

extern char stext[], etext[], erodata[];
extern pte_t idmap_l0[TABLE_ENTRIES];

/* What TTBR1 maps at an address. entry is 0 if nothing is mapped there. */
struct leaf {
    uintptr va;  /* first address the entry covers */
    uint64 size; /* bytes it covers */
    pte_t entry;
    int level;
    uintptr table[4]; /* PA of each table the walk read */
};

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
    __asm__ volatile("at s1e1r, %0" : : "r"(va));
    isb();

    return read_par_el1();
}

static uint64 translate_write(uintptr va)
{
    __asm__ volatile("at s1e1w, %0" : : "r"(va));
    isb();

    return read_par_el1();
}

static struct leaf kernel_leaf(uintptr va)
{
    const int shift[] = {L0_SHIFT, L1_SHIFT, L2_SHIFT, L3_SHIFT};
    struct leaf l = {0};
    const pte_t *table;
    uintptr pa;
    pte_t e;

    pa = PTE_ADDR(read_ttbr1_el1());

    for (int i = 0; i < 4; i++) {
        table = (const pte_t *)PA_TO_KVA(pa);
        e = table[(va >> shift[i]) & (TABLE_ENTRIES - 1)];

        l.table[i] = pa;
        l.level = i;
        l.size = 1UL << shift[i];

        if ((e & PTE_VALID) == 0) {
            break;
        }

        if (i == 3 || (e & PTE_TABLE) == 0) {
            l.entry = e;
            break;
        }

        pa = PTE_ADDR(e);
    }

    l.va = va & ~(l.size - 1);
    return l;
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

/* What a table maps: valid entries, and the last one of them */
static int count_entries(const pte_t *table, pte_t *last)
{
    int n = 0;

    for (int i = 0; i < TABLE_ENTRIES; i++) {
        if ((table[i] & PTE_VALID) != 0) {
            *last = table[i];
            n++;
        }
    }

    return n;
}

/* The boot map holds the pages of the image, up to the first 2 MB. */
static void boot_map_is_image(struct ktest *t)
{
    uint64 pages = ((uintptr)end - IMAGE_BASE) / PGSIZE;
    const pte_t *table = idmap_l0;
    pte_t entry = 0;

    if (pages > TABLE_ENTRIES) {
        pages = TABLE_ENTRIES;
    }

    for (int level = 0; level < 3; level++) {
        KTEST_ASSERT_EQ(t, count_entries(table, &entry), 1);
        KTEST_ASSERT(t, (entry & PTE_TABLE) != 0);
        table = (const pte_t *)PA_TO_KVA(PTE_ADDR(entry));
    }

    KTEST_EXPECT_EQ(t, (uint64)count_entries(table, &entry), pages);
    KTEST_EXPECT_EQ(t, PTE_ADDR(table[0]), image_phys);
    KTEST_EXPECT_EQ(t, PTE_ADDR(entry), image_phys + (pages - 1) * PGSIZE);
}
KTEST_CASE(boot_map_is_image);

static void image_load_address(struct ktest *t)
{
    uint64 par = translate((uintptr)stext);

    KTEST_EXPECT_EQ(t, (uintptr)stext, IMAGE_BASE);
    KTEST_EXPECT_EQ(t, image_phys & (BLOCK_SIZE_2M - 1), 0UL);
    KTEST_EXPECT_EQ(t, par & PAR_F, 0UL);
    KTEST_EXPECT_EQ(t, PAR_PA(par), image_phys);
    KTEST_EXPECT_EQ(t, PAR_PA(translate((uintptr)erodata)),
        IMAGE_TO_PA(erodata));
}
KTEST_CASE(image_load_address);

static void pa_in_image_end(struct ktest *t)
{
    KTEST_EXPECT(t, !pa_in_image(image_phys - 1));
    KTEST_EXPECT(t, pa_in_image(image_phys));
    KTEST_EXPECT(t, pa_in_image(IMAGE_TO_PA(end) - 1));
    KTEST_EXPECT(t, !pa_in_image(IMAGE_TO_PA(end)));
}
KTEST_CASE(pa_in_image_end);

static void image_permissions(struct ktest *t)
{
    struct leaf text = kernel_leaf((uintptr)stext);

    KTEST_EXPECT_EQ(t, translate_write((uintptr)stext) & PAR_F, PAR_F);
    KTEST_EXPECT_EQ(t, translate_write((uintptr)etext) & PAR_F, PAR_F);
    KTEST_EXPECT_EQ(t, translate_write((uintptr)erodata) & PAR_F, 0UL);

    KTEST_EXPECT_EQ(t, text.level, 3);
    KTEST_EXPECT_EQ(t, text.entry & PTE_PXN, 0UL);
    KTEST_EXPECT_NE(t, kernel_leaf((uintptr)etext).entry & PTE_PXN, 0UL);
    KTEST_EXPECT_NE(t, kernel_leaf((uintptr)erodata).entry & PTE_PXN, 0UL);
}
KTEST_CASE(image_permissions);

static void dmap_no_exec(struct ktest *t)
{
    struct leaf l = kernel_leaf(PA_TO_KVA(image_phys));

    KTEST_ASSERT(t, l.entry != 0);
    KTEST_EXPECT_EQ(t, l.level, 3);
    KTEST_EXPECT_NE(t, l.entry & PTE_PXN, 0UL);
}
KTEST_CASE(dmap_no_exec);

static void mapro_is_read_only(struct ktest *t)
{
    uintptr va = (uintptr)mapro(image_phys + 0x18, 4);

    KTEST_EXPECT_EQ(t, va & (PGSIZE - 1), 0x18UL);
    KTEST_EXPECT_EQ(t, PAR_PA(translate(va)), image_phys);
    KTEST_EXPECT_EQ(t, translate_write(va) & PAR_F, PAR_F);
    KTEST_EXPECT_NE(t, kernel_leaf(va).entry & PTE_PXN, 0UL);
}
KTEST_CASE(mapro_is_read_only);

/* The mapping window maps no RAM but the device tree and the image. */
static void physmem_alloc_excluded(struct ktest *t)
{
    struct leaf l;
    uintptr va;
    int tables = 0, pages = 0;

    KTEST_EXPECT(t, physmem_seg(0) == NULL);
    KTEST_EXPECT(t, physmem_seg(image_phys) == NULL);
    KTEST_EXPECT(t, physmem_seg(IMAGE_TO_PA(end) - 1) == NULL);

    for (int i = 0; i < vm_phys_nsegs; i++) {
        va = (uintptr)vm_phys_segs[i].first_page;
        KTEST_EXPECT(t, physmem_seg(KVA_TO_PA(va)) == NULL);
    }

    for (va = KERN_BASE; va < KERN_BASE + DMAP_SIZE; va = l.va + l.size) {
        l = kernel_leaf(va);
        for (int i = 0; i <= l.level; i++) {
            tables += physmem_seg(l.table[i]) != NULL;
        }
    }
    KTEST_EXPECT_EQ(t, tables, 0);

    for (va = KMAP_BASE; va < KMAP_END; va = l.va + l.size) {
        l = kernel_leaf(va);
        pages += l.entry != 0 && physmem_seg(PTE_ADDR(l.entry)) != NULL;
    }
    KTEST_EXPECT_EQ(t, pages, 0);
}
KTEST_CASE(physmem_alloc_excluded);

static uint64 shared_bytes(const struct region *a, const struct region *b)
{
    uint64 start = (a->addr > b->addr) ? a->addr : b->addr;
    uint64 stop = (a->addr + a->size < b->addr + b->size) ? a->addr + a->size
                                                          : b->addr + b->size;

    return (start < stop) ? stop - start : 0;
}

/* Bytes of a range that are RAM, without the no-map regions */
static uint64 mappable(const struct region *range)
{
    struct region bank, nomap, part;
    uint64 size = 0;

    for (int i = 0; physmem_bank(i, &bank); i++) {
        part.size = shared_bytes(range, &bank);
        part.addr = (range->addr > bank.addr) ? range->addr : bank.addr;
        size += part.size;

        for (int j = 0; physmem_nomap(j, &nomap); j++) {
            size -= shared_bytes(&part, &nomap);
        }
    }

    return size;
}

static void nomap_unused(struct ktest *t)
{
    struct region r;
    uint64 pa;
    int free = 0, mapped = 0;

    if (!physmem_nomap(0, &r)) {
        KTEST_SKIP(t, "needs a no-map region, see RESERVE");
    }

    for (int i = 0; physmem_nomap(i, &r); i++) {
        for (pa = r.addr; pa < r.addr + r.size; pa += PGSIZE) {
            free += physmem_seg(pa) != NULL;
            mapped += (translate(PA_TO_KVA(pa)) & PAR_F) == 0;
        }
    }

    KTEST_EXPECT_EQ(t, free, 0);
    KTEST_EXPECT_EQ(t, mapped, 0);
}
KTEST_CASE(nomap_unused);

static void dmap_matches_ram(struct ktest *t)
{
    const pte_t bits = PTE_ATTRINDX(7) | PTE_PXN | PTE_UXN;
    const pte_t want = PTE_ATTRINDX(MT_NORMAL) | PTE_PXN | PTE_UXN;
    const struct region all = {0, DMAP_SIZE};
    struct region range;
    struct leaf l;
    uint64 mapped = 0;
    uintptr va;
    int wrong = 0;

    for (va = KERN_BASE; va < KERN_BASE + DMAP_SIZE; va = l.va + l.size) {
        l = kernel_leaf(va);
        if (l.entry == 0) {
            continue;
        }

        range.addr = l.va - KERN_BASE;
        range.size = l.size;
        mapped += l.size;
        wrong += PTE_ADDR(l.entry) != range.addr
            || mappable(&range) != l.size
            || (l.entry & bits) != want;
    }

    KTEST_EXPECT_EQ(t, wrong, 0);
    KTEST_EXPECT_EQ(t, mapped, mappable(&all));
}
KTEST_CASE(dmap_matches_ram);

static void kernel_exec_mappings(struct ktest *t)
{
    uintptr start = (uintptr)stext, stop = (uintptr)etext, va;
    struct leaf l;
    uint64 size = 0;
    int wrong = 0;

    /* Past the last table entry, va wraps to 0. */
    for (va = KERN_BASE; va != 0; va = l.va + l.size) {
        l = kernel_leaf(va);
        if (l.entry == 0 || (l.entry & PTE_PXN) != 0) {
            continue;
        }

        size += l.size;
        wrong += l.va < start || l.va + l.size > stop;
    }

    KTEST_EXPECT_EQ(t, wrong, 0);
    KTEST_EXPECT_EQ(t, size, stop - start);
}
KTEST_CASE(kernel_exec_mappings);

/* Needs a debug build. */
static void panic_wrong_address(struct ktest *t)
{
    ktest_expect_output(t,
        "KVA_TO_PA: 0xffff800000000000 is not in the direct map");

    ktest_note(t, "converted to %#lx", KVA_TO_PA(IMAGE_BASE));
}
KTEST_SCENARIO(panic_wrong_address);

static void mapdev_page_offset(struct ktest *t)
{
    struct mmio_region r = {.pa = platform.uart.pa + 0x18, .size = 4};
    uintptr va = (uintptr)mapdev(&r);
    uint64 par = translate_write(va);

    KTEST_EXPECT_EQ(t, va & (PGSIZE - 1), r.pa & (PGSIZE - 1));
    KTEST_EXPECT_EQ(t, par & PAR_F, 0UL);
    KTEST_EXPECT_EQ(t, PAR_PA(par), PGROUNDDW(r.pa));
    KTEST_EXPECT_EQ(t, PAR_ATTR(par), (uint64)MAIR_DEVICE_nGnRE);
}
KTEST_CASE(mapdev_page_offset);

/* Only translated, never accessed: no device sits at this address. */
static void mapdev_block_nonposted(struct ktest *t)
{
    struct mmio_region r = {
        .pa = (100UL << 40) + BLOCK_SIZE_2M - PGSIZE,
        .size = BLOCK_SIZE_2M + 2UL * PGSIZE,
        .nonposted = true,
    };
    uintptr va = (uintptr)mapdev(&r);
    uintptr last = va + r.size - 1;

    KTEST_EXPECT_EQ(t, kernel_leaf(va).level, 3);
    KTEST_EXPECT_EQ(t, kernel_leaf(va + PGSIZE).level, 2);
    KTEST_EXPECT_EQ(t, kernel_leaf(last).level, 3);

    KTEST_EXPECT_EQ(t, PAR_PA(translate(va)), r.pa);
    KTEST_EXPECT_EQ(t, PAR_PA(translate(va + PGSIZE)), r.pa + PGSIZE);
    KTEST_EXPECT_EQ(t, PAR_PA(translate(last)), PGROUNDDW(r.pa + r.size - 1));

    KTEST_EXPECT_EQ(t, PAR_ATTR(translate(va)), (uint64)MAIR_DEVICE_nGnRnE);
    KTEST_EXPECT_EQ(t, PAR_ATTR(translate(va + PGSIZE)),
        (uint64)MAIR_DEVICE_nGnRnE);
}
KTEST_CASE(mapdev_block_nonposted);
