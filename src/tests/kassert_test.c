/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Test suite for the invariant macros.
 */

#include <sys/kassert.h>
#include <sys/types.h>
#include <tests/ktest.h>

static void kassert_is_gated(struct ktest *t)
{
#ifdef AV6_INVARIANTS
    KTEST_SKIP(t, "a live KASSERT would panic");
#else
    KASSERT(0, "must not fire");
    KTEST_EXPECT_EQ(t, 1, 1);
#endif
}
KTEST_CASE(kassert_is_gated);
