/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_PMAP_TEST_H_
#define _AV6_PMAP_TEST_H_

#include <sys/types.h>

/* The L3 entry for va, or 0 if a table on the way is missing. */
pte_t leaf_entry(const pte_t *table, uintptr va);

#endif /* _AV6_PMAP_TEST_H_ */
