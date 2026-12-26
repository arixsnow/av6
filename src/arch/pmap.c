/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * pmap.c - AArch64 translation tables
 *
 * Kernel: entry.s builds the image window. kvminit() adds the direct map,
 * mapdev() device registers and mapro() read-only memory. All of them hang
 * off kernel_l0 in TTBR1 and are only ever added to.
 *
 * Users: one L0-L3 table per process in TTBR0, tagged with its ASID.
 */

#include <arch/pmap.h>
#include <arch/arm64.h>
#include <arch/asid.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/mte.h>
#include <arch/pan.h>
#include <arch/platform.h>
#include <sys/bitstring.h>
#include <sys/kassert.h>
#include <sys/kio.h>
#include <sys/param.h>
#include <sys/spinlock.h>
#include <sys/string.h>
#include <sys/types.h>
#include <vm/kalloc.h>
#include <vm/physmem.h>

/* entry.s */
extern pte_t kernel_l0[TABLE_ENTRIES];
extern pte_t l1_high[TABLE_ENTRIES];
extern pte_t l3_image[];

/* kernel.ld: the last page of the image window. Only kvminit() uses it. */
extern pte_t boot_slot_page[TABLE_ENTRIES];

static pte_t l0_reserved[TABLE_ENTRIES] __attribute__((aligned(PGSIZE)));

uintptr image_phys;

static pte_t *ptalloc(void);
static pte_t *walk(pte_t *pagetable, uintptr va, int alloc);

static struct spinlock kstack_lock = SPINLOCK_INIT("kstack");
static bit_decl(kstack_slotmap, KSTACK_NSLOTS);
static const int pt_shift[4] = {L0_SHIFT, L1_SHIFT, L2_SHIFT, L3_SHIFT};

static uintptr boot_slot_pa;

/*
 * The mapping window and its first tables, for use before kinit(). They cover
 * 4 MB, enough for the largest device tree and the console.
 */
static struct spinlock kmap_lock = SPINLOCK_INIT("kmap");
static uintptr kmap_next = KMAP_BASE;
static pte_t kmap_early[3][TABLE_ENTRIES] __attribute__((aligned(PGSIZE)));
static uint32 kmap_early_used;

/* Index of va's entry in a table of this level */
static int pt_index(uintptr va, int level)
{
    return (int)((va >> pt_shift[level]) & (TABLE_ENTRIES - 1));
}

/* The next 1 << shift boundary after va, or end if that comes first */
static uintptr pt_next(uintptr va, uintptr end, int shift)
{
    uintptr next;

    next = (va + (1UL << shift)) & ~((1UL << shift) - 1);

    return (next < end) ? next : end;
}

static pte_t *boot_slot_pte(void)
{
    return &l3_image[((uintptr)boot_slot_page - IMAGE_BASE) / PGSIZE];
}

/* Map pa at the boot slot and return the slot. */
static pte_t *boot_slot(uintptr pa)
{
    pte_t *pte = boot_slot_pte();

    if (pa == boot_slot_pa) {
        return boot_slot_page;
    }

    if (boot_slot_pa != 0) {
        *pte = 0;
        tlbi_vaae1is_range((uintptr)boot_slot_page, 1);
    }

    *pte = pa | PAGE_KERNEL;
    dsb_ishst();
    isb();
    boot_slot_pa = pa;

    return boot_slot_page;
}

static void boot_slot_release(void)
{
    *boot_slot_pte() = 0;
    tlbi_vaae1is_range((uintptr)boot_slot_page, 1);
    boot_slot_pa = 0;
}

/* One zeroed table page, by PA */
static uintptr boot_pgtable(void)
{
    uintptr pa = physmem_alloc(PGSIZE);

    if (pa == 0) {
        panic("kvminit: no memory for page tables");
    }

    memset(boot_slot(pa), 0x00, PGSIZE);
    /* No CPU may see the link to this table before the zeroes. */
    dsb_ishst();

    return pa;
}

/* PA of the table that entry i of a table points to, created on first use */
static uintptr boot_next_table(uintptr table, int i)
{
    pte_t desc = boot_slot(table)[i];
    uintptr next;

    if (desc & PTE_VALID) {
        return PTE_ADDR(desc);
    }

    next = boot_pgtable();
    boot_slot(table)[i] = next | PTE_VALID | PTE_TABLE;

    return next;
}

/* Map [pa, end_pa) with entries of this level. They all lie in one table. */
static void dmap_fill(uint64 pa, uint64 end_pa, int level)
{
    uintptr table = IMAGE_TO_PA(kernel_l0);
    pte_t attr = (level == 3) ? PAGE_KERNEL : BLOCK_NORMAL;
    pte_t *t;
    int i;

    for (i = 0; i < level; i++) {
        table = boot_next_table(table, pt_index(PA_TO_KVA(pa), i));
    }

    t = boot_slot(table);
    for (; pa < end_pa; pa += 1UL << pt_shift[level]) {
        t[pt_index(PA_TO_KVA(pa), level)] = pa | attr;
    }
}

/* The largest entry that fits at pa: 1 GB is level 1, 2 MB 2, 4 KB 3. */
static int dmap_level(uint64 pa, uint64 end_pa)
{
    uint64 size;
    int level;

    for (level = 1; level < 3; level++) {
        size = 1UL << pt_shift[level];
        if ((pa & (size - 1)) == 0 && end_pa - pa >= size) {
            break;
        }
    }

    return level;
}

/* [pa, end_pa) with the largest entries that fit, or 4 KB pages only. */
static void dmap_range(uint64 pa, uint64 end_pa, bool pages_only)
{
    uint64 next;
    int level;

    for (; pa < end_pa; pa = next) {
        level = pages_only ? 3 : dmap_level(pa, end_pa);

        /* Whole entries, up to the end of their table */
        next = pt_next(pa, end_pa, pt_shift[level - 1]);
        next &= ~((1UL << pt_shift[level]) - 1);

        dmap_fill(pa, next, level);
    }
}

/*
 * Map a range of RAM into the direct map. The 2 MB blocks that hold the image
 * get 4 KB pages, so its alias can later be made read-only without splitting
 * a block in use.
 */
static void dmap_ram(uint64 start_pa, uint64 end_pa)
{
    uint64 ks = image_phys;
    uint64 ke = (IMAGE_TO_PA(end) + BLOCK_SIZE_2M - 1) & ~(BLOCK_SIZE_2M - 1);
    uint64 lo, hi;

    if (start_pa < ks) {
        dmap_range(start_pa, (end_pa < ks) ? end_pa : ks, false);
    }

    lo = (start_pa > ks) ? start_pa : ks;
    hi = (end_pa < ke) ? end_pa : ke;
    if (lo < hi) {
        dmap_range(lo, hi, true);
    }

    if (end_pa > ke) {
        dmap_range((start_pa > ke) ? start_pa : ke, end_pa, false);
    }
}

/*
 * kvminit - map all RAM into the direct map, except for the no-map regions.
 *
 * Must be called after dtb_init(), which fills the physmem lists.
 */
void kvminit(void)
{
    struct region range;
    uint64 pa, size = 0;
    int n = 0;

    physmem_exclude_region(image_phys, IMAGE_TO_PA(end) - image_phys);

    for (pa = 0; physmem_next_mapped(pa, &range);
        pa = range.addr + range.size) {
        dmap_ram(range.addr, range.addr + range.size);
        size += range.size;
        n++;
    }
    boot_slot_release();

    dsb_ishst();
    isb();

    printk("kvminit: direct map covers %lu MB of RAM in %d range(s)\n",
        size >> MB_SHIFT, n);
}

static const uint16 parange_bits[] = {32, 36, 40, 42, 44, 48, 52, 56};

static uint64 pa_range(void)
{
    uint64 parange = SYS_FIELD(read_sysreg(id_aa64mmfr0_el1),
        ID_AA64MMFR0_PARANGE);

    /* av6 walks 48-bit tables; a wider PARange would change PTE bits [51:48] */
    return (parange > ID_AA64MMFR0_PARANGE_48) ? ID_AA64MMFR0_PARANGE_48
                                               : parange;
}

static int has_hafdbs(void)
{
    return SYS_FIELD(read_sysreg(id_aa64mmfr1_el1), ID_AA64MMFR1_HAFDBS)
        != ID_AA64MMFR1_HAFDBS_NONE;
}

static int has_nmi(void)
{
    return SYS_FIELD(read_sysreg(id_aa64pfr1_el1), ID_AA64PFR1_NMI)
        != ID_AA64PFR1_NMI_NONE;
}

/*
 * kvminithart - per-CPU MMU state on top of what entry.s set.
 *
 * PAN is required. SCTLR_EL1.SPAN is 0, so every exception entry sets
 * PSTATE.PAN. Set it now as well, so the kernel runs with PAN from here on.
 */
void kvminithart(void)
{
    if (!has_pan()) {
        panic("kvminithart: CPU does not implement FEAT_PAN");
    }
    pan_on();
    isb();

    mte_init();

    if (cpuid() == 0) {
        printk("kvminithart: PAN armed, MTE: user tags armed\n");
        printk("cpu: PA %d-bit, HAFDBS %s, FEAT_NMI %s\n",
            parange_bits[pa_range()], has_hafdbs() ? "yes" : "no",
            has_nmi() ? "yes" : "no");
    }
}

/* A kernel table's address, from the descriptor that points to it */
static pte_t *ktable(pte_t desc)
{
    uintptr pa = PTE_ADDR(desc);

    if (pa_in_image(pa)) {
        return (pte_t *)(pa - image_phys + IMAGE_BASE);
    }

    return (pte_t *)PA_TO_KVA(pa);
}

/* Table for *desc, created on first use: the early ones first, then kalloc. */
static pte_t *kmap_table(pte_t *desc)
{
    pte_t *t;
    uintptr pa;

    if (*desc & PTE_VALID) {
        return ktable(*desc);
    }

    if (kmap_early_used < NELEM(kmap_early)) {
        t = kmap_early[kmap_early_used++];
        pa = IMAGE_TO_PA(t);
    } else {
        t = ptalloc();
        if (t == NULL) {
            return NULL;
        }
        pa = KVA_TO_PA((uintptr)t);
    }

    *desc = pa | PTE_VALID | PTE_TABLE;
    return t;
}

/* One page or 2 MB block. Caller holds kmap_lock. */
static void kmap_one(uintptr va, uintptr pa, uint64 len, pte_t block,
    pte_t page)
{
    pte_t *l2, *l3;

    l2 = kmap_table(&l1_high[L1X(va)]);
    if (l2 != NULL && len == BLOCK_SIZE_2M) {
        l2[L2X(va)] = pa | block;
        return;
    }

    l3 = (l2 != NULL) ? kmap_table(&l2[L2X(va)]) : NULL;
    if (l3 == NULL) {
        panic("kmap: no memory for page tables");
    }

    l3[L3X(va)] = pa | page;
}

/* Map size bytes at pa and return the address of pa. The window only grows. */
static void *kmap(uintptr pa, uint64 size, pte_t block, pte_t page)
{
    uintptr off = pa & (PGSIZE - 1);
    uintptr va, base, block_pa;
    uint64 len, step;

    KASSERT(size != 0, "kmap: empty region at %#lx", pa);

    pa -= off;
    len = PGROUNDUP(off + size);

    acquire_spinlock(&kmap_lock);

    /* For 2 MB blocks, va and pa must have the same offset within 2 MB. */
    block_pa = (pa + BLOCK_SIZE_2M - 1) & ~(BLOCK_SIZE_2M - 1);
    if (block_pa + BLOCK_SIZE_2M <= pa + len) {
        kmap_next += (pa - kmap_next) & (BLOCK_SIZE_2M - 1);
    }

    base = kmap_next;
    if (len > KMAP_END - base) {
        panic("kmap: no room for %lu bytes at %#lx", size, pa + off);
    }

    for (va = base; va < base + len; va += step, pa += step) {
        step = (((va | pa) & (BLOCK_SIZE_2M - 1)) == 0
                   && base + len - va >= BLOCK_SIZE_2M)
            ? BLOCK_SIZE_2M
            : PGSIZE;

        kmap_one(va, pa, step, block, page);
    }

    kmap_next = base + len;
    dsb_ishst();
    isb();

    release_spinlock(&kmap_lock);

    return (void *)(base + off);
}

/* Device registers */
void *mapdev(const struct mmio_region *r)
{
    if (r->nonposted) {
        return kmap(r->pa, r->size, BLOCK_DEVICE_NP, PAGE_DEVICE_NP);
    }

    return kmap(r->pa, r->size, BLOCK_DEVICE, PAGE_DEVICE);
}

/* Memory the kernel only reads, such as the device tree */
void *mapro(uintptr pa, uint64 size)
{
    return kmap(pa, size, BLOCK_NORMAL_RO, PAGE_KERNEL_RO);
}

/* Per-process kernel stacks (the kstack window) */

/* kstack_base_va - VA of slot's lowest stack page, just above the guard. */
static uint64 kstack_base_va(int idx)
{
    return KSTACK_WINDOW + idx * KSTACK_SLOT_SIZE + KSTACK_GUARD_SIZE;
}

/* Caller holds kstack_lock. */
static void kstack_unmap(uint64 base_va, int npages, struct kpage_list *free)
{
    pte_t *pte;

    for (int i = 0; i < npages; i++) {
        pte = walk(kernel_l0, base_va + (uint64)i * PGSIZE, 0);
        if (pte != NULL && (*pte & PTE_VALID)) {
            kpage_defer(free, (char *)PA_TO_KVA(PTE_ADDR(*pte)));
            *pte = 0;
        }
    }

    tlbi_vaae1is_range(base_va, (uint64)npages);
}

/*
 * kstack_alloc - map slot 'idx's kernel stack in the kstack window.
 *
 * Each slot is a power-of-2 32 KB block. The lower KSTACK_GUARD_PAGES are the
 * unmapped guard, the upper KSTACK_PAGES are the stack. Returns the
 * top-of-stack VA (where SP_EL1 starts) or 0 on out-of-memory.
 */
uint64 kstack_alloc(int idx)
{
    struct kpage_list free = {NULL};
    uint64 base_va, va;
    int i;
    char *mem;
    pte_t *pte;

    KASSERT(idx >= 0 && (idx + 1) * KSTACK_SLOT_SIZE <= KSTACK_WINDOW_SIZE,
        "kstack_alloc: slot %d outside the kstack window", idx);

    base_va = kstack_base_va(idx);

    acquire_spinlock(&kstack_lock);

    for (i = 0; i < KSTACK_PAGES; i++) {
        va = base_va + (uint64)i * PGSIZE;

        pte = walk(kernel_l0, va, 1);
        mem = (pte != NULL) ? kpage_alloc() : NULL;
        if (pte == NULL || mem == NULL) {
            /* out of memory (L3 page or stack page) : unwind, then fail */
            if (mem != NULL) {
                kpage_free(mem);
            }
            kstack_unmap(base_va, i, &free);
            release_spinlock(&kstack_lock);
            kpage_free_list(&free);
            return 0;
        }
        *pte = KVA_TO_PA((uintptr)mem) | PAGE_KERNEL;
    }

    dsb_ishst();
    isb();

    release_spinlock(&kstack_lock);

    return KSTACK_WINDOW + (idx + 1) * KSTACK_SLOT_SIZE;
}

/*
 * kstack_free : unmap and free slot 'idx's kernel-stack pages.
 *
 * The kstack window is a GLOBAL kernel mapping (TTBR1, shared by every CPU),
 * and a dying proc may have run on several CPUs, so the stale entries must be
 * dropped across the inner-shareable domain before the slot is reused. Order:
 * clear PTEs, make the clears visible, broadcast-invalidate each VA, wait.
 * Only then are the pages freed. The L3 table is kept (the slot will be reused
 * by a future proc).
 */
void kstack_free(int idx)
{
    struct kpage_list free = {NULL};

    acquire_spinlock(&kstack_lock);
    kstack_unmap(kstack_base_va(idx), KSTACK_PAGES, &free);
    release_spinlock(&kstack_lock);

    kpage_free_list(&free);
}

/*
 * kstack_slot_alloc - reserve a free kstack-window slot id, or -1 if the window
 * is full (the graceful proc-exhaustion path: allocproc then fails, fork
 * returns -1). The slot id indexes kstack_alloc/kstack_free. It replaces the
 * old proctab index.
 */
int kstack_slot_alloc(void)
{
    int slot;

    acquire_spinlock(&kstack_lock);
    bit_ffc(kstack_slotmap, (int)KSTACK_NSLOTS, &slot);
    if (slot >= 0) {
        bit_set(kstack_slotmap, slot);
    }
    release_spinlock(&kstack_lock);

    return slot;
}

/* kstack_slot_free - release a slot back to the window */
void kstack_slot_free(int slot)
{
    acquire_spinlock(&kstack_lock);
    bit_clear(kstack_slotmap, slot);
    release_spinlock(&kstack_lock);
}

/* User page tables */

/*
 * Allocate a page-table page: kalloc + zero + strip MTE tags
 *
 * Page table entries store physical addresses. The MTE tag from
 * kalloc must be stripped before converting KVA->PA for the entry.
 * Returns the clean (untagged) KVA.
 */
static pte_t *ptalloc(void)
{
    char *mem;

    mem = kpage_alloc();
    if (mem == NULL) {
        return NULL;
    }

    memset(mem, 0, PGSIZE);
    /* No CPU may see the link to this table before the zeroes. */
    dsb_ishst();

    return (pte_t *)mem;
}

/*
 * Walk the 4-level page table to find the L3 PTE for a user VA.
 *
 * If alloc is set, missing intermediate tables are allocated.
 * Returns pointer to the L3 PTE, or NULL on failure.
 *
 * L0[VA[47:39]] -> L1[VA[38:30]] -> L2[VA[29:21]] -> L3[VA[20:12]]
 */
static pte_t *walk(pte_t *pagetable, uintptr va, int alloc)
{
    pte_t *pte, *next;
    int level;

    for (level = 0; level < 3; level++) {
        pte = &pagetable[pt_index(va, level)];

        if (*pte & PTE_VALID) {
            /* follow table desc to next level */
            pagetable = (pte_t *)PA_TO_KVA(PTE_ADDR(*pte));
        } else {
            if (!alloc) {
                return NULL;
            }

            next = ptalloc();
            if (next == NULL) {
                return NULL;
            }

            *pte = KVA_TO_PA((uintptr)next) | PTE_VALID | PTE_TABLE;
            pagetable = next;
        }
    }

    /* At L3: return pointer to the page entry */
    return &pagetable[L3X(va)];
}

/*
 * Map a range of user virtual addresses to physical addresses.
 *
 * va and pa must be page-aligned. Creates L3 page entries
 * with the given permission bits.
 *
 * Returns 0 on success, -1 on failure (out of memory)
 */
int mappages(pte_t *pagetable, uintptr va, uintptr pa, uint64 sz, uint64 perm)
{
    uintptr a, last;
    pte_t *pte;

    KASSERT(sz != 0, "mappages: sz == 0");
    KASSERT(va < MAXUVA && sz <= MAXUVA - va,
        "mappages: %lu bytes at va %#lx out of range", sz, va);
    KASSERT(perm & PTE_NG, "mappages: global user mapping at va %#lx", va);

    a = PGROUNDDW(va);
    last = PGROUNDDW(va + sz - 1);

    while (true) {
        pte = walk(pagetable, a, 1);
        if (pte == NULL) {
            return -1;
        }

        KASSERT(!(*pte & PTE_VALID), "mappages: remap at va %#lx", a);

        *pte = pa | perm;
        if (a == last) {
            break;
        }

        a += PGSIZE;
        pa += PGSIZE;
    }

    /* Publish every PTE written above */
    dsb_ishst();

    return 0;
}

/*
 * icache_sync_page : make one freshly-written page coherent for
 * instruction fetch.
 *
 * After the kernel writes bytes a user will execute, the D-cache
 * holds them but the I-cache cannot see them. Clean every D-cache
 * line in the page to the Point of Unification (dc cvau), then
 * invalidate the matching I-cache lines (ic ivau). The loop strides
 * by cacheline_size() so no line is skipped on any implementation.
 *
 * dsb ish orders the maintenance to completion. isb re-syncs the
 * fetch pipeline. Mandatory after kernel-side writes user code.
 */
void icache_sync_page(void *page)
{
    uintptr a;
    uintptr base = (uintptr)page;
    uint64 step = cacheline_size();

    for (a = base; a < base + PGSIZE; a += step) {
        asm volatile("dc cvau, %0" : : "r"(a) : "memory");
    }
    dsb_ish();

    for (a = base; a < base + PGSIZE; a += step) {
        asm volatile("ic ivau, %0" : : "r"(a) : "memory");
    }
    dsb_ish();
    isb();
}

/*
 * uvmcopy: duplicate a user address space for fork()
 *
 * Walks src's mappings in [USER_BASE, USER_BASE + sz) and creates
 * a parallel mapping in dst with freshly allocated, byte-for-byte
 * copies of each page. Page permissions/attrs are inherited from
 * source PTE (so RX code stays RX, RW data stays RW once we have
 * those distinctions).
 *
 * Returns 0 on success, -1 on out-of-memory. On failure the caller
 * is expected to release dst via uvmfree(), which copes with
 * partially-populated pagetables.
 *
 * MTE note: page contents are copied via the kernel DMAP (untagged),
 * but per-granule allocation tags are NOT propagated. Userland that
 * carries IRG-tagged pointers across fork() will tag-fault.
 */
int uvmcopy(pte_t *src, pte_t *dst, uint64 sz)
{
    pte_t *pte;
    uintptr pa, va;
    uint64 flags;
    char *mem;

    KASSERT(sz <= MAXUVA, "uvmcopy: size %lu out of range", sz);

    for (va = USER_BASE; va < USER_BASE + sz; va += PGSIZE) {
        pte = walk(src, va, 0x0);
        if (pte == NULL || (*pte & PTE_VALID) == 0) {
            continue;
        }

        pa = PTE_ADDR(*pte);
        flags = *pte ^ pa;

        mem = kpage_alloc();
        if (mem == NULL) {
            return -1;
        }

        memcpy(mem, (void *)PA_TO_KVA(pa), PGSIZE);

        /*
         * Make the copied page coherent for instruction fetch:
         * a forked code page lands via D-cache writes the I-cache
         * cannot see. icache_sync_page covers the whole page.
         */
        icache_sync_page(mem);

        if (mappages(dst, va, KVA_TO_PA((uintptr)mem), PGSIZE, flags) < 0) {
            kpage_free(mem);
            return -1;
        }
    }

    return 0;
}

/*
 * uvmalloc : grow the user mapping from oldsz to newsz.
 *
 * Allocates and zeroes pages for [PGROUNDUP(oldsz), newsz) and
 * maps them with PAGE_USER permissions. On out-of-memory, the pages
 * it mapped go on free and it returns 0.
 *
 * Returns the new size (newsz) on success, 0 on failure.
 *
 * Both oldsz and newsz are byte counts measured from USER_BASE
 * (matching uvmcopy's convention). The caller (growproc) passes
 * p->sz directly.
 */
uint64 uvmalloc(pte_t *pagetable, uint64 oldsz, uint64 newsz,
    struct kpage_list *free)
{
    char *mem;
    uint64 a;
    int err;

    if (newsz < oldsz) {
        return oldsz;
    }

    oldsz = PGROUNDUP(oldsz);
    for (a = oldsz; a < newsz; a += PGSIZE) {
        mem = kpage_alloc();
        if (mem == NULL) {
            uvmdealloc(pagetable, a, oldsz, free);
            return 0;
        }

        memset(mem, 0, PGSIZE);

        err = mappages(pagetable, USER_BASE + a, KVA_TO_PA((uintptr)mem),
            PGSIZE, PAGE_USER);
        if (err < 0) {
            kpage_free(mem);
            uvmdealloc(pagetable, a, oldsz, free);
            return 0;
        }
    }

    return newsz;
}

static bool pt_empty(const pte_t *table)
{
    for (int i = 0; i < TABLE_ENTRIES; i++) {
        if (table[i] != 0) {
            return false;
        }
    }

    return true;
}

static void unmap_l3(pte_t *l3, uintptr va, uintptr end,
    struct kpage_list *free)
{
    pte_t *pte;

    for (; va < end; va += PGSIZE) {
        pte = &l3[L3X(va)];
        if (*pte & PTE_VALID) {
            kpage_defer(free, (char *)PA_TO_KVA(PTE_ADDR(*pte)));
            *pte = 0;
        }
    }
}

static void unmap_l2(pte_t *l2, uintptr va, uintptr end,
    struct kpage_list *free)
{
    uintptr next;
    pte_t *pte, *l3;

    for (; va < end; va = next) {
        next = pt_next(va, end, L2_SHIFT);
        pte = &l2[L2X(va)];
        if ((*pte & PTE_VALID) == 0) {
            continue;
        }

        l3 = (pte_t *)PA_TO_KVA(PTE_ADDR(*pte));
        unmap_l3(l3, va, next, free);
        if (pt_empty(l3)) {
            kpage_defer(free, (char *)l3);
            *pte = 0;
        }
    }
}

static void unmap_l1(pte_t *l1, uintptr va, uintptr end,
    struct kpage_list *free)
{
    uintptr next;
    pte_t *pte, *l2;

    for (; va < end; va = next) {
        next = pt_next(va, end, L1_SHIFT);
        pte = &l1[L1X(va)];
        if ((*pte & PTE_VALID) == 0) {
            continue;
        }

        l2 = (pte_t *)PA_TO_KVA(PTE_ADDR(*pte));
        unmap_l2(l2, va, next, free);
        if (pt_empty(l2)) {
            kpage_defer(free, (char *)l2);
            *pte = 0;
        }
    }
}

/* Unmap [va, end) and defer each page and emptied table, except the root. */
static void unmap_l0(pte_t *l0, uintptr va, uintptr end,
    struct kpage_list *free)
{
    uintptr next;
    pte_t *pte, *l1;

    for (; va < end; va = next) {
        next = pt_next(va, end, L0_SHIFT);
        pte = &l0[L0X(va)];
        if ((*pte & PTE_VALID) == 0) {
            continue;
        }

        l1 = (pte_t *)PA_TO_KVA(PTE_ADDR(*pte));
        unmap_l1(l1, va, next, free);
        if (pt_empty(l1)) {
            kpage_defer(free, (char *)l1);
            *pte = 0;
        }
    }
}

/*
 * uvmdealloc : shrink the user mapping from oldsz to newsz.
 *
 * Walks each leaf PTE in [PGROUNDUP(newsz), PGROUNDUP(oldsz)),
 * clears it, and puts the underlying page on free.
 *
 * Returns newsz unconditionally (the operation cannot fail; pages
 * outside the active range are simply not freed).
 *
 * The caller invalidates the TLB, then frees the pages on free.
 */
uint64 uvmdealloc(pte_t *pagetable, uint64 oldsz, uint64 newsz,
    struct kpage_list *free)
{
    uintptr va_start, va_end;

    if (newsz >= oldsz) {
        return oldsz;
    }

    va_start = USER_BASE + PGROUNDUP(newsz);
    va_end = USER_BASE + PGROUNDUP(oldsz);

    if (va_start < va_end) {
        unmap_l0(pagetable, va_start, va_end, free);
    }

    return newsz;
}

/*
 * Create an empty user page table (just the L0 page)
 *
 * Returns pointer to the L0 table, or NULL on failure.
 * The caller must map pages into it with mappages().
 */
pte_t *uvmcreate(void)
{
    return ptalloc();
}

static void freewalk_l3(pte_t *l3)
{
    for (int i = 0; i < TABLE_ENTRIES; i++) {
        if (l3[i] & PTE_VALID) {
            kpage_free((char *)PA_TO_KVA(PTE_ADDR(l3[i])));
            l3[i] = 0;
        }
    }

    kpage_free((char *)l3);
}

static void freewalk_l2(pte_t *l2)
{
    for (int i = 0; i < TABLE_ENTRIES; i++) {
        if (l2[i] & PTE_VALID) {
            freewalk_l3((pte_t *)PA_TO_KVA(PTE_ADDR(l2[i])));
            l2[i] = 0;
        }
    }

    kpage_free((char *)l2);
}

static void freewalk_l1(pte_t *l1)
{
    for (int i = 0; i < TABLE_ENTRIES; i++) {
        if (l1[i] & PTE_VALID) {
            freewalk_l2((pte_t *)PA_TO_KVA(PTE_ADDR(l1[i])));
            l1[i] = 0;
        }
    }

    kpage_free((char *)l1);
}

static void freewalk_l0(pte_t *l0)
{
    for (int i = 0; i < TABLE_ENTRIES; i++) {
        if (l0[i] & PTE_VALID) {
            freewalk_l1((pte_t *)PA_TO_KVA(PTE_ADDR(l0[i])));
            l0[i] = 0;
        }
    }

    kpage_free((char *)l0);
}

/* Free the page table with every table and page under it. */
void uvmfree(pte_t *pagetable)
{
    KASSERT(PTE_ADDR(read_sysreg(ttbr0_el1)) != KVA_TO_PA((uintptr)pagetable),
        "uvmfree: %p is still in TTBR0", (void *)pagetable);

    freewalk_l0(pagetable);
}

/*
 * Switch to a user address space.
 *
 * Loads TTBR0 with the process's page table physical address
 * and ASID. The TLB retains entries from other ASIDs so, no flush
 * needed.
 *
 * TTBR0 format:
 *      [63:48] = ASID (8-bit in low config, 16-bit if TCR.AS=1)
 *      [47:1] = BADDR (physical address of L0 table)
 *      [0] = CnP (ignored, set to 0)
 */
static void set_ttbr0(uint16 asid, uintptr pa)
{
    uint64 ttbr = ((uint64)asid << TTBR_ASID_SHIFT) | pa;

    asm volatile("msr ttbr0_el1, %0" : : "r"(ttbr));
    isb();
}

void switchuvm(uint16 asid, const pte_t *pagetable)
{
    KASSERT(pagetable != NULL, "switchuvm: no page table");

    set_ttbr0(asid, KVA_TO_PA((uintptr)pagetable));
}

/*
 * Part TTBR0 on the empty table. The walker may fil the TLB speculatively from
 * any reachable table, so a freed one must never stay installed.
 */
void switchuvm_reserved(void)
{
    set_ttbr0(ASID_RESERVED, IMAGE_TO_PA(l0_reserved));
}

/*
 * Drop the boot identity map from TTBR0 and from this CPU's TLB. Its entries
 * are global and share the user VA range, so this precedes any user table.
 */
void idmap_retire(void)
{
    switchuvm_reserved();
    tlbi_vmalle1();
}
