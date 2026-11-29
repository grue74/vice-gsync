/*
 * hsusb_test.h - A minimal test harness for libhardsidusb.
 *
 * Written by
 *  Max A. Vilkki a.k.a. codise
 *
 * Ported from the HardSID USB driver of flipSID
 * (https://gitlab.com/dahliazone/c64/flipsid), by the same author.
 * The port was written with the help of Claude Opus 5.5 (Anthropic);
 * this note is about the code's origin, not a copyright claim.
 *
 * This file is part of libhardsidusb, distributed with VICE, the
 * Versatile Commodore Emulator. See README for copyright notice.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */

/** \file   hsusb_test.h
 * \brief   A minimal test harness: CHECK, CHECK_EQ, TEST and a main
 *
 * Each test file defines its tests with HSUSB_TEST(name) { ... }, lists
 * them with HSUSB_TEST_LIST(...) at the end, and gets a main() that runs
 * them all and returns non-zero when any check failed.
 */

#ifndef HSUSB_TEST_H
#define HSUSB_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hsusb_test_failures = 0;
static int hsusb_test_checks = 0;
static const char *hsusb_test_current = "";

#define CHECK(cond) \
    do { \
        hsusb_test_checks++; \
        if (!(cond)) { \
            hsusb_test_failures++; \
            fprintf(stderr, "%s:%d: %s: CHECK(%s) failed\n", \
                    __FILE__, __LINE__, hsusb_test_current, #cond); \
        } \
    } while (0)

#define CHECK_EQ(a, b) \
    do { \
        unsigned long long hsusb_a_ = (unsigned long long)(a); \
        unsigned long long hsusb_b_ = (unsigned long long)(b); \
        hsusb_test_checks++; \
        if (hsusb_a_ != hsusb_b_) { \
            hsusb_test_failures++; \
            fprintf(stderr, "%s:%d: %s: CHECK_EQ(%s, %s) failed: %llu != %llu\n", \
                    __FILE__, __LINE__, hsusb_test_current, #a, #b, hsusb_a_, hsusb_b_); \
        } \
    } while (0)

#define CHECK_MEM(a, b, n) \
    do { \
        hsusb_test_checks++; \
        if (memcmp((a), (b), (n)) != 0) { \
            hsusb_test_failures++; \
            fprintf(stderr, "%s:%d: %s: CHECK_MEM(%s, %s, %s) failed\n", \
                    __FILE__, __LINE__, hsusb_test_current, #a, #b, #n); \
        } \
    } while (0)

#define HSUSB_TEST(name) static void name(void)

typedef struct hsusb_test_entry_s {
    const char *name;
    void (*fn)(void);
} hsusb_test_entry_t;

#define HSUSB_TEST_ENTRY(name) { #name, name }

#define HSUSB_TEST_MAIN(...) \
    int main(void) \
    { \
        static const hsusb_test_entry_t tests[] = { __VA_ARGS__ }; \
        size_t i; \
        for (i = 0; i < sizeof tests / sizeof tests[0]; i++) { \
            hsusb_test_current = tests[i].name; \
            tests[i].fn(); \
        } \
        printf("%s: %d checks, %d failed\n", __FILE__, hsusb_test_checks, \
               hsusb_test_failures); \
        return hsusb_test_failures ? 1 : 0; \
    }

#endif
