/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests that end with a panic
 *
 * make check SCENARIO=<name> runs one of them. The log must contain every text
 * that the test gives to ktest_expect_output(). Each line with PANIC must
 * contain one of these texts, and nothing may be printed after the last one.
 */

#include <arch/arm64.h>
#include <arch/memlayout.h>
#include <sys/kio.h>
#include <sys/kmsg.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/types.h>
#include <tests/ktest.h>

/* An idle CPU finds a new thread at its next timer tick, within 100 ms. */
#define HELPER_WAIT_MS 1000
#define FLOOD_LINES    50

static volatile int helper_up[NCPU_MAX];
static volatile int release;

static bool wait_for_helper(int i)
{
    uint64 deadline;

    deadline = read_cntpct() + (read_cntfrq() * HELPER_WAIT_MS) / MSEC_PER_SEC;

    while (read_cntpct() < deadline) {
        if (helper_up[i]) {
            return true;
        }
    }

    return false;
}

/* The boot CPU is busy with the test, so this needs a second CPU. */
static bool start_helper(void (*fn)(void), int i, const char *name)
{
    if (kthread_add(fn, (void *)(uintptr)i, name) < 0) {
        return false;
    }

    return wait_for_helper(i);
}

static void load_thread(void)
{
    char line[128];
    int i, id;

    id = (int)(uintptr)myproc()->isrc;

    for (i = 0; i < (int)sizeof(line) - 1; i++) {
        line[i] = 'a' + (id % 26);
    }

    line[sizeof(line) - 1] = '\0';

    helper_up[id] = 1;

    while (true) {
        printk("load%d %s\n", id, line);
    }
}

/* Needs EL2=1, so that hvc reaches the EL2 vectors. */
static void panic_el2_trap(struct ktest *t)
{
    ktest_expect_output(t, "unexpected trap to EL2");

    __asm__ volatile("hvc #0x7f" ::: "memory");
}
KTEST_SCENARIO(panic_el2_trap);

static void panic_load(struct ktest *t)
{
    int i, up = 0;

    ktest_expect_output(t, "PANIC (cpu0): panic under load");

    for (i = 0; i < 3; i++) {
        if (start_helper(load_thread, i, "ktload")) {
            up++;
        }
    }

    KTEST_ASSERT_GT(t, up, 0);
    ktest_note(t, "%d load threads running", up);

    panic("panic under load");
}
KTEST_SCENARIO(panic_load);

/*
 * Two CPUs panic at the same time. Interrupts are off on both, so that the
 * first panic cannot stop the other CPU before it panics too.
 */
static void racer_thread(void)
{
    irq_disable();
    helper_up[0] = 1;

    while (release == 0) {
        continue;
    }

    panic("concurrent panic from cpu%d", cpuid());
}

static void panic_concurrent(struct ktest *t)
{
    ktest_expect_output(t, "): concurrent panic from cpu");

    KTEST_ASSERT(t, start_helper(racer_thread, 0, "ktrace"));

    irq_disable();
    release = 1;
    panic("concurrent panic from cpu%d", cpuid());
}
KTEST_SCENARIO(panic_concurrent);

static void wedge_thread(void)
{
    irq_disable();
    helper_up[0] = 1;

    while (true) {
        continue;
    }
}

static void panic_wedge(struct ktest *t)
{
    ktest_expect_output(t, "PANIC: 1 CPUs did not stop");
    ktest_expect_output(t, "still running ktwedge");
    ktest_expect_output(t, "PANIC (cpu0): one CPU is wedged");

    KTEST_ASSERT(t, start_helper(wedge_thread, 0, "ktwedge"));
    panic("one CPU is wedged");
}
KTEST_SCENARIO(panic_wedge);

static void panic_thread(void)
{
    helper_up[0] = 1;

    while (release == 0) {
        continue;
    }

    panic("the boot CPU is wedged");
}

/* The boot CPU runs the tests. Here it is the CPU that does not stop. */
static void panic_wedge_boot_cpu(struct ktest *t)
{
    ktest_expect_output(t, "PANIC: 1 CPUs did not stop");
    ktest_expect_output(t, "PANIC: cpu0 still running");
    ktest_expect_output(t, "): the boot CPU is wedged");

    KTEST_ASSERT(t, start_helper(panic_thread, 0, "ktpanic"));

    irq_disable();
    release = 1;

    while (true) {
        continue;
    }
}
KTEST_SCENARIO(panic_wedge_boot_cpu);

/* The string is not mapped, so panic() itself causes a data abort. */
static void panic_in_panic(struct ktest *t)
{
    ktest_expect_output(t, "PANIC (cpu0): the first message");
    ktest_expect_output(t, "PANIC (cpu0): data abort");

    panic("the first message %s", (const char *)KSTACK_WINDOW);
}
KTEST_SCENARIO(panic_in_panic);

/* Add messages to the log faster than the UART can print them. */
static void flood_thread(void)
{
    const char text[] = "flood\n";

    for (uint64 n = 0;; n++) {
        kmsg_add(KERN_INFO, text, sizeof(text) - 1);
        if (n == KMSG_NDESC) {
            helper_up[0] = 1; /* one message more than the log can hold */
        }
    }
}

static void panic_in_flood(struct ktest *t)
{
    ktest_expect_output(t, "messages dropped");
    ktest_expect_output(t, "PANIC (cpu0): the log is flooded");

    KTEST_ASSERT(t, start_helper(flood_thread, 0, "ktflood"));

    for (int i = 0; i < FLOOD_LINES; i++) {
        printk("line %d\n", i);
    }

    panic("the log is flooded");
}
KTEST_SCENARIO(panic_in_flood);
