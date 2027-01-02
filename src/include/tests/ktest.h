/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * ktest.h - tests that run in the kernel
 *
 * A test is a function. KTEST_CASE() adds it to the list of tests, which is the
 * linker section .ktest. The tests run in link order, but a test should not
 * depend on another test.
 *
 * If a KTEST_EXPECT check fails, the test continues, so that one run shows all
 * errors. If a KTEST_ASSERT check fails, the test returns. Use it only where
 * the next lines would crash.
 */

#ifndef _AV6_KTEST_H_
#define _AV6_KTEST_H_

#include <sys/string.h>
#include <sys/types.h>

/* The test ends with a panic. One boot runs one such test, chosen by name. */
#define KTEST_NORETURN 0x01

struct ktest {
    const char *name;
    uint32 index;     /* number of the test, from 1 */
    uint32 checks;    /* number of checks */
    uint32 bad;       /* number of failed checks */
    const char *skip; /* why the test was skipped, or NULL */
    int quiet;        /* do not print failed checks */
};

struct ktest_case {
    const char *name;
    void (*run)(struct ktest *t);
    uint32 flags;
};

void ktest_init(struct ktest *t, const char *name, uint32 index);
int64 ktest_memdiff(const void *a, const void *b, uint64 n);
void ktest_bad(struct ktest *t, const char *file, int lineno, const char *fmt,
    ...) __printflike(4, 5);
void ktest_note(struct ktest *t, const char *fmt, ...) __printflike(2, 3);
void ktest_expect_output(struct ktest *t, const char *text);
void ktest_run_all(void);

#define KTEST_REGISTER(fn, fl)                           \
    static const struct ktest_case __ktest_c_##fn = {    \
        .name = #fn,                                     \
        .run = (fn),                                     \
        .flags = (fl),                                   \
    };                                                   \
    static const struct ktest_case *const __ktest_p_##fn \
        __attribute__((used, section(".ktest"))) = &__ktest_c_##fn

#define KTEST_CASE(fn)     KTEST_REGISTER(fn, 0)
#define KTEST_SCENARIO(fn) KTEST_REGISTER(fn, KTEST_NORETURN)

/*
 * Only for the KTEST_EXPECT and KTEST_ASSERT macros below. abort is executed
 * after a failed check. It is empty for KTEST_EXPECT, return for KTEST_ASSERT.
 */
#define KTEST_BASE_CHECK(t, cond, abort, ...)              \
    do {                                                   \
        (t)->checks++;                                     \
        if (!(cond)) {                                     \
            ktest_bad(t, __FILE__, __LINE__, __VA_ARGS__); \
            abort;                                         \
        }                                                  \
    } while (false)

#define KTEST_BASE_CMP(t, a, op, b, abort)                                  \
    do {                                                                    \
        __typeof__(a) _a = (a);                                             \
        __typeof__(b) _b = (b);                                             \
        KTEST_BASE_CHECK((t), _a op _b, abort, "%s %s %s, got %ld and %ld", \
            #a, #op, #b, (int64)_a, (int64)_b);                             \
    } while (false)

#define KTEST_BASE_MEM(t, a, b, n, abort)                         \
    do {                                                          \
        int64 _d = ktest_memdiff(a, b, n);                        \
        KTEST_BASE_CHECK((t), _d < 0, abort,                      \
            "%s != %s at byte %ld, got %#x want %#x", #a, #b, _d, \
            ((const uchar *)(a))[_d < 0 ? 0 : _d],                \
            ((const uchar *)(b))[_d < 0 ? 0 : _d]);               \
    } while (false)

#define KTEST_SKIP(t, why) \
    do {                   \
        (t)->skip = (why); \
        return;            \
    } while (false)

#define KTEST_EXPECT(t, c) KTEST_BASE_CHECK((t), (c), , "expected %s", #c)
#define KTEST_ASSERT(t, c) KTEST_BASE_CHECK((t), (c), return, "expected %s", #c)

/* For a check in a loop. The message says which round failed. */
#define KTEST_EXPECT_MSG(t, c, ...) KTEST_BASE_CHECK((t), (c), , __VA_ARGS__)

#define KTEST_EXPECT_EQ(t, a, b)    KTEST_BASE_CMP((t), a, ==, b, )
#define KTEST_EXPECT_NE(t, a, b)    KTEST_BASE_CMP((t), a, !=, b, )
#define KTEST_EXPECT_LT(t, a, b)    KTEST_BASE_CMP((t), a, <, b, )
#define KTEST_EXPECT_LE(t, a, b)    KTEST_BASE_CMP((t), a, <=, b, )
#define KTEST_EXPECT_GT(t, a, b)    KTEST_BASE_CMP((t), a, >, b, )
#define KTEST_EXPECT_GE(t, a, b)    KTEST_BASE_CMP((t), a, >=, b, )

#define KTEST_ASSERT_EQ(t, a, b)    KTEST_BASE_CMP((t), a, ==, b, return)
#define KTEST_ASSERT_NE(t, a, b)    KTEST_BASE_CMP((t), a, !=, b, return)
#define KTEST_ASSERT_LT(t, a, b)    KTEST_BASE_CMP((t), a, <, b, return)
#define KTEST_ASSERT_LE(t, a, b)    KTEST_BASE_CMP((t), a, <=, b, return)
#define KTEST_ASSERT_GT(t, a, b)    KTEST_BASE_CMP((t), a, >, b, return)
#define KTEST_ASSERT_GE(t, a, b)    KTEST_BASE_CMP((t), a, >=, b, return)

#define KTEST_EXPECT_MEM_EQ(t, a, b, n) KTEST_BASE_MEM((t), a, b, n, )
#define KTEST_ASSERT_MEM_EQ(t, a, b, n) KTEST_BASE_MEM((t), a, b, n, return)

#endif /* _AV6_KTEST_H_ */
