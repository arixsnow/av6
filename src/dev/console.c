/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * console.c - console input layer
 *
 * Sits on top of uart.c. Handles line editing (backspace, ctrl+U),
 * echo, and input buffering. Output goes straight to uart_putc.
 */

#include <dev/console.h>
#include <arch/arm64.h>
#include <arch/platform.h>
#include <dev/uart.h>
#include <sys/fmt.h>
#include <sys/intr.h>
#include <sys/kio.h>
#include <sys/kmsg.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/spinlock.h>
#include <sys/types.h>

/*
 * Short History lesson:
 *
 * When you hold CTRL and press a key, the terminal doesn't set the letter,
 * it sends the letter minus 64 (which is '@'). This is a hardware convention
 * from the 1960s. The terminal literally clears bit 6, that's what the CTRL
 * key does electrically. 'A' is 0100 0001, clear bit 6 -> 0000 0001
 */
#define CTRL(x)           ((x) - '@')

#define INPUT_BUF_SIZE    128
#define CONSOLE_DRAIN_MAX 256

/* Receive faults, by cause. Caller holds cons_lock */
static struct {
    uint64 overrun;
    uint64 brk;
    uint64 parity;
    uint64 frame;
} cons_rx_err;

static struct spinlock cons_lock = SPINLOCK_INIT("cons"); /* input ring */
/* the port, and cons_seq */
static struct spinlock cons_out_lock = SPINLOCK_INIT("cons_out");
static uint64 cons_seq;    /* next record to render: cons_out_lock */
static uint64 cons_lost;   /* overwritten, not reported yet: cons_out_lock */
static bool cons_attached; /* cons_out_lock */

static struct {
    char buf[INPUT_BUF_SIZE];
    uint64 r; /* read index */
    uint64 w; /* write index (committed lines) */
    uint64 e; /* edit index (current typing position) */
} cons;

void console_write(const char *buf, uint64 n)
{
    uint64 i;

    acquire_spinlock(&cons_out_lock);

    for (i = 0; i < n; i++) {
        uart_putc(buf[i]);
    }

    release_spinlock(&cons_out_lock);
}

/* Caller holds cons_out_lock */
static void console_puts(const char *s)
{
    while (*s != '\0') {
        uart_putc(*s++);
    }
}

static const char *level_tag(int level)
{
    switch (level) {
        case KERN_EMERG:
            return "EMERG:  ";
        case KERN_ALERT:
            return "ALERT:  ";
        case KERN_CRIT:
            return "CRIT:  ";
        case KERN_ERR:
            return "ERROR:  ";
        case KERN_WARNING:
            return "WARNING:  ";
        default:
            return "";
    }
}

/* Render one record as "[sec.usec] tag text". Caller holds cons_out_lock */
static void console_render(const struct kmsg_desc *d, const char *text)
{
    char hdr[32];
    uint64 f;
    uint16 i;

    f = read_cntfrq();
    if (f != 0) {
        snprintf(hdr, sizeof(hdr), "[%5lu.%06lu] ", d->ts / f,
            ((d->ts % f) * USEC_PER_SEC) / f);
        console_puts(hdr);
    }

    console_puts(level_tag(d->level));

    for (i = 0; i < d->len; i++) {
        uart_putc(text[i]);
    }
}

static void console_dropped(uint64 n)
{
    char msg[64];

    snprintf(msg, sizeof(msg), "** %lu messages dropped **\n", n);
    console_puts(msg);
}

static void console_drain(uint64 end)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 first;

    if (!cons_attached) {
        return;
    }

    while (cons_seq < end) {
        if (kmsg_read(cons_seq, &d, buf) < 0) {
            first = kmsg_first_seq();
            if (cons_seq < first) {
                cons_lost += first - cons_seq;
                cons_seq = first;
                continue;
            }
            break;
        }

        /* Not before the read: while this prints, more is overwritten. */
        if (cons_lost != 0) {
            console_dropped(cons_lost);
            cons_lost = 0;
        }

        console_render(&d, buf);
        cons_seq++;
    }
}

/* Lock order: cons_out_lock -> kmsg_lock */
void console_flush_upto(uint64 seq)
{
    if (seq == KMSG_NO_SEQ) {
        return;
    }

    acquire_spinlock(&cons_out_lock);
    console_drain(seq + 1);
    release_spinlock(&cons_out_lock);
}

/* Lock order: cons_out_lock -> kmsg_lock */
void console_flush(void)
{
    acquire_spinlock(&cons_out_lock);
    console_drain(kmsg_next_seq());
    release_spinlock(&cons_out_lock);
}

/*
 * Render everything still held, oldest first. cons_seq is left alone: a replay
 * is not a flush, and what has already gone out stays out.
 *
 * Lock order: cons_out_lock -> kmsg_lock
 */
void console_replay(void)
{
    struct kmsg_desc d;
    char buf[KMSG_RECORD_MAX];
    uint64 seq, first, last;

    acquire_spinlock(&cons_out_lock);

    seq = kmsg_first_seq();
    last = kmsg_next_seq();

    while (seq < last) {
        if (kmsg_read(seq, &d, buf) < 0) {
            first = kmsg_first_seq();
            if (seq < first) {
                seq = first;
                continue;
            }
            break;
        }
        console_render(&d, buf);
        seq++;
    }

    release_spinlock(&cons_out_lock);
}

static void console_echo(char c)
{
    if (c == '\b') {
        console_write("\b \b", 3);
    } else {
        console_write(&c, 1);
    }
}

/* Attach the UART at uart, then print what was logged before it. */
void console_init(uintptr uart)
{
    cons.r = 0;
    cons.w = 0;
    cons.e = 0;
    uart_init(uart);

    acquire_spinlock(&cons_out_lock);
    cons_attached = true;
    release_spinlock(&cons_out_lock);

    console_flush();
}

void console_config(void)
{
    uart_config(platform.uart_clk);
    intr_register(platform.uart_irq, "uart", console_filter, console_intr);
}

uint32 console_rx_error(uint32 dr)
{
    if (dr & UART_DR_BE) {
        return UART_DR_BE;
    }

    if (dr & UART_DR_PE) {
        return UART_DR_PE;
    }

    if (dr & UART_DR_FE) {
        return UART_DR_FE;
    }

    return 0;
}

/* Caller holds cons_lock. First of each cause is logged, the rest counted */
static void console_rx_fault(uint32 cause)
{
    const char *what;
    uint64 *n;

    switch (cause) {
        case UART_DR_OE:
            n = &cons_rx_err.overrun;
            what = "overrun";
            break;
        case UART_DR_BE:
            n = &cons_rx_err.brk;
            what = "break";
            break;
        case UART_DR_PE:
            n = &cons_rx_err.parity;
            what = "parity";
            break;
        default:
            n = &cons_rx_err.frame;
            what = "framing";
            break;
    }

    if ((*n)++ == 0) {
        pr_warn("console: %s error on receive\n", what);
    }
}

/* Caller holds cons_lock. */
static void console_rubout(void)
{
    cons.e--;
    console_echo('\b');
}

/* Caller holds cons_lock. */
static void console_rx_char(int c)
{
    switch (c) {
        case CTRL('U'):
            /* kill line, erase back to start of input */
            while (cons.e != cons.w
                && cons.buf[(cons.e - 1) % INPUT_BUF_SIZE] != '\n') {
                console_rubout();
            }
            break;
        case CTRL('H'):
        case '\x7f':
            /* backspace */
            if (cons.e != cons.w) {
                console_rubout();
            }
            break;
        default:
            if (c != 0 && cons.e - cons.r < INPUT_BUF_SIZE) {
                c = (c == '\r') ? '\n' : c;

                console_echo(c);

                cons.buf[cons.e++ % INPUT_BUF_SIZE] = c;

                if (c == '\n'
                    || c == CTRL('D')
                    || cons.e - cons.r == INPUT_BUF_SIZE) {
                    /* Complete line ready. Advance write index. */
                    cons.w = cons.e;
                    wakeup(&cons.r);
                }
            }
            break;
    }
}

/*
 * Called from trap_irq() when UART interrupt fires.
 * Drains all available characters from the UART
 */

void console_intr(void)
{
    uint32 cause;
    int drained, raw;

    acquire_spinlock(&cons_lock);

    for (drained = 0; drained < CONSOLE_DRAIN_MAX; drained++) {
        raw = uart_getc();

        if (raw < 0) {
            break;
        }

        if (raw & UART_DR_OE) {
            console_rx_fault(UART_DR_OE);
        }

        cause = console_rx_error((uint32)raw);

        if (cause != 0) {
            console_rx_fault(cause);
            continue;
        }

        console_rx_char(raw & UART_DR_DATA);
    }

    release_spinlock(&cons_lock);
}

int console_filter(void)
{
    /*
     * Hardirq half: the GIC already identified the UART, so there is
     * nothing to check here. Defer the FIFO drain to the UART ithread,
     * which runs console_intr() in thread context.
     */
    return FILTER_SCHEDULE_THREAD;
}

int64 console_read(char *dst, uint64 n)
{
    int c;
    uint64 target;

    target = n;

    acquire_spinlock(&cons_lock);

    while (n > 0) {
        /* Wait until a complete line is available */
        while (cons.r == cons.w) {
            if (killed(myproc())) {
                release_spinlock(&cons_lock);
                return -1;
            }
            sleep(&cons.r, &cons_lock);
        }

        c = cons.buf[cons.r++ % INPUT_BUF_SIZE];

        if (c == CTRL('D')) {
            if (n < target) {
                /* Save ^D for next time, so caller gets 0-byte result */
                cons.r--;
            }
            break;
        }

        *dst++ = c;
        n--;

        if (c == '\n') {
            break;
        }
    }

    release_spinlock(&cons_lock);

    return (int64)(target - n);
}
