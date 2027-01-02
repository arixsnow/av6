/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the registers that a CPU sets when it boots
 */

#include <arch/arm64.h>
#include <arch/mte.h>
#include <arch/pan.h>
#include <arch/sysreg.h>
#include <sys/types.h>
#include <tests/ktest.h>

SYSREG_READER(cntkctl_el1)
SYSREG_READER(contextidr_el1)
SYSREG_READER(cpacr_el1)
SYSREG_READER(gcr_el1)
SYSREG_READER(id_aa64dfr0_el1)
SYSREG_READER(mdscr_el1)
SYSREG_READER(pan)
SYSREG_READER(pmuserenr_el0)
SYSREG_READER(tpidr_el0)
SYSREG_READER(tpidrro_el0)

#define ID_AA64DFR0_PMUVER_SHIFT 8
#define ID_AA64DFR0_PMUVER_WIDTH 4
#define ID_AA64DFR0_PMUVER_NONE  0x0
#define ID_AA64DFR0_PMUVER_OTHER 0xf /* not the PMU that Arm defines */

/* Firmware can leave other values here. DIRTY=1 does the same. */
static void el1_state_is_set(struct ktest *t)
{
    const uint64 pmu = SYS_FIELD(read_id_aa64dfr0_el1(), ID_AA64DFR0_PMUVER);

    KTEST_EXPECT_EQ(t, read_cpacr_el1(), 0UL);
    KTEST_EXPECT_EQ(t, read_cntkctl_el1(), 0UL);
    KTEST_EXPECT_EQ(t, read_mdscr_el1(), 0UL);
    KTEST_EXPECT_EQ(t, read_contextidr_el1(), 0UL);
    KTEST_EXPECT_EQ(t, read_tpidr_el0(), 0UL);
    KTEST_EXPECT_EQ(t, read_tpidrro_el0(), 0UL);

    if (pmu != ID_AA64DFR0_PMUVER_NONE && pmu != ID_AA64DFR0_PMUVER_OTHER) {
        KTEST_EXPECT_EQ(t, read_pmuserenr_el0(), 0UL);
    }
}
KTEST_CASE(el1_state_is_set);

/* SPAN = 0 also turns PAN on at every exception entry. */
static void pan_is_on(struct ktest *t)
{
    KTEST_EXPECT_NE(t, read_pan(), 0UL);
    KTEST_EXPECT_EQ(t, read_sctlr_el1() & SCTLR_EL1_SPAN, 0UL);
}
KTEST_CASE(pan_is_on);

/* The CPU checks the tags of a program, but not those of the kernel. */
static void mte_checks_user_tags(struct ktest *t)
{
    const uint64 sctlr = read_sctlr_el1();

    KTEST_EXPECT_EQ(t, sctlr & SCTLR_EL1_TCF0_MASK, SCTLR_EL1_TCF0_SYNC);
    KTEST_EXPECT_EQ(t, sctlr & SCTLR_EL1_TCF_MASK, 0UL);
    KTEST_EXPECT_NE(t, sctlr & SCTLR_EL1_ATA0, 0UL);
    KTEST_EXPECT_NE(t, sctlr & SCTLR_EL1_ATA, 0UL);
    KTEST_EXPECT_EQ(t, read_gcr_el1(), (uint64)GCR_EL1_EXCLUDE_0_F);
}
KTEST_CASE(mte_checks_user_tags);
