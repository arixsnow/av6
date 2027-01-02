/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#include <arch/arm64.h>
#include <arch/asid.h>
#include <arch/dtb.h>
#include <arch/entry.h>
#include <arch/gic.h>
#include <arch/platform.h>
#include <arch/pmap.h>
#include <arch/smp.h>
#include <arch/timer.h>
#include <dev/console.h>
#include <sys/intr.h>
#include <sys/kio.h>
#include <sys/proc.h>
#include <vm/kalloc.h>
#include <vm/kmalloc.h>
#include <vm/kmem.h>

#ifdef AV6_KTEST
#include <tests/ktest.h>
#endif

void main(uintptr dtb_pa)
{
    idmap_retire();
    printk("AV6 [AArch64] booting...\n");

    dtb_open(dtb_pa);
    dtb_console();
    console_init((uintptr)mapdev(&platform.uart));

    /* Can panic, so it needs the console. */
    kvminithart();
    dtb_init();

    kvminit();
    kinit();
    kmem_init();
    kmalloc_init();
    procinit();
    asid_init();
    gic_init();
    intr_init();
    timer_init();
    console_config();
    gic_inithart();
    timer_inithart();
    smp_init();

#ifdef AV6_KTEST
    ktest_run_all();
#endif

    userinit();
    daif_procctx();
    printk("BSP: enabling scheduler...\n");
    scheduler();

    /* Halt until interrupted - timer will wake us every 100ms */
    while (true) {
        wfi();
    }
}
