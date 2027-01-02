/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_KALLOC_TEST_H_
#define _AV6_KALLOC_TEST_H_

#include <sys/types.h>

struct kpage_resv;

/* How many pages can be reserved now */
uint64 free_count(void);

/* Reserve all pages but n, so that a test can run out of memory. */
void leave_pages(struct kpage_resv *resv, uint64 n);

/* Fill the next pages that are allocated, so that they are not zero. */
void dirty_pages(void);

#endif /* _AV6_KALLOC_TEST_H_ */
