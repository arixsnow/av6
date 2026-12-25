/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Test suite for the kernel message ring.
 */

#include <arch/arm64.h>
#include <arch/cpu.h>
#include <dev/console.h>
#include <sys/fmt.h>
#include <sys/kio.h>
#include <sys/kmsg.h>
#include <sys/proc.h>
#include <sys/spinlock.h>
#include <sys/types.h>
#include <tests/ktest.h>

/*
 * Other CPUs log while these cases run. A case finds its own records by the
 * number kmsg_add() returned, and starts over if another record came between.
 */

static void kmsg_seq_contiguous(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 first, last, seq;
    int i;

    first = kmsg_add(KERN_INFO, "seq\n", 4);
    last = first;
    for (i = 1; i < 8; i++) {
        seq = kmsg_add(KERN_INFO, "seq\n", 4);
        KTEST_ASSERT_GT(t, seq, last);
        last = seq;
    }

    for (seq = first; seq <= last; seq++) {
        KTEST_ASSERT_GT(t, kmsg_read(seq, &d, buf), 0);
        KTEST_EXPECT_EQ(t, d.seq, seq);
    }
}
KTEST_CASE(kmsg_seq_contiguous);

static void kmsg_cont_appends(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 seq, cont;

    do {
        seq = kmsg_add(KERN_WARNING, "abc", 3);
        cont = kmsg_add(KERN_CONT, "def\n", 4);
    } while (cont > seq + 1);

    KTEST_ASSERT_EQ(t, cont, seq);
    KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), 7);

    KTEST_EXPECT_EQ(t, d.level, KERN_WARNING);
    KTEST_EXPECT_MEM_EQ(t, buf, "abcdef\n", 7);
}
KTEST_CASE(kmsg_cont_appends);

static void kmsg_open_is_hidden(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 seq;
    int len;

    do {
        seq = kmsg_add(KERN_INFO, "open", 4);
        len = kmsg_read(seq, &d, buf);
    } while (kmsg_next_seq() > seq + 1);

    KTEST_EXPECT_LT(t, len, 0);

    kmsg_finalize();

    KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), 4);
    KTEST_EXPECT_MEM_EQ(t, buf, "open", 4);
}
KTEST_CASE(kmsg_open_is_hidden);

static void kmsg_next_record_closes(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 seq, next;
    int len;

    do {
        seq = kmsg_add(KERN_INFO, "first", 5);
        len = kmsg_read(seq, &d, buf);
        next = kmsg_add(KERN_INFO, "second\n", 7);
    } while (next > seq + 1);

    KTEST_EXPECT_LT(t, len, 0);
    KTEST_ASSERT_EQ(t, next, seq + 1);
    KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), 5);
    KTEST_EXPECT_MEM_EQ(t, buf, "first", 5);
}
KTEST_CASE(kmsg_next_record_closes);

static void kmsg_record_cap(struct ktest *t)
{
    struct kmsg_desc d;
    char big[KMSG_RECORD_MAX + 64];
    char buf[KMSG_RECORD_MAX];
    uint64 seq;
    int i;

    for (i = 0; i < (int)sizeof(big); i++) {
        big[i] = 'x';
    }

    seq = kmsg_add(KERN_INFO, big, sizeof(big));
    kmsg_add(KERN_INFO, "cap\n", 4);

    KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), KMSG_RECORD_MAX);
    KTEST_EXPECT_EQ(t, d.len, KMSG_RECORD_MAX);
}
KTEST_CASE(kmsg_record_cap);

static void kmsg_read_bounds(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 next, seq;
    int oldest, past, beyond;

    seq = kmsg_add(KERN_INFO, "bounds\n", 7);
    KTEST_EXPECT_EQ(t, kmsg_read(seq, &d, buf), 7);

    do {
        next = kmsg_next_seq();
        oldest = kmsg_read(kmsg_first_seq(), &d, buf);
        past = kmsg_read(next, &d, buf);
        beyond = kmsg_read(next + 100, &d, buf);
    } while (kmsg_next_seq() != next);

    KTEST_EXPECT_GT(t, oldest, 0);
    KTEST_EXPECT_LT(t, past, 0);
    KTEST_EXPECT_LT(t, beyond, 0);
}
KTEST_CASE(kmsg_read_bounds);

static void kmsg_wrap(struct ktest *t)
{
    static uint64 seqs[KMSG_NDESC + 200];
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    char rec[8];
    uint64 first, next;
    uint32 i;
    int len, past;

    for (i = 0; i < NELEM(seqs); i++) {
        snprintf(rec, sizeof(rec), "#%04u\n", i);
        seqs[i] = kmsg_add(KERN_INFO, rec, 6);
    }

    /* The slot of the next record still holds an old one. */
    do {
        next = kmsg_next_seq();
        first = kmsg_first_seq();
        past = kmsg_read(next, &d, buf);
    } while (kmsg_next_seq() != next);

    KTEST_ASSERT_EQ(t, next - first, (uint64)KMSG_NDESC);
    KTEST_EXPECT_LT(t, past, 0);
    KTEST_EXPECT_LT(t, kmsg_read(seqs[0], &d, buf), 0);

    for (i = 0; i < NELEM(seqs); i++) {
        len = kmsg_read(seqs[i], &d, buf);
        if (seqs[i] < kmsg_first_seq()) {
            continue;
        }

        snprintf(rec, sizeof(rec), "#%04u\n", i);
        KTEST_ASSERT_EQ(t, len, 6);
        KTEST_ASSERT_EQ(t, d.seq, seqs[i]);
        KTEST_ASSERT_MEM_EQ(t, buf, rec, 6);
    }

    console_flush();
}
KTEST_CASE(kmsg_wrap);

/* kmsg_add() as if another process ran on this CPU */
static uint64 kmsg_add_as_other(int level, const char *text, uint16 len)
{
    static struct proc other;
    struct proc *saved;
    struct cpu *c;
    uint64 seq;

    push_off();
    c = &cpus[cpuid()];
    saved = c->proc;

    other.pid = 1000000;
    c->proc = &other;
    seq = kmsg_add(level, text, len);
    c->proc = saved;
    pop_off();

    return seq;
}

static void kmsg_cont_other_caller(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 seq, cont;

    do {
        seq = kmsg_add(KERN_INFO, "owner", 5);
        cont = kmsg_add_as_other(KERN_CONT, "other\n", 6);
    } while (cont > seq + 1);

    KTEST_ASSERT_EQ(t, cont, seq + 1);
    KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), 5);
    KTEST_EXPECT_MEM_EQ(t, buf, "owner", 5);
    KTEST_ASSERT_EQ(t, kmsg_read(cont, &d, buf), 6);
    KTEST_EXPECT_MEM_EQ(t, buf, "other\n", 6);
}
KTEST_CASE(kmsg_cont_other_caller);
