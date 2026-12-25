/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * smp.c - multi-core boot via PSCI
 *
 * PSCI (Power State Coordination Interface) is ARM's firmware API
 * for CPU power management.
 */

#include <arch/smp.h>
#include <arch/arm64.h>
#include <arch/cpu.h>
#include <arch/dtb.h>
#include <arch/entry.h>
#include <arch/gic.h>
#include <arch/memlayout.h>
#include <arch/pmap.h>
#include <arch/timer.h>
#include <sys/kio.h>
#include <sys/proc.h>
#include <sys/types.h>

/* PSCI function IDs (SMC Calling Convention, 64-bit) */
#define PSCI_CPU_ON            0xC4000003UL

#define PSCI_RET_NOT_SUPPORTED (-1)

#define SMP_ONLINE_SECS        5
#define SMP_ONLINE_SPINS       500000000UL

/* Per-CPU state */
struct cpu cpus[NCPU_MAX];

extern void mpentry(void);

static int64 psci_call(uint64 fn, uint64 arg0, uint64 arg1, uint64 arg2)
{
    register uint64 x0 asm("x0") = fn;
    register uint64 x1 asm("x1") = arg0;
    register uint64 x2 asm("x2") = arg1;
    register uint64 x3 asm("x3") = arg2;

    if (psci_conduit == PSCI_CONDUIT_SMC) {
        asm volatile("smc #0"
            : "+r"(x0)
            : "r"(x1), "r"(x2), "r"(x3)
            : "memory");
    } else if (psci_conduit == PSCI_CONDUIT_HVC) {
        asm volatile("hvc #0"
            : "+r"(x0)
            : "r"(x1), "r"(x2), "r"(x3)
            : "memory");
    } else {
        return PSCI_RET_NOT_SUPPORTED;
    }

    return (int64)x0;
}

static bool smp_wait_online(int i)
{
    uint64 deadline, freq, spins;

    freq = read_cntfrq();
    spins = SMP_ONLINE_SPINS;
    deadline = (freq != 0) ? read_cntpct() + freq * SMP_ONLINE_SECS : 0;

    while (cpus[i].online == 0) {
        if (panic_in_progress()) {
            panic_stop_self();
        }

        if (freq != 0) {
            if (read_cntpct() >= deadline) {
                break;
            }
        } else if (--spins == 0) {
            break;
        }
    }

    if (cpus[i].online == 0) {
        return false;
    }

    dmb(); /* pairs with the dsb_ishst() in mpmain() */
    return true;
}

/*
 * Wake all secondary CPUs.
 * Called by BSP (CPU 0) after its own init is complete
 */
void smp_init(void)
{
    int i, online;
    int64 ret;

    cpus[cpuid()].online = 1;
    online = 1;

    if (ncpus > 1 && psci_conduit == PSCI_CONDUIT_NONE) {
        pr_warn("smp: no PSCI conduit, %d secondary CPUs not started\n",
            ncpus - 1);
    } else if (ncpus > 1) {
        printk("smp: bringing up %d secondary CPUs\n", ncpus - 1);
    }

    for (i = 1; i < ncpus && psci_conduit != PSCI_CONDUIT_NONE; i++) {
        if (!cpumask_test(&psci_cpus, i)) {
            pr_warn("smp: CPU %d enable-method is not psci, not started\n", i);
            continue;
        }

        /* The new CPU reads what was written so far. */
        dsb_ishst();

        /*
         * PSCI CPU_ON:
         *      arg0 = target MPIDR (which core to wake)
         *      arg1 = entry point (where it starts executing)
         *      arg2 = context ID (passed in x0 to the entry point)
         *
         * We pass CPU ID as context so mpentry can set
         * tpidr_el1 without reading MPIDR.
         */
        ret = psci_call(PSCI_CPU_ON, cpu_mpidr[i], IMAGE_TO_PA(mpentry), i);
        if (ret != 0) {
            pr_warn("smp: CPU %d PSCI CPU_ON failed (error %ld)\n", i, ret);
            continue;
        }

        /* wait for CPU i to come online before waking up the next */
        if (!smp_wait_online(i)) {
            pr_warn("smp: CPU %d did not come online\n", i);
            continue;
        }

        online++;
    }
    printk("smp: %d of %d CPUs are online\n", online, ncpus);
}

void mpmain(void)
{
    idmap_retire();
    kvminithart();
    gic_inithart();
    timer_inithart();

    printk("cpu%d: online\n", cpuid());

    /* Publish the per-CPU setup above before smp_init() can observe it. */
    dsb_ishst();
    cpus[cpuid()].online = 1;
    daif_procctx();
    scheduler();
}
