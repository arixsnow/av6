/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * The kernel is linked at IMAGE_BASE and loaded at any 2 MB-aligned physical
 * address. Load addresses start at 0, so the file offset of a byte is its
 * offset in the image. Sections start on 64 KB boundaries, so each run of
 * 16 pages has one permission.
 */

OUTPUT_FORMAT("elf64-littleaarch64")
OUTPUT_ARCH(aarch64)
ENTRY(_head)

IMAGE_BASE = 0xFFFF800000000000;
SEGMENT_ALIGN = 0x10000;
IMAGE_WINDOW_SIZE = 0x800000;

SECTIONS
{
    . = IMAGE_BASE;
    PROVIDE(_head = .);
    PROVIDE(stext = .);

    .text : AT(ADDR(.text) - IMAGE_BASE) {
        KEEP(*(.text.head))
        KEEP(*(.text.boot))
        *(.text .text.*)
    }

    . = ALIGN(SEGMENT_ALIGN);
    PROVIDE(etext = .);

    .rodata : AT(ADDR(.rodata) - IMAGE_BASE) {
        *(.rodata .rodata.*)

        /* Test-case registry. Empty unless built with KTEST=1 */
        . = ALIGN(8);
        PROVIDE(__ktest_start = .);
        KEEP(*(.ktest))
        PROVIDE(__ktest_end = .);
    }

    .eh_frame : AT(ADDR(.eh_frame) - IMAGE_BASE) {
        *(.eh_frame)
    }

    . = ALIGN(SEGMENT_ALIGN);
    PROVIDE(erodata = .);

    .data : AT(ADDR(.data) - IMAGE_BASE) {
        *(.data .data.*)
    }

    PROVIDE(edata = .);

    .bss (NOLOAD) : AT(ADDR(.bss) - IMAGE_BASE) {
        . = ALIGN(8);
        PROVIDE(__bss_start = .);
        *(COMMON)
        *(.bss .bss.*)
        . = ALIGN(8);
        PROVIDE(__bss_end = .);
    }

    /*
     * Per-CPU boot and idle stacks, 32 KB each and 32 KB-aligned. NCPU_MAX
     * comes from --defsym so it matches the C array bound.
     */
    . = ALIGN(0x8000);
    .stack (NOLOAD) : AT(ADDR(.stack) - IMAGE_BASE) {
        PROVIDE(_stack_base = .);
        . += 0x8000 * NCPU_MAX;
        PROVIDE(_stack_top = .);
    }

    /* Built with the MMU off, so outside .bss. */
    .boot_tables (NOLOAD) : AT(ADDR(.boot_tables) - IMAGE_BASE) {
        . = ALIGN(0x1000);
        PROVIDE(__boot_tables_start = .);
        *(.boot_tables)
        . = ALIGN(0x1000);
        PROVIDE(__boot_tables_end = .);
    }

    . = ALIGN(SEGMENT_ALIGN);
    PROVIDE(end = .);
    __image_size = end - IMAGE_BASE;
}

/*
 * The last page of the window. end is 64 KB-aligned, so no image page shares
 * the slot's 64 KB run.
 */
boot_slot_page = IMAGE_BASE + IMAGE_WINDOW_SIZE - 0x1000;

ASSERT(end <= boot_slot_page, "kernel image does not fit the 8 MB window")
