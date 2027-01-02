/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the page tables of the kernel and of programs
 */

#include <tests/pmap_test.h>
#include <arch/arm64.h>
#include <arch/dtb.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/platform.h>
#include <arch/pmap.h>
#include <arch/sysreg.h>
#include <sys/cdefs.h>
#include <sys/fdt.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/kalloc_test.h>
#include <tests/ktest.h>
#include <vm/kalloc.h>
#include <vm/physmem.h>

SYSREG_READER(par_el1)
SYSREG_READER(ttbr1_el1)

#define MAX_REGIONS   256
#define DESC_SIZE     16 /* sizeof(struct page) in kalloc.c */

#define PAR_F         0x1UL /* the translation failed */
#define PAR_PA(par)   ((par) & 0x0000FFFFFFFFF000UL)
#define PAR_ATTR(par) ((par) >> 56)

static const int pt_shift[] = {L0_SHIFT, L1_SHIFT, L2_SHIFT, L3_SHIFT};

extern char stext[], etext[], erodata[];
extern pte_t idmap_l0[TABLE_ENTRIES];

struct region_list {
    struct region region[MAX_REGIONS];
    int n;
};

static struct region_list owners;     /* RAM that kalloc must not use */
static struct region_list tree_banks; /* the banks in the device tree */
static struct region_list tree_nomap; /* its no-map regions */

/* What TTBR1 maps at an address. entry is 0 if nothing is mapped there. */
struct leaf {
    uintptr va;  /* first address the entry covers */
    uint64 size; /* bytes it covers */
    pte_t entry;
    int level;
    uintptr table[4]; /* PA of the table at each level */
};

pte_t leaf_entry(const pte_t *table, uintptr va)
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

/* Define a function that asks the CPU to translate an address. */
#define TRANSLATE_FN(name, op)                          \
    static uint64 name(uintptr va)                      \
    {                                                   \
        __asm__ volatile("at " #op ", %0" : : "r"(va)); \
        isb();                                          \
        return read_par_el1();                          \
    }

TRANSLATE_FN(translate, s1e1r)
TRANSLATE_FN(translate_write, s1e1w)

static struct leaf kernel_leaf(uintptr va)
{
    struct leaf l = {0};
    const pte_t *table;
    uintptr pa;
    pte_t e;

    pa = PTE_ADDR(read_ttbr1_el1());

    for (int i = 0; i < 4; i++) {
        table = (const pte_t *)PA_TO_KVA(pa);
        e = table[(va >> pt_shift[i]) & (TABLE_ENTRIES - 1)];

        l.table[i] = pa;
        l.level = i;
        l.size = 1UL << pt_shift[i];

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

/* Returns the number of valid entries. *last is the last one of them. */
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

static void user_pages_are_nonglobal(struct ktest *t)
{
    pte_t *parent, *child;

    parent = uvmcreate();
    child = uvmcreate();
    KTEST_ASSERT(t, parent != NULL && child != NULL);

    KTEST_EXPECT_EQ(t, uvmalloc(parent, 0, PGSIZE), 0);
    KTEST_EXPECT_EQ(t, uvmcopy(parent, child, PGSIZE), 0);

    KTEST_EXPECT_NE(t, leaf_entry(parent, USER_BASE) & PTE_NG, 0UL);
    KTEST_EXPECT_NE(t, leaf_entry(child, USER_BASE) & PTE_NG, 0UL);

    uvmfree(parent);
    uvmfree(child);
}
KTEST_CASE(user_pages_are_nonglobal);

static void pt_max_pages_borders(struct ktest *t)
{
    static const struct {
        uintptr start, end;
        uint64 npages;
    } range[] = {
        {0x5000, 0x5000, 0},
        {0x5000, 0x4000, 0},
        {0x5000, 0x5001, 1 + 3},
        {0x5fff, 0x6001, 2 + 3},
        {(1UL << L2_SHIFT) - 1, (1UL << L2_SHIFT) + 1, 2 + 4},
        {(1UL << L1_SHIFT) - 1, (1UL << L1_SHIFT) + 1, 2 + 5},
        {(1UL << L0_SHIFT) - 1, (1UL << L0_SHIFT) + 1, 2 + 6},
        {0, MAXUVA, (1UL << 36) + (1UL << 27) + (1UL << 18) + (1UL << 9)},
        {KSTACK_WINDOW, KSTACK_WINDOW + PGSIZE, 1 + 3},
    };

    for (uint32 i = 0; i < NELEM(range); i++) {
        KTEST_EXPECT_EQ(t, pt_max_pages(range[i].start, range[i].end),
            range[i].npages);
    }
}
KTEST_CASE(pt_max_pages_borders);

/* uvmalloc() maps all pages or none. These 2 pages need 6 tables. */
static void uvmalloc_all_or_none(struct ktest *t)
{
    const uint64 border = 1UL << L0_SHIFT; /* between two L1 tables */
    struct kpage_resv resv;
    pte_t *table, entry;
    uint64 n;

    n = free_count();
    table = uvmcreate();
    KTEST_ASSERT(t, table != NULL);

    leave_pages(&resv, 7);
    KTEST_EXPECT_EQ(t, uvmalloc(table, border - PGSIZE, border + 1), -1);
    KTEST_EXPECT_EQ(t, count_entries(table, &entry), 0);
    KTEST_EXPECT_EQ(t, free_count(), 7UL);
    kpage_unreserve(&resv);

    leave_pages(&resv, 8);
    KTEST_EXPECT_EQ(t, uvmalloc(table, border - PGSIZE, border + 1), 0);
    KTEST_EXPECT_EQ(t, free_count(), 0UL);
    kpage_unreserve(&resv);

    /* Growing inside the last page takes no memory. */
    leave_pages(&resv, 0);
    KTEST_EXPECT_EQ(t, uvmalloc(table, border + 1, border + PGSIZE), 0);
    kpage_unreserve(&resv);

    /* One more page. Its tables exist already. */
    KTEST_EXPECT_EQ(t, uvmalloc(table, border + PGSIZE, border + PGSIZE + 1),
        0);
    KTEST_EXPECT_EQ(t, free_count(), n - 10);
    KTEST_EXPECT_NE(t, leaf_entry(table, border - PGSIZE), 0UL);
    KTEST_EXPECT_NE(t, leaf_entry(table, border + PGSIZE), 0UL);
    KTEST_EXPECT_EQ(t, leaf_entry(table, border + 2UL * PGSIZE), 0UL);

    uvmfree(table);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(uvmalloc_all_or_none);

/* Returns how many pages and page tables uvmdealloc() removes. */
static uint64 shrink(pte_t *table, uint64 oldsz, uint64 newsz)
{
    struct kpage_list list = {NULL};
    uint64 n = free_count();

    uvmdealloc(table, oldsz, newsz, &list);
    kpage_free_list(&list);

    return free_count() - n;
}

/* Memory on both sides of a border between two tables of each level */
static void uvmdealloc_frees_tables(struct ktest *t)
{
    pte_t *table, entry;
    uint64 n, border;

    dirty_pages();
    n = free_count();
    table = uvmcreate();
    KTEST_ASSERT(t, table != NULL);

    /* The memory on each side of the border has its own tables below level. */
    for (int level = 0; level < 3; level++) {
        border = 1UL << pt_shift[level];
        KTEST_ASSERT_EQ(t,
            uvmalloc(table, border - 2UL * PGSIZE, border + 2UL * PGSIZE), 0);

        /* The size is still inside the last page. */
        KTEST_EXPECT_EQ(t,
            shrink(table, border + 2UL * PGSIZE, border + PGSIZE + 1), 0UL);
        KTEST_EXPECT_EQ(t,
            shrink(table, border + 2UL * PGSIZE, border + PGSIZE), 1UL);
        KTEST_EXPECT_EQ(t, leaf_entry(table, border + PGSIZE), 0UL);
        KTEST_EXPECT_NE(t, leaf_entry(table, border), 0UL);

        /* The last page, and the tables that only this page needed */
        KTEST_EXPECT_EQ(t, shrink(table, border + PGSIZE, border),
            1UL + 3 - level);
        KTEST_EXPECT_NE(t, leaf_entry(table, border - PGSIZE), 0UL);

        /* A page with a mapped page after it */
        KTEST_EXPECT_EQ(t,
            shrink(table, border - PGSIZE, border - 2UL * PGSIZE), 1UL);
        KTEST_EXPECT_NE(t, leaf_entry(table, border - PGSIZE), 0UL);

        /* Most of this range is not mapped. */
        KTEST_EXPECT_EQ(t, shrink(table, 2 * border, 0), 1UL + 3);
        KTEST_EXPECT_EQ(t, count_entries(table, &entry), 0);
    }

    uvmfree(table);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(uvmdealloc_frees_tables);

/* 5 pages that are far from each other, so that they need 9 tables */
static void uvmcopy_sparse(struct ktest *t)
{
    static const struct {
        uintptr va;
        uint64 perm;
    } user[] = {
        {PGSIZE, PAGE_USER_TEXT},
        {2UL * PGSIZE, PAGE_USER},
        {1UL << L2_SHIFT, PAGE_USER_RO},
        {1UL << L1_SHIFT, PAGE_USER},
        {MAXUVA - PGSIZE, PAGE_USER},
    };
    struct kpage_resv resv;
    pte_t *parent, *child, from, to;
    uint64 n;
    char *page;

    n = free_count();
    parent = uvmcreate();
    child = uvmcreate();
    KTEST_ASSERT(t, parent != NULL && child != NULL);
    KTEST_ASSERT(t, kpage_reserve(&resv, 14));

    for (uint32 i = 0; i < NELEM(user); i++) {
        page = kpage_take(&resv);
        memset(page, (uchar)('a' + i), PGSIZE);
        mappage(parent, user[i].va, KVA_TO_PA(page), user[i].perm, &resv);
    }
    KTEST_ASSERT_EQ(t, resv.left, 0UL);

    leave_pages(&resv, 13);
    KTEST_EXPECT_EQ(t, uvmcopy(parent, child, MAXUVA), -1);
    KTEST_EXPECT_EQ(t, count_entries(child, &to), 0);
    KTEST_EXPECT_EQ(t, free_count(), 13UL);
    kpage_unreserve(&resv);

    leave_pages(&resv, 14);
    KTEST_EXPECT_EQ(t, uvmcopy(parent, child, MAXUVA), 0);
    KTEST_EXPECT_EQ(t, free_count(), 0UL);
    kpage_unreserve(&resv);

    for (uint32 i = 0; i < NELEM(user); i++) {
        from = leaf_entry(parent, user[i].va);
        to = leaf_entry(child, user[i].va);
        KTEST_ASSERT(t, from != 0 && to != 0);
        KTEST_EXPECT_NE(t, PTE_ADDR(to), PTE_ADDR(from));
        KTEST_EXPECT_EQ(t, to - PTE_ADDR(to), user[i].perm);
        KTEST_EXPECT_MEM_EQ(t, (void *)PA_TO_KVA(PTE_ADDR(to)),
            (void *)PA_TO_KVA(PTE_ADDR(from)), PGSIZE);
    }

    uvmfree(parent);
    uvmfree(child);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(uvmcopy_sparse);

/* A stack has 4 pages. The kernel may reserve 3 more for its tables. */
static void kstack_all_or_none(struct ktest *t)
{
    const int slot = kstack_slot_alloc();
    struct kpage_resv resv;
    uint64 n;

    KTEST_ASSERT(t, slot >= 0);

    /* The tables stay when a stack is freed. */
    KTEST_ASSERT(t, kstack_alloc(slot) != 0);
    kstack_free(slot);
    n = free_count();

    leave_pages(&resv, 3);
    KTEST_EXPECT_EQ(t, kstack_alloc(slot), 0UL);
    KTEST_EXPECT_EQ(t, free_count(), 3UL);
    kpage_unreserve(&resv);

    leave_pages(&resv, 7);
    KTEST_ASSERT(t, kstack_alloc(slot) != 0);
    KTEST_EXPECT_EQ(t, free_count(), 3UL);
    kpage_unreserve(&resv);

    kstack_free(slot);
    kstack_slot_free(slot);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kstack_all_or_none);

/* The second stack of a slot has other pages than the first. */
static void kstack_slot_reuse(struct ktest *t)
{
    const int slot = kstack_slot_alloc();
    const int other = kstack_slot_alloc();
    uintptr start, top, va;
    int mapped = 0, wrong = 0;
    char *page;

    KTEST_ASSERT(t, slot >= 0 && other >= 0);
    KTEST_EXPECT_NE(t, slot, other);
    top = kstack_alloc(slot);
    KTEST_ASSERT(t, top != 0);
    start = top - (uintptr)KSTACK_PAGES * PGSIZE;

    KTEST_EXPECT_EQ(t, translate(start - 1) & PAR_F, PAR_F);

    /* Now the TLB holds the first pages. */
    memset((void *)start, 0, top - start);
    kstack_free(slot);
    for (va = start; va < top; va += PGSIZE) {
        mapped += (translate(va) & PAR_F) == 0;
    }
    KTEST_EXPECT_EQ(t, mapped, 0);

    /* Take one of the freed pages, so that the others move. */
    page = kpage_alloc();
    KTEST_ASSERT(t, page != NULL);
    KTEST_ASSERT_EQ(t, kstack_alloc(slot), top);
    for (va = start; va < top; va += PGSIZE) {
        *(volatile uint64 *)va = va;
        wrong += *(uint64 *)PA_TO_KVA(PAR_PA(translate(va))) != va;
    }
    KTEST_EXPECT_EQ(t, wrong, 0);

    kpage_free(page);
    kstack_free(slot);
    kstack_slot_free(slot);
    kstack_slot_free(other);

    /* The lowest free slot is used first. */
    KTEST_EXPECT_EQ(t, kstack_slot_alloc(), slot);
    kstack_slot_free(slot);
}
KTEST_CASE(kstack_slot_reuse);

static void boot_map_is_retired(struct ktest *t)
{
    KTEST_EXPECT_EQ(t, translate((uintptr)stext) & PAR_F, 0UL);
    KTEST_EXPECT_EQ(t, translate(IMAGE_TO_PA(stext)) & PAR_F, PAR_F);
}
KTEST_CASE(boot_map_is_retired);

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

/* Nothing but the image is mapped in the image window. */
static void image_load_address(struct ktest *t)
{
    int wrong = 0, mapped = 0;
    uintptr va;
    uint64 par;

    KTEST_EXPECT_EQ(t, (uintptr)stext, IMAGE_BASE);
    KTEST_EXPECT_EQ(t, image_phys & (BLOCK_SIZE_2M - 1), 0UL);

    for (va = IMAGE_BASE; va < (uintptr)end; va += PGSIZE) {
        par = translate(va);
        wrong += (par & PAR_F) != 0 || PAR_PA(par) != IMAGE_TO_PA(va);
    }
    KTEST_EXPECT_EQ(t, wrong, 0);

    for (; va < IMAGE_BASE + IMAGE_WINDOW_SIZE; va += PGSIZE) {
        mapped += (translate(va) & PAR_F) == 0;
    }
    KTEST_EXPECT_EQ(t, mapped, 0);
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

/* Only the pages from erodata on can be written. */
static void image_permissions(struct ktest *t)
{
    int wrong = 0;
    uintptr va;

    for (va = IMAGE_BASE; va < (uintptr)end; va += PGSIZE) {
        wrong += (translate_write(va) & PAR_F) != (va < (uintptr)erodata);
    }

    KTEST_EXPECT_EQ(t, wrong, 0);
}
KTEST_CASE(image_permissions);

static void mapro_is_read_only(struct ktest *t)
{
    uintptr va = (uintptr)mapro(image_phys + 0x18, 4);

    KTEST_EXPECT_EQ(t, va & (PGSIZE - 1), 0x18UL);
    KTEST_EXPECT_EQ(t, PAR_PA(translate(va)), image_phys);
    KTEST_EXPECT_EQ(t, translate_write(va) & PAR_F, PAR_F);
    KTEST_EXPECT_NE(t, kernel_leaf(va).entry & PTE_PXN, 0UL);
}
KTEST_CASE(mapro_is_read_only);

/*
 * The page table makes this page writable and executable. The CPU must not
 * execute it, because SCTLR_EL1.WXN is set.
 */
static void panic_exec_writable(struct ktest *t)
{
    const uint32 ret = 0xd65f03c0;
    char *page = kpage_alloc();
    uintptr va;
    pte_t *pte;

    KTEST_ASSERT(t, page != NULL);
    memcpy(page, &ret, sizeof(ret));
    icache_sync_page(page);

    va = (uintptr)mapro(KVA_TO_PA(page), PGSIZE);
    pte = (pte_t *)PA_TO_KVA(kernel_leaf(va).table[3]) + L3X(va);
    *pte = 0;
    dsb_ishst();
    tlbi_vaae1is_range(va, 1);
    *pte = KVA_TO_PA(page) | (PAGE_KERNEL & ~PTE_PXN);
    dsb_ishst();
    isb();

    ktest_expect_output(t, "PANIC (cpu0): instruction abort");
    ((void (*)(void))va)();
}
KTEST_SCENARIO(panic_exec_writable);

/* The kernel uses nothing from DMAP_SIZE on. */
static void add_region(struct region_list *list, uint64 start, uint64 stop)
{
    if (stop > DMAP_SIZE) {
        stop = DMAP_SIZE;
    }

    if (start < stop && list->n < MAX_REGIONS) {
        list->region[list->n].addr = start;
        list->region[list->n].size = stop - start;
        list->n++;
    }
}

/* Add all pages that the region touches. */
static void add_pages(struct region_list *list, uint64 pa, uint64 size)
{
    if (size != 0) {
        add_region(list, PGROUNDDW(pa), PGROUNDUP(pa + size));
    }
}

static bool in_list(const struct region_list *list, uint64 pa)
{
    for (int i = 0; i < list->n; i++) {
        if (pa - list->region[i].addr < list->region[i].size) {
            return true;
        }
    }

    return false;
}

/* The kernel can use only the whole pages of a bank. */
static void add_tree_banks(const struct fdt *fdt, const struct fdt_node *node)
{
    struct region r;

    for (uint32 i = 0; fdt_translate_reg(fdt, node, i, &r.addr, &r.size); i++) {
        add_region(&tree_banks, PGROUNDUP(r.addr), PGROUNDDW(r.addr + r.size));
    }
}

static void add_tree_reserved(const struct fdt *fdt,
    const struct fdt_node *node)
{
    struct region r;

    for (uint32 i = 0; fdt_translate_reg(fdt, node, i, &r.addr, &r.size); i++) {
        add_pages(&owners, r.addr, r.size);
        if (fdt_hasprop(fdt, node, "no-map")) {
            add_pages(&tree_nomap, r.addr, r.size);
        }
    }
}

/*
 * Read the device tree again, without the kernel's own lists. Fill tree_banks
 * and tree_nomap, and add the tree and all that it reserves to owners.
 */
static bool read_boot_tree(void)
{
    static const char path[] = "/reserved-memory";
    struct fdt_node parent, node;
    struct region r;
    struct fdt fdt;
    uint32 off = 0, size;
    uintptr pa;
    int ok;

    owners.n = tree_banks.n = tree_nomap.n = 0;

    /* The kernel maps the header of the tree before anything else. */
    while ((size = fdt_totalsize((char *)KMAP_BASE + off)) == 0) {
        off += FDT_ALIGN;
        if (off == PGSIZE) {
            return false;
        }
    }

    pa = PAR_PA(translate(KMAP_BASE)) + off;
    if (fdt_open(&fdt, mapro(pa, size)) != NULL) {
        return false;
    }
    add_pages(&owners, pa, size);

    for (ok = fdt_first_node(&fdt, &node); ok;
        ok = fdt_next_node(&fdt, &node)) {
        if (dtb_is_memory(&fdt, &node) && fdt_node_is_available(&fdt, &node)) {
            add_tree_banks(&fdt, &node);
        }
    }

    for (uint32 i = 0; fdt_memreserve(&fdt, i, &r.addr, &r.size); i++) {
        add_pages(&owners, r.addr, r.size);
    }

    if (fdt_find_path(&fdt, path, sizeof(path) - 1, &parent)) {
        for (ok = fdt_first_subnode(&fdt, &parent, &node); ok;
            ok = fdt_next_subnode(&fdt, &parent, &node)) {
            if (fdt_node_is_available(&fdt, &node)) {
                add_tree_reserved(&fdt, &node);
            }
        }
    }

    return true;
}

/* How many pages are in one list, but not in the other? */
static uint64 pages_missing(const struct region_list *from,
    const struct region_list *in)
{
    const struct region *r;
    uint64 pa, n = 0;

    for (r = from->region; r < &from->region[from->n]; r++) {
        for (pa = r->addr; pa < r->addr + r->size; pa += PGSIZE) {
            n += !in_list(in, pa);
        }
    }

    return n;
}

/* The kernel must know exactly the banks and no-map regions of the tree. */
static void physmem_matches_tree(struct ktest *t)
{
    static struct region_list banks, nomap;
    struct region r;

    KTEST_ASSERT(t, read_boot_tree());
    KTEST_ASSERT_GT(t, tree_banks.n, 0);
    KTEST_ASSERT_LT(t, tree_banks.n, MAX_REGIONS);
    KTEST_ASSERT_LT(t, tree_nomap.n, MAX_REGIONS);

    banks.n = nomap.n = 0;
    while (physmem_bank(banks.n, &r)) {
        add_region(&banks, r.addr, r.addr + r.size);
    }
    while (physmem_nomap(nomap.n, &r)) {
        add_region(&nomap, r.addr, r.addr + r.size);
    }

    KTEST_EXPECT_EQ(t, pages_missing(&tree_banks, &banks), 0UL);
    KTEST_EXPECT_EQ(t, pages_missing(&banks, &tree_banks), 0UL);
    KTEST_EXPECT_EQ(t, pages_missing(&tree_nomap, &nomap), 0UL);
    KTEST_EXPECT_EQ(t, pages_missing(&nomap, &tree_nomap), 0UL);
}
KTEST_CASE(physmem_matches_tree);

/* The page tables of the direct map */
static void add_dmap_tables(void)
{
    uintptr last[4] = {0}, va;
    struct leaf l;

    for (va = KERN_BASE; va < KERN_BASE + DMAP_SIZE; va = l.va + l.size) {
        l = kernel_leaf(va);
        for (int i = 0; i <= l.level; i++) {
            if (l.table[i] != last[i]) {
                add_pages(&owners, l.table[i], PGSIZE);
                last[i] = l.table[i];
            }
        }
    }
}

/*
 * Each page of RAM is free, or is in the list owners, or holds page
 * descriptors. The pages with the descriptors have descriptors too.
 */
static void physmem_page_owners(struct ktest *t)
{
    const struct vm_phys_seg *seg = vm_phys_segs;
    uint64 pa, next, desc, array, npages = 0, rest = 0;
    struct region bank;
    int shared = 0, outside = 0;

    KTEST_ASSERT_GT(t, vm_phys_nsegs, 0);
    array = KVA_TO_PA(seg[0].first_page);

    /* The descriptors have the same order as the pages, without gaps. */
    desc = array;
    for (int i = 0; i < vm_phys_nsegs; i++) {
        KTEST_EXPECT_EQ(t, KVA_TO_PA(seg[i].first_page), desc);
        desc += (seg[i].end - seg[i].start) / PGSIZE * DESC_SIZE;
        npages += (seg[i].end - seg[i].start) / PGSIZE;
    }
    KTEST_EXPECT_EQ(t, physmem_size(), npages * PGSIZE);

    KTEST_ASSERT(t, read_boot_tree());
    add_pages(&owners, 0, PGSIZE);
    add_pages(&owners, image_phys, (uintptr)end - IMAGE_BASE);
    add_dmap_tables();
    KTEST_ASSERT_LT(t, owners.n, MAX_REGIONS);

    for (int i = 0; i < owners.n; i++) {
        bank = owners.region[i];
        for (pa = bank.addr; pa < bank.addr + bank.size; pa += PGSIZE) {
            shared += physmem_seg(pa) != NULL;
        }
    }
    KTEST_EXPECT_EQ(t, shared, 0);

    for (int i = 0; physmem_bank(i, &bank); i++) {
        for (pa = bank.addr; pa < bank.addr + bank.size; pa = next) {
            seg = physmem_seg(pa);
            next = (seg != NULL) ? seg->end : pa + PGSIZE;
            if (seg == NULL && !in_list(&owners, pa)) {
                outside += pa != array + rest * PGSIZE;
                rest++;
            }
        }
    }
    KTEST_EXPECT_EQ(t, outside, 0);
    KTEST_EXPECT_EQ(t, rest, PGROUNDUP((npages + rest) * DESC_SIZE) / PGSIZE);
}
KTEST_CASE(physmem_page_owners);

/*
 * Fill the list of banks to its last entry, and then add one more. There is no
 * RAM at these addresses, but nothing runs after this test.
 */
static void panic_too_many_banks(struct ktest *t)
{
    const uint64 top = DMAP_SIZE - PGSIZE;
    struct region bank;
    int n = 0;

    while (physmem_bank(n, &bank)) {
        n++;
    }

    /* The kernel uses no RAM from DMAP_SIZE on. */
    physmem_hardware_region(top, 3UL * PGSIZE);
    KTEST_ASSERT(t, physmem_bank(n, &bank));
    KTEST_EXPECT_EQ(t, bank.addr, top);
    KTEST_EXPECT_EQ(t, bank.size, (uint64)PGSIZE);

    /* From the highest address to the lowest, with a gap between the banks */
    for (int i = n + 1; i < MAX_HWCNT; i++) {
        physmem_hardware_region(top - (uint64)(i - n) * 2 * PGSIZE, PGSIZE);
        KTEST_ASSERT(t, physmem_bank(n, &bank));
        KTEST_EXPECT_EQ(t, bank.addr, top - (uint64)(i - n) * 2 * PGSIZE);
        KTEST_ASSERT(t, physmem_bank(i, &bank));
        KTEST_EXPECT_EQ(t, bank.addr, top);
    }

    ktest_expect_output(t, "physmem: too many memory banks");
    physmem_hardware_region(top - 2UL * MAX_HWCNT * PGSIZE, PGSIZE);
}
KTEST_SCENARIO(panic_too_many_banks);

static uint64 shared_bytes(const struct region *a, const struct region *b)
{
    uint64 start = (a->addr > b->addr) ? a->addr : b->addr;
    uint64 stop = (a->addr + a->size < b->addr + b->size) ? a->addr + a->size
                                                          : b->addr + b->size;

    return (start < stop) ? stop - start : 0;
}

/* How many bytes of a range are RAM, without the no-map regions */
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

/* Does the 2 MB or 1 GB around an entry lie in RAM? Then it is too small. */
static bool leaf_too_small(const struct leaf *l)
{
    const struct region image = {image_phys, (uintptr)end - IMAGE_BASE};
    struct region block;

    if (l->level <= 1) {
        return false;
    }

    block.size = 1UL << pt_shift[l->level - 1];
    block.addr = PTE_ADDR(l->entry) & ~(block.size - 1);

    /* The image has 4 KB pages in the direct map. */
    if (shared_bytes(&block, &image) != 0) {
        return false;
    }

    return mappable(&block) == block.size;
}

static void dmap_matches_ram(struct ktest *t)
{
    const pte_t bits = PTE_ATTRINDX(7) | PTE_PXN | PTE_UXN;
    const pte_t want = PTE_ATTRINDX(MT_NORMAL) | PTE_PXN | PTE_UXN;
    const struct region all = {0, DMAP_SIZE};
    struct region range;
    struct leaf l;
    uint64 mapped = 0;
    uintptr va;
    int wrong = 0, too_small = 0;

    for (va = KERN_BASE; va < KERN_BASE + DMAP_SIZE; va = l.va + l.size) {
        l = kernel_leaf(va);
        if (l.entry == 0) {
            continue;
        }

        range.addr = l.va - KERN_BASE;
        range.size = l.size;
        mapped += l.size;
        if (leaf_too_small(&l)) {
            too_small++;
        }
        wrong += PTE_ADDR(l.entry) != range.addr
            || mappable(&range) != l.size
            || (l.entry & bits) != want;
    }

    KTEST_EXPECT_EQ(t, wrong, 0);
    KTEST_EXPECT_EQ(t, too_small, 0);
    KTEST_EXPECT_EQ(t, mapped, mappable(&all));
}
KTEST_CASE(dmap_matches_ram);

/* The kernel can execute only .text, and programs cannot use its pages. */
static void kernel_exec_mappings(struct ktest *t)
{
    uintptr start = (uintptr)stext, stop = (uintptr)etext, va;
    struct leaf l;
    uint64 size = 0;
    int wrong = 0, user = 0;

    /* After the last table entry, va becomes 0. */
    for (va = KERN_BASE; va != 0; va = l.va + l.size) {
        l = kernel_leaf(va);
        user += l.entry != 0
            && (l.entry & (PTE_UXN | PTE_AP_RW_ALL)) != PTE_UXN;
        if (l.entry == 0 || (l.entry & PTE_PXN) != 0) {
            continue;
        }

        size += l.size;
        wrong += l.va < start || l.va + l.size > stop;
    }

    KTEST_EXPECT_EQ(t, wrong, 0);
    KTEST_EXPECT_EQ(t, user, 0);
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

/* There is no device at this address. The test only translates it. */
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
    KTEST_EXPECT_EQ(t, translate(last + 1) & PAR_F, PAR_F);
}
KTEST_CASE(mapdev_block_nonposted);

/* A region of exactly 2 MB must get a block, at any free address. */
static void mapdev_one_block(struct ktest *t)
{
    struct mmio_region r = {.pa = 100UL << 40};
    uintptr va;

    for (int i = 0; i < 2; i++) {
        /* After one page, the next free address is not at a 2 MB boundary. */
        r.size = PGSIZE;
        mapdev(&r);

        r.pa += BLOCK_SIZE_2M;
        r.size = BLOCK_SIZE_2M;
        va = (uintptr)mapdev(&r);

        KTEST_EXPECT_EQ(t, kernel_leaf(va).level, 2);
        KTEST_EXPECT_EQ(t, PAR_PA(translate(va)), r.pa);
        KTEST_EXPECT_EQ(t, translate(va + r.size) & PAR_F, PAR_F);
    }
}
KTEST_CASE(mapdev_one_block);

/* Use all addresses for devices, up to the last page. One more has no room. */
static void panic_mapdev_full(struct ktest *t)
{
    struct mmio_region r = {.pa = 100UL << 40, .size = PGSIZE};
    uintptr next = (uintptr)mapdev(&r) + PGSIZE;

    r.pa += next % BLOCK_SIZE_2M;
    r.size = KMAP_END - next;
    KTEST_ASSERT_EQ(t, (uintptr)mapdev(&r), next);
    KTEST_ASSERT_EQ(t, PAR_PA(translate(KMAP_END - 1)), r.pa + r.size - PGSIZE);

    ktest_expect_output(t, "kmap: no room for 5 bytes at 0x640000000000");
    r.pa = 100UL << 40;
    r.size = 5;
    mapdev(&r);
}
KTEST_SCENARIO(panic_mapdev_full);
