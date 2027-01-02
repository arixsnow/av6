/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * ktest.c - run the tests and print the results
 *
 * The output format is KTRF (Kernel Test Report Format), version 1. Each line
 * is "ktest: VERB ...". The verbs are ktrf, count, run, note, expect, bad,
 * pass, fail, skip and done.
 *
 * "run" is printed before a test, so that the output names a test that stops
 * the kernel. If "done" is missing, the kernel stopped before the last test
 * ended.
 *
 * The output goes directly to the UART and not to the kernel log, because the
 * kernel log is also tested.
 */

#include <tests/ktest.h>
#include <arch/arm64.h>
#include <arch/cpu.h>
#include <arch/stdarg.h>
#include <dev/console.h>
#include <sys/fmt.h>
#include <sys/param.h>
#include <sys/types.h>

#define KTRF_VERSION   1
#define KTEST_LINE_MAX 256

extern const struct ktest_case *__ktest_start[];
extern const struct ktest_case *__ktest_end[];

static char line[KTEST_LINE_MAX];
static int line_len;

/* Add a text to the line. One byte stays free for the newline. */
static void line_vadd(const char *fmt, va_list ap)
{
    int room = KTEST_LINE_MAX - 1 - line_len;
    int n = vsnprintf(line + line_len, room, fmt, ap);

    line_len += (n < room) ? n : room - 1;
}

static __printflike(1, 2) void line_add(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    line_vadd(fmt, ap);
    va_end(ap);
}

static void line_end(void)
{
    line[line_len] = '\n';
    console_write(line, (uint64)line_len + 1);
    line_len = 0;
}

void ktest_init(struct ktest *t, const char *name, uint32 index)
{
    *t = (struct ktest){.name = name, .index = index};
}

static __printflike(1, 2) void ktest_log(const char *fmt, ...)
{
    va_list ap;

    line_add("ktest: ");
    va_start(ap, fmt);
    line_vadd(fmt, ap);
    va_end(ap);
    line_end();
}

int64 ktest_memdiff(const void *a, const void *b, uint64 n)
{
    const uchar *x = a, *y = b;
    uint64 i;

    for (i = 0; i < n; i++) {
        if (x[i] != y[i]) {
            return (int64)i;
        }
    }

    return -1;
}

/* Print a remark. It does not change the result of the test. */
void ktest_note(struct ktest *t, const char *fmt, ...)
{
    va_list ap;

    line_add("ktest: note %u ", t->index);
    va_start(ap, fmt);
    line_vadd(fmt, ap);
    va_end(ap);
    line_end();
}

/* The test fails if the log does not contain this text. */
void ktest_expect_output(struct ktest *t, const char *text)
{
    ktest_log("expect %u %s", t->index, text);
}

void ktest_bad(struct ktest *t, const char *file, int lineno, const char *fmt,
    ...)
{
    va_list ap;

    t->bad++;

    if (t->quiet) {
        return;
    }

    line_add("ktest: bad %u %s:%d ", t->index, file, lineno);
    va_start(ap, fmt);
    line_vadd(fmt, ap);
    va_end(ap);
    line_end();
}

/* freq is in ticks per second. Dividing first would lose the fraction. */
static uint64 to_us(uint64 ticks, uint64 freq)
{
    if (freq == 0) {
        return 0;
    }

    return (ticks * USEC_PER_SEC) / freq;
}

#ifdef KTEST_SCENARIO_NAME
#define wanted(c)                  \
    (((c)->flags & KTEST_NORETURN) \
        && strcmp((c)->name, KTEST_SCENARIO_NAME) == 0)
#elif defined(KTEST_ONLY)
#define wanted(c)                   \
    (!((c)->flags & KTEST_NORETURN) \
        && strncmp((c)->name, KTEST_ONLY, strlen(KTEST_ONLY)) == 0)
#else
#define wanted(c) (!((c)->flags & KTEST_NORETURN))
#endif

void ktest_run_all(void)
{
    const struct ktest_case *const *v = __ktest_start;
    struct ktest t;
    uint64 freq, us, started;
    uint32 total, n, i, pass, fail, skip;
    int noff;

    total = (uint32)(((uintptr)__ktest_end - (uintptr)__ktest_start)
        / sizeof(*__ktest_start));
    freq = read_cntfrq();
    pass = 0;
    fail = 0;
    skip = 0;

    n = 0;
    for (i = 0; i < total; i++) {
        if (wanted(v[i])) {
            n++;
        }
    }

    ktest_log("ktrf %u", KTRF_VERSION);
    ktest_log("count %u", n);

    started = read_cntpct();

    for (i = 0; i < total; i++) {
        if (!wanted(v[i])) {
            continue;
        }

        ktest_init(&t, v[i]->name, pass + fail + skip + 1);

        ktest_log("run %u %s%s", t.index, t.name,
            (v[i]->flags & KTEST_NORETURN) ? " noreturn" : "");

        noff = cpus[cpuid()].noff;
        us = read_cntpct();

        v[i]->run(&t);

        /* Every push_off() of the test needs a pop_off(). */
        KTEST_EXPECT_EQ(&t, cpus[cpuid()].noff, noff);

        us = to_us(read_cntpct() - us, freq);

        if (t.bad != 0) {
            fail++;
            ktest_log("fail %u %s checks=%u bad=%u us=%lu", t.index, t.name,
                t.checks, t.bad, us);
        } else if (t.skip != NULL) {
            skip++;
            ktest_log("skip %u %s %s", t.index, t.name, t.skip);
        } else {
            pass++;
            ktest_log("pass %u %s checks=%u us=%lu", t.index, t.name, t.checks,
                us);
        }
    }

    ktest_log("done count=%u pass=%u fail=%u skip=%u us=%lu", n, pass, fail,
        skip, to_us(read_cntpct() - started, freq));
}
