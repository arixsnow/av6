/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for kmalloc() and kfree()
 */

#include <arch/mmu.h>
#include <sys/cdefs.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/kalloc_test.h>
#include <tests/ktest.h>
#include <vm/kmalloc.h>

#define NBLOCK 4

/* The sizes of the kmalloc caches, one byte less and one byte more */
static const uint16 edge[] = {
    1,
    15,
    16,
    17,
    31,
    32,
    33,
    63,
    64,
    65,
    95,
    96,
    97,
    127,
    128,
    129,
    191,
    192,
    193,
    255,
    256,
    257,
    383,
    384,
    385,
    511,
    512,
    513,
    1023,
    1024,
    1025,
};

static void *blk[NBLOCK];

/*
 * Fill four blocks with different bytes and read them back. If a block is
 * smaller than the request, filling it overwrites another block.
 */
static void kmalloc_class_boundaries(struct ktest *t)
{
    uint64 i, j, n;
    int b, bad;

    for (i = 0; i < NELEM(edge); i++) {
        n = edge[i];

        for (b = 0; b < NBLOCK; b++) {
            blk[b] = kmalloc(n);
            KTEST_ASSERT(t, blk[b] != NULL);
            KTEST_EXPECT_EQ(t, (uintptr)blk[b] % 16, 0UL);
            memset(blk[b], 0xA0 + b, n);
        }

        bad = -1;
        for (b = 0; b < NBLOCK && bad < 0; b++) {
            for (j = 0; j < n; j++) {
                if (((uchar *)blk[b])[j] != (uchar)(0xA0 + b)) {
                    bad = b;
                    break;
                }
            }
        }
        KTEST_EXPECT_EQ(t, bad, -1);

        for (b = 0; b < NBLOCK; b++) {
            kfree(blk[b]);
        }
    }
}
KTEST_CASE(kmalloc_class_boundaries);

/*
 * 1025 bytes up to PGSIZE take a whole page. Larger requests fail. An object of
 * a cache is never at the start of a page, because the slab header is there.
 */
static void kmalloc_page_path(struct ktest *t)
{
    static const struct {
        uint64 size;
        bool whole_page;
    } request[] = {
        {KMALLOC_MAX_SLAB, false},
        {KMALLOC_MAX_SLAB + 1, true},
        {PGSIZE, true},
    };
    void *p;

    for (uint32 i = 0; i < NELEM(request); i++) {
        p = kmalloc(request[i].size);
        KTEST_ASSERT(t, p != NULL);
        KTEST_EXPECT_EQ(t, (uintptr)p % PGSIZE == 0, request[i].whole_page);
        kfree(p);
    }

    KTEST_EXPECT_EQ(t, kmalloc(PGSIZE + 1), NULL);
}
KTEST_CASE(kmalloc_page_path);

static void kmalloc_zero_size(struct ktest *t)
{
    void *p = kmalloc(0);

    KTEST_EXPECT_NE(t, p, NULL);
    KTEST_EXPECT_EQ(t, ZERO_OR_NULL_PTR(p), 1);

    kfree(p);
    kfree(NULL);
}
KTEST_CASE(kmalloc_zero_size);

static void kfree_returns_memory(struct ktest *t)
{
    uint64 n;
    void *p;

    /* The cache takes its pages here and keeps them. */
    kfree(kmalloc(96));
    n = free_count();

    for (int i = 0; i < 4096; i++) {
        p = kmalloc(96);
        KTEST_ASSERT(t, p != NULL);
        kfree(p);
    }
    KTEST_EXPECT_EQ(t, free_count(), n);

    for (int i = 0; i < 512; i++) {
        p = kmalloc(PGSIZE);
        KTEST_ASSERT(t, p != NULL);
        kfree(p);
    }
    KTEST_EXPECT_EQ(t, free_count(), n);
}
KTEST_CASE(kfree_returns_memory);
