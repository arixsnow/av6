/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Copyright (c) 2026, Arka Mondal. All rights reserved.
 * Use of this source code is governed by a BSD-style license that
 * can be found in the LICENSE file.
 */

/*
 * Tests for snprintf() and vsnprintf()
 *
 * Most results are the same as in standard C. AV6 has its own results for %p,
 * %n, %s with a NULL pointer, and unknown conversions such as %y.
 */

#include <sys/fmt.h>
#include <sys/string.h>
#include <sys/types.h>
#include <tests/ktest.h>

/* Without __printflike, for formats that compilers warn about. */
static int snprintf_unchecked(char *buf, uint64 size, const char *fmt, ...)
{
    va_list ap;
    int len;

    va_start(ap, fmt);
    len = vsnprintf(buf, size, fmt, ap);
    va_end(ap);

    return len;
}

#define FMT_BASE(t, want, print, ...)                         \
    do {                                                      \
        char _buf[96];                                        \
        int _n = print(_buf, sizeof(_buf), __VA_ARGS__);      \
        KTEST_EXPECT_EQ(t, _n, (int)strlen(want));            \
        KTEST_EXPECT_MEM_EQ(t, _buf, want, strlen(want) + 1); \
    } while (false)

#define FMT_EXPECT(t, want, ...) FMT_BASE(t, want, snprintf, __VA_ARGS__)
#define FMT_EXPECT_UNCHECKED(t, want, ...) \
    FMT_BASE(t, want, snprintf_unchecked, __VA_ARGS__)

static void fmt_signed_conversions(struct ktest *t)
{
    FMT_EXPECT(t, "0", "%d", 0);
    FMT_EXPECT(t, "42", "%d", 42);
    FMT_EXPECT(t, "-42", "%d", -42);
    FMT_EXPECT(t, "-42", "%i", -42);
    FMT_EXPECT(t, "2147483647", "%d", 2147483647);
    FMT_EXPECT(t, "-2147483648", "%d", -2147483647 - 1);
    FMT_EXPECT(t, "-9223372036854775808", "%ld", -9223372036854775807L - 1);
    FMT_EXPECT(t, "9223372036854775807", "%ld", 9223372036854775807L);
}
KTEST_CASE(fmt_signed_conversions);

static void fmt_unsigned_conversions(struct ktest *t)
{
    FMT_EXPECT(t, "4294967295", "%u", 4294967295U);
    FMT_EXPECT(t, "18446744073709551615", "%lu", 18446744073709551615UL);
    FMT_EXPECT(t, "10", "%o", 8U);
    FMT_EXPECT(t, "1777777777777777777777", "%lo", 18446744073709551615UL);
    FMT_EXPECT(t, "ff", "%x", 255U);
    FMT_EXPECT(t, "FF", "%X", 255U);
    FMT_EXPECT(t, "deadbeef", "%x", 0xdeadbeefU);
    FMT_EXPECT(t, "ffffffffffffffff", "%lx", 18446744073709551615UL);
}
KTEST_CASE(fmt_unsigned_conversions);

static void fmt_sign_and_space_flags(struct ktest *t)
{
    FMT_EXPECT(t, "+42", "%+d", 42);
    FMT_EXPECT(t, "-42", "%+d", -42);
    FMT_EXPECT(t, "+0", "%+d", 0);
    FMT_EXPECT(t, " 42", "% d", 42);
    FMT_EXPECT(t, "-42", "% d", -42);
    FMT_EXPECT_UNCHECKED(t, "+42", "%+ d", 42);

    /* An unsigned number never has a sign. */
    FMT_EXPECT_UNCHECKED(t, "42", "%+u", 42U);
    FMT_EXPECT_UNCHECKED(t, "2a", "% x", 42U);
}
KTEST_CASE(fmt_sign_and_space_flags);

static void fmt_width_and_alignment(struct ktest *t)
{
    FMT_EXPECT(t, "   42", "%5d", 42);
    FMT_EXPECT(t, "       42", "%9d", 42);
    FMT_EXPECT(t, "42   |", "%-5d|", 42);
    FMT_EXPECT(t, "00042", "%05d", 42);
    FMT_EXPECT(t, "-0042", "%05d", -42);
    FMT_EXPECT(t, "+0042", "%+05d", 42);
    FMT_EXPECT_UNCHECKED(t, "-42  |", "%-05d|", -42);
    FMT_EXPECT(t, "12345", "%3d", 12345);
    FMT_EXPECT(t, "  -42", "%5d", -42);
}
KTEST_CASE(fmt_width_and_alignment);

static void fmt_integer_precision(struct ktest *t)
{
    FMT_EXPECT(t, "007", "%.3d", 7);
    FMT_EXPECT(t, "-007", "%.3d", -7);
    FMT_EXPECT(t, "", "%.0d", 0);
    FMT_EXPECT(t, "   ", "%3.0d", 0);
    FMT_EXPECT(t, "  007", "%5.3d", 7);
    FMT_EXPECT_UNCHECKED(t, "  007", "%05.3d", 7);
    FMT_EXPECT_UNCHECKED(t, "   42", "%05.0d", 42);
    FMT_EXPECT_UNCHECKED(t, "     0ff", "%08.3x", 255U);
    FMT_EXPECT(t, "", "%.0x", 0U);
    FMT_EXPECT(t, "12345", "%.2d", 12345);
}
KTEST_CASE(fmt_integer_precision);

static void fmt_alternate_form(struct ktest *t)
{
    FMT_EXPECT(t, "0xff", "%#x", 255U);
    FMT_EXPECT(t, "0XFF", "%#X", 255U);
    FMT_EXPECT(t, "0", "%#x", 0U);
    FMT_EXPECT(t, "010", "%#o", 8U);
    FMT_EXPECT(t, "0", "%#o", 0U);
    FMT_EXPECT(t, "0", "%#.0o", 0U);
    FMT_EXPECT(t, "", "%#.0x", 0U);
    FMT_EXPECT(t, "0x0000ff", "%#08x", 255U);
    FMT_EXPECT(t, "  010", "%#5o", 8U);
    FMT_EXPECT(t, "00010", "%#.5o", 8U);
    FMT_EXPECT(t, "0x0000000040080000", "0x%016lx", 0x40080000UL);
    FMT_EXPECT(t, "0x0000000000000000", "0x%016lx", 0UL);
}
KTEST_CASE(fmt_alternate_form);

static void fmt_star_arguments(struct ktest *t)
{
    FMT_EXPECT(t, "   42", "%*d", 5, 42);
    FMT_EXPECT(t, "42   |", "%*d|", -5, 42);
    FMT_EXPECT(t, "007", "%.*d", 3, 7);
    FMT_EXPECT(t, "7", "%.*d", -1, 7);
    FMT_EXPECT(t, "  007", "%*.*d", 5, 3, 7);
    FMT_EXPECT(t, "ab", "%.*s", 2, "abcdef");
}
KTEST_CASE(fmt_star_arguments);

static void fmt_length_modifiers(struct ktest *t)
{
    FMT_EXPECT(t, "44", "%hhd", 300);
    FMT_EXPECT(t, "-56", "%hhd", 200);
    FMT_EXPECT(t, "255", "%hhu", 511);
    FMT_EXPECT(t, "4464", "%hd", 70000);
    FMT_EXPECT(t, "-1", "%hd", 65535);
    FMT_EXPECT(t, "4464", "%hu", 70000);
    FMT_EXPECT(t, "ffff", "%hx", 0x1ffffU);

    /* These numbers do not fit in 32 bits. */
    FMT_EXPECT(t, "-5000000000", "%lld", -5000000000LL);
    FMT_EXPECT(t, "-5000000000", "%jd", (int64)-5000000000L);
    FMT_EXPECT(t, "-5000000000", "%zd", (int64)-5000000000L);
    FMT_EXPECT(t, "-5000000000", "%td", (int64)-5000000000L);
    FMT_EXPECT(t, "18446744073709551615", "%llu", 18446744073709551615ULL);
    FMT_EXPECT(t, "5000000000", "%ju", (uint64)5000000000UL);
    FMT_EXPECT(t, "5000000000", "%zu", (uint64)5000000000UL);
    FMT_EXPECT(t, "5000000000", "%tu", (uint64)5000000000UL);

    /* The length of one conversion does not change the next one. */
    FMT_EXPECT(t, "1 -5000000000", "%hhd %jd", 1, (int64)-5000000000L);
    FMT_EXPECT(t, "1 -5000000000", "%hhd %zd", 1, (int64)-5000000000L);
    FMT_EXPECT(t, "1 -5000000000", "%hhd %td", 1, (int64)-5000000000L);
    FMT_EXPECT(t, "1 70000", "%hhd %d", 1, 70000);
}
KTEST_CASE(fmt_length_modifiers);

static void fmt_chars_and_strings(struct ktest *t)
{
    static const char unterminated[3] = {'x', 'y', 'z'};
    char buf[8];

    FMT_EXPECT(t, "A", "%c", 'A');
    FMT_EXPECT(t, "  A", "%3c", 'A');
    FMT_EXPECT(t, "A  |", "%-3c|", 'A');
    FMT_EXPECT(t, "abc", "%s", "abc");
    FMT_EXPECT(t, "  abc", "%5s", "abc");
    FMT_EXPECT(t, "abc  |", "%-5s|", "abc");
    FMT_EXPECT(t, "ab", "%.2s", "abc");
    FMT_EXPECT(t, "", "%.0s", "abc");
    FMT_EXPECT(t, "    a", "%5.1s", "abc");
    FMT_EXPECT(t, "xyz", "%.3s", unterminated);
    FMT_EXPECT(t, "100%", "%d%%", 100);
    FMT_EXPECT(t, "a 1 b", "%c %d %s", 'a', 1, "b");

    KTEST_EXPECT_EQ(t, snprintf(buf, sizeof(buf), "a%cb", 0), 3);
    KTEST_EXPECT_MEM_EQ(t, buf, "a\0b", 4);
}
KTEST_CASE(fmt_chars_and_strings);

static void fmt_truncation(struct ktest *t)
{
    char buf[8];

    memset(buf, 'Z', sizeof(buf));
    KTEST_EXPECT_EQ(t, snprintf(buf, 4, "%d", 12345), 5);
    KTEST_EXPECT_MEM_EQ(t, buf, "123\0ZZZZ", 8);

    /* The text without its 0 byte is as long as the buffer. */
    memset(buf, 'Z', sizeof(buf));
    KTEST_EXPECT_EQ(t, snprintf(buf, 3, "%s", "abc"), 3);
    KTEST_EXPECT_MEM_EQ(t, buf, "ab\0ZZZZZ", 8);

    memset(buf, 'Z', sizeof(buf));
    KTEST_EXPECT_EQ(t, snprintf(buf, 0, "%s", "abc"), 3);
    KTEST_EXPECT_MEM_EQ(t, buf, "ZZZZZZZZ", 8);

    memset(buf, 'Z', sizeof(buf));
    KTEST_EXPECT_EQ(t, snprintf(buf, 1, "%s", "abc"), 3);
    KTEST_EXPECT_MEM_EQ(t, buf, "\0ZZZZZZZ", 8);

    KTEST_EXPECT_EQ(t, snprintf(NULL, 0, "%08x", 1U), 8);
}
KTEST_CASE(fmt_truncation);

static void fmt_pointer(struct ktest *t)
{
    FMT_EXPECT(t, "0x0000000000001234", "%p", (void *)0x1234);
    FMT_EXPECT(t, "0x0000000000000000", "%p", (void *)0);
    FMT_EXPECT(t, "0xffff000040080000", "%p", (void *)0xffff000040080000UL);
    FMT_EXPECT(t, "  0x0000000000001234", "%20p", (void *)0x1234);
    FMT_EXPECT(t, "0x0000000000001234  |", "%-20p|", (void *)0x1234);
}
KTEST_CASE(fmt_pointer);

static void fmt_null_and_percent_n(struct ktest *t)
{
    const char *null = NULL;
    int count = -7;

    FMT_EXPECT(t, "(null)", "%s", null);
    FMT_EXPECT_UNCHECKED(t, "ab5", "a%nb%d", &count, 5);
    KTEST_EXPECT_EQ(t, count, -7);
}
KTEST_CASE(fmt_null_and_percent_n);

static void fmt_unknown_conversion(struct ktest *t)
{
    FMT_EXPECT_UNCHECKED(t, "x%yz %d", "x%yz %d", 1);
    FMT_EXPECT_UNCHECKED(t, "%ls %d", "%ls %d", "s", 1);
    FMT_EXPECT_UNCHECKED(t, "50%", "50%");
}
KTEST_CASE(fmt_unknown_conversion);
