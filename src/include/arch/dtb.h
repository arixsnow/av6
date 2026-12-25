/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_DTB_H_
#define _AV6_DTB_H_

#include <sys/cpumask.h>
#include <sys/fdt.h>
#include <sys/types.h>

struct mmio_region;

extern int ncpus;

/*
 * Logical CPU id -> MPIDR affinity, from /cpus/cpu@N "reg". cpu_mpidr[0] is
 * the boot CPU. It is the PSCI_CPU_ON target for each logical id.
 */
extern uint64 cpu_mpidr[NCPU_MAX];

enum {
    PSCI_CONDUIT_NONE = 0,
    PSCI_CONDUIT_HVC,
    PSCI_CONDUIT_SMC,
};

extern int psci_conduit;

/* Logical CPUs whose enable-method is "psci". */
extern struct cpumask psci_cpus;

extern uint64 timer_freq_dtb;

void dtb_open(uintptr pa);
void dtb_console(void);
void dtb_init(void);

/* Redistributor region i. Returns 0 past the last one. */
int dtb_gicr(uint32 i, struct mmio_region *r);

int dtb_is_memory(const struct fdt *fdt, const struct fdt_node *node);
int dtb_is_psci(const struct fdt *fdt, const struct fdt_node *node);
int dtb_is_timer(const struct fdt *fdt, const struct fdt_node *node);
int dtb_is_gic(const struct fdt *fdt, const struct fdt_node *node);
int dtb_is_console(const struct fdt *fdt, const struct fdt_node *node);
uint32 dtb_intid(const struct fdt *fdt, const struct fdt_irq *irq);
int dtb_psci_conduit(const struct fdt *fdt, const struct fdt_node *node);
int dtb_cpu_uses_psci(const struct fdt *fdt, const struct fdt_node *cpu);
int dtb_cpu_failed(const struct fdt *fdt, const struct fdt_node *cpu);
uint32 dtb_timer_intid(const struct fdt *fdt, const struct fdt_node *timer);
int dtb_cpu_mpidr(const struct fdt *fdt, const struct fdt_node *cpu, uint32 ac,
    uint64 *mpidr);
int dtb_mmio_region(const struct fdt *fdt, const struct fdt_node *node,
    uint32 i, struct mmio_region *r);
int dtb_gicr_region(const struct fdt *fdt, const struct fdt_node *gic, uint32 i,
    struct mmio_region *r);
uint64 dtb_gicr_stride(const struct fdt *fdt, const struct fdt_node *gic);

#endif /* _AV6_DTB_H_ */
