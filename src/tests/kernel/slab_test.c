/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the slab allocator
 */

#include <arch/mmu.h>
#include <sys/cdefs.h>
#include <sys/types.h>
#include <tests/kalloc_test.h>
#include <tests/ktest.h>
#include <vm/kalloc.h>
#include <vm/kmem.h>

#define NOBJ     1024
#define OBJ_SIZE 64
#define NCACHE   8
#define NEW_MARK 0x6e6577UL

/* A page has a header of 64 bytes, and then 63 objects of 64 bytes. */
#define PER_PAGE 63

/* 3 objects of this size fit in a page. */
#define LARGE_SIZE 1344

static uint64 *obj[NOBJ];
static uint64 *old_obj[NOBJ];
static int nconstructed;

/* Allocate n objects, write a different number into each, and read it back. */
static bool use_objects(struct kmem_cache *cache, int n)
{
    int i, w;

    for (i = 0; i < n; i++) {
        obj[i] = kmem_cache_alloc(cache);
        if (obj[i] == NULL) {
            return false;
        }
        for (w = 0; w < OBJ_SIZE / 8; w++) {
            obj[i][w] = (uint64)i;
        }
    }

    for (i = 0; i < n; i++) {
        for (w = 0; w < OBJ_SIZE / 8; w++) {
            if (obj[i][w] != (uint64)i) {
                return false;
            }
        }
    }

    return true;
}

static void free_objects(struct kmem_cache *cache, int n)
{
    for (int i = 0; i < n; i++) {
        kmem_cache_free(cache, obj[i]);
    }
}

static void kmem_cache_reclaim_cycle(struct ktest *t)
{
    const uint64 n = free_count();
    struct kmem_cache *cache;

    cache = kmem_cache_create("kmem_test", OBJ_SIZE, 0, NULL);
    KTEST_ASSERT(t, cache != NULL);

    KTEST_ASSERT(t, use_objects(cache, NOBJ));
    KTEST_EXPECT_EQ(t, kmem_reclaim(), 0);
    free_objects(cache, NOBJ);

    /* The CPU keeps the last 30 objects. They are in at most 2 pages. */
    KTEST_EXPECT_GE(t, kmem_reclaim(), NOBJ / PER_PAGE - 2);

    /*
     * The lists of free objects are memory too. NOBJ free objects need 68
     * lists, and a page has room for 28. When all objects are in use again, the
     * lists are empty and must be given back. The CPU keeps two of them, so at
     * least one of the 3 pages is free.
     */
    KTEST_ASSERT(t, use_objects(cache, NOBJ));
    free_objects(cache, NOBJ);
    KTEST_ASSERT(t, use_objects(cache, NOBJ));
    KTEST_EXPECT_GE(t, kmem_reclaim(), 1);

    /* The old lists are gone, so the cache must not use them again. */
    dirty_pages();
    free_objects(cache, NOBJ);

    kmem_cache_destroy(cache);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kmem_cache_reclaim_cycle);

/* Free one object of each of 100 full pages. New objects take their places. */
static void kmem_cache_partial_pages(struct ktest *t)
{
    const uint64 n = free_count();
    const int nobj = 3 * 100;
    struct kmem_cache *cache;
    int i, k, reused = 0;

    cache = kmem_cache_create("kmem_test", LARGE_SIZE, 0, NULL);
    KTEST_ASSERT(t, cache != NULL);
    KTEST_ASSERT(t, use_objects(cache, nobj));

    for (i = 0; i < nobj; i += 3) {
        old_obj[i] = obj[i];
        kmem_cache_free(cache, obj[i]);
    }
    /* This gives the free objects back to their pages. */
    kmem_reclaim();

    for (i = 0; i < nobj; i += 3) {
        obj[i] = kmem_cache_alloc(cache);
        KTEST_ASSERT(t, obj[i] != NULL);

        for (k = 0; k < nobj && old_obj[k] != obj[i]; k += 3) {
            continue;
        }
        if (k < nobj) {
            old_obj[k] = NULL;
            reused++;
        }
    }
    KTEST_EXPECT_EQ(t, reused, nobj / 3);

    free_objects(cache, nobj);
    kmem_cache_destroy(cache);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kmem_cache_partial_pages);

/* Fill one page with objects. The next object needs a second page. */
static void kmem_cache_layout(struct ktest *t)
{
    static const struct {
        uint64 size, align, per_page;
    } layout[] = {
        {1, 0, 252},
        {24, 0, 126},
        {32, 0, 126},
        {64, 0, 63},
        {64, 128, 31},
        {100, 256, 15},
        {LARGE_SIZE, 0, 3},
        {4032, 0, 1},
    };
    struct kmem_cache *cache;
    uint64 n, i, align, bad;

    for (uint32 k = 0; k < NELEM(layout); k++) {
        cache = kmem_cache_create("kmem_test", layout[k].size, layout[k].align,
            NULL);
        KTEST_ASSERT(t, cache != NULL);
        n = free_count();
        align = layout[k].align != 0 ? layout[k].align : 16;
        bad = 0;

        for (i = 0; i <= layout[k].per_page; i++) {
            KTEST_EXPECT_EQ(t, free_count(), n - (i != 0));
            obj[i] = kmem_cache_alloc(cache);
            KTEST_ASSERT(t, obj[i] != NULL);
            bad += (uintptr)obj[i] % align != 0;
            bad += (uintptr)obj[i] % PGSIZE + layout[k].size > PGSIZE;
        }
        KTEST_EXPECT_EQ(t, free_count(), n - 2);
        KTEST_EXPECT_EQ(t, bad, 0UL);

        free_objects(cache, (int)i);
        kmem_cache_destroy(cache);
    }
}
KTEST_CASE(kmem_cache_layout);

static void kmem_cache_too_large(struct ktest *t)
{
    const uint64 n = free_count();

    KTEST_EXPECT(t, kmem_cache_create("kmem_test", 0, 0, NULL) == NULL);

    /* Often enough to see it if a refused cache kept its memory */
    for (int i = 0; i < 2 * NCACHE; i++) {
        KTEST_EXPECT(t, kmem_cache_create("kmem_test", 4033, 0, NULL) == NULL);
    }
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kmem_cache_too_large);

static void construct(void *new)
{
    *(uint64 *)new = NEW_MARK;
    nconstructed++;
}

/* The constructor runs for the objects of a new page, not at every alloc. */
static void kmem_cache_constructor(struct ktest *t)
{
    struct kmem_cache *cache;
    int i, bad = 0;

    nconstructed = 0;
    cache = kmem_cache_create("kmem_test", OBJ_SIZE, 0, construct);
    KTEST_ASSERT(t, cache != NULL);
    KTEST_EXPECT_EQ(t, nconstructed, 0);

    for (int round = 0; round < 2; round++) {
        for (i = 0; i < PER_PAGE; i++) {
            obj[i] = kmem_cache_alloc(cache);
            KTEST_ASSERT(t, obj[i] != NULL);
            bad += obj[i][0] != NEW_MARK;
        }
        KTEST_EXPECT_EQ(t, nconstructed, PER_PAGE);
        KTEST_EXPECT_EQ(t, bad, 0);
        free_objects(cache, PER_PAGE);
    }

    kmem_cache_destroy(cache);
}
KTEST_CASE(kmem_cache_constructor);

/* Old data in the memory of a new cache must not matter. */
static void kmem_cache_dirty_memory(struct ktest *t)
{
    const uint64 n = free_count();
    struct kmem_cache *cache[NCACHE];

    /* The caches do not fit in one page, so one of them gets a new page. */
    dirty_pages();
    for (int i = 0; i < NCACHE; i++) {
        cache[i] = kmem_cache_create("kmem_test", OBJ_SIZE, 0, NULL);
        KTEST_ASSERT(t, cache[i] != NULL);
    }
    for (int i = 0; i < NCACHE; i++) {
        KTEST_EXPECT(t, use_objects(cache[i], 2 * PER_PAGE));
        free_objects(cache[i], 2 * PER_PAGE);
        kmem_cache_destroy(cache[i]);
    }
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kmem_cache_dirty_memory);

static void kmem_cache_no_memory(struct ktest *t)
{
    const uint64 n = free_count();
    struct kmem_cache *cache;
    struct kpage_resv resv;

    cache = kmem_cache_create("kmem_test", OBJ_SIZE, 0, NULL);
    KTEST_ASSERT(t, cache != NULL);
    KTEST_ASSERT(t, use_objects(cache, NOBJ - NOBJ % PER_PAGE));

    /* All pages of the cache are full, and no other page is free. */
    leave_pages(&resv, 0);
    KTEST_EXPECT(t, kmem_cache_alloc(cache) == NULL);

    /* The CPU has no memory for lists of free objects either. */
    free_objects(cache, NOBJ - NOBJ % PER_PAGE);
    KTEST_EXPECT(t, use_objects(cache, NOBJ - 2 * PER_PAGE));
    free_objects(cache, NOBJ - 2 * PER_PAGE);
    kpage_unreserve(&resv);

    kmem_cache_destroy(cache);
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kmem_cache_no_memory);

/* Needs a debug build. The error is found when the CPU returns its objects. */
static void panic_object_freed_twice(struct ktest *t)
{
    struct kmem_cache *cache = kmem_cache_create("kmem_test", OBJ_SIZE, 0,
        NULL);
    void *twice;

    KTEST_ASSERT(t, cache != NULL);
    twice = kmem_cache_alloc(cache);
    KTEST_ASSERT(t, twice != NULL);

    ktest_expect_output(t, "kmem_cache_free: bad address or double free");
    kmem_cache_free(cache, twice);
    kmem_cache_free(cache, twice);
    kmem_cache_destroy(cache);
}
KTEST_SCENARIO(panic_object_freed_twice);
