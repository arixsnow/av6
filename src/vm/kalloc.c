/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * kalloc.c - Physical page allocator
 *
 * One struct page per usable physical page. The descriptors live in one array
 * from physmem_alloc(), sliced across the physmem segments, each segment
 * pointing at its own slice. Holes between DRAM banks, and excluded ranges
 * inside them, get no descriptors at all.
 *
 * The freelist links descriptors, not data pages, and only pages physmem left
 * usable are on it.
 *
 * kinit() runs with MMU on: addresses here are KVAs, and physical memory is
 * reached through the DMAP.
 */

#include <vm/kalloc.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/pmap.h>
#include <sys/kassert.h>
#include <sys/kio.h>
#include <sys/param.h>
#include <sys/spinlock.h>
#include <sys/types.h>
#include <vm/kmem.h>
#include <vm/physmem.h>

/* Page flags */
#define PG_UNUSED 0 /* not on any list */
#define PG_FREE   1 /* on freelist, available */
#define PG_USED   2 /* allocated, in use */
#define PG_SLAB   3 /* allocated, carved into objects by the slab */
#define PG_DEFER  4 /* allocated, waiting on a kpage_list */

/*
 * Physical page descriptor. .next links a free or deferred page, .flags and
 * .refcnt are always valid. The PA is not stored, page_to_pa() derives it from
 * the owning segment, which costs a short scan and saves 8 bytes per page.
 */
struct page {
    struct page *next; /* freelist or kpage_list link */
    uint32 flags;      /* PG_* */
    int32 refcnt;      /* reference count (COW fork) */
};

static struct page *pages; /* descriptor array, from physmem_alloc() */
static uint64 npages;      /* descriptors allocated */

static struct {
    struct spinlock lock;
    struct page *freelist;
    uint64 nfree;     /* pages on freelist */
    uint64 nreserved; /* of these, reserved by kpage_reserve() */
} kmem;

/* PA -> descriptor, or NULL if pa is not usable RAM */
static struct page *pa_to_page(uintptr pa)
{
    struct vm_phys_seg *seg = physmem_seg(pa);

    if (seg == NULL) {
        return NULL;
    }

    return &seg->first_page[(pa - seg->start) >> PGSHIFT];
}

/* Descriptor -> PA. Scans the segments, as physmem_seg() does. */
static uintptr page_to_pa(struct page *pg)
{
    uint64 n;
    int i;

    for (i = 0; i < vm_phys_nsegs; i++) {
        n = (vm_phys_segs[i].end - vm_phys_segs[i].start) >> PGSHIFT;
        if (pg >= vm_phys_segs[i].first_page
            && pg < vm_phys_segs[i].first_page + n) {
            return vm_phys_segs[i].start
                + ((uintptr)(pg - vm_phys_segs[i].first_page) << PGSHIFT);
        }
    }

    KASSERT_UNREACHABLE();
}

/* The slab marks its pages to kfree() can tell an object from a whole page */
void kpage_set_slab(void *va)
{
    struct page *pg = pa_to_page(KVA_TO_PA((uintptr)va));

    KASSERT(pg != NULL, "kpage_set_slab: %p is not managed RAM", va);
    pg->flags = PG_SLAB;
}

int kpage_is_slab(void *va)
{
    struct page *pg = pa_to_page(KVA_TO_PA(PGROUNDDW((uintptr)va)));

    return pg != NULL && pg->flags == PG_SLAB;
}

/* Caller holds kmem.lock. */
static void page_free_locked(struct page *pg)
{
    pg->flags = PG_FREE;
    pg->refcnt = 0;
    pg->next = kmem.freelist;
    kmem.freelist = pg;
    kmem.nfree++;
}

/*
 * kinit - carve the descriptor array and build the freelist.
 *
 * The array has to be excluded from the memory it describes. So the page count
 * is taken before that exclusion and the subtract is rerun afterwards, leaving
 * the array oversized by its own page count, which is 16KB per GB. Cheaper than
 * iterating to a fixpoint, and the reason physmem_avail() is idempotent.
 */
void kinit(void)
{
    uint64 array_bytes, n;
    uintptr array_pa, pa;
    struct page *pg;
    int i;

    init_spinlock(&kmem.lock, "kmem");

    physmem_avail();
    npages = physmem_size() >> PGSHIFT;

    array_bytes = PGROUNDUP(npages * sizeof(struct page));
    array_pa = physmem_alloc(array_bytes);
    if (array_pa == 0) {
        /* the machine's RAM is too small, not a kernel contradiction */
        panic("kinit: no room for the %lu KB page-descriptor array",
            array_bytes >> KB_SHIFT);
    }

    physmem_avail();

    pages = (struct page *)PA_TO_KVA(array_pa);

    /* Slice the array across the segments, in order */
    pg = pages;
    for (i = 0; i < vm_phys_nsegs; i++) {
        vm_phys_segs[i].first_page = pg;
        n = (vm_phys_segs[i].end - vm_phys_segs[i].start) >> PGSHIFT;
        pg += n;
    }

    /*
     * Every page of every segment is free by now. Each reachable descriptor is
     * written exactly once, so the array needs no prior zeroing.
     */
    acquire_spinlock(&kmem.lock);
    for (i = 0; i < vm_phys_nsegs; i++) {
        for (pa = vm_phys_segs[i].start; pa < vm_phys_segs[i].end;
            pa += PGSIZE) {
            page_free_locked(pa_to_page(pa));
        }
    }
    release_spinlock(&kmem.lock);

    physmem_print();
    printk("kalloc: %lu MB free in %d segment(s), %lu KB of descriptors\n",
        physmem_size() >> MB_SHIFT, vm_phys_nsegs, array_bytes >> KB_SHIFT);
}

void kpage_free(const char *vaddr)
{
    struct page *pg;
    uintptr pa;

    pa = KVA_TO_PA((uintptr)vaddr);

    KASSERT(pa % PGSIZE == 0, "kfree: unaligned address %#lx", pa);

    pg = pa_to_page(pa);
    KASSERT(pg != NULL, "kfree: %#lx is not managed RAM", pa);

    acquire_spinlock(&kmem.lock);

    KASSERT(pg->flags == PG_USED || pg->flags == PG_SLAB,
        "kpage_free: %#lx not allocated (flags %d)", pa, pg->flags);
    KASSERT(pg->refcnt == 1, "kfree: %#lx bad refcnt %d", pa, pg->refcnt);

    page_free_locked(pg);

    release_spinlock(&kmem.lock);
}

void kpage_defer(struct kpage_list *list, const char *vaddr)
{
    struct page *pg;
    uintptr pa;

    pa = KVA_TO_PA((uintptr)vaddr);

    KASSERT(pa % PGSIZE == 0, "kpage_defer: unaligned address %#lx", pa);

    pg = pa_to_page(pa);
    KASSERT(pg != NULL, "kpage_defer: %#lx is not managed RAM", pa);
    KASSERT(pg->flags == PG_USED && pg->refcnt == 1,
        "kpage_defer: %#lx not allocated (flags %d)", pa, pg->flags);

    pg->flags = PG_DEFER;
    pg->next = list->head;
    list->head = pg;
}

void kpage_free_list(struct kpage_list *list)
{
    struct page *pg;

    acquire_spinlock(&kmem.lock);

    while (list->head != NULL) {
        pg = list->head;
        list->head = pg->next;

        KASSERT(pg->flags == PG_DEFER, "kpage_free_list: page not deferred");
        page_free_locked(pg);
    }

    release_spinlock(&kmem.lock);
}

/* Take a page of resv. If resv is NULL, take one that is not reserved. */
static struct page *freelist_pop(struct kpage_resv *resv)
{
    struct page *pg = NULL;

    acquire_spinlock(&kmem.lock);

    if (resv != NULL) {
        KASSERT(resv->left > 0, "kpage_take: nothing left of the reservation");
        resv->left--;
        kmem.nreserved--;
    }

    if (kmem.nfree > kmem.nreserved) {
        pg = kmem.freelist;
        kmem.freelist = pg->next;
        kmem.nfree--;
        pg->flags = PG_USED;
        pg->refcnt = 1;
    }

    release_spinlock(&kmem.lock);

    return pg;
}

char *kpage_alloc(void)
{
    struct page *pg;

    pg = freelist_pop(NULL);
    if (pg == NULL && kmem_reclaim() > 0) {
        pg = freelist_pop(NULL);
    }

    if (pg == NULL) {
        return NULL;
    }

    return (char *)PA_TO_KVA(page_to_pa(pg));
}

static bool freelist_reserve(uint64 n)
{
    bool ok;

    acquire_spinlock(&kmem.lock);
    ok = n <= kmem.nfree - kmem.nreserved;
    if (ok) {
        kmem.nreserved += n;
    }
    release_spinlock(&kmem.lock);

    return ok;
}

bool kpage_reserve(struct kpage_resv *resv, uint64 n)
{
    bool ok;

    ok = freelist_reserve(n);
    if (!ok && kmem_reclaim() > 0) {
        ok = freelist_reserve(n);
    }
    resv->left = ok ? n : 0;

    return ok;
}

char *kpage_take(struct kpage_resv *resv)
{
    struct page *pg = freelist_pop(resv);

    KASSERT(pg != NULL, "kpage_take: a reserved page is missing");

    return (char *)PA_TO_KVA(page_to_pa(pg));
}

void kpage_unreserve(struct kpage_resv *resv)
{
    acquire_spinlock(&kmem.lock);
    kmem.nreserved -= resv->left;
    release_spinlock(&kmem.lock);

    resv->left = 0;
}
