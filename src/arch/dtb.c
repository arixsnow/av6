/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * dtb.c
 *
 * Pulls out the handful of facts the kernel needs before it can do anything:
 * CPU count and MPIDRs, DRAM banks, the memory the firmware reserves, the PSCI
 * conduit, the timer frequency, and the registers of the console and the
 * interrupt controller.
 *
 * One consumer per node type. The walk and its bounds live in the fdt reader.
 */

#include <arch/dtb.h>
#include <arch/arm64.h>
#include <arch/gic.h>
#include <arch/memlayout.h>
#include <arch/mmu.h>
#include <arch/platform.h>
#include <arch/pmap.h>
#include <sys/fdt.h>
#include <sys/kio.h>
#include <sys/string.h>
#include <sys/types.h>
#include <vm/physmem.h>

/* First cell of a GIC interrupt specifier */
#define DT_INTR_SPI      0
#define DT_INTR_PPI      1

#define DT_TIMER_PHYS_NS 1

/* The boot protocol allows no more. */
#define DTB_SIZE_MAX (2UL << 20)

/* Runtime hardware parameters */
int ncpus;
int psci_conduit;
struct cpumask psci_cpus;
uint64 timer_freq_dtb;
struct platform platform;
uint64 cpu_mpidr[NCPU_MAX];

static uint64 boot_mpidr;
static int nbanks;
static int boot_found;
static int cpu_overflow;
static uint32 uart_clk_phandle;
static struct fdt boot_fdt;
static struct region boot_fdt_pages;
static struct fdt_node gic_node;

/* A non-zero fourth cell names a PPI partition, which AV6 does not support. */
uint32 dtb_intid(const struct fdt *fdt, const struct fdt_irq *irq)
{
    uint32 n;

    if (!dtb_is_gic(fdt, &irq->ctrl)
        || (irq->ncells != 3 && (irq->ncells != 4 || irq->cells[3] != 0))) {
        return 0;
    }

    n = irq->cells[1];

    if (irq->cells[0] == DT_INTR_SPI && n < GIC_SPI_END - GIC_SPI_BASE) {
        return GIC_SPI_BASE + n;
    }

    if (irq->cells[0] == DT_INTR_PPI && n < GIC_SPI_BASE - GIC_PPI_BASE) {
        return GIC_PPI_BASE + n;
    }

    return 0;
}

int dtb_cpu_mpidr(const struct fdt *fdt, const struct fdt_node *cpu, uint32 ac,
    uint64 *mpidr)
{
    const uint32 *reg;
    uint32 len;

    reg = fdt_getprop(fdt, cpu, "reg", &len);

    return (reg != NULL
        && len == ac * 4
        && fdt_cells(reg, (int)ac, mpidr)
        && (*mpidr & ~MPIDR_AFF_MASK) == 0);
}

static void dtb_parse_cpus(const struct fdt *fdt, const struct fdt_node *cpus)
{
    struct fdt_node cpu;
    uint64 mpidr;
    uint32 ac;
    int ok, k;

    if (!fdt_prop_u32(fdt, cpus, "#address-cells", &ac)
        || (ac != 1 && ac != 2)) {
        panic("dtb: /cpus #address-cells must be 1 or 2");
    }

    for (ok = fdt_first_subnode(fdt, cpus, &cpu); ok;
        ok = fdt_next_subnode(fdt, cpus, &cpu)) {

        if (!fdt_node_is(&cpu, "cpu") || dtb_cpu_failed(fdt, &cpu)) {
            continue;
        }

        if (!dtb_cpu_mpidr(fdt, &cpu, ac, &mpidr)) {
            pr_warn("dtb: %s: reg is not an MPIDR, skipped\n", cpu.name);
            continue;
        }

        if (mpidr == boot_mpidr) {
            if (boot_found) {
                panic("dtb: duplicate CPU MPIDR");
            }

            boot_found = 1;
            continue;
        }

        for (k = 1; k < ncpus; k++) {
            if (cpu_mpidr[k] == mpidr) {
                panic("dtb: duplicate CPU MPIDR");
            }
        }

        if (ncpus < NCPU_MAX) {
            if (dtb_cpu_uses_psci(fdt, &cpu)) {
                cpumask_set(&psci_cpus, ncpus);
            }

            cpu_mpidr[ncpus++] = mpidr;
        } else {
            cpu_overflow = 1;
        }
    }
}

int dtb_is_memory(const struct fdt *fdt, const struct fdt_node *node)
{
    const char *type;
    uint32 len;

    type = fdt_getprop(fdt, node, "device_type", &len);

    return (type != NULL
        && len > 0
        && type[len - 1] == '\0'
        && strcmp(type, "memory") == 0);
}

/*
 * reg is (base, size) pairs. Several pairs, or several memory nodes, mean
 * several DRAM banks.
 */
static void dtb_parse_memory(const struct fdt *fdt, const struct fdt_node *node)
{
    uint64 base, size;
    uint32 i;

    for (i = 0; fdt_translate_reg(fdt, node, i, &base, &size); i++) {
        if (size > 0) {
            physmem_hardware_region(base, size);
            nbanks++;
        }
    }
}

static bool regions_overlap(const struct region *a, const struct region *b)
{
    if (a->addr < b->addr) {
        return b->addr - a->addr < a->size;
    }

    return a->addr - b->addr < b->size;
}

/* The kernel and its device tree stay mapped, and neither can move. */
static void dtb_check_nomap(const char *name, const struct region *nomap)
{
    const struct region kernel = {image_phys, IMAGE_TO_PA(end) - image_phys};

    if (regions_overlap(nomap, &kernel)) {
        panic("dtb: no-map region %s overlaps the kernel at %#lx", name,
            kernel.addr);
    }

    if (regions_overlap(nomap, &boot_fdt_pages)) {
        panic("dtb: no-map region %s overlaps the device tree at %#lx", name,
            boot_fdt_pages.addr);
    }
}

/* One /reserved-memory region, which can have several ranges. */
static void dtb_parse_reserved(const struct fdt *fdt,
    const struct fdt_node *node)
{
    int nomap = fdt_hasprop(fdt, node, "no-map");
    int n = fdt_reg_count(fdt, node);
    struct region range;
    int i;

    if (n < 0) {
        panic("dtb: reserved region %s has a malformed reg", node->name);
    }

    /* With only a size, the address is for the kernel to choose. */
    if (n == 0) {
        printk("dtb: reserved region %s has no address, skipped\n", node->name);
    }

    for (i = 0; i < n; i++) {
        if (!fdt_translate_reg(fdt, node, (uint32)i, &range.addr,
                &range.size)) {
            panic("dtb: reserved region %s has an unusable address",
                node->name);
        }

        if (nomap != 0 && range.size != 0) {
            dtb_check_nomap(node->name, &range);
            physmem_nomap_region(range.addr, range.size);
        } else {
            physmem_exclude_region(range.addr, range.size);
        }
    }
}

/* Must run before the first physmem_alloc(). */
static void dtb_reserve_memory(const struct fdt *fdt)
{
    static const char path[] = "/reserved-memory";
    struct fdt_node parent, node;
    uint64 addr, size;
    uint32 i;
    int ok;

    for (i = 0; fdt_memreserve(fdt, i, &addr, &size); i++) {
        physmem_exclude_region(addr, size);
    }

    if (!fdt_find_path(fdt, path, sizeof(path) - 1, &parent)) {
        return;
    }

    for (ok = fdt_first_subnode(fdt, &parent, &node); ok != 0;
        ok = fdt_next_subnode(fdt, &parent, &node)) {
        if (fdt_node_is_available(fdt, &node)) {
            dtb_parse_reserved(fdt, &node);
        }
    }
}

int dtb_is_psci(const struct fdt *fdt, const struct fdt_node *node)
{
    return (fdt_node_is_compatible(fdt, node, "arm,psci-1.0")
        || fdt_node_is_compatible(fdt, node, "arm,psci-0.2"));
}

int dtb_psci_conduit(const struct fdt *fdt, const struct fdt_node *node)
{
    const char *method;
    uint32 len;

    method = fdt_getprop(fdt, node, "method", &len);

    if (method == NULL || len == 0 || method[len - 1] != '\0') {
        return PSCI_CONDUIT_NONE;
    }

    if (strcmp(method, "hvc") == 0) {
        return PSCI_CONDUIT_HVC;
    }

    if (strcmp(method, "smc") == 0) {
        return PSCI_CONDUIT_SMC;
    }

    return PSCI_CONDUIT_NONE;
}

static const char *dtb_psci_conduit_name(int conduit)
{
    switch (conduit) {
        case PSCI_CONDUIT_HVC:
            return "hvc";
        case PSCI_CONDUIT_SMC:
            return "smc";
        default:
            return "none";
    }
}

static void dtb_parse_psci(const struct fdt *fdt, const struct fdt_node *node)
{
    psci_conduit = dtb_psci_conduit(fdt, node);

    if (psci_conduit == PSCI_CONDUIT_NONE) {
        pr_warn("dtb: PSCI method is neither hvc nor smc\n");
    }
}

int dtb_cpu_uses_psci(const struct fdt *fdt, const struct fdt_node *cpu)
{
    const char *method;
    uint32 len;

    method = fdt_getprop(fdt, cpu, "enable-method", &len);

    return (method != NULL
        && len > 0
        && method[len - 1] == '\0'
        && strcmp(method, "psci") == 0);
}

/* "fail", or "fail-" and a reason: the CPU is broken or does not exist. */
int dtb_cpu_failed(const struct fdt *fdt, const struct fdt_node *cpu)
{
    const char *status;
    uint32 len;

    status = fdt_getprop(fdt, cpu, "status", &len);

    return (status != NULL
        && len > 0
        && status[len - 1] == '\0'
        && (strcmp(status, "fail") == 0
            || strncmp(status, "fail-", strlen("fail-")) == 0));
}

int dtb_is_timer(const struct fdt *fdt, const struct fdt_node *node)
{
    return (fdt_node_is_compatible(fdt, node, "arm,armv8-timer")
        || fdt_node_is_compatible(fdt, node, "arm,armv7-timer"));
}

/* The non-secure physical timer. The order is fixed if there are no names. */
uint32 dtb_timer_intid(const struct fdt *fdt, const struct fdt_node *timer)
{
    struct fdt_irq irq;
    uint32 i = DT_TIMER_PHYS_NS;

    if (fdt_hasprop(fdt, timer, "interrupt-names")
        && !fdt_string_index(fdt, timer, "interrupt-names", "phys", &i)) {
        return 0;
    }

    return fdt_irq(fdt, timer, i, &irq) ? dtb_intid(fdt, &irq) : 0;
}

static void dtb_parse_timer(const struct fdt *fdt, const struct fdt_node *node)
{
    uint32 v;

    if (fdt_prop_u32(fdt, node, "clock-frequency", &v)) {
        timer_freq_dtb = v;
    }

    platform.timer_irq = dtb_timer_intid(fdt, node);
}

/* reg entry i of a device. nonposted-mmio is set on it or on its bus. */
int dtb_mmio_region(const struct fdt *fdt, const struct fdt_node *node,
    uint32 i, struct mmio_region *r)
{
    struct fdt_node bus;

    if (!fdt_translate_reg(fdt, node, i, &r->pa, &r->size) || r->size == 0) {
        return 0;
    }

    r->nonposted = false;
    if (fdt_hasprop(fdt, node, "nonposted-mmio")
        || (fdt_parent(fdt, node, &bus)
            && fdt_hasprop(fdt, &bus, "nonposted-mmio"))) {
        r->nonposted = true;
    }

    return 1;
}

static void dtb_parse_uart(const struct fdt *fdt, const struct fdt_node *node)
{
    struct fdt_irq irq;
    uint32 v;

    if (!dtb_mmio_region(fdt, node, 0, &platform.uart)) {
        panic("dtb: console has no register range");
    }

    if (fdt_prop_u32(fdt, node, "clock-frequency", &v)) {
        platform.uart_clk = v;
    } else if (fdt_prop_u32(fdt, node, "clocks", &v)) {
        uart_clk_phandle = v;
    }

    if (fdt_irq(fdt, node, 0, &irq)) {
        platform.uart_irq = dtb_intid(fdt, &irq);
    }
}

int dtb_is_gic(const struct fdt *fdt, const struct fdt_node *node)
{
    return fdt_node_is_compatible(fdt, node, "arm,gic-v3");
}

/* reg holds the distributor first, then the redistributor regions. */
int dtb_gicr_region(const struct fdt *fdt, const struct fdt_node *gic, uint32 i,
    struct mmio_region *r)
{
    uint32 n;

    if (!fdt_prop_u32(fdt, gic, "#redistributor-regions", &n)) {
        n = 1;
    }

    return i < n && dtb_mmio_region(fdt, gic, 1 + i, r);
}

uint64 dtb_gicr_stride(const struct fdt *fdt, const struct fdt_node *gic)
{
    const uint32 *p;
    uint64 stride;
    uint32 len;

    p = fdt_getprop(fdt, gic, "redistributor-stride", &len);

    if (p == NULL || !fdt_cells(p, (int)(len / 4), &stride)) {
        return 0;
    }

    return stride;
}

int dtb_gicr(uint32 i, struct mmio_region *r)
{
    return dtb_gicr_region(&boot_fdt, &gic_node, i, r);
}

static void dtb_parse_gic(const struct fdt *fdt, const struct fdt_node *node)
{
    struct mmio_region r;

    if (!dtb_mmio_region(fdt, node, 0, &platform.gicd)
        || !dtb_gicr_region(fdt, node, 0, &r)) {
        panic("dtb: %s: no distributor or redistributor range", node->name);
    }

    gic_node = *node;
    platform.gicr_stride = dtb_gicr_stride(fdt, node);
}

int dtb_is_console(const struct fdt *fdt, const struct fdt_node *node)
{
    return fdt_node_is_available(fdt, node)
        && fdt_node_is_compatible(fdt, node, "arm,pl011");
}

/* serial0 stands in only when stdout-path names nothing */
static int dtb_console_node(const struct fdt *fdt, struct fdt_node *node)
{
    struct fdt_node chosen;
    const char *path = NULL;
    uint32 len, n;

    if (fdt_find_path(fdt, "/chosen", (uint32)strlen("/chosen"), &chosen)) {
        path = fdt_getprop(fdt, &chosen, "stdout-path", &len);
    }

    if (path != NULL && len > 0 && path[len - 1] == '\0') {
        for (n = 0; n < len - 1 && path[n] != ':'; n++) {
            continue;
        }

        if (fdt_find_path(fdt, path, n, node)) {
            return dtb_is_console(fdt, node);
        }
    }

    return fdt_find_path(fdt, "serial0", (uint32)strlen("serial0"), node)
        && dtb_is_console(fdt, node);
}

/* The header is mapped first, because it holds the size of the rest. */
void dtb_open(uintptr pa)
{
    const char *why;
    uint32 size;

    if (pa == 0 || (pa & (FDT_ALIGN - 1)) != 0) {
        panic("dtb: no 8-byte aligned device tree at %#lx", pa);
    }

    size = fdt_totalsize(mapro(pa, FDT_HEADER_SIZE));
    if (size == 0 || size > DTB_SIZE_MAX) {
        panic("dtb: no usable device tree at %#lx, size %u", pa, size);
    }

    physmem_exclude_region(pa, size);
    boot_fdt_pages.addr = PGROUNDDW(pa);
    boot_fdt_pages.size = PGROUNDUP(pa + size) - PGROUNDDW(pa);

    why = fdt_open(&boot_fdt, mapro(pa, size));
    if (why != NULL) {
        panic("dtb: device tree at %#lx: %s", pa, why);
    }
}

/* Find the console first, so that every later error is seen. */
void dtb_console(void)
{
    struct fdt_node clk, console;

    if (!dtb_console_node(&boot_fdt, &console)) {
        panic("dtb: no usable PL011 named by stdout-path or the serial0 alias");
    }

    dtb_parse_uart(&boot_fdt, &console);

    if (platform.uart_clk == 0
        && uart_clk_phandle != 0
        && fdt_node_by_phandle(&boot_fdt, uart_clk_phandle, &clk)) {
        fdt_prop_u32(&boot_fdt, &clk, "clock-frequency", &platform.uart_clk);
    }
}

void dtb_init(void)
{
    const struct fdt *fdt = &boot_fdt;
    struct fdt_node node;
    int ok;

    boot_mpidr = read_mpidr();
    cpu_mpidr[0] = boot_mpidr;
    ncpus = 1;

    for (ok = fdt_first_node(fdt, &node); ok != 0;
        ok = fdt_next_node(fdt, &node)) {
        if (node.depth == 1 && fdt_node_is(&node, "cpus")) {
            dtb_parse_cpus(fdt, &node);
        } else if (!fdt_node_is_available(fdt, &node)) {
            continue;
        } else if (node.depth == 1 && dtb_is_memory(fdt, &node)) {
            dtb_parse_memory(fdt, &node);
        } else if (dtb_is_psci(fdt, &node)) {
            dtb_parse_psci(fdt, &node);
        } else if (dtb_is_timer(fdt, &node)) {
            dtb_parse_timer(fdt, &node);
        } else if (dtb_is_gic(fdt, &node)) {
            dtb_parse_gic(fdt, &node);
        }
    }

    if (!boot_found) {
        panic("dtb: boot CPU MPIDR not described in device tree");
    }

    if (cpu_overflow) {
        printk("dtb: more than %d CPUs present, using %d\n", NCPU_MAX,
            NCPU_MAX);
    }

    if (nbanks == 0) {
        panic("dtb: no usable /memory node in device tree");
    }

    if (platform.gicd.size == 0) {
        panic("dtb: no GICv3 in device tree");
    }

    if (platform.uart_irq == 0) {
        panic("dtb: uart interrupt not described in device tree");
    }

    if (platform.timer_irq == 0) {
        panic("dtb: timer interrupt not described in device tree");
    }

    dtb_reserve_memory(fdt);

    printk("dtb: %d CPUs\n", ncpus);
    physmem_print();

    printk("dtb: PSCI conduit = %s\n", dtb_psci_conduit_name(psci_conduit));

    printk("platform: uart=%#lx irq=%u clk=%u Hz\n", platform.uart.pa,
        platform.uart_irq, platform.uart_clk);

    printk("platform: gicd=%#lx timer irq=%u\n", platform.gicd.pa,
        platform.timer_irq);
}
