/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for console_rx_error(), which finds the error in a received character
 */

#include <dev/console.h>
#include <dev/uart.h>
#include <sys/cdefs.h>
#include <sys/types.h>
#include <tests/ktest.h>

static void console_rx_errors(struct ktest *t)
{
    static const struct {
        uint32 dr, error;
    } rx[] = {
        {'A', 0},
        {UART_DR_FE | 'A', UART_DR_FE},
        {UART_DR_PE | 'A', UART_DR_PE},
        {UART_DR_BE | 'A', UART_DR_BE},
        /* A break sets the other two bits too. */
        {UART_DR_BE | UART_DR_FE | UART_DR_PE, UART_DR_BE},
        {UART_DR_PE | UART_DR_FE, UART_DR_PE},
        /* An overrun lost other characters. This one is good. */
        {UART_DR_OE | 'A', 0},
        {UART_DR_OE | UART_DR_FE, UART_DR_FE},
    };

    for (uint32 i = 0; i < NELEM(rx); i++) {
        KTEST_EXPECT_EQ(t, console_rx_error(rx[i].dr), rx[i].error);
    }
}
KTEST_CASE(console_rx_errors);
