/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_MEMLAYOUT_H_
#define _AV6_MEMLAYOUT_H_

#include <arch/assym.h>
#include <sys/kassert.h>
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
 * TTBR1, by L0 slot of 512 GB:
 *      0-255   KERN_BASE       direct map: all RAM at KERN_BASE + PA
 *      256     IMAGE_BASE      the kernel image, wherever it was loaded
 *              KMAP_BASE       mapdev() and mapro(), up to KMAP_END
 *      257     KSTACK_WINDOW   kernel stacks
 */

#define KERN_BASE  0xFFFF000000000000UL
#define DMAP_SIZE  (1UL << 47)
#define IMAGE_BASE 0xFFFF800000000000UL
#define KMAP_BASE  (IMAGE_BASE + (1UL << 30))
#define KMAP_END   (IMAGE_BASE + (512UL << 30))

/* The window the boot tables map. Its last page is the boot slot */
#define IMAGE_WINDOW_SIZE (8UL << 20)

/* Where the image was loaded. Set once, before C runs. */
extern uintptr image_phys;

/* The first address after the image */
extern char end[];

/* The window is larger than the image. */
static inline bool pa_in_image(uintptr pa)
{
    return pa - image_phys < (uintptr)end - IMAGE_BASE;
}

static inline uintptr kva_to_pa(uintptr va)
{
    KASSERT(va - KERN_BASE < DMAP_SIZE,
        "KVA_TO_PA: %#lx is not in the direct map", va);
    return va - KERN_BASE;
}

static inline uintptr pa_to_kva(uintptr pa)
{
    KASSERT(pa < DMAP_SIZE, "PA_TO_KVA: %#lx is above the direct map", pa);
    return pa + KERN_BASE;
}

static inline uintptr image_to_pa(uintptr va)
{
    KASSERT(va - IMAGE_BASE <= (uintptr)end - IMAGE_BASE,
        "IMAGE_TO_PA: %#lx is not in the image", va);
    return va - IMAGE_BASE + image_phys;
}

/* For the direct map only. Image addresses use IMAGE_TO_PA. */
#define KVA_TO_PA(addr)   kva_to_pa((uintptr)(addr))
#define PA_TO_KVA(addr)   pa_to_kva((uintptr)(addr))
#define IMAGE_TO_PA(addr) image_to_pa((uintptr)(addr))

/*
 * Kernel stack window. Its page tables are allocated as stacks are created,
 * and 1 GB holds 32768 stacks.
 *
 * Each proc owns a slot of 32 KB, aligned to 32 KB. The upper 16 KB are the
 * stack, the lower 16 KB an unmapped guard. A valid SP has bit KSTACK_SHIFT
 * set. A push into the guard clears it, and the vectors test that bit before
 * they store anything.
 */
#define KSTACK_WINDOW      0xFFFF808000000000UL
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
