/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for the kernel log
 */

#include <arch/arm64.h>
#include <arch/cpu.h>
#include <dev/console.h>
#include <sys/cdefs.h>
#include <sys/fmt.h>
#include <sys/kio.h>
#include <sys/kmsg.h>
#include <sys/proc.h>
#include <sys/spinlock.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/ktest.h>

/*
 * Other CPUs can add records to the log during these tests. kmsg_add() returns
 * the number of the new record, so that a test can find its own records. A test
 * that needs two records in a row repeats kmsg_add() until it has them.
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

    /* The next record must not overwrite the second part. */
    kmsg_add(KERN_INFO, "next\n", 5);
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
    uint64 first, next;
    int before, oldest, newest, past, beyond;

    /* Fill the log. Every wrong number then leads to an existing record. */
    for (int i = 0; i < KMSG_NDESC; i++) {
        kmsg_add(KERN_INFO, "bounds\n", 7);
    }

    do {
        first = kmsg_first_seq();
        next = kmsg_next_seq();
        before = kmsg_read(first - 1, &d, buf);
        oldest = kmsg_read(first, &d, buf);
        newest = kmsg_read(next - 1, &d, buf);
        past = kmsg_read(next, &d, buf);
        beyond = kmsg_read(next + 100, &d, buf);
    } while (kmsg_next_seq() != next);

    KTEST_EXPECT_LT(t, before, 0);
    KTEST_EXPECT_GT(t, oldest, 0);
    KTEST_EXPECT_GT(t, newest, 0);
    KTEST_EXPECT_LT(t, past, 0);
    KTEST_EXPECT_LT(t, beyond, 0);
}
KTEST_CASE(kmsg_read_bounds);

/* A record of len bytes with a different text for each i */
static void wrap_text(char *rec, uint32 i, uint16 len)
{
    uint32 n = (uint32)snprintf(rec, KMSG_RECORD_MAX, "#%04u", i);

    for (; n < len - 1U; n++) {
        rec[n] = (char)('a' + (i + n) % 26);
    }
    rec[len - 1] = '\n';
}

/* Is there no room for one more record of len bytes? */
static bool log_is_full(uint16 len)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 first, next, bytes;

    do {
        first = kmsg_first_seq();
        next = kmsg_next_seq();
        bytes = 0;
        for (uint64 seq = first; seq < next; seq++) {
            bytes += (uint64)kmsg_read(seq, &d, buf);
        }
    } while (kmsg_next_seq() != next);

    if (next - first == KMSG_NDESC) {
        return true;
    }

    return bytes + len > (uint64)KMSG_TEXTSZ;
}

/*
 * Add more records than the log can hold. It must keep as many of the newest
 * ones as possible, and their text must be unchanged.
 */
static void wrap_check(struct ktest *t, uint32 nrec, uint16 len)
{
    static uint64 seqs[KMSG_NDESC + 200];
    struct kmsg_desc d;
    char rec[KMSG_RECORD_MAX], buf[KMSG_RECORD_MAX];
    uint32 i, kept = 0;
    int n;

    KTEST_ASSERT_LE(t, nrec, (uint32)NELEM(seqs));

    for (i = 0; i < nrec; i++) {
        wrap_text(rec, i, len);
        seqs[i] = kmsg_add(KERN_INFO, rec, len);
    }

    KTEST_EXPECT_LT(t, kmsg_read(seqs[0], &d, buf), 0);
    KTEST_EXPECT(t, log_is_full(len));

    for (i = 0; i < nrec; i++) {
        n = kmsg_read(seqs[i], &d, buf);
        if (seqs[i] < kmsg_first_seq()) {
            continue;
        }

        wrap_text(rec, i, len);
        KTEST_ASSERT_EQ(t, n, (int)len);
        KTEST_ASSERT_EQ(t, d.seq, seqs[i]);
        KTEST_ASSERT_MEM_EQ(t, buf, rec, len);
        kept++;
    }
    KTEST_EXPECT_GT(t, kept, 0U);
}

/*
 * Long records fill the text buffer first. Short records fill the list of
 * records first.
 */
static void kmsg_wrap(struct ktest *t)
{
    wrap_check(t, 600, 251);
    wrap_check(t, 600, KMSG_RECORD_MAX);
    wrap_check(t, KMSG_NDESC + 200, 6);
    console_flush();
}
KTEST_CASE(kmsg_wrap);

/*
 * Add records until the next one starts at offset off of the text buffer, and
 * return its number. The added records are short, so the buffer is only half
 * full and has room for more text.
 */
static uint64 pad_log(uint32 off)
{
    static const char pad[] = "...............................\n";
    const uint32 max = sizeof(pad) - 1;
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 next;
    uint32 left;

    for (int i = 0; i < KMSG_NDESC; i++) {
        kmsg_add(KERN_INFO, pad, (uint16)max);
    }

    while (true) {
        next = kmsg_next_seq();
        if (kmsg_read(next - 1, &d, buf) < 0) {
            kmsg_finalize();
            continue;
        }

        left = (off + KMSG_TEXTSZ - (d.off + d.len) % KMSG_TEXTSZ)
            % KMSG_TEXTSZ;
        if (left == 0) {
            return next;
        }
        if (left > max) {
            left = max;
        }
        kmsg_add(KERN_INFO, pad + max - left, (uint16)left);
    }
}

/* Records that start near the end of the text buffer and end at its start */
static void kmsg_text_wraps(struct ktest *t)
{
    static const uint32 at_end[] = {1, 99, 100, 101, 199};
    const uint16 len = 200, half = 100;
    struct kmsg_desc d;
    char rec[KMSG_RECORD_MAX], buf[KMSG_RECORD_MAX];
    uint64 next, seq, cont;

    for (uint32 i = 0; i < NELEM(at_end); i++) {
        wrap_text(rec, i, len);
        do {
            next = pad_log(KMSG_TEXTSZ - at_end[i]);
            seq = kmsg_add(KERN_INFO, rec, half);
            cont = kmsg_add(KERN_CONT, rec + half, len - half);
        } while (seq != next || cont > seq + 1);

        KTEST_ASSERT_EQ(t, cont, seq);
        KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), (int)len);
        KTEST_EXPECT_EQ(t, d.off, KMSG_TEXTSZ - at_end[i]);
        KTEST_EXPECT_MEM_EQ(t, buf, rec, len);
    }

    console_flush();
}
KTEST_CASE(kmsg_text_wraps);

/*
 * KERN_CONT starts a new record if the text does not fit into the old one, or
 * if the text buffer is full. 1024 records of 64 bytes fill the buffer.
 */
static void kmsg_cont_limits(struct ktest *t)
{
    static const struct {
        uint16 fill, len, more;
        bool appended;
    } limit[] = {
        {2, 200, 56, true},
        {2, 200, 57, false},
        {64, 10, 54, true},
        {64, 10, 55, false},
        {2, 1, 1, true},
    };
    char text[KMSG_RECORD_MAX];
    const char *stop = text + sizeof(text);
    uint64 start, seq, cont;

    memset(text, 'x', sizeof(text));
    text[sizeof(text) - 1] = '\n';

    for (uint32 i = 0; i < NELEM(limit); i++) {
        do {
            start = kmsg_next_seq();
            for (int j = 0; j < KMSG_NDESC; j++) {
                kmsg_add(KERN_INFO, stop - limit[i].fill, limit[i].fill);
            }
            seq = kmsg_add(KERN_INFO, text, limit[i].len);
            cont = kmsg_add(KERN_CONT, stop - limit[i].more, limit[i].more);
        } while (kmsg_next_seq() - start != KMSG_NDESC + 1 + (cont != seq));

        KTEST_EXPECT_EQ(t, cont == seq, limit[i].appended);
    }

    console_flush();
}
KTEST_CASE(kmsg_cont_limits);

static void kmsg_record_fields(struct ktest *t)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 seq, before, after;

    before = read_cntpct();
    seq = kmsg_add(KERN_ERR, "fields\n", 7);
    after = read_cntpct();

    buf[7] = 'Z';
    KTEST_ASSERT_EQ(t, kmsg_read(seq, &d, buf), 7);
    KTEST_EXPECT_GE(t, d.ts, before);
    KTEST_EXPECT_LE(t, d.ts, after);
    KTEST_EXPECT_EQ(t, d.caller, KMSG_CALLER_CPU | (uint32)cpuid());
    KTEST_EXPECT_EQ(t, d.len, 7);
    KTEST_EXPECT_EQ(t, d.level, KERN_ERR);
    KTEST_EXPECT_EQ(t, d.flags, KMSG_F_FINAL);

    /* kmsg_read() writes nothing behind the text. */
    KTEST_EXPECT_EQ(t, buf[7], 'Z');
}
KTEST_CASE(kmsg_record_fields);

/*
 * An exception inside kmsg_add() can call kmsg_add() again. The CPU must not
 * wait for the lock that it holds itself. The text goes to the UART.
 */
static void kmsg_nested_call(struct ktest *t)
{
    static const char text[] = "nested call\nnot printed";
    struct cpu *c;
    uint64 seq;

    ktest_expect_output(t, "nested call");

    push_off();
    c = &cpus[cpuid()];
    c->in_kmsg = 1;
    seq = kmsg_add(KERN_INFO, text, 12);
    c->in_kmsg = 0;
    pop_off();

    KTEST_EXPECT_EQ(t, seq, KMSG_NO_SEQ);
}
KTEST_CASE(kmsg_nested_call);

/* Add a record as if another process ran on this CPU. */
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
    KTEST_EXPECT_EQ(t, d.level, KERN_INFO);
    KTEST_EXPECT_MEM_EQ(t, buf, "other\n", 6);
}
KTEST_CASE(kmsg_cont_other_caller);
