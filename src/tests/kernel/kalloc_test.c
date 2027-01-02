/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the page allocator
 */

#include <tests/kalloc_test.h>
#include <arch/mmu.h>
#include <sys/kassert.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/ktest.h>
#include <vm/kalloc.h>
#include <vm/kmem.h>

#define DEFER_PROBES 64
#define DIRTY_PAGES  32
#define NOBJ         256

uint64 free_count(void)
{
    struct kpage_resv resv;
    uint64 n = 0;

    for (uint64 bit = 1UL << 40; bit != 0; bit >>= 1) {
        if (kpage_reserve(&resv, n + bit)) {
            n += bit;
            kpage_unreserve(&resv);
        }
    }

    return n;
}

void leave_pages(struct kpage_resv *resv, uint64 n)
{
    bool ok = kpage_reserve(resv, free_count() - n);

    KASSERT(ok, "leave_pages: fewer than %lu pages are free", n);
    (void)ok;
}

void dirty_pages(void)
{
    struct kpage_list list = {NULL};
    char *page;

    for (int i = 0; i < DIRTY_PAGES && (page = kpage_alloc()) != NULL; i++) {
        memset(page, 0xa5, PGSIZE);
        kpage_defer(&list, page);
    }

    /* The page that is freed last is allocated first. */
    kpage_free_list(&list);
}

static void kpage_defer_pages_kept(struct ktest *t)
{
    static char *got[DEFER_PROBES];
    struct kpage_list free = {NULL};
    char *a, *b;
    int i;

    a = kpage_alloc();
    b = kpage_alloc();
    KTEST_ASSERT(t, a != NULL && b != NULL);

    kpage_defer(&free, a);
    kpage_defer(&free, b);

    for (i = 0; i < DEFER_PROBES; i++) {
        got[i] = kpage_alloc();
        KTEST_ASSERT(t, got[i] != NULL);
        KTEST_EXPECT(t, got[i] != a && got[i] != b);
    }

    for (i = 0; i < DEFER_PROBES; i++) {
        kpage_free(got[i]);
    }

    kpage_free_list(&free);
    KTEST_EXPECT(t, free.head == NULL);
}
KTEST_CASE(kpage_defer_pages_kept);

/* A reserved page stays free, but only its owner can take it. */
static void kpage_reserve_counts(struct ktest *t)
{
    struct kpage_list list = {NULL};
    struct kpage_resv resv;
    const uint64 n = free_count();
    char *page;

    KTEST_ASSERT(t, kpage_reserve(&resv, 3));
    KTEST_EXPECT_EQ(t, free_count(), n - 3);
    page = kpage_take(&resv);
    KTEST_EXPECT_EQ(t, free_count(), n - 3);
    kpage_unreserve(&resv);
    KTEST_EXPECT_EQ(t, resv.left, 0UL);
    KTEST_EXPECT_EQ(t, free_count(), n - 1);
    kpage_free(page);
    KTEST_EXPECT_EQ(t, free_count(), n);

    page = kpage_alloc();
    KTEST_ASSERT(t, page != NULL);
    kpage_defer(&list, page);
    KTEST_EXPECT_EQ(t, free_count(), n - 1);
    kpage_free_list(&list);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kpage_reserve_counts);

/* Take all free pages. The other CPUs are idle and take none. */
static void kpage_reserve_all(struct ktest *t)
{
    struct kpage_list taken = {NULL};
    struct kpage_resv resv, other;
    const uint64 n = free_count();
    char *page;

    KTEST_EXPECT(t, !kpage_reserve(&other, n + 1));
    KTEST_EXPECT_EQ(t, other.left, 0UL);
    KTEST_ASSERT(t, kpage_reserve(&resv, n));

    KTEST_EXPECT(t, kpage_alloc() == NULL);
    KTEST_EXPECT(t, !kpage_reserve(&other, ~0UL));
    KTEST_EXPECT(t, !kpage_reserve(&other, 1));
    KTEST_EXPECT(t, kpage_reserve(&other, 0));

    for (uint64 i = 0; i < n; i++) {
        kpage_defer(&taken, kpage_take(&resv));
    }
    KTEST_EXPECT(t, kpage_alloc() == NULL);

    kpage_free_list(&taken);
    KTEST_EXPECT_EQ(t, free_count(), n);

    /* The last free page can be taken. */
    leave_pages(&resv, 1);
    page = kpage_alloc();
    kpage_unreserve(&resv);
    KTEST_ASSERT(t, page != NULL);
    kpage_free(page);
}
KTEST_CASE(kpage_reserve_all);

/* If no page is free, the pages of empty slabs are used. */
static void kpage_reclaims_slabs(struct ktest *t)
{
    static void *objs[NOBJ];
    const uint64 n = free_count();
    struct kpage_resv resv, other;
    struct kmem_cache *cache;
    char *page;
    bool ok;

    /* 256 objects of 256 bytes need more than 16 pages. */
    cache = kmem_cache_create("alloc_test", 256, 0, NULL);
    KTEST_ASSERT(t, cache != NULL);
    for (int i = 0; i < NOBJ; i++) {
        objs[i] = kmem_cache_alloc(cache);
        KTEST_ASSERT(t, objs[i] != NULL);
    }

    leave_pages(&resv, 0);
    for (int i = 0; i < NOBJ; i++) {
        kmem_cache_free(cache, objs[i]);
    }

    /* The first call frees the pages of all empty slabs. */
    ok = kpage_reserve(&other, 8);
    KTEST_EXPECT(t, ok);
    kpage_unreserve(&resv);
    kpage_unreserve(&other);

    /* The same for kpage_alloc() */
    for (int i = 0; i < NOBJ; i++) {
        objs[i] = kmem_cache_alloc(cache);
        KTEST_ASSERT(t, objs[i] != NULL);
    }
    leave_pages(&resv, 0);
    for (int i = 0; i < NOBJ; i++) {
        kmem_cache_free(cache, objs[i]);
    }
    page = kpage_alloc();
    kpage_unreserve(&resv);
    KTEST_ASSERT(t, page != NULL);
    kpage_free(page);

    kmem_cache_destroy(cache);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kpage_reclaims_slabs);

/* Needs a debug build. */
static void panic_page_freed_twice(struct ktest *t)
{
    char *page = kpage_alloc();

    KTEST_ASSERT(t, page != NULL);
    ktest_expect_output(t, "not allocated (flags 1)");
    kpage_free(page);
    kpage_free(page);
}
KTEST_SCENARIO(panic_page_freed_twice);
