/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * physmem.h - physical memory map
 *
 * DRAM does not start at 0 and need not be contiguous: it occupies one or more
 * banks at addresses the board chose, and the device tree reports them. Two
 * sets are kept:
 *      mapped ranges       banks minus no-map regions  -> kvminit maps these
 *      avail segments      banks minus exclusions      -> kalloc frees these
 *
 * Exclusions are the kernel image, the device tree, page 0, what the firmware
 * reserves and whatever physmem_alloc() handed out. A no-map region is always
 * excluded too. The arrays are static, because they are needed to find the
 * first free page. Overflow panics. A bank is never silently dropped.
 */

#ifndef _AV6_PHYSMEM_H_
#define _AV6_PHYSMEM_H_

#include <sys/types.h>

#define MAX_HWCNT 16  /* DTB-reported banks */
#define MAX_EXCNT 128 /* excluded ranges */

/* An exclusion splits a segment in two at most. */
#define VM_PHYSSEG_MAX (MAX_HWCNT + MAX_EXCNT)

struct page;

struct region {
    uint64 addr;
    uint64 size;
};

/*
 * [start, end) of usable RAM, page-aligned. first_page addresses this segment's
 * slice of the descriptor array, so PA -> struct page is
 * &first_page[(pa - start) >> PGSHIFT]. Per-segment bases are what let holes
 * between banks cost no descriptors. NULL until kinit().
 */
struct vm_phys_seg {
    uint64 start;
    uint64 end;
    struct page *first_page;
};

extern struct vm_phys_seg vm_phys_segs[VM_PHYSSEG_MAX];
extern int vm_phys_nsegs;

/* Record a RAM bank. dtb_init() only. Sorted insert, coalescing neighbours. */
void physmem_hardware_region(uint64 pa, uint64 size);

/* Bank i or no-map region i, lowest first. False past the last one. */
bool physmem_bank(int i, struct region *bank);
bool physmem_nomap(int i, struct region *region);

/* Withhold a range from kalloc. Must precede physmem_avail(). */
void physmem_exclude_region(uint64 pa, uint64 size);

/* The same, and keep the range out of the direct map. */
void physmem_nomap_region(uint64 pa, uint64 size);

/* The first range at or above pa that the direct map covers. False if none. */
bool physmem_next_mapped(uint64 pa, struct region *range);

/*
 * Take size bytes from the top of the highest free range that holds them, and
 * exclude them. Returns the PA, or 0 if no range is big enough. Only for use
 * before kinit().
 */
uint64 physmem_alloc(uint64 size);

/*
 * Subtract the exclusions from the hardware regions and publish the result in
 * vm_phys_segs[]. Idempotent: kinit() runs it twice, once to size the
 * descriptor array and again after excluding the array itself.
 */
void physmem_avail(void);

/* Segment containing pa, or NULL. Linear scan: a board has few segments. */
struct vm_phys_seg *physmem_seg(uint64 pa);

uint64 physmem_size(void); /* usable bytes. holes and exclusions omitted */

void physmem_print(void);

#endif /* _AV6_PHYSMEM_H_ */
