/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the macros in ktest.h
 */

#include <sys/types.h>
#include <tests/ktest.h>

/* A check that does not use the macros in ktest.h. They can be wrong here. */
#define SELF_CHECK(t, c)                                           \
    do {                                                           \
        if (!(c)) {                                                \
            ktest_bad((t), __FILE__, __LINE__, "expected %s", #c); \
        }                                                          \
    } while (false)

/* Three good checks and three bad checks, one of each kind */
static void expect_then_mark(struct ktest *inner, bool *reached)
{
    KTEST_EXPECT(inner, true);
    KTEST_EXPECT_EQ(inner, 2, 2);
    KTEST_EXPECT_MEM_EQ(inner, "abc", "abd", 2);
    KTEST_EXPECT(inner, false);
    KTEST_EXPECT_EQ(inner, 1, 2);
    KTEST_EXPECT_MEM_EQ(inner, "abc", "abd", 3);
    *reached = true;
}

static void assert_then_mark(struct ktest *inner, bool *reached)
{
    KTEST_ASSERT(inner, false);
    *reached = true;
}

static void skip_then_mark(struct ktest *inner, bool *reached)
{
    KTEST_SKIP(inner, "scratch");
    *reached = true;
}

static void ktest_expect_continues(struct ktest *t)
{
    struct ktest inner = {.quiet = 1};
    bool reached = false;

    expect_then_mark(&inner, &reached);

    SELF_CHECK(t, reached);
    SELF_CHECK(t, inner.checks == 6);
    SELF_CHECK(t, inner.bad == 3);
}
KTEST_CASE(ktest_expect_continues);

static void ktest_assert_aborts(struct ktest *t)
{
    struct ktest inner = {.quiet = 1};
    bool reached = false;

    assert_then_mark(&inner, &reached);

    SELF_CHECK(t, !reached);
    SELF_CHECK(t, inner.bad == 1);
}
KTEST_CASE(ktest_assert_aborts);

static void ktest_skip_no_failure(struct ktest *t)
{
    struct ktest inner = {.quiet = 1};
    bool reached = false;

    skip_then_mark(&inner, &reached);

    SELF_CHECK(t, !reached);
    SELF_CHECK(t, inner.bad == 0);
    SELF_CHECK(t, inner.skip != NULL);
}
KTEST_CASE(ktest_skip_no_failure);
