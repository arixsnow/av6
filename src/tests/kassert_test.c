/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Test suite for the invariant macros.
 */

#include <arch/arm64.h>
#include <sys/kassert.h>
#include <sys/kmsg.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/ktest.h>

static void kwarn_returns_condition(struct ktest *t)
{
    int taken;

    KTEST_EXPECT_EQ(t, KWARN(1), 1);
    KTEST_EXPECT_EQ(t, KWARN(0), 0);

    KTEST_EXPECT_EQ(t, KWARN(7), 1);

    taken = 0;
    if (KWARN(1 == 1)) {
        taken = 1;
    }
    KTEST_EXPECT_EQ(t, taken, 1);

    taken = 0;
    if (KWARN(1 == 0)) {
        taken = 1;
    }
    KTEST_EXPECT_EQ(t, taken, 0);
}
KTEST_CASE(kwarn_returns_condition);

#ifdef AV6_INVARIANTS
/*
 * Warnings from this CPU since record base, or -1 if some of those records are
 * already overwritten. Other CPUs log at the same time.
 */
static int warnings_since(uint64 base)
{
    uint64 seq, end = kmsg_next_seq();
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    int n = 0;

    for (seq = base; seq < end; seq++) {
        if (kmsg_read(seq, &d, buf) >= 6
            && d.caller == (KMSG_CALLER_CPU | (uint32)cpuid())
            && strncmp(buf, "WARN: ", 6) == 0) {
            n++;
        }
    }

    return (kmsg_first_seq() <= base) ? n : -1;
}
#endif

static void kwarn_reports_when_armed(struct ktest *t)
{
#ifndef AV6_INVARIANTS
    KTEST_SKIP(t, "needs DEBUG=1");
#else
    uint64 base;
    int n;

    do {
        base = kmsg_next_seq();
        KWARN(1);
        n = warnings_since(base);
    } while (n < 0);
    KTEST_EXPECT_EQ(t, n, 1);

    do {
        base = kmsg_next_seq();
        KWARN(0);
        n = warnings_since(base);
    } while (n < 0);
    KTEST_EXPECT_EQ(t, n, 0);
#endif
}
KTEST_CASE(kwarn_reports_when_armed);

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
