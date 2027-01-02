/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#include <arch/dtb.h>
#include <arch/platform.h>
#include <sys/cdefs.h>
#include <sys/fdt.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/ktest.h>

/* Not shared with fdt.c, so that the tests find a wrong value there. */
#define FDT_MAGIC      0xD00DFEED
#define FDT_BEGIN_NODE 1
#define FDT_END_NODE   2
#define FDT_PROP       3
#define FDT_NOP        4
#define FDT_END        9

#define SW_HDR_WORDS   26 /* the header and the memory reservation block */
#define SW_WORDS       3072
#define SW_STRINGS     512

/* The words of the header */
enum {
    HDR_MAGIC,
    HDR_SIZE,
    HDR_STRUCT,
    HDR_STRINGS,
    HDR_RESERVES,
    HDR_VERSION,
    HDR_LAST_COMP,
    HDR_BOOT_CPU,
    HDR_STRINGS_SIZE,
    HDR_STRUCT_SIZE,
};

/* struct damage: change the length of a property, or remove the property */
#define DAMAGE_LEN  (-1)
#define DAMAGE_GONE (-2)

/* A damaged property. After that, nothing is found for the device dev. */
struct damage {
    const char *path;
    const char *prop;
    int cell; /* number of the cell, or DAMAGE_* */
    uint32 value;
    const char *dev;
};

/* What a function says about a node */
struct node_case {
    int (*ask)(const struct fdt *fdt, const struct fdt_node *node);
    const char *path;
    int answer;
};

static uint32 sw_buf[SW_WORDS];
static char sw_str[SW_STRINGS];
static uint32 sw_n, sw_slen;
static int sw_err;

/* Only an entry with two zeroes ends the list. */
static const uint64 sw_reserves[4][2] = {
    {0x80000000, 0x10000},
    {0x900000000, 0},
    {0, 0x1000},
    {0, 0},
};

static void sw_data(const void *p, uint32 len)
{
    uint32 words = (len >> 2) + ((len & 3) != 0);

    if (words > SW_WORDS - sw_n) {
        sw_err = 1;
        return;
    }

    memset(&sw_buf[sw_n], 0, words << 2);
    memcpy(&sw_buf[sw_n], p, len);
    sw_n += words;
}

static void sw_cell(uint32 v)
{
    v = fdt32(v);
    sw_data(&v, 4);
}

static void sw_begin(const char *name)
{
    sw_cell(FDT_BEGIN_NODE);
    sw_data(name, (uint32)strlen(name) + 1);
}

static void sw_end(void)
{
    sw_cell(FDT_END_NODE);
}

static uint32 sw_string(const char *name)
{
    uint32 nlen, i;

    nlen = (uint32)strlen(name) + 1;

    for (i = 0; i + nlen <= sw_slen; i++) {
        if (memcmp(&sw_str[i], name, nlen) == 0) {
            return i;
        }
    }

    if (nlen > SW_STRINGS - sw_slen) {
        sw_err = 1;
        return 0;
    }

    memcpy(&sw_str[sw_slen], name, nlen);
    sw_slen += nlen;

    return sw_slen - nlen;
}

static void sw_prop(const char *name, const void *val, uint32 len)
{
    sw_cell(FDT_PROP);
    sw_cell(len);
    sw_cell(sw_string(name));
    sw_data(val, len);
}

static void sw_prop_cells(const char *name, const uint32 *v, uint32 n)
{
    uint32 be[32], i;

    if (n > 32) {
        sw_err = 1;
        return;
    }

    for (i = 0; i < n; i++) {
        be[i] = fdt32(v[i]);
    }

    sw_prop(name, be, n << 2);
}

#define SW_STR(name, lit) sw_prop((name), (lit), sizeof(lit))
#define SW_CELLS(name, ...)                              \
    sw_prop_cells((name), (const uint32[]){__VA_ARGS__}, \
        sizeof((const uint32[]){__VA_ARGS__}) / 4)
#define SW_EMPTY(name) sw_prop((name), "", 0)

static const void *sw_finish(void)
{
    uint32 off_str, i;

    sw_cell(FDT_END);

    if (sw_err || (sw_n << 2) + sw_slen > sizeof(sw_buf)) {
        return NULL;
    }

    off_str = sw_n << 2;
    memcpy((char *)sw_buf + off_str, sw_str, sw_slen);

    sw_buf[HDR_MAGIC] = fdt32(FDT_MAGIC);
    sw_buf[HDR_SIZE] = fdt32(off_str + sw_slen);
    sw_buf[HDR_STRUCT] = fdt32(SW_HDR_WORDS << 2);
    sw_buf[HDR_STRINGS] = fdt32(off_str);
    sw_buf[HDR_RESERVES] = fdt32(FDT_HEADER_SIZE);
    sw_buf[HDR_VERSION] = fdt32(17);
    sw_buf[HDR_LAST_COMP] = fdt32(16);
    sw_buf[HDR_BOOT_CPU] = 0;
    sw_buf[HDR_STRINGS_SIZE] = fdt32(sw_slen);
    sw_buf[HDR_STRUCT_SIZE] = fdt32(off_str - (SW_HDR_WORDS << 2));

    for (i = 0; i < 8; i++) {
        sw_buf[10 + 2 * i] = fdt32((uint32)(sw_reserves[i / 2][i % 2] >> 32));
        sw_buf[11 + 2 * i] = fdt32((uint32)sw_reserves[i / 2][i % 2]);
    }

    return sw_buf;
}

static void sw_start(void)
{
    memset(sw_buf, 0, sizeof(sw_buf));
    sw_n = SW_HDR_WORDS;
    sw_slen = 0;
    sw_err = 0;
}

static const void *fdt_fixture(void)
{
    sw_start();

    /* clang-format off */
    sw_begin("");
        SW_CELLS("#address-cells", 2);
        SW_CELLS("#size-cells", 2);
        SW_CELLS("interrupt-parent", 1);
        sw_begin("chosen");
            SW_STR("stdout-path", "serial0:115200n8");
        sw_end();
        sw_begin("aliases");
            SW_STR("serial0", "/bus@8000000/motherboard-bus@8000000"
                "/iofpga-bus@300000000/serial@90000");
            SW_STR("root", "/");
            SW_STR("relative", "timer");
            SW_STR("gone", "/gone");
            sw_prop("cut", "/timer0", 7); /* no NUL at the end */
        sw_end();
        sw_begin("psci");
            SW_STR("compatible", "arm,psci-0.2");
            SW_STR("method", "smc");
        sw_end();
        sw_begin("psci-v1");
            SW_STR("compatible", "arm,psci-1.0");
            SW_STR("method", "hvc");
        sw_end();
        sw_begin("psci-v0");
            SW_STR("compatible", "arm,psci");
            SW_STR("method", "svc");
        sw_end();
        sw_begin("psci-cut");
            sw_prop("method", "hvc", 3); /* no NUL at the end */
        sw_end();
        sw_begin("cpus");
            SW_CELLS("#address-cells", 1);
            SW_CELLS("#size-cells", 0);
            sw_begin("cpu@0");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 0);
                SW_STR("enable-method", "psci");
            sw_end();
            sw_begin("cpu@1");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 1);
                SW_STR("enable-method", "spin-table");
            sw_end();
            sw_begin("cpu@2");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 2);
            sw_end();
            sw_begin("cpu@3");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 0, 3);
            sw_end();
            sw_begin("cpu@4");
                SW_CELLS("reg", 4);
                SW_STR("status", "fail");
            sw_end();
            sw_begin("cpu@5");
                SW_CELLS("reg", 5);
                SW_STR("status", "fail-fused");
            sw_end();
            sw_begin("cpu@6");
                SW_CELLS("reg", 6);
                SW_STR("status", "disabled");
            sw_end();
            sw_begin("cpu@7");
                SW_CELLS("reg", 7);
                sw_prop("status", "fail", 4); /* no NUL at the end */
                sw_prop("enable-method", "psci", 4);
            sw_end();
            sw_begin("cpu@1000000");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 0x1000000);
            sw_end();
        sw_end();
        sw_begin("cpus2");
            SW_CELLS("#address-cells", 2);
            SW_CELLS("#size-cells", 0);
            sw_begin("cpu@100000000");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 1, 0);
            sw_end();
            sw_begin("cpu@10000000000");
                SW_STR("device_type", "cpu");
                SW_CELLS("reg", 0x100, 0);
            sw_end();
        sw_end();
        sw_begin("timer");
            SW_STR("compatible", "arm,armv8-timer");
            SW_CELLS("interrupts", 1, 13, 8, 1, 14, 8, 1, 11, 8, 1, 10, 8);
        sw_end();
        sw_begin("timer-named");
            SW_STR("compatible", "arm,armv8-timer");
            SW_STR("interrupt-names", "phys\0virt");
            SW_CELLS("interrupts", 1, 14, 8, 1, 11, 8);
        sw_end();
        sw_begin("timer-virt");
            SW_STR("compatible", "arm,armv8-timer");
            SW_STR("interrupt-names", "virt");
            SW_CELLS("interrupts", 1, 11, 8, 1, 14, 8);
        sw_end();
        sw_begin("timer-v7");
            SW_STR("compatible", "arm,armv7-timer");
        sw_end();
        sw_begin("interrupt-controller@2f000000");
            SW_STR("compatible", "arm,gic-v3");
            SW_CELLS("#interrupt-cells", 3);
            SW_CELLS("#address-cells", 2);
            SW_CELLS("#size-cells", 2);
            SW_EMPTY("interrupt-controller");
            SW_CELLS("reg", 0, 0x2f000000, 0, 0x10000,
                0, 0x2f100000, 0, 0x200000,
                0, 0x2c000000, 0, 0x2000);
            SW_CELLS("phandle", 1);
        sw_end();
        sw_begin("intc-split@30000000");
            SW_STR("compatible", "arm,gic-v3");
            SW_CELLS("#redistributor-regions", 2);
            SW_CELLS("redistributor-stride", 0, 0x40000);
            SW_CELLS("reg", 0, 0x30000000, 0, 0x10000,
                0, 0x30100000, 0, 0x100000,
                8, 0x30200000, 0, 0x80000,
                0, 0x30300000, 0, 0x2000);
        sw_end();
        sw_begin("intc-off");
            SW_CELLS("#interrupt-cells", 3);
            SW_EMPTY("interrupt-controller");
            SW_STR("status", "disabled");
            SW_CELLS("phandle", 2);
        sw_end();
        sw_begin("memory@80000000");
            SW_STR("device_type", "memory");
            SW_CELLS("reg", 0, 0x80000000, 0, 0x7c000000,
                8, 0x80000000, 0, 0x80000000);
        sw_end();
        sw_begin("memory-cut");
            sw_prop("device_type", "memory", 6); /* no NUL at the end */
        sw_end();
        sw_begin("uart-off");
            SW_STR("compatible", "arm,pl011");
            SW_STR("status", "disabled");
        sw_end();
        sw_begin("bus@8000000");
            SW_STR("compatible", "simple-bus");
            SW_CELLS("#address-cells", 2);
            SW_CELLS("#size-cells", 1);
            SW_CELLS("ranges", 0, 0x8000000, 0, 0x8000000, 0x18000000);
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("interrupt-map-mask", 0, 0, 63);
            SW_CELLS("interrupt-map",
                0, 0, 5, 1, 0, 0, 0, 5, 4,
                0, 0, 7, 2, 0, 7, 4,
                0, 0, 15, 2, 0, 15, 4,
                0, 0, 15, 1, 0, 0, 0, 15, 4);
            sw_begin("motherboard-bus@8000000");
                SW_CELLS("#address-cells", 2);
                SW_CELLS("#size-cells", 1);
                SW_CELLS("ranges",
                    0, 0, 0, 0x08000000, 0x04000000,
                    1, 0, 0, 0x14000000, 0x04000000,
                    2, 0, 0, 0x18000000, 0x04000000,
                    3, 0, 0, 0x1c000000, 0x04000000,
                    4, 0, 0, 0x0c000000, 0x04000000,
                    5, 0, 0, 0x10000000, 0x04000000);
                /* Read as a part of ranges, this is a window at 0x4000000. */
                SW_CELLS("after-ranges",
                    0, 0, 0, 0x04000000, 0, 0x08000000, 0x1000);
                sw_begin("flash@0");
                    SW_CELLS("reg", 0, 0, 0x04000000, 4, 0, 0x04000000);
                sw_end();
                sw_begin("iofpga-bus@300000000");
                    SW_STR("compatible", "simple-bus");
                    SW_CELLS("#address-cells", 1);
                    SW_CELLS("#size-cells", 1);
                    SW_CELLS("ranges", 0, 3, 0, 0x210000,
                        0x300000, 3, 0x300000, 0x1000);
                    sw_begin("serial@90000");
                        SW_STR("compatible", "arm,pl011\0arm,primecell");
                        SW_CELLS("reg", 0x90000, 0x1000);
                        SW_STR("status", "okay");
                        SW_CELLS("interrupts", 5);
                    sw_end();
                    sw_begin("serial@a0000");
                        SW_STR("compatible", "arm,pl011\0arm,primecell");
                        SW_CELLS("reg", 0xa0000, 0x1000);
                        SW_STR("status", "disabled");
                    sw_end();
                    sw_begin("nomap@b0000");
                        SW_CELLS("reg", 0xb0000, 0x1000);
                        SW_CELLS("interrupts", 9);
                    sw_end();
                    sw_begin("offmap@c0000");
                        SW_CELLS("reg", 0xc0000, 0x1000);
                        SW_CELLS("interrupts", 7);
                    sw_end();
                    /*
                     * interrupts-extended comes last. The next word in the
                     * tree is then FDT_END_NODE, 2, which is also a phandle.
                     */
                    sw_begin("ext@d0000");
                        SW_CELLS("reg", 0xd0000, 0x1000);
                        SW_CELLS("interrupts", 5);
                        SW_STR("status", "ok");
                        SW_CELLS("interrupts-extended",
                            1, 0, 7, 4, 1, 1, 10, 8);
                    sw_end();
                    sw_begin("last@300000");
                        SW_CELLS("reg", 0x300000, 0x1000);
                        SW_CELLS("interrupts", 15);
                    sw_end();
                sw_end();
                sw_begin("past@4000000");
                    SW_CELLS("reg", 0, 0x04000000, 0x1000);
                sw_end();
                sw_begin("sram@700000000");
                    SW_CELLS("reg", 7, 0, 0x1000);
                sw_end();
            sw_end();
        sw_end();
        sw_begin("reserved-memory");
            SW_CELLS("#address-cells", 2);
            SW_CELLS("#size-cells", 2);
            SW_EMPTY("ranges");
            sw_begin("two@880000000");
                SW_CELLS("reg", 8, 0x80000000, 0, 0x1000,
                    8, 0x90000000, 0, 0x2000);
                SW_EMPTY("no-map");
            sw_end();
            sw_begin("later");
                SW_CELLS("size", 0, 0x400000);
            sw_end();
            sw_begin("short@80000000");
                SW_CELLS("reg", 0, 0x80000000, 0x1000);
            sw_end();
        sw_end();
        sw_begin("plain-bus");
            SW_EMPTY("ranges");
            sw_begin("dev@52000000");
                SW_CELLS("reg", 0, 0x52000000, 0x3000);
            sw_end();
        sw_end();
        sw_begin("strict-bus");
            SW_CELLS("#address-cells", 2);
            SW_CELLS("#size-cells", 2);
            SW_EMPTY("ranges");
            SW_EMPTY("nonposted-mmio");
            sw_begin("dev@50000000");
                SW_CELLS("reg", 0, 0x50000000, 0, 0x1000, 0, 0x50001000, 0, 0);
            sw_end();
        sw_end();
        sw_begin("strict-dev@51000000");
            SW_CELLS("reg", 0, 0x51000000, 0, 0x1000);
            SW_EMPTY("nonposted-mmio");
        sw_end();
        sw_begin("noranges");
            SW_CELLS("#address-cells", 1);
            SW_CELLS("#size-cells", 1);
            sw_begin("dev@0");
                SW_CELLS("reg", 0, 0x1000);
            sw_end();
        sw_end();
        sw_begin("oversize");
            SW_CELLS("#address-cells", 1);
            SW_CELLS("#size-cells", 5);
            sw_begin("dev@0");
                SW_CELLS("reg", 0, 0, 0, 0, 0, 0x1000);
            sw_end();
        sw_end();
        sw_begin("wide-bus");
            SW_CELLS("#address-cells", 4);
            SW_CELLS("#size-cells", 4);
            SW_CELLS("#interrupt-cells", 12);
            SW_CELLS("interrupt-map-mask",
                0, 0, 0, ~0U, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            SW_CELLS("interrupt-map",
                0, 0, 0, 0x53000000, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                1, 0, 0, 0, 24, 4);
            SW_CELLS("phandle", 15);
            SW_CELLS("ranges",
                0, 0, 0, 0x1000, 0, 0x54000000, 0, 0, 0, 0x1000,
                0, 0, 0, 0x53000000, 0, 0x53000000, 0, 0, 0, 0x1000000);
            sw_begin("dev@53000000");
                SW_CELLS("reg", 0, 0, 0, 0x53000000, 0, 0, 0, 0x1000);
                SW_CELLS("interrupts", 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            sw_end();
            sw_begin("big@10000000000000000");
                SW_CELLS("reg", 0, 1, 0, 0, 0, 0, 0, 0x1000);
            sw_end();
            sw_begin("narrow-bus@53100000");
                SW_CELLS("#address-cells", 1);
                SW_CELLS("#size-cells", 1);
                SW_CELLS("ranges", 0, 0, 0, 0, 0x53100000, 0x1000);
                sw_begin("dev@10");
                    SW_CELLS("reg", 0x10, 0x20);
                sw_end();
            sw_end();
        sw_end();
        sw_begin("to-wide-bus");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("#address-cells", 0);
            SW_CELLS("interrupt-map",
                1, 15, 0, 0, 0, 0x53000000,
                1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            sw_begin("dev");
                SW_CELLS("interrupts", 1);
            sw_end();
        sw_end();
        sw_begin("cells-5");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("#address-cells", 5);
            SW_CELLS("interrupt-map-mask", 0, 0, 0, 0, 0, 7);
            SW_CELLS("interrupt-map", 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 25, 4);
            sw_begin("dev");
                SW_CELLS("interrupts", 1);
            sw_end();
        sw_end();
        sw_begin("cells-17");
            SW_CELLS("#interrupt-cells", 13);
            SW_CELLS("#address-cells", 4);
            SW_CELLS("interrupt-map-mask",
                0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            SW_CELLS("interrupt-map",
                0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                1, 0, 0, 0, 26, 4);
            sw_begin("dev");
                SW_CELLS("interrupts", 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            sw_end();
        sw_end();
        sw_begin("top-bus");
            SW_CELLS("#address-cells", 1);
            SW_CELLS("#size-cells", 1);
            SW_CELLS("ranges", 0x80000000, 0xffffffff, 0xfffff000, 0x10000);
            sw_begin("dev@80000000");
                SW_CELLS("reg", 0x80000000, 0x1000);
            sw_end();
            sw_begin("dev@80001000");
                SW_CELLS("reg", 0x80001000, 0x1000);
            sw_end();
        sw_end();
        sw_begin("pcie@60000000");
            SW_CELLS("#address-cells", 3);
            SW_CELLS("#size-cells", 2);
            SW_CELLS("ranges",
                0x02000000, 0, 0x60000000, 0, 0x60000000, 0, 0x1000000);
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("interrupt-map-mask", 0x1800, 0, 0, 7);
            SW_CELLS("interrupt-map",
                0, 0, 0, 1, 1, 0, 0, 0, 3, 4,
                0x800, 0, 0, 1, 1, 0, 0, 0, 4, 4,
                0x1000, 0, 0, 1, 8, 0, 6, 4);
            sw_begin("dev@0,0");
                SW_CELLS("reg", 0, 0, 0x60000000, 0, 0x1000);
                SW_CELLS("interrupts", 1);
            sw_end();
            sw_begin("dev@1,0");
                SW_CELLS("reg", 0x800, 0, 0, 0, 0);
                SW_CELLS("interrupts", 1);
            sw_end();
            sw_begin("dev@2,0");
                SW_CELLS("reg", 0x1000, 0, 0, 0, 0);
                SW_CELLS("interrupts", 1);
            sw_end();
        sw_end();
        sw_begin("intc-2");
            SW_STR("compatible", "arm,gic-v3");
            SW_CELLS("#interrupt-cells", 3);
            SW_EMPTY("interrupt-controller");
            SW_CELLS("phandle", 8);
        sw_end();
        sw_begin("bridge");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("interrupt-map-mask", 0, 0, 7);
            SW_CELLS("interrupt-map", 0, 0, 1, 9, 8, 1);
            SW_CELLS("phandle", 16);
            sw_begin("dev");
                SW_CELLS("interrupts", 1);
            sw_end();
        sw_end();
        sw_begin("to-bridge");
            SW_CELLS("interrupts-extended", 16, 1);
        sw_end();
        sw_begin("mux");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("#address-cells", 1);
            SW_CELLS("#size-cells", 0);
            SW_CELLS("interrupt-map",
                7, 1, 1, 0, 0, 0, 20, 4,
                8, 1, 1, 0, 0, 0, 21, 4);
            SW_CELLS("phandle", 9);
            sw_begin("dev@7");
                SW_CELLS("reg", 7);
                SW_CELLS("interrupts", 1);
            sw_end();
        sw_end();
        sw_begin("intc-most");
            SW_CELLS("#interrupt-cells", FDT_MAX_IRQ_ARGS);
            SW_EMPTY("interrupt-controller");
            SW_CELLS("phandle", 17);
        sw_end();
        sw_begin("most-cells");
            SW_CELLS("interrupt-parent", 17);
            SW_CELLS("interrupts",
                1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
        sw_end();
        sw_begin("most-cells-ext");
            SW_CELLS("interrupts-extended", 17,
                1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16);
        sw_end();
        sw_begin("intc-self");
            SW_STR("compatible", "arm,gic-v3");
            SW_CELLS("#interrupt-cells", 3);
            SW_CELLS("#address-cells", 0);
            SW_EMPTY("interrupt-controller");
            SW_CELLS("interrupt-map", 0, 9, 4, 10, 0, 22, 4);
            SW_CELLS("phandle", 10);
        sw_end();
        sw_begin("self");
            SW_CELLS("interrupt-parent", 10);
            SW_CELLS("interrupts", 0, 9, 4);
        sw_end();
        sw_begin("pass-3");
            SW_CELLS("#interrupt-cells", 3);
            SW_CELLS("phandle", 11);
        sw_end();
        sw_begin("passed");
            SW_CELLS("interrupt-parent", 11);
            SW_CELLS("interrupts", 0, 23, 4);
        sw_end();
        sw_begin("pass-2");
            SW_CELLS("#interrupt-cells", 2);
            SW_CELLS("phandle", 12);
        sw_end();
        sw_begin("not-passed");
            SW_CELLS("interrupt-parent", 12);
            SW_CELLS("interrupts", 0, 23);
        sw_end();
        sw_begin("ring-a");
            SW_CELLS("interrupt-parent", 14);
            SW_CELLS("phandle", 13);
        sw_end();
        sw_begin("ring-b");
            SW_CELLS("interrupt-parent", 18);
            SW_CELLS("phandle", 14);
        sw_end();
        sw_begin("ring-c");
            SW_CELLS("interrupt-parent", 13);
            SW_CELLS("phandle", 18);
        sw_end();
        sw_begin("in-ring");
            SW_CELLS("interrupt-parent", 13);
            SW_CELLS("interrupts", 1);
        sw_end();
        sw_begin("odd@1@2");
        sw_end();
        sw_begin("seven-regs");
            SW_CELLS("reg", [27] = 0);
        sw_end();
        sw_begin("list-end");
            SW_STR("compatible", "acme,uart");
            SW_STR("label", "x\0arm,pl011");
        sw_end();
        sw_begin("list-cut");
            sw_prop("compatible", "arm,pl011", 9); /* no NUL at the end */
        sw_end();
        sw_begin("status-cut");
            sw_prop("status", "okay", 4); /* no NUL at the end */
        sw_end();
        sw_begin("status-empty");
            SW_EMPTY("status");
        sw_end();
        sw_begin("loop-a");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("#address-cells", 0);
            SW_CELLS("interrupt-map", 1, 4, 1);
            SW_CELLS("phandle", 3);
        sw_end();
        sw_begin("loop-b");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("#address-cells", 0);
            SW_CELLS("interrupt-map", 1, 3, 1);
            SW_CELLS("phandle", 4);
        sw_end();
        sw_begin("looped");
            SW_CELLS("interrupt-parent", 3);
            SW_CELLS("interrupts", 1);
        sw_end();
        sw_begin("badmask");
            SW_CELLS("#interrupt-cells", 1);
            SW_CELLS("#address-cells", 0);
            SW_CELLS("interrupt-map-mask", 0, 63);
            SW_CELLS("interrupt-map", 5, 1, 0, 0, 0, 5, 4);
            SW_CELLS("phandle", 5);
        sw_end();
        sw_begin("masked");
            SW_CELLS("interrupt-parent", 5);
            SW_CELLS("interrupts", 5);
        sw_end();
    sw_end();
    /* clang-format on */

    return sw_finish();
}

static const char fdt_console[] = "/bus@8000000/motherboard-bus@8000000"
                                  "/iofpga-bus@300000000/serial@90000";

static const char fdt_gic[] = "/interrupt-controller@2f000000";

/* Build a new test tree. SW_WORDS and SW_STRINGS limit its size. */
static int new_tree(struct fdt *fdt)
{
    return fdt_fixture() != NULL && fdt_open(fdt, sw_buf) == NULL;
}

static int find_node(const struct fdt *fdt, const char *path,
    struct fdt_node *node)
{
    return fdt_find_path(fdt, path, (uint32)strlen(path), node);
}

/* Build a new test tree with this damage, and find the device d->dev in it. */
static int damaged_tree(const struct damage *d, struct fdt *fdt,
    struct fdt_node *node)
{
    uint32 *value, len;
    int first;

    if (!new_tree(fdt) || !find_node(fdt, d->path, node)) {
        return 0;
    }

    value = (uint32 *)fdt_getprop(fdt, node, d->prop, &len);
    if (value == NULL) {
        return 0;
    }

    if (d->cell >= 0) {
        value[d->cell] = fdt32(d->value);
    } else {
        /* Three words come before the value: FDT_PROP, the length, the name. */
        first = (d->cell == DAMAGE_LEN) ? (int)d->value / 4 : -3;
        for (int i = first; i < (int)((len + 3) / 4); i++) {
            value[i] = fdt32(FDT_NOP);
        }
        if (d->cell == DAMAGE_LEN) {
            value[-2] = fdt32(d->value);
        }
    }

    return fdt_open(fdt, sw_buf) == NULL && find_node(fdt, d->dev, node);
}

static void check_nodes(struct ktest *t, const struct node_case *c, uint32 n)
{
    struct fdt fdt;
    struct fdt_node node;
    int answer;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < n; i++) {
        KTEST_ASSERT(t, find_node(&fdt, c[i].path, &node));
        answer = c[i].ask(&fdt, &node);
        KTEST_EXPECT_MSG(t, answer == c[i].answer,
            "case %u, %s: got %d, want %d", i, c[i].path, answer, c[i].answer);
    }
}

static void fdt_cells_overflow(struct ktest *t)
{
    /* The number 1, written with one cell more than allowed */
    const uint32 one[FDT_MAX_CELLS + 1] = {[FDT_MAX_CELLS] = fdt32(1)};
    uint32 c[4];
    uint64 v;

    c[0] = 0;
    c[1] = fdt32(0xdead);
    c[2] = fdt32(0xbeef);
    c[3] = fdt32(1);

    KTEST_EXPECT(t, fdt_cells(c, 3, &v) && v == 0xdead0000beefUL);
    KTEST_EXPECT(t, fdt_cells(c + 2, 2, &v) && v == 0xbeef00000001UL);
    KTEST_EXPECT(t, !fdt_cells(c + 1, 3, &v));
    KTEST_EXPECT(t, !fdt_cells(c, 0, &v));
    KTEST_EXPECT(t, fdt_cells(one + 1, FDT_MAX_CELLS, &v) && v == 1);
    KTEST_EXPECT(t, !fdt_cells(one, FDT_MAX_CELLS + 1, &v));
}
KTEST_CASE(fdt_cells_overflow);

static void fdt_compatible_list(struct ktest *t)
{
    static const struct {
        const char *path;
        const char *compat;
        int answer;
    } list[] = {
        {fdt_console, "arm,pl011", 1},
        {fdt_console, "arm,primecell", 1},
        {fdt_console, "arm,pl0", 0},
        {fdt_console, "arm,pl011x", 0},
        {"/list-end", "arm,pl011", 0},
        {"/list-cut", "arm,pl011", 0},
    };
    struct fdt fdt;
    struct fdt_node node;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(list); i++) {
        KTEST_ASSERT(t, find_node(&fdt, list[i].path, &node));
        KTEST_EXPECT_MSG(t,
            fdt_node_is_compatible(&fdt, &node, list[i].compat)
                == list[i].answer,
            "%s in %s: want %d", list[i].compat, list[i].path, list[i].answer);
    }
}
KTEST_CASE(fdt_compatible_list);

static void fdt_translate_found(struct ktest *t)
{
    static const char flash[] = "/bus@8000000/motherboard-bus@8000000/flash@0";
    static const char mem[] = "/memory@80000000";
    static const char two[] = "/reserved-memory/two";
    static const struct {
        const char *path;
        uint32 index;
        uint64 addr, size;
    } reg[] = {
        /* three buses, each with its own windows */
        {fdt_console, 0, 0x1c090000, 0x1000},
        {"/bus/motherboard-bus/iofpga-bus/last", 0, 0x1c300000, 0x1000},
        {flash, 0, 0x08000000, 0x04000000},
        {flash, 1, 0x0c000000, 0x04000000},
        /* 4 cells for an address */
        {"/wide-bus/dev", 0, 0x53000000, 0x1000},
        {"/wide-bus/narrow-bus/dev", 0, 0x53100010, 0x20},
        /* up to the last byte of the address space */
        {"/top-bus/dev@80000000", 0, 0xfffffffffffff000, 0x1000},
        /* a bus without #address-cells and #size-cells */
        {"/plain-bus/dev", 0, 0x52000000, 0x3000},
        /* no bus */
        {fdt_gic, 0, 0x2f000000, 0x10000},
        {fdt_gic, 1, 0x2f100000, 0x200000},
        {mem, 0, 0x80000000, 0x7c000000},
        {mem, 1, 0x880000000, 0x80000000},
        {two, 1, 0x890000000, 0x2000},
    };
    struct fdt fdt;
    struct fdt_node node;
    uint64 addr, size;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(reg); i++) {
        KTEST_ASSERT(t, find_node(&fdt, reg[i].path, &node));
        addr = size = 0;
        KTEST_EXPECT_MSG(t,
            fdt_translate_reg(&fdt, &node, reg[i].index, &addr, &size)
                && addr == reg[i].addr
                && size == reg[i].size,
            "%s, reg %u: got %#lx, size %#lx", reg[i].path, reg[i].index, addr,
            size);
    }

    /* The size is optional. */
    KTEST_EXPECT(t, fdt_translate_reg(&fdt, &node, 0, &addr, NULL));
}
KTEST_CASE(fdt_translate_found);

static void fdt_translate_refused(struct ktest *t)
{
    static const struct {
        const char *path;
        uint32 index;
    } reg[] = {
        {fdt_console, 1},
        /* The windows of this bus end at 0x4000000. */
        {"/bus@8000000/motherboard-bus@8000000/past@4000000", 0},
        {"/bus@8000000/motherboard-bus@8000000/sram@700000000", 0},
        {"/noranges/dev@0", 0},
        {"/oversize/dev@0", 0},
        /* These addresses have more than 64 bits. */
        {"/wide-bus/big", 0},
        {"/pcie/dev@0,0", 0},
        {"/top-bus/dev@80001000", 0},
    };
    struct fdt fdt;
    struct fdt_node node;
    uint64 addr, size;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(reg); i++) {
        KTEST_ASSERT(t, find_node(&fdt, reg[i].path, &node));
        KTEST_EXPECT_MSG(t,
            !fdt_translate_reg(&fdt, &node, reg[i].index, &addr, &size),
            "%s, reg %u was translated", reg[i].path, reg[i].index);
    }
}
KTEST_CASE(fdt_translate_refused);

static void fdt_translate_damaged(struct ktest *t)
{
    static const struct damage damage[] = {
        {"/", "#address-cells", 0, 0, fdt_gic},
        {"/", "#address-cells", 0, FDT_MAX_CELLS + 1, fdt_gic},
        {"/", "#size-cells", 0, 0, fdt_gic},
        {"/", "#size-cells", 0, FDT_MAX_CELLS + 1, fdt_gic},
        {"/", "#address-cells", 0, 0, fdt_console},
        {"/bus", "#address-cells", 0, FDT_MAX_CELLS + 1, fdt_console},
        {"/bus", "ranges", DAMAGE_LEN, 16, fdt_console},
        {"/bus", "ranges", DAMAGE_GONE, 0, fdt_console},
        {fdt_gic, "reg", DAMAGE_LEN, 12, fdt_gic},
        {fdt_gic, "reg", DAMAGE_GONE, 0, fdt_gic},
    };
    struct fdt fdt;
    struct fdt_node node;
    uint64 addr, size;

    for (uint32 i = 0; i < NELEM(damage); i++) {
        KTEST_ASSERT(t, damaged_tree(&damage[i], &fdt, &node));
        KTEST_EXPECT_MSG(t, !fdt_translate_reg(&fdt, &node, 0, &addr, &size),
            "damage %u was not noticed", i);
    }
}
KTEST_CASE(fdt_translate_damaged);

static void fdt_parent_walks_up(struct ktest *t)
{
    struct fdt fdt;
    struct fdt_node node, up;

    KTEST_ASSERT(t, new_tree(&fdt));
    KTEST_ASSERT(t, find_node(&fdt, fdt_console, &node));

    KTEST_ASSERT(t, fdt_parent(&fdt, &node, &up));
    KTEST_EXPECT(t, fdt_node_is(&up, "iofpga-bus"));

    KTEST_ASSERT(t, fdt_parent(&fdt, &up, &node));
    KTEST_EXPECT(t, fdt_node_is(&node, "motherboard-bus"));

    KTEST_ASSERT(t, fdt_parent(&fdt, &node, &up));
    KTEST_EXPECT(t, fdt_node_is(&up, "bus"));

    KTEST_ASSERT(t, fdt_parent(&fdt, &up, &node));
    KTEST_EXPECT_EQ(t, node.depth, 0);
    KTEST_EXPECT(t, !fdt_parent(&fdt, &node, &up));
}
KTEST_CASE(fdt_parent_walks_up);

static void fdt_node_disabled(struct ktest *t)
{
    static const struct node_case node[] = {
        {fdt_node_is_available, "/timer", 1},    /* no status */
        {fdt_node_is_available, fdt_console, 1}, /* "okay" */
        {fdt_node_is_available, "/bus/motherboard-bus/iofpga-bus/ext", 1},
        {fdt_node_is_available, "/intc-off", 0},   /* "disabled" */
        {fdt_node_is_available, "/cpus/cpu@4", 0}, /* "fail" */
        {fdt_node_is_available, "/status-cut", 0}, /* "okay" without the NUL */
        {fdt_node_is_available, "/status-empty", 0}, /* no string */
    };

    check_nodes(t, node, NELEM(node));
}
KTEST_CASE(fdt_node_disabled);

static void fdt_find_path_alias(struct ktest *t)
{
    static const char chosen[] = "serial0:115200n8";
    static const char *const same[] = {
        "serial0",
        "/bus@8000000/motherboard-bus/iofpga-bus/serial@90000",
    };
    struct fdt fdt;
    struct fdt_node want, node;

    KTEST_ASSERT(t, new_tree(&fdt));
    KTEST_ASSERT(t, find_node(&fdt, fdt_console, &want));

    for (uint32 i = 0; i < NELEM(same); i++) {
        KTEST_EXPECT(t,
            find_node(&fdt, same[i], &node) && node.props == want.props);
    }
    KTEST_EXPECT(t,
        fdt_find_path(&fdt, chosen, 7, &node) && node.props == want.props);
    KTEST_EXPECT(t, !fdt_find_path(&fdt, chosen, 0, &node));
    KTEST_EXPECT(t, find_node(&fdt, "root", &node) && node.depth == 0);

    /* A tree without /aliases */
    KTEST_ASSERT(t, find_node(&fdt, "/aliases", &node));
    *(char *)node.name = 'x';
    KTEST_EXPECT(t, !find_node(&fdt, "serial0", &node));
}
KTEST_CASE(fdt_find_path_alias);

static void fdt_find_path_names(struct ktest *t)
{
    static const char path[] = "/bus@8000000/motherboard-bus";
    static const char *const wrong[] = {
        "/bus@8000000/nosuch",
        "/tim",          /* the start of a name */
        "/psci/cpu@0",   /* a child of another node */
        "/psci/psci-v1", /* the next node on the same level */
        "/odd@1",        /* only the address can be left out */
        "serial9",       /* no such alias */
        "relative",      /* an alias that is not a path */
        "gone",          /* an alias for a node that does not exist */
        "cut",           /* an alias without the NUL */
    };
    struct fdt fdt;
    struct fdt_node node;

    KTEST_ASSERT(t, new_tree(&fdt));

    /* Only the first bytes count: "/bus", "/bus@8000000", "/bus/", "/tim" */
    KTEST_EXPECT(t,
        fdt_find_path(&fdt, path, 4, &node) && fdt_node_is(&node, "bus"));
    KTEST_EXPECT(t,
        fdt_find_path(&fdt, path, 12, &node) && fdt_node_is(&node, "bus"));
    KTEST_EXPECT(t,
        fdt_find_path(&fdt, "/bus//x", 5, &node) && fdt_node_is(&node, "bus"));
    KTEST_EXPECT(t, !fdt_find_path(&fdt, "/timer", 4, &node));

    for (uint32 i = 0; i < NELEM(wrong); i++) {
        KTEST_EXPECT_MSG(t, !find_node(&fdt, wrong[i], &node), "found %s",
            wrong[i]);
    }

    KTEST_EXPECT(t,
        fdt_node_by_phandle(&fdt, 1, &node)
            && fdt_node_is(&node, "interrupt-controller"));
    KTEST_EXPECT(t, !fdt_node_by_phandle(&fdt, 99, &node));
}
KTEST_CASE(fdt_find_path_names);

static void dtb_compatible(struct ktest *t)
{
    static const struct node_case node[] = {
        {dtb_is_psci, "/psci", 1},
        {dtb_is_psci, "/psci-v1", 1},
        {dtb_is_psci, "/psci-v0", 0},
        {dtb_is_timer, "/timer", 1},
        {dtb_is_timer, "/timer-v7", 1},
        {dtb_is_timer, fdt_gic, 0},
        {dtb_is_gic, fdt_gic, 1},
        {dtb_is_gic, "/memory", 0},
        {dtb_is_memory, "/memory", 1},
        {dtb_is_memory, "/memory-cut", 0},
        {dtb_is_memory, fdt_console, 0},
        {dtb_is_console, fdt_console, 1},
        {dtb_is_console, "/memory", 0},
        {dtb_is_console, "/uart-off", 0},
    };

    check_nodes(t, node, NELEM(node));
}
KTEST_CASE(dtb_compatible);

static void dtb_gicr_regions(struct ktest *t)
{
    struct mmio_region r;
    struct fdt fdt;
    struct fdt_node gic;

    KTEST_ASSERT(t, new_tree(&fdt));

    KTEST_ASSERT(t, find_node(&fdt, "/intc-split", &gic));
    KTEST_EXPECT(t,
        dtb_gicr_region(&fdt, &gic, 0, &r)
            && r.pa == 0x30100000UL
            && r.size == 0x100000UL);
    KTEST_EXPECT(t,
        dtb_gicr_region(&fdt, &gic, 1, &r)
            && r.pa == 0x830200000UL
            && r.size == 0x80000UL);
    KTEST_EXPECT(t, !dtb_gicr_region(&fdt, &gic, 2, &r));
    KTEST_EXPECT_EQ(t, dtb_gicr_stride(&fdt, &gic), 0x40000UL);

    KTEST_ASSERT(t, find_node(&fdt, fdt_gic, &gic));
    KTEST_EXPECT(t, dtb_gicr_region(&fdt, &gic, 0, &r) && r.pa == 0x2f100000UL);
    KTEST_EXPECT(t, !dtb_gicr_region(&fdt, &gic, 1, &r));
    KTEST_EXPECT_EQ(t, dtb_gicr_stride(&fdt, &gic), 0UL);
}
KTEST_CASE(dtb_gicr_regions);

static void dtb_mmio_nonposted(struct ktest *t)
{
    struct mmio_region r;
    struct fdt fdt;
    struct fdt_node node;

    KTEST_ASSERT(t, new_tree(&fdt));

    KTEST_ASSERT(t, find_node(&fdt, "/strict-bus/dev", &node));
    KTEST_EXPECT(t, dtb_mmio_region(&fdt, &node, 0, &r) && r.nonposted);
    KTEST_EXPECT(t, !dtb_mmio_region(&fdt, &node, 1, &r));

    KTEST_ASSERT(t, find_node(&fdt, "/strict-dev", &node));
    KTEST_EXPECT(t, dtb_mmio_region(&fdt, &node, 0, &r) && r.nonposted);

    KTEST_ASSERT(t, find_node(&fdt, fdt_console, &node));
    KTEST_EXPECT(t, dtb_mmio_region(&fdt, &node, 0, &r) && !r.nonposted);
}
KTEST_CASE(dtb_mmio_nonposted);

/* Different ways to an interrupt controller. ctrl and intid are the results. */
static void fdt_irq_routes(struct ktest *t)
{
    static const char gic[] = "interrupt-controller";
    static const char ext[] = "/bus/motherboard-bus/iofpga-bus/ext";
    static const struct {
        const char *path;
        const char *ctrl;
        uint32 index;
        uint32 intid;
    } route[] = {
        {"/timer", gic, 1, 30},
        {"/timer", gic, 3, 26},
        {fdt_console, gic, 0, 37},
        {ext, gic, 0, 39},
        {ext, gic, 1, 26},
        /* The first entry for it names a disabled controller. */
        {"/bus/motherboard-bus/iofpga-bus/last", gic, 0, 47},
        /* The address of the device selects the entry. */
        {"/pcie/dev@0,0", gic, 0, 35},
        {"/pcie/dev@1,0", gic, 0, 36},
        /* a controller that has no #address-cells */
        {"/pcie/dev@2,0", "intc-2", 0, 38},
        /* one cell for the address, and no size */
        {"/mux/dev", gic, 0, 52},
        /* two maps, one after the other */
        {"/bridge/dev", gic, 0, 53},
        {"/to-bridge", gic, 0, 53},
        /* a controller with a map to itself */
        {"/self", "intc-self", 0, 54},
        /* a parent without a map passes the interrupt on */
        {"/passed", gic, 0, 55},
        /* 4 cells for the address and 12 for the interrupt */
        {"/wide-bus/dev", gic, 0, 56},
        {"/to-wide-bus/dev", gic, 0, 56},
    };
    struct fdt fdt;
    struct fdt_node node;
    struct fdt_irq irq;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(route); i++) {
        KTEST_ASSERT(t, find_node(&fdt, route[i].path, &node));
        KTEST_EXPECT_MSG(t,
            fdt_irq(&fdt, &node, route[i].index, &irq)
                && fdt_node_is(&irq.ctrl, route[i].ctrl)
                && dtb_intid(&fdt, &irq) == route[i].intid,
            "%s, interrupt %u: want %u at %s", route[i].path, route[i].index,
            route[i].intid, route[i].ctrl);
    }
}
KTEST_CASE(fdt_irq_routes);

/* An interrupt can have at most 16 cells. */
static void fdt_irq_most_cells(struct ktest *t)
{
    static const char *const path[] = {"/most-cells", "/most-cells-ext"};
    struct fdt fdt;
    struct fdt_node node;
    struct fdt_irq irq[2];

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(path); i++) {
        memset(irq, 0, sizeof(irq));
        KTEST_ASSERT(t, find_node(&fdt, path[i], &node));
        KTEST_ASSERT(t, fdt_irq(&fdt, &node, 0, &irq[0]));
        KTEST_EXPECT(t, fdt_node_is(&irq[0].ctrl, "intc-most"));
        KTEST_EXPECT_EQ(t, irq[0].ncells, (uint32)FDT_MAX_IRQ_ARGS);
        for (uint32 n = 0; n < FDT_MAX_IRQ_ARGS; n++) {
            KTEST_EXPECT_EQ(t, irq[0].cells[n], n + 1);
        }

        /* Nothing is written behind the last cell. */
        KTEST_EXPECT(t, irq[1].ctrl.props == NULL);
    }
}
KTEST_CASE(fdt_irq_most_cells);

static void fdt_irq_no_route(struct ktest *t)
{
    static const struct {
        const char *path;
        uint32 index;
    } irqs[] = {
        /* one more than the device has */
        {fdt_console, 1},
        {"/timer", 4},
        {"/bus/motherboard-bus/iofpga-bus/ext", 2},
        {"/bus/motherboard-bus/iofpga-bus/nomap", 0},
        {"/bus/motherboard-bus/iofpga-bus/offmap", 0},
        {"/looped", 0},
        {"/masked", 0},
        {"/in-ring", 0},
        {"/not-passed", 0},
        /* a map with too many cells */
        {"/cells-5/dev", 0},
        {"/cells-17/dev", 0},
    };
    struct fdt fdt;
    struct fdt_node node;
    struct fdt_irq irq;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(irqs); i++) {
        KTEST_ASSERT(t, find_node(&fdt, irqs[i].path, &node));
        KTEST_EXPECT_MSG(t, !fdt_irq(&fdt, &node, irqs[i].index, &irq),
            "%s, interrupt %u was found", irqs[i].path, irqs[i].index);
    }
}
KTEST_CASE(fdt_irq_no_route);

static void fdt_irq_damaged(struct ktest *t)
{
    static const char ext[] = "/bus/motherboard-bus/iofpga-bus/ext";
    static const char dev0[] = "/pcie/dev@0,0";
    static const char dev[] = "/pcie/dev@1,0";
    static const struct damage damage[] = {
        {fdt_gic, "#interrupt-cells", 0, 0, "/timer"},
        {fdt_gic, "#interrupt-cells", 0, FDT_MAX_IRQ_ARGS + 1, "/timer"},
        {fdt_gic, "#interrupt-cells", DAMAGE_GONE, 0, "/timer"},
        {"/timer", "interrupts", DAMAGE_LEN, 8, "/timer"},
        {"/timer", "interrupts", DAMAGE_GONE, 0, "/timer"},
        {"/", "interrupt-parent", 0, 99, "/timer"},
        {"/", "interrupt-parent", DAMAGE_GONE, 0, "/timer"},
        {fdt_gic, "#interrupt-cells", 0, 0, ext},
        {fdt_gic, "#interrupt-cells", 0, FDT_MAX_IRQ_ARGS + 1, ext},
        {ext, "interrupts-extended", 0, 99, ext},
        {ext, "interrupts-extended", DAMAGE_LEN, 12, ext},
        {"/pcie", "#address-cells", 0, FDT_MAX_CELLS + 1, dev},
        {"/pcie", "#interrupt-cells", 0, FDT_MAX_IRQ_ARGS, dev},
        {"/pcie", "interrupt-map-mask", DAMAGE_LEN, 12, dev},
        {"/pcie", "interrupt-map", 14, 0, dev},
        {"/pcie", "interrupt-map", 14, ~0U, dev},
        {"/pcie", "interrupt-map", 14, 99, dev},
        {"/pcie", "interrupt-map", DAMAGE_LEN, 19 * 4, dev},
        {fdt_gic, "#address-cells", 0, FDT_MAX_CELLS + 1, dev0},
        {fdt_gic, "#interrupt-cells", 0, 0, dev0},
        {fdt_gic, "#interrupt-cells", 0, FDT_MAX_IRQ_ARGS, dev},
        {dev, "reg", DAMAGE_LEN, 8, dev},
        {dev, "reg", DAMAGE_GONE, 0, dev},
    };
    /* Only the last cell of the second interrupt is cut off. */
    static const struct damage second = {
        .path = ext,
        .prop = "interrupts-extended",
        .cell = DAMAGE_LEN,
        .value = 28,
        .dev = ext,
    };
    struct fdt fdt;
    struct fdt_node node;
    struct fdt_irq irq;

    for (uint32 i = 0; i < NELEM(damage); i++) {
        KTEST_ASSERT(t, damaged_tree(&damage[i], &fdt, &node));
        KTEST_EXPECT_MSG(t, !fdt_irq(&fdt, &node, 0, &irq),
            "%s was found, but %s in %s is wrong", damage[i].dev,
            damage[i].prop, damage[i].path);
    }

    KTEST_ASSERT(t, damaged_tree(&second, &fdt, &node));
    KTEST_EXPECT(t, fdt_irq(&fdt, &node, 0, &irq));
    KTEST_EXPECT(t, !fdt_irq(&fdt, &node, 1, &irq));
}
KTEST_CASE(fdt_irq_damaged);

static void dtb_intid_spi_ppi(struct ktest *t)
{
    static const struct {
        const char *ctrl;
        uint32 ncells;
        uint32 cells[4]; /* type, number, trigger, CPUs */
        uint32 intid;
    } irqs[] = {
        {fdt_gic, 3, {0, 5, 4}, 37},
        {fdt_gic, 3, {0, 987, 4}, 1019},
        {fdt_gic, 3, {0, 988, 4}, 0},
        {fdt_gic, 3, {1, 15, 4}, 31},
        {fdt_gic, 3, {1, 16, 4}, 0},
        {fdt_gic, 3, {2, 0, 4}, 0},
        {fdt_gic, 4, {0, 5, 4, 0}, 37},
        {fdt_gic, 4, {0, 5, 4, 1}, 0},
        {fdt_gic, 2, {0, 5, 4}, 0},
        {"/intc-off", 3, {0, 5, 4}, 0},
    };
    struct fdt fdt;
    struct fdt_irq irq;
    uint32 intid;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(irqs); i++) {
        KTEST_ASSERT(t, find_node(&fdt, irqs[i].ctrl, &irq.ctrl));
        irq.ncells = irqs[i].ncells;
        memcpy(irq.cells, irqs[i].cells, sizeof(irqs[i].cells));
        intid = dtb_intid(&fdt, &irq);
        KTEST_EXPECT_MSG(t, intid == irqs[i].intid, "case %u: got %u, want %u",
            i, intid, irqs[i].intid);
    }
}
KTEST_CASE(dtb_intid_spi_ppi);

static void dtb_psci_methods(struct ktest *t)
{
    static const struct node_case node[] = {
        {dtb_psci_conduit, "/psci", PSCI_CONDUIT_SMC},
        {dtb_psci_conduit, "/psci-v1", PSCI_CONDUIT_HVC},
        {dtb_psci_conduit, "/psci-v0", PSCI_CONDUIT_NONE},
        {dtb_psci_conduit, "/timer", PSCI_CONDUIT_NONE},
        {dtb_psci_conduit, "/psci-cut", PSCI_CONDUIT_NONE},
        {dtb_cpu_uses_psci, "/cpus/cpu@0", 1},
        {dtb_cpu_uses_psci, "/cpus/cpu@1", 0},
        {dtb_cpu_uses_psci, "/cpus/cpu@2", 0},
        {dtb_cpu_uses_psci, "/cpus/cpu@7", 0},
    };

    check_nodes(t, node, NELEM(node));
}
KTEST_CASE(dtb_psci_methods);

static void dtb_cpu_failed_status(struct ktest *t)
{
    static const struct node_case node[] = {
        {dtb_cpu_failed, "/cpus/cpu@0", 0},
        {dtb_cpu_failed, "/cpus/cpu@4", 1},
        {dtb_cpu_failed, "/cpus/cpu@5", 1},
        {dtb_cpu_failed, "/cpus/cpu@6", 0},
        {dtb_cpu_failed, "/cpus/cpu@7", 0},
    };

    check_nodes(t, node, NELEM(node));
}
KTEST_CASE(dtb_cpu_failed_status);

static void dtb_cpu_mpidr_affinity(struct ktest *t)
{
    static const uint64 bad = ~0UL;
    const struct {
        const char *path;
        uint32 address_cells;
        uint64 mpidr;
    } cpu[] = {
        {"/cpus/cpu@1", 1, 1},
        {"/cpus/cpu@1", 2, bad},
        {"/cpus/cpu@3", 1, bad},
        {"/cpus/cpu@3", 2, 3},
        {"/cpus/cpu@1000000", 1, bad},
        {"/cpus2/cpu@100000000", 2, 0x100000000},
        {"/cpus2/cpu@10000000000", 2, bad},
    };
    struct fdt fdt;
    struct fdt_node node;
    uint64 mpidr;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(cpu); i++) {
        KTEST_ASSERT(t, find_node(&fdt, cpu[i].path, &node));
        if (!dtb_cpu_mpidr(&fdt, &node, cpu[i].address_cells, &mpidr)) {
            mpidr = bad;
        }
        KTEST_EXPECT_MSG(t, mpidr == cpu[i].mpidr, "%s: got %#lx, want %#lx",
            cpu[i].path, mpidr, cpu[i].mpidr);
    }
}
KTEST_CASE(dtb_cpu_mpidr_affinity);

static void dtb_timer_intid_names(struct ktest *t)
{
    static const struct {
        const char *path;
        uint32 intid;
    } timer[] = {
        {"/timer", 30},
        {"/timer-named", 30},
        {"/timer-virt", 0},
    };
    struct fdt fdt;
    struct fdt_node node;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < NELEM(timer); i++) {
        KTEST_ASSERT(t, find_node(&fdt, timer[i].path, &node));
        KTEST_EXPECT_EQ(t, dtb_timer_intid(&fdt, &node), timer[i].intid);
    }
}
KTEST_CASE(dtb_timer_intid_names);

static void fdt_hasprop_empty(struct ktest *t)
{
    struct fdt fdt;
    struct fdt_node node;

    KTEST_ASSERT(t, new_tree(&fdt));
    KTEST_ASSERT(t, find_node(&fdt, fdt_gic, &node));
    KTEST_EXPECT(t, fdt_hasprop(&fdt, &node, "interrupt-controller"));
    KTEST_EXPECT(t, !fdt_hasprop(&fdt, &node, "interrupt-map"));
}
KTEST_CASE(fdt_hasprop_empty);

static void fdt_nop_skipped(struct ktest *t)
{
    static const struct damage gone = {
        .path = fdt_gic,
        .prop = "compatible",
        .cell = DAMAGE_GONE,
        .dev = fdt_gic,
    };
    struct fdt fdt;
    struct fdt_node node;
    uint32 v = 0;

    KTEST_ASSERT(t, damaged_tree(&gone, &fdt, &node));
    KTEST_EXPECT(t, !fdt_hasprop(&fdt, &node, "compatible"));
    KTEST_EXPECT(t,
        fdt_prop_u32(&fdt, &node, "#interrupt-cells", &v) && v == 3);
}
KTEST_CASE(fdt_nop_skipped);

static void fdt_memreserve_list(struct ktest *t)
{
    struct fdt fdt;
    uint64 addr, size;

    KTEST_ASSERT(t, new_tree(&fdt));

    for (uint32 i = 0; i < 3; i++) {
        KTEST_ASSERT(t, fdt_memreserve(&fdt, i, &addr, &size));
        KTEST_EXPECT_EQ(t, addr, sw_reserves[i][0]);
        KTEST_EXPECT_EQ(t, size, sw_reserves[i][1]);
    }

    KTEST_EXPECT(t, !fdt_memreserve(&fdt, 3, &addr, &size));

    /* The entry that ends the list can be the last 16 bytes of the tree. */
    sw_buf[HDR_RESERVES] = fdt32((fdt32(sw_buf[HDR_SIZE]) + 7) & ~7U);
    sw_buf[HDR_SIZE] = fdt32(fdt32(sw_buf[HDR_RESERVES]) + 16);
    /* A newer format that can be read as version 17 */
    sw_buf[HDR_VERSION] = fdt32(18);
    sw_buf[HDR_LAST_COMP] = fdt32(17);
    KTEST_ASSERT(t, fdt_open(&fdt, sw_buf) == NULL);
    KTEST_EXPECT(t, !fdt_memreserve(&fdt, 0, &addr, &size));
}
KTEST_CASE(fdt_memreserve_list);

/* The structure block can also be the last block of the tree. */
static void fdt_block_order(struct ktest *t)
{
    const uint32 first = SW_HDR_WORDS * 4;
    struct fdt fdt;
    struct fdt_node node;
    uint32 names, size;

    KTEST_ASSERT(t, fdt_fixture() != NULL);
    names = (sw_slen + 3) & ~3U;
    size = fdt32(sw_buf[HDR_STRUCT_SIZE]);
    KTEST_ASSERT_LE(t, first + names + size, (uint32)sizeof(sw_buf));

    memmove((char *)sw_buf + first + names, (char *)sw_buf + first, size);
    memcpy((char *)sw_buf + first, sw_str, sw_slen);
    sw_buf[HDR_STRINGS] = fdt32(first);
    sw_buf[HDR_STRUCT] = fdt32(first + names);
    sw_buf[HDR_SIZE] = fdt32(first + names + size);

    KTEST_ASSERT(t, fdt_open(&fdt, sw_buf) == NULL);
    KTEST_ASSERT(t, find_node(&fdt, "/timer", &node));
    KTEST_EXPECT(t, fdt_node_is_compatible(&fdt, &node, "arm,armv8-timer"));
}
KTEST_CASE(fdt_block_order);

/* Only a root node. Without properties, the strings block is empty. */
static void fdt_smallest_tree(struct ktest *t)
{
    struct fdt fdt;
    struct fdt_node node;

    sw_start();
    sw_begin("");
    sw_end();
    KTEST_ASSERT(t, sw_finish() != NULL);

    KTEST_ASSERT(t, fdt_open(&fdt, sw_buf) == NULL);
    KTEST_EXPECT(t, fdt_first_node(&fdt, &node) && node.depth == 0);
    KTEST_EXPECT(t, !fdt_next_node(&fdt, &node));
}
KTEST_CASE(fdt_smallest_tree);

static void fdt_reg_counts(struct ktest *t)
{
    static const struct node_case node[] = {
        {fdt_reg_count, "/seven-regs", 7},
        {fdt_reg_count, "/reserved-memory/two", 2},
        {fdt_reg_count, "/reserved-memory/later", 0},
        {fdt_reg_count, "/reserved-memory/short", -1},
        {fdt_reg_count, "/oversize/dev", -1},
    };

    check_nodes(t, node, NELEM(node));
}
KTEST_CASE(fdt_reg_counts);

/*
 * The 28 cells of this property are 7 entries of 4 cells. With a wrong number
 * of cells they could also be 14 entries of 2, or 4 entries of 7.
 */
static void fdt_reg_count_damaged(struct ktest *t)
{
    static const char dev[] = "/seven-regs";
    static const struct damage damage[] = {
        {"/", "#address-cells", 0, 0, dev},
        {"/", "#address-cells", 0, FDT_MAX_CELLS + 1, dev},
        {"/", "#size-cells", 0, 0, dev},
        {"/", "#size-cells", 0, FDT_MAX_CELLS + 1, dev},
    };
    struct fdt fdt;
    struct fdt_node node;

    for (uint32 i = 0; i < NELEM(damage); i++) {
        KTEST_ASSERT(t, damaged_tree(&damage[i], &fdt, &node));
        KTEST_EXPECT_EQ(t, fdt_reg_count(&fdt, &node), -1);
    }
}
KTEST_CASE(fdt_reg_count_damaged);

/* Put a value into one word of the tree. fdt_open() must name the problem. */
static void expect_refused(struct ktest *t, uint32 word, uint32 value,
    const char *want)
{
    const uint32 good = sw_buf[word];
    const char *why;
    struct fdt fdt;

    sw_buf[word] = fdt32(value);
    why = fdt_open(&fdt, sw_buf);
    sw_buf[word] = good;

    KTEST_EXPECT_MSG(t, why != NULL && strcmp(why, want) == 0,
        "word %u is %#x: got \"%s\", want \"%s\"", word, value,
        (why != NULL) ? why : "no error", want);
}

static void fdt_open_damaged(struct ktest *t)
{
    static const char outside[] = "block outside the blob";
    static const char unaligned[] = "misaligned structure block";
    const uint32 first = SW_HDR_WORDS; /* word of the structure block */
    uint32 size, struct_off, struct_size, names_off, names_size;

    KTEST_ASSERT(t, fdt_fixture() != NULL);
    size = fdt32(sw_buf[HDR_SIZE]);
    struct_off = fdt32(sw_buf[HDR_STRUCT]);
    struct_size = fdt32(sw_buf[HDR_STRUCT_SIZE]);
    names_off = fdt32(sw_buf[HDR_STRINGS]);
    names_size = fdt32(sw_buf[HDR_STRINGS_SIZE]);

    expect_refused(t, HDR_MAGIC, 0, "bad magic or size");
    expect_refused(t, HDR_SIZE, FDT_HEADER_SIZE - 1, "bad magic or size");
    expect_refused(t, HDR_VERSION, 16, "unsupported format version");
    expect_refused(t, HDR_LAST_COMP, 18, "unsupported format version");

    expect_refused(t, HDR_STRUCT, size + 4, outside);
    expect_refused(t, HDR_STRUCT_SIZE, size - struct_off + 4, outside);
    expect_refused(t, HDR_STRINGS, size + 1, outside);
    expect_refused(t, HDR_STRINGS_SIZE, size - names_off + 1, outside);
    expect_refused(t, HDR_RESERVES, (size & ~7U) + 8, outside);
    expect_refused(t, HDR_STRUCT, struct_off + 2, unaligned);
    expect_refused(t, HDR_STRUCT_SIZE, struct_size - 2, unaligned);
    expect_refused(t, HDR_RESERVES, FDT_HEADER_SIZE + 4,
        "misaligned memory reservation block");
    /* The block starts 16 bytes before the end of the tree. */
    expect_refused(t, HDR_RESERVES, (size & ~7U) - 16,
        "memory reservation block has no end");
    expect_refused(t, HDR_STRINGS_SIZE, names_size - 1,
        "strings block does not end with a NUL");

    /*
     * The structure block starts with the words BEGIN_NODE, 0 (the root has no
     * name), PROP, length, name and value. Words 14 to 16 are BEGIN_NODE,
     * "chos" and "en". The last two words are END_NODE and END.
     */
    expect_refused(t, HDR_STRUCT_SIZE, struct_size - 4,
        "structure block ends without FDT_END");
    expect_refused(t, HDR_STRUCT_SIZE, 16 * 4, "unterminated node name");
    expect_refused(t, HDR_STRUCT_SIZE, 4 * 4, "truncated property header");
    expect_refused(t, first + 2, 5, "unknown token");
    /* This length becomes 0 when it is rounded up to whole words. */
    expect_refused(t, first + 3, ~0U,
        "property value outside the structure block");
    expect_refused(t, first + 4, names_size,
        "property name outside the strings block");
    expect_refused(t, HDR_STRUCT, struct_off + 8, "node ends before it begins");
    expect_refused(t, first + struct_size / 4 - 2, FDT_NOP,
        "node does not end");
}
KTEST_CASE(fdt_open_damaged);
