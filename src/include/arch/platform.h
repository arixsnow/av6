/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

#ifndef _AV6_PLATFORM_H_
#define _AV6_PLATFORM_H_

#include <sys/types.h>

/* A range of device registers, for mapdev() */
struct mmio_region {
    uint64 pa;
    uint64 size;
    bool nonposted; /* a write must reach the device before it completes */
};

struct platform {
    struct mmio_region uart; /* PL011 UART */
    uint32 uart_clk;         /* UARTCLK in Hz. 0 if unspecified */
    uint32 uart_irq;         /* PL011 INTID */
    struct mmio_region gicd; /* GICv3 distributor */
    uint64 gicr_stride;      /* 0 if the tree gives none */
    uint32 timer_irq;        /* generic timer INTID */
};

extern struct platform platform;

#endif /* _AV6_PLATFORM_H_ */
