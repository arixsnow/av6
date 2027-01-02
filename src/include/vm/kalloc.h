/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_KALLOC_H_
#define _AV6_KALLOC_H_

#include <sys/types.h>

void kinit(void);

/*
 * The page allocator: one page. kmalloc() sits on top for variable-size
 * requests and takes the slab of a whole page from here.
 */

char *kpage_alloc(void);
void kpage_free(const char *vaddr);

/*
 * Reserve all pages before work that must not run out of memory in the middle.
 *
 * kpage_reserve() reserves n free pages, or returns false. After that,
 * kpage_take() cannot fail. kpage_unreserve() gives back the pages that were
 * not taken.
 */
struct kpage_resv {
    uint64 left;
};

bool kpage_reserve(struct kpage_resv *resv, uint64 n);
char *kpage_take(struct kpage_resv *resv);
void kpage_unreserve(struct kpage_resv *resv);

/*
 * A page the TLB may still reach waits on a kpage_list until the caller has
 * invalidated the TLB.
 */
struct page;

struct kpage_list {
    struct page *head;
};

void kpage_defer(struct kpage_list *list, const char *vaddr);
void kpage_free_list(struct kpage_list *list);

void kpage_set_slab(void *va);
int kpage_is_slab(void *va);

#endif /* _AV6_KALLOC_H_ */
