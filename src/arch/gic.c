/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * gic.c - GICv3 driver
 *
 * Three components to initialize:
 *      1. ICC (CPU interface) - system registers, fastest path
 *      2. GICR (Redistributor) - per-CPU, manages PPIs/SGIs
 *      3. GICD (Distributor) - global, routes SPIs
 *
 * Two init paths:
 *      gic_init()      - BSP only, sets up GICD (global) + UART SPI
 *      gic_inithart()  - all CPUs, sets up per-CPU GICR + ICC
 */

#include <arch/gic.h>
#include <arch/arm64.h>
#include <arch/dtb.h>
#include <arch/mmio.h>
#include <arch/platform.h>
#include <arch/pmap.h>
#include <sys/kio.h>
#include <sys/types.h>
#include <vm/kmalloc.h>

/* GICD (Distributor) - one per system */
#define GICD_CTLR               0x000
#define GICD_TYPER              0x004
#define GICD_ISENABLER(n)       (0x100 + 4 * (n))
#define GICD_ICENABLER(n)       (0x180 + 4 * (n))
#define GICD_ICACTIVER(n)       (0x380 + 4 * (n))
#define GICD_ICFGR(n)           (0xC00 + 4 * (n))
#define GICD_IPRIORITYR(n)      (0x400 + 4 * (n))
#define GICD_IGROUPR(n)         (0x080 + 4 * (n))
#define GICD_IROUTER(n)         (0x6000 + 8 * (n))
#define GICD_PIDR2              0xFFE8

#define GICD_CTLR_EN_GRP1NS     (1U << 1)
#define GICD_CTLR_EN_GRP1A      (1U << 2)
#define GICD_CTLR_ARE_NS        (1U << 4)
#define GICD_CTLR_RWP           (1U << 31)

#define GICD_TYPER_ITLINES_MASK 0x1fU

/* One second or a spin count if CNTFRQ_EL0 reads 0 */
#define GIC_WAIT_SPINS           100000000UL

#define GICD_PIDR2_ARCHREV_SHIFT 4
#define GICD_PIDR2_ARCHREV_MASK  0xF

/*
 * GICR (Redistributor) - one per CPU, in one or more regions
 *
 * SGI_base is at offset 0x10000 within each frame. The next frame follows
 * after 0x20000, or after 0x40000 if GICR_TYPER.VLPIS is set. A stride in the
 * device tree overrides both.
 */
#define GICR_FRAME_SIZE        0x20000
#define GICR_FRAME_SIZE_VLPI   0x40000

#define GICR_CTLR_OFF          0x000
#define GICR_CTLR_RWP          (1U << 3)

#define GICR_TYPER_OFF         0x008
#define GICR_TYPER_VLPIS       (1UL << 1)
#define GICR_TYPER_LAST        (1UL << 4)
#define GICR_TYPER_AFF_SHIFT   32

#define GICR_WAKER_OFF         0x014
#define GICR_SGI_OFF           0x10000
#define GICR_IGROUPR0_OFF      (GICR_SGI_OFF + 0x080)
#define GICR_ISENABLER0_OFF    (GICR_SGI_OFF + 0x100)
#define GICR_ICENABLER0_OFF    (GICR_SGI_OFF + 0x180)
#define GICR_ICACTIVER0_OFF    (GICR_SGI_OFF + 0x380)
#define GICR_IPRIORITYR_OFF(N) (GICR_SGI_OFF + 0x400 + 4 * (N))

#define GICR_WAKER_PSLEEP      (1U << 1)
#define GICR_WAKER_CASLEEP     (1U << 2)

#define ICC_CTLR_EOIMODE       (1U << 1)
#define ICC_IAR1_INTID_MASK    0x3FFU
#define ICC_SGI1R_INTID_SHIFT  24
#define ICC_SGI1R_INTID_MASK   (0xFUL << ICC_SGI1R_INTID_SHIFT)
#define ICC_SGI1R_IRM          (1UL << 40)

struct gicr_region {
    uintptr base;
    uint64 size;
};

static uintptr gicd;
static uint32 gic_nirq;

/* Mapped by gic_init() */
static struct gicr_region *gicr_regions;
static uint32 gicr_nregions;

/* Per-CPU redistributor frame (KVA), found once by gicr_find() at init. */
static uintptr gicr_frame[NCPU_MAX];

/* ICC (CPU interface) system register helpers */
static inline void icc_write_sre(uint64 val)
{
    __asm__ volatile("msr s3_0_c12_c12_5, %0" : : "r"(val));
    isb();
}

static inline void icc_write_pmr(uint32 val)
{
    __asm__ volatile("msr s3_0_c4_c6_0, %0" : : "r"((uint64)val));
}

static inline void icc_write_igrpen1(uint32 val)
{
    __asm__ volatile("msr s3_0_c12_c12_7, %0" : : "r"((uint64)val));
}

static inline uint32 icc_read_iar1(void)
{
    uint64 val;

    __asm__ volatile("mrs %0, s3_0_c12_c12_0" : "=r"(val));

    return (uint32)val;
}

static inline void icc_write_eoir1(uint32 val)
{
    __asm__ volatile("msr s3_0_c12_c12_1, %0" : : "r"((uint64)val));
}

static inline uint64 icc_read_ctlr(void)
{
    uint64 val;

    __asm__ volatile("mrs %0, s3_0_c12_c12_4" : "=r"(val));

    return val;
}

static inline void icc_write_ctlr(uint64 val)
{
    __asm__ volatile("msr s3_0_c12_c12_4, %0" : : "r"(val));
    isb();
}

static inline void icc_write_dir(uint32 val)
{
    __asm__ volatile("msr s3_0_c12_c11_1, %0" : : "r"((uint64)val));
}

static inline uintptr gicr_base(void)
{
    return gicr_frame[cpuid()];
}

static inline uint32 gicd_read32(uint64 off)
{
    return mmio_read32(gicd + off);
}

static inline void gicd_write32(uint64 off, uint32 val)
{
    mmio_write32(gicd + off, val);
}

static inline void gicd_write64(uint64 off, uint64 val)
{
    mmio_write64(gicd + off, val);
}

/*
 * ITLinesNumber encodes 32*(N+1); the arch caps SPIs 1019, so an
 * unclamped value walks past the register file.
 */
static uint32 gic_typer_nirq(void)
{
    uint32 lines = gicd_read32(GICD_TYPER) & GICD_TYPER_ITLINES_MASK;
    uint32 n = 32 * (lines + 1);

    return (n > GIC_SPI_END) ? GIC_SPI_END : n;
}

/* Poll until the bits read 0. False if that takes more than one second. */
static bool gic_wait_clear(uintptr reg, uint32 bits)
{
    uint64 deadline, freq, spins;

    freq = read_cntfrq();
    spins = GIC_WAIT_SPINS;
    deadline = (freq != 0) ? read_cntpct() + freq : 0;

    while (mmio_read32(reg) & bits) {
        if (freq != 0) {
            if (read_cntpct() >= deadline) {
                return false;
            }
        } else if (--spins == 0) {
            return false;
        }
    }

    return true;
}

/* Wait until the GIC has taken the writes made so far. */
static void gic_wait_rwp(uintptr ctlr, uint32 rwp)
{
    if (!gic_wait_clear(ctlr, rwp)) {
        pr_err("gic: register write still pending after one second\n");
    }
}

/*
 * Pack an MPIDR affinity into the contiguous from GICR_TYPER[63:32]
 * uses (Aff3|Aff2|Aff1|Aff0).
 */
static uint64 mpidr_to_affinity(uint64 mpidr)
{
    return ((mpidr & MPIDR_AFF3_MASK) >> 8)
        | (mpidr & (MPIDR_AFF2_MASK | MPIDR_AFF1_MASK | MPIDR_AFF0_MASK));
}

/* Map every redistributor region the device tree lists. */
static void gicr_map(void)
{
    struct mmio_region r;
    uint32 i;

    while (dtb_gicr(gicr_nregions, &r)) {
        gicr_nregions++;
    }

    gicr_regions = kmalloc(gicr_nregions * sizeof(*gicr_regions));
    if (gicr_regions == NULL) {
        panic("gic: no memory for %u redistributor regions", gicr_nregions);
    }

    for (i = 0; dtb_gicr(i, &r); i++) {
        gicr_regions[i].base = (uintptr)mapdev(&r);
        gicr_regions[i].size = r.size;
    }
}

/* Distance from the redistributor with this GICR_TYPER to the next one */
static uint64 gicr_frame_stride(uint64 typer)
{
    if (platform.gicr_stride != 0) {
        return platform.gicr_stride;
    }

    return (typer & GICR_TYPER_VLPIS) ? GICR_FRAME_SIZE_VLPI : GICR_FRAME_SIZE;
}

/* Find this CPU's redistributor */
static uintptr gicr_find(void)
{
    uint64 target = mpidr_to_affinity(cpu_mpidr[cpuid()]);
    uint64 off, typer;
    uint32 i;

    for (i = 0; i < gicr_nregions; i++) {
        for (off = 0; off + GICR_FRAME_SIZE <= gicr_regions[i].size;
            off += gicr_frame_stride(typer)) {
            typer = mmio_read64(gicr_regions[i].base + off + GICR_TYPER_OFF);

            if ((typer >> GICR_TYPER_AFF_SHIFT) == target) {
                return gicr_regions[i].base + off;
            }

            if (typer & GICR_TYPER_LAST) {
                break;
            }
        }
    }

    panic("gic: no redistributor for cpu%d, affinity %#lx", cpuid(), target);
}

uint32 gic_nirqs(void)
{
    return gic_nirq;
}

void gic_irq_enable(uint32 irq)
{
    if (irq >= GIC_SPI_BASE) {
        gicd_write32(GICD_ISENABLER(irq / 32), 1U << (irq % 32));
    } else {
        mmio_write32(gicr_base() + GICR_ISENABLER0_OFF, 1U << irq);
    }
}

void gic_irq_disable(uint32 irq)
{
    if (irq >= GIC_SPI_BASE) {
        gicd_write32(GICD_ICENABLER(irq / 32), 1U << (irq % 32));
    } else {
        mmio_write32(gicr_base() + GICR_ICENABLER0_OFF, 1U << irq);
    }
}

void gic_irq_set_group(uint32 irq, uint32 group)
{
    uintptr reg;
    uint32 bit;

    if (irq >= GIC_SPI_BASE) {
        reg = gicd + GICD_IGROUPR(irq / 32);
        bit = 1U << (irq % 32);
    } else {
        reg = gicr_base() + GICR_IGROUPR0_OFF;
        bit = 1U << irq;
    }

    if (group) {
        mmio_setbits32(reg, bit);
    } else {
        mmio_clrbits32(reg, bit);
    }
}

void gic_irq_set_priority(uint32 irq, uint8 prio)
{
    uint32 shift = (irq % 4) * 8;
    uintptr reg;

    if (irq >= GIC_SPI_BASE) {
        reg = gicd + GICD_IPRIORITYR(irq / 4);
    } else {
        reg = gicr_base() + GICR_IPRIORITYR_OFF(irq / 4);
    }

    mmio_clrsetbits32(reg, GIC_PRIO_MASK << shift, (uint32)prio << shift);
}

void gic_irq_set_affinity(uint32 irq, uint64 aff)
{
    /*
     * Only SPIs are routable. SGIs/PPIs are inherently per-CPU and have no
     * GICD_IROUTER. 'aff' is an MPIDR affinity (Aff3.Aff2.Aff1.Aff0). IRM is
     * left 0 so the SPI targets exactly the PE with that affinity. Requires
     * GICD_CTLR.ARE_NS to already be set.
     */

    if (irq < GIC_SPI_BASE) {
        return;
    }

    gicd_write64(GICD_IROUTER(irq), aff);
}

/*
 * gic_init - global distributor setup (BSP only, called once)
 *
 * Configured GICD for affinity routing and enables shared
 * interrupts (SPIs).
 */
void gic_init(void)
{
    uint32 archrev, i;

    gicd = (uintptr)mapdev(&platform.gicd);
    gicr_map();

    archrev = (gicd_read32(GICD_PIDR2) >> GICD_PIDR2_ARCHREV_SHIFT)
        & GICD_PIDR2_ARCHREV_MASK;

    if (archrev < 3) {
        panic("gic: not a GICv3 distributor (PIDR2 ArchRev < 3)");
    }

    gic_nirq = gic_typer_nirq();

    /* Disable the distributor */
    gicd_write32(GICD_CTLR, 0);
    gic_wait_rwp(gicd + GICD_CTLR, GICD_CTLR_RWP);

    for (i = GIC_SPI_BASE; i < gic_nirq; i += 32) {
        gicd_write32(GICD_IGROUPR(i >> 5), ~0U);
        gicd_write32(GICD_ICENABLER(i >> 5), ~0U);
        gicd_write32(GICD_ICACTIVER(i >> 5), ~0U);
    }

    for (i = GIC_SPI_BASE; i < gic_nirq; i += 16) {
        gicd_write32(GICD_ICFGR(i >> 4), 0);
    }

    for (i = GIC_SPI_BASE; i < gic_nirq; i++) {
        gic_irq_set_priority(i, GIC_PRIO_DEFAULT);
    }

    gic_wait_rwp(gicd + GICD_CTLR, GICD_CTLR_RWP);

    /* Enable then wait */
    gicd_write32(GICD_CTLR,
        GICD_CTLR_ARE_NS | GICD_CTLR_EN_GRP1NS | GICD_CTLR_EN_GRP1A);
    gic_wait_rwp(gicd + GICD_CTLR, GICD_CTLR_RWP);

    for (i = GIC_SPI_BASE; i < gic_nirq; i++) {
        gic_irq_set_affinity(i, read_mpidr());
    }

    gic_irq_set_priority(platform.uart_irq, GIC_PRIO_DEFAULT);
    gic_irq_enable(platform.uart_irq);

    printk("gic: %u SPIs, %u redistributor region(s)\n",
        gic_nirq - GIC_SPI_BASE, gicr_nregions);
}

void gic_inithart(void)
{
    uintptr gicr;

    gicr = gicr_find();
    gicr_frame[cpuid()] = gicr;

    /*
     * Redistributor
     *
     * It may be asleep. Until it is awake, writing any CPU interface register
     * but ICC_SRE is unpredictable, so this comes first.
     */
    mmio_clrbits32(gicr + GICR_WAKER_OFF, GICR_WAKER_PSLEEP);

    if (!gic_wait_clear(gicr + GICR_WAKER_OFF, GICR_WAKER_CASLEEP)) {
        panic("gic: cpu%d redistributor does not wake up", cpuid());
    }

    /* Firmware may have left SGIs or PPIs enabled. */
    mmio_write32(gicr + GICR_ICENABLER0_OFF, ~0U);
    mmio_write32(gicr + GICR_ICACTIVER0_OFF, ~0U);
    gic_wait_rwp(gicr + GICR_CTLR_OFF, GICR_CTLR_RWP);

    /*
     * Set all SGIs (0-15) and PPIs (16-31) to group 1 (non-secure).
     * A non-secure OS has no business leaving interrupts in Group 0
     * (secure/FIQ). Individual interrupts are still gated by ISENABLER.
     */
    mmio_write32(gicr + GICR_IGROUPR0_OFF, ~0U);

    /*
     * CPU interface - enable system register access
     *
     * GICv3 moved the CPU interface from MMIO (GICv2) to system
     * registers. ICC_SRE_EL1 bit 0 = 1 enables this.
     */
    icc_write_sre(1);

    /*
     * EOImode = 1
     * A threaded interrupt can then drop its running priority
     * immediately yet stay active. The active state masks the
     * source in hardware until the serving ithread issues ICC_DIR.
     */
    icc_write_ctlr(icc_read_ctlr() | ICC_CTLR_EOIMODE);

    /* accept all priority levels */
    icc_write_pmr(GIC_PRIO_MASK);

    /* enable group 1 (non-secure) interrupts */
    icc_write_igrpen1(1);

    /*
     * Timer and the panic IPI (SGI 0): flat default priority, then
     * enable. Both target this CPU's redistributor, so this runs on
     * every hart.
     */
    gic_irq_set_priority(platform.timer_irq, GIC_PRIO_DEFAULT);
    gic_irq_set_priority(IRQ_PANIC, GIC_PRIO_DEFAULT);
    gic_irq_enable(platform.timer_irq);
    gic_irq_enable(IRQ_PANIC);

    printk("gic: cpu%d redistributor initialized\n", cpuid());
}

uint32 gic_acknwlg(void)
{
    return icc_read_iar1() & ICC_IAR1_INTID_MASK;
}

void gic_eoi(uint32 irq)
{
    icc_write_eoir1(irq);
}

void gic_deactivate(uint32 irq)
{
    icc_write_dir(irq);
}

/*
 * Send an SGI to all CPUs except self
 *
 * ICC_SGI1_EL1 register format:
 *      Bit 40 (IRM) = 1: route to all PEs except the caller
 *      Bit [27:24] (INTID): which SGI (0-15)
 *
 * Used by panic() to halt all other cores immediately
 */
void gic_send_sgi_all(uint32 intid)
{
    uint64 val = ICC_SGI1R_IRM
        | (((uint64)intid << ICC_SGI1R_INTID_SHIFT) & ICC_SGI1R_INTID_MASK);

    __asm__ volatile("msr s3_0_c12_c11_5, %0" : : "r"(val) : "memory");
    isb();
}
