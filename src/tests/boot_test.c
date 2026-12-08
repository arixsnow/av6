/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Test suite for the register state el_setup leaves behind.
 */

#include <arch/arm64.h>
#include <arch/sysreg.h>
#include <sys/types.h>
#include <tests/ktest.h>

static void el1_state_is_set(struct ktest *t)
{
    KTEST_EXPECT_EQ(t, read_sysreg(cpacr_el1), 0UL);
    KTEST_EXPECT_EQ(t, read_sysreg(cntkctl_el1), 0UL);
    KTEST_EXPECT_EQ(t, read_sysreg(mdscr_el1), 0UL);
    KTEST_EXPECT_EQ(t, read_sysreg(contextidr_el1), 0UL);
}
KTEST_CASE(el1_state_is_set);
