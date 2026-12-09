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

/* Kernel page tables */
uintptr boot_alloc(uint64 npages);
void kvminit(void);
void kvminithart(void);
void *mapdev(uintptr pa, uint64 size);
void *mapro(uintptr pa, uint64 size);

/* Per-process kernel stacks (kstack window, with a guard page) */
int kstack_slot_alloc(void);
void kstack_slot_free(int slot);
uint64 kstack_alloc(int idx);
void kstack_free(int idx);

/* User page tables */
pte_t *uvmcreate(void);
int mappages(pte_t *pagetable, uintptr va, uintptr pa, uint64 sz, uint64 perm);
int uvmcopy(pte_t *src, pte_t *dst, uint64 sz);
uint64 uvmalloc(pte_t *pagetable, uint64 oldsz, uint64 newsz,
    struct kpage_list *free);
uint64 uvmdealloc(pte_t *pagetable, uint64 oldsz, uint64 newsz,
    struct kpage_list *free);
void uvmfree(pte_t *pagetable);

/* Address space switch */
void switchuvm(uint16 asid, const pte_t *pagetable);
void switchuvm_reserved(void);
void idmap_retire(void);

/* Cache maintenance */
void icache_sync_page(void *page);

#endif /* _AV6_PMAP_H_ */
