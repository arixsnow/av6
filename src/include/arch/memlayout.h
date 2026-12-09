/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_MEMLAYOUT_H_
#define _AV6_MEMLAYOUT_H_

#include <arch/assym.h>
#include <sys/types.h>

/*
 * AArch64 virtual address space split (48-bit VA, TBI enabled)
 *
 *      TTBR0 (user, per-process)
 *      0x0000_0000_0000_0000 - 0x0000_FFFF_FFFF_FFFF
 *
 *      TTBR1 (kernel, shared)
 *      0xFFFF_0000_0000_0000 - 0xFFFF_FFFF_FFFF_FFFF
 *
 * The CPU selects TTBR0 or TTBR1 by VA[55]:
 *      bit 55 = 0 -> TTBR0 (user)
 *      bit 55 = 1 -> TTBR1 (kernel)
 *
 * TTBR1:
 *      L0[0]           KERN_BASE   direct map: all RAM at KERN_BASE + PA,
 *                                  and the kernel stacks
 *      L0[256] L1[0]   IMAGE_BASE  the kernel image, wherever it was loaded
 *              L1[1]   KMAP_BASE   mapdev() and mapro(), up to KMAP_END
 */

#define KERN_BASE  0xFFFF000000000000UL
#define IMAGE_BASE 0xFFFF800000000000UL
#define KMAP_BASE  (IMAGE_BASE + (1UL << 30))
#define KMAP_END   (IMAGE_BASE + (512UL << 30))

/* The window the boot tables map. Its last page is the boot slot */
#define IMAGE_WINDOW_SIZE (8UL << 20)

/* For the direct map only. Image addresses use IMAGE_TO_PA. */
#define KVA_TO_PA(addr) ((uintptr)(addr) - KERN_BASE)
#define PA_TO_KVA(addr) ((uintptr)(addr) + KERN_BASE)

/* Where the image was loaded. Set once, before C runs. */
extern uintptr image_phys;

#define IMAGE_TO_PA(addr) ((uintptr)(addr) - IMAGE_BASE + image_phys)

/*
 * Kernel-stack window: a 4-KB granule region for per-proc kernel stacks at a
 * high, RAM-free L1 slot. Each kstack carries an unmapped guard the 2 MB-block
 * direct map cannot host.
 *
 * The window spans one whole 1GB L1 slot. A single static L2 table covers it.
 * The L3 tables beneath are allocated on DEMAND as stacks are created (see
 * kstack_walk). So the window's page-table footprint tracks the live proc count
 * rather than any configured ceiling. Region capacity is 1 GB / 32 KB = 32768
 * stacks.
 *
 * Each proc owns a power-of-2 32 KB slot, 32-KB aligned (KSTACK_WINDOW is
 * GB-aligned). Upper 16 KB = stack, lower 16 KB = guard (unmapped). The
 * alignment lets the vectors detect overflow with a one-bit test on SP. A valid
 * SP (upper half) has bit KSTACK_SHIFT set. A push into the guard clears it,
 * caught before the guard is ever touched.
 */
#define KSTACK_WINDOW_L1   511
#define KSTACK_WINDOW      (KERN_BASE + (511UL << 30))
#define KSTACK_WINDOW_SIZE (1UL << 30)
#define KSTACK_PAGES       4
#define KSTACK_GUARD_PAGES 4
#define KSTACK_SLOT_PAGES  (KSTACK_GUARD_PAGES + KSTACK_PAGES)
#define KSTACK_SLOT_SIZE   ((uint64)KSTACK_SLOT_PAGES * PGSIZE)
#define KSTACK_GUARD_SIZE  ((uint64)KSTACK_GUARD_PAGES * PGSIZE)
#define KSTACK_NSLOTS      (KSTACK_WINDOW_SIZE / KSTACK_SLOT_SIZE)

/*
 * MTE tag stripping for kernel virtual addresses.
 *
 * TBI (Top Byte Ignore): bits [63:56] are the top byte
 * MTE uses bits [59:56] as the 4-bit allocation tag.
 * For kernel VAs (TTBR1), the untagged top byte is 0xFF.
 * IRG replaces [59:56] with a random tag: 0xFF -> 0xFX.
 * OR-ing bits [59:56] back to 1 restores the clean KVA.
 */
#define KVA_STRIP_TAG(addr) ((uintptr)(addr) | (0xFUL << 56))

/*
 * User virtual address layout
 *
 * initcode is mapped at VA 0. User stack pointer starts at PGSIZE
 * (grows down into the same page) for now!
 * Later should add text/data/stack/heap separation.
 */
#define USER_BASE 0x0UL

/* AAPCS64: SP is 16-byte aligned at every public interface */
#define STACK_ALIGN 16UL

#endif /* _AV6_MEMLAYOUT_H_ */
