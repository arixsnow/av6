/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_PMAP_H_
#define _AV6_PMAP_H_

#include <sys/types.h>

struct kpage_list;
struct kpage_resv;
struct mmio_region;

/* Kernel page tables */
void kvminit(void);
void kvminithart(void);
void *mapdev(const struct mmio_region *r);
void *mapro(uintptr pa, uint64 size);

/* Per-process kernel stacks (kstack window, with a guard page) */
int kstack_slot_alloc(void);
void kstack_slot_free(int slot);
uint64 kstack_alloc(int idx);
void kstack_free(int idx);

/* User page tables */
pte_t *uvmcreate(void);
uint64 pt_max_pages(uintptr start, uintptr end);
void mappage(pte_t *pagetable, uintptr va, uintptr pa, uint64 perm,
    struct kpage_resv *resv);
int uvmcopy(pte_t *src, pte_t *dst, uint64 sz);
int uvmalloc(pte_t *pagetable, uint64 oldsz, uint64 newsz);
void uvmdealloc(pte_t *pagetable, uint64 oldsz, uint64 newsz,
    struct kpage_list *free);
void uvmfree(pte_t *pagetable);

/* Address space switch */
void switchuvm(uint16 asid, const pte_t *pagetable);
void switchuvm_reserved(void);
void idmap_retire(void);

/* Cache maintenance */
void icache_sync_page(void *page);

#endif /* _AV6_PMAP_H_ */
