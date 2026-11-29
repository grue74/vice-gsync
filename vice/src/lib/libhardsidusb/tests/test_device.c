/*
 * test_device.c - Tests of the HardSID USB device logic against a simulated unit.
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

/** \file   test_device.c
 * \brief   The device (hsusb_device.c) over the simulated 4U of
 *          mock_transport.c, on a fake clock
 *
 * Ported from flipSID's tests/hardsid_device_test.cpp: the open sequence
 * and its order, the claim's rules, the mode and abort blocks with their
 * polls, the fill rule (by the cursors, #423), the reckoning, the timeouts,
 * an unplug and the partial-send rule. Where flipSID scripted every status
 * by hand, the simulated unit answers as it executes, so the cases also
 * check when the writes play. No USB anywhere.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hsusb_device.h"
#include "hsusb_protocol.h"
#include "hsusb_sequences.h"
#include "hsusb_test.h"
#include "mock_transport.h"

/* ------------------------------------------------------------------------ */
/* Helpers */

typedef struct fixture_s {
    mock_unit_t *mu;
    hsusb_device_t *dev;
} fixture_t;

static fixture_t setup_model(uint16_t product_id)
{
    fixture_t f;
    hsusb_clock_t clock;

    f.mu = mock_unit_create();
    mock_unit_set_product(f.mu, product_id);
    clock = mock_unit_clock(f.mu);
    f.dev = hsusb_device_create(mock_unit_transport(f.mu), &clock);
    return f;
}

static fixture_t setup(void)
{
    return setup_model(HSUSB_PRODUCT_4U);
}

static void teardown(fixture_t *f)
{
    const mock_counters_t *c = mock_unit_counters(f->mu);

    /* Nothing the real unit might not survive, in any test. */
    CHECK_EQ(c->ring_overflows, 0);
    CHECK_EQ(c->protocol_errors, 0);
    CHECK_EQ(c->writes_under_floor, 0);
    hsusb_device_destroy(f->dev);
    mock_unit_destroy(f->mu);
}

static hsusb_open_params_t params_of(hsusb_shape_t shape, unsigned mask, int guard)
{
    hsusb_open_params_t p;

    memset(&p, 0, sizeof p);
    p.shape = shape;
    p.socket_mask = mask;
    p.reckon_guard = guard;
    return p;
}

/* A warm, idle unit that got nothing since its last abort or mode block,
 * opened with no socket: nothing is sent. */
static void open_warm_shape(fixture_t *f, hsusb_shape_t shape, int guard)
{
    hsusb_open_params_t p = params_of(shape, 0, guard);
    size_t packages;

    mock_unit_make_idle(f->mu, HSUSB_RING_BASE, 0);
    CHECK_EQ(hsusb_device_open(f->dev, &p), HSUSB_OK);
    CHECK_EQ(hsusb_device_state(f->dev), HSUSB_DEVICE_READY);
    mock_unit_packages(f->mu, &packages);
    CHECK_EQ(packages, 0);
}

static void open_warm(fixture_t *f)
{
    open_warm_shape(f, HSUSB_SHAPE_A, 1);
}

static hsusb_result_t submit1(fixture_t *f, hsusb_op_t op)
{
    size_t accepted = 0;
    hsusb_result_t result = hsusb_device_submit(f->dev, &op, 1, &accepted);

    CHECK_EQ(accepted, 1);
    return result;
}

static hsusb_result_t send_delay(fixture_t *f, uint32_t cycles)
{
    hsusb_result_t result = submit1(f, hsusb_delay_op(cycles));

    return result == HSUSB_OK ? hsusb_device_flush(f->dev) : result;
}

static hsusb_result_t read_status(fixture_t *f)
{
    hsusb_status_block_t status;

    return hsusb_device_read_status(f->dev, &status);
}

/* A package of one delay, as another program might have left it. */
static void delay_package(uint32_t cycles, uint8_t out[HSUSB_PACKAGE_SIZE])
{
    hsusb_encoder_t e;
    hsusb_op_t op = hsusb_delay_op(cycles);

    hsusb_encoder_init(&e, HSUSB_SHAPE_A, HSUSB_MODEL_4U);
    hsusb_encoder_add(&e, &op);
    hsusb_encoder_take(&e, out, NULL);
}

static void inject_delays(fixture_t *f, unsigned count, uint32_t cycles)
{
    uint8_t package[HSUSB_PACKAGE_SIZE];
    unsigned i;

    delay_package(cycles, package);
    for (i = 0; i < count; i++) {
        mock_unit_inject(f->mu, package);
    }
}

/* The packages a fresh encoder makes of these ops, flushed at the end. */
static size_t encode(const hsusb_op_t *ops, size_t count, hsusb_shape_t shape, hsusb_model_t model,
                     uint8_t (*out)[HSUSB_PACKAGE_SIZE], size_t max)
{
    hsusb_encoder_t e;
    size_t made = 0;
    size_t i = 0;

    hsusb_encoder_init(&e, shape, model);
    while (i < count) {
        if (hsusb_encoder_add(&e, &ops[i])) {
            i++;
        } else if (made < max) {
            hsusb_encoder_take(&e, out[made++], NULL);
        }
    }
    while (made < max && hsusb_encoder_take(&e, out[made], NULL)) {
        made++;
    }
    return made;
}

static size_t count_kind(fixture_t *f, mock_package_kind_t kind)
{
    size_t count;
    size_t found = 0;
    size_t i;
    const mock_package_t *p = mock_unit_packages(f->mu, &count);

    for (i = 0; i < count; i++) {
        if (p[i].kind == kind) {
            found++;
        }
    }
    return found;
}

/* Makes the unit's status read idle (play one slot behind circ, pkg_count
 * 0) whatever is in it. */
static void lie_idle(void *context, uint8_t bytes[HSUSB_STATUS_SIZE])
{
    uint16_t circ = (uint16_t)(bytes[HSUSB_STATUS_OFFSET_CIRC_CURSOR]
                               | (bytes[HSUSB_STATUS_OFFSET_CIRC_CURSOR + 1] << 8));
    uint16_t play = (uint16_t)(circ == HSUSB_RING_BASE ? 0x3E00 : circ - HSUSB_PACKAGE_SIZE);

    (void)context;
    bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR] = (uint8_t)(play & 0xFF);
    bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR + 1] = (uint8_t)(play >> 8);
    bytes[HSUSB_STATUS_OFFSET_PKG_COUNT] = 0;
    bytes[HSUSB_STATUS_OFFSET_PKG_COUNT + 1] = 0;
}

/* Puts the play cursor one slot back: a status read between a send and the
 * cursor's move. */
static void lag_play(void *context, uint8_t bytes[HSUSB_STATUS_SIZE])
{
    uint16_t play = (uint16_t)(bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR]
                               | (bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR + 1] << 8));

    (void)context;
    play = (uint16_t)(play == HSUSB_RING_BASE ? 0x3E00 : play - HSUSB_PACKAGE_SIZE);
    bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR] = (uint8_t)(play & 0xFF);
    bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR + 1] = (uint8_t)(play >> 8);
}

/* ------------------------------------------------------------------------ */
/* The simulated unit itself */

HSUSB_TEST(test_mock_status_layout)
{
    mock_unit_t *mu = mock_unit_create();
    uint8_t s[HSUSB_STATUS_SIZE];
    hsusb_status_block_t parsed;
    uint8_t package[HSUSB_PACKAGE_SIZE];
    size_t i;

    /* Cold: both cursors 0x2000, nothing, mode 0, the ring's head 0xFF. */
    mock_unit_status_bytes(mu, s);
    CHECK(hsusb_parse_status(s, sizeof s, &parsed));
    CHECK_EQ(parsed.pkg_count, 0);
    CHECK_EQ(parsed.play_cursor, 0x2000);
    CHECK_EQ(parsed.circ_cursor, 0x2000);
    CHECK_EQ(parsed.sys_mode, 0);
    CHECK_EQ(hsusb_status_word(&parsed, 0x12), 0x2000);
    CHECK_EQ(hsusb_status_word(&parsed, 0x16), 0x07D0);
    CHECK_EQ(s[0x18], 0);
    CHECK_EQ(s[0x1A], 0x00);
    CHECK_EQ(s[0x1B], 0x20);
    for (i = 0x20; i < 0x40; i++) {
        CHECK_EQ(s[i], 0xFF);
    }
    CHECK_EQ(hsusb_packages_in_unit(parsed.play_cursor, parsed.circ_cursor), 0);
    CHECK_EQ(mock_unit_configuration(mu), 0);

    /* Warm and idle: one in the unit. */
    mock_unit_make_idle(mu, 0x3800, 12);
    mock_unit_status_bytes(mu, s);
    CHECK(hsusb_parse_status(s, sizeof s, &parsed));
    CHECK_EQ(parsed.play_cursor, 0x3600);
    CHECK_EQ(parsed.circ_cursor, 0x3800);
    CHECK_EQ(parsed.pkg_count, 12);
    CHECK_EQ(parsed.sys_mode, HSUSB_SYS_MODE_READY);
    CHECK_EQ(hsusb_packages_in_unit(parsed.play_cursor, parsed.circ_cursor), 1);

    /* A package lands and starts at once; it ends 1,000 us later. */
    delay_package(1000, package);
    mock_unit_inject(mu, package);
    CHECK_EQ(mock_unit_play_cursor(mu), 0x3800);
    CHECK_EQ(mock_unit_circ_cursor(mu), 0x3A00);
    CHECK_EQ(mock_unit_pkg_count(mu), 13);
    CHECK_EQ(mock_unit_live(mu), 1);
    mock_unit_advance_us(mu, 999);
    CHECK_EQ(mock_unit_live(mu), 1);
    CHECK_EQ(mock_unit_executed_cycles(mu), 999);
    mock_unit_advance_us(mu, 1);
    CHECK_EQ(mock_unit_live(mu), 0);
    CHECK_EQ(mock_unit_executed_cycles(mu), 1000);
    CHECK_EQ(mock_unit_play_cursor(mu), 0x3800);   /* at rest on its slot */
    CHECK_EQ(mock_unit_counters(mu)->idle_periods, 1);

    /* Across the wrap: 0x3E00 to 0x2000. */
    mock_unit_make_idle(mu, 0x3E00, 0);
    mock_unit_inject(mu, package);
    CHECK_EQ(mock_unit_circ_cursor(mu), 0x2000);
    mock_unit_destroy(mu);
}

/* ------------------------------------------------------------------------ */
/* The open sequence */

HSUSB_TEST(test_open_cold)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x3, 1);
    hsusb_socket_state_t sockets[2];
    hsusb_sequence_t reset;
    uint8_t expected[4][HSUSB_PACKAGE_SIZE];
    size_t expected_count;
    const mock_package_t *packages;
    size_t count;
    size_t i;
    size_t writes = 0;

    memset(sockets, 0, sizeof sockets);
    sockets[1].socket = 1;
    hsusb_reset_sequence(sockets, 2, 1, &reset);
    expected_count = encode(reset.ops, reset.size, HSUSB_SHAPE_A, HSUSB_MODEL_4U, expected, 4);
    CHECK(expected_count >= 1);
    for (i = 0; i < reset.size; i++) {
        if (reset.ops[i].flags & HSUSB_OP_WRITE) {
            writes++;
        }
    }

    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_READY);
    CHECK_EQ(mock_unit_configuration(f.mu), 1);
    CHECK_EQ(mock_unit_counters(f.mu)->set_configurations, 1);

    /* The mode block first; pkg_count was 0 and the ring empty: no abort.
     * Then the reset, each package after a status read. */
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1 + expected_count);
    CHECK_EQ(packages[0].kind, MOCK_PACKAGE_MODE);
    for (i = 0; i < expected_count && i + 1 < count; i++) {
        CHECK_EQ(packages[1 + i].kind, MOCK_PACKAGE_DATA);
        CHECK_MEM(packages[1 + i].bytes, expected[i], HSUSB_PACKAGE_SIZE);
    }
    CHECK_EQ(mock_unit_counters(f.mu)->packages_before_mode, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->mode_blocks, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->aborts, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, expected_count);
    CHECK_EQ(hsusb_device_stats(f.dev)->cycles_sent, hsusb_sequence_cycles(&reset));
    CHECK_EQ(hsusb_device_stats(f.dev)->writes_sent, writes);
    CHECK_EQ(hsusb_device_last_abort_us(f.dev), -1);
    CHECK(!hsusb_device_has_unsent(f.dev));
    /* The mode delay is 3 ms: polled at 0, 2 and 4 ms. */
    CHECK_EQ(mock_unit_sleeps(f.mu), 2);

    /* It plays: every write executes, $18 last on each socket and 0. */
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 500), HSUSB_OK);
    CHECK_EQ(mock_unit_count_writes(f.mu, -1, -1), writes);
    CHECK_EQ(mock_unit_count_writes(f.mu, 0, 0x18), 1);
    CHECK_EQ(mock_unit_count_writes(f.mu, 1, 0x18), 1);
    CHECK_EQ(mock_unit_count_writes(f.mu, 2, -1), 0);
    CHECK_EQ(hsusb_device_position(f.dev), hsusb_device_cycles_sent(f.dev));
    CHECK_EQ(mock_unit_executed_cycles(f.mu), hsusb_device_cycles_sent(f.dev));
    teardown(&f);
}

HSUSB_TEST(test_open_warm_idle)
{
    fixture_t f = setup();

    open_warm(&f);
    CHECK_EQ(mock_unit_counters(f.mu)->set_configurations, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->mode_blocks, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->aborts, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->status_reads, 1);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK(hsusb_device_queue_empty(f.dev));
    CHECK_EQ(hsusb_device_position(f.dev), 0);
    CHECK_EQ(mock_unit_sleeps(f.mu), 0);
    teardown(&f);
}

HSUSB_TEST(test_open_warm_idle_with_pkg_count)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0, 1);
    size_t count;
    const mock_package_t *packages;

    /* Run 8: run 7 left it idle on its last slot with 12 received. The block
     * took 0x3800. */
    mock_unit_make_idle(f.mu, 0x3800, 12);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_EQ(packages[0].kind, MOCK_PACKAGE_ABORT);
    CHECK_EQ(hsusb_device_stats(f.dev)->aborts, 1);
    /* 0xFFFF at 0, 2, 4 and 6 ms; 0 at 8 ms. */
    CHECK_EQ(hsusb_device_last_abort_us(f.dev), 8000);
    CHECK_EQ(hsusb_device_last_status(f.dev)->play_cursor, 0x3800);
    CHECK_EQ(hsusb_device_last_status(f.dev)->circ_cursor, 0x3A00);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK(hsusb_device_queue_empty(f.dev));
    CHECK_EQ(hsusb_device_position(f.dev), 0);

    /* And the unit is as good as any idle one: the next package goes out. */
    CHECK_EQ(send_delay(&f, 5000), HSUSB_OK);
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, 1);
    teardown(&f);
}

HSUSB_TEST(test_open_aborts_what_another_program_left)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);

    mock_unit_make_idle(f.mu, 0x2C00, 0);
    inject_delays(&f, 3, 200000);
    mock_unit_clear_packages(f.mu);
    mock_unit_advance_us(f.mu, 1000);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    CHECK_EQ(count_kind(&f, MOCK_PACKAGE_ABORT), 1);
    CHECK_EQ(mock_unit_counters(f.mu)->dropped_by_abort, 3);
    /* Only the reset is left to run: about 41 ms. */
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_OK);
    CHECK_EQ(mock_unit_executed_cycles(f.mu), 1000 + hsusb_device_cycles_sent(f.dev));
    teardown(&f);
}

HSUSB_TEST(test_open_abort_goes_before_the_mode_block)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0, 1);
    const mock_package_t *packages;
    size_t count;

    /* Mode 0, and two packages received: the vendor's order is the abort
     * first, then the mode block. */
    mock_unit_set_configuration(f.mu, 1);
    inject_delays(&f, 2, 50000);
    mock_unit_clear_packages(f.mu);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 2);
    if (count == 2) {
        CHECK_EQ(packages[0].kind, MOCK_PACKAGE_ABORT);
        CHECK_EQ(packages[1].kind, MOCK_PACKAGE_MODE);
    }
    CHECK_EQ(hsusb_device_stats(f.dev)->aborts, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->mode_blocks, 1);
    CHECK_EQ(mock_unit_sys_mode(f.mu), HSUSB_SYS_MODE_READY);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    teardown(&f);
}

HSUSB_TEST(test_open_mode_timeout)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);
    int64_t start = mock_unit_now_us(f.mu);
    int64_t took;

    mock_unit_hold_mode(f.mu, 1);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_MODE_TIMEOUT);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_FAILED);
    CHECK(!mock_unit_is_open(f.mu));
    took = mock_unit_now_us(f.mu) - start;
    CHECK(took >= 500000);
    CHECK(took < 500000 + HSUSB_POLL_INTERVAL_US);
    teardown(&f);
}

HSUSB_TEST(test_abort_timeout)
{
    fixture_t f = setup();
    int64_t start;
    int64_t took;

    open_warm(&f);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    mock_unit_hold_abort(f.mu, 1);
    start = mock_unit_now_us(f.mu);
    CHECK_EQ(hsusb_device_abort(f.dev), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_ABORT_TIMEOUT);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_FAILED);
    took = mock_unit_now_us(f.mu) - start;
    CHECK(took >= 500000);
    CHECK(took < 500000 + HSUSB_POLL_INTERVAL_US);
    teardown(&f);
}

HSUSB_TEST(test_claim_alone_sends_nothing)
{
    fixture_t f = setup();

    CHECK_EQ(hsusb_device_claim(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_CLAIMED);
    CHECK(mock_unit_is_claimed(f.mu));
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 0);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_in, 0);
    /* Claimed isn't ready: no package. */
    {
        hsusb_op_t op = hsusb_delay_op(100);
        size_t accepted = 1;
        CHECK_EQ(hsusb_device_submit(f.dev, &op, 1, &accepted), HSUSB_NOT_OPEN);
        CHECK_EQ(accepted, 0);
    }
    hsusb_device_close(f.dev);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_CLOSED);
    CHECK(!mock_unit_is_open(f.mu));
    teardown(&f);
}

HSUSB_TEST(test_open_refused_with_an_owner_is_in_use)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);
    char text[256];

    mock_unit_refuse_open(f.mu, HSUSB_USB_ACCESS, "pid 71004, flipSID");
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_IN_USE);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_IN_USE);
    CHECK(strcmp(hsusb_device_owner(f.dev), "flipSID (pid 71004)") == 0);
    CHECK_EQ(hsusb_device_last_usb_result(f.dev), HSUSB_USB_ACCESS);
    hsusb_device_state_text(f.dev, text, sizeof text);
    CHECK(strstr(text, "flipSID (pid 71004)") != NULL);
    CHECK_EQ(mock_unit_counters(f.mu)->claims, 0);

    /* No owner named: a missing permission (Linux: no udev rule). */
    mock_unit_refuse_open(f.mu, HSUSB_USB_ACCESS, "");
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_OPEN_REFUSED);
    CHECK(strcmp(hsusb_device_owner(f.dev), "") == 0);

    /* Let go: it opens. */
    mock_unit_refuse_open(f.mu, HSUSB_USB_OK, NULL);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_NONE);
    teardown(&f);
}

HSUSB_TEST(test_refused_claim_is_in_use_and_not_retried)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);

    mock_unit_script_claim(f.mu, HSUSB_USB_BUSY);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_IN_USE);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_IN_USE);
    CHECK_EQ(mock_unit_counters(f.mu)->claims, 1);
    CHECK(!mock_unit_is_open(f.mu));
    CHECK_EQ(mock_unit_sleeps(f.mu), 0);

    /* A refused set_configuration is someone else's claim too. */
    mock_unit_power_cycle(f.mu);
    mock_unit_script_set_configuration(f.mu, HSUSB_USB_ACCESS);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_IN_USE);
    teardown(&f);
}

HSUSB_TEST(test_claim_tried_three_times)
{
    fixture_t f = setup();

    mock_unit_set_configuration(f.mu, 1);
    mock_unit_script_claim(f.mu, HSUSB_USB_ERROR);
    mock_unit_script_claim(f.mu, HSUSB_USB_ERROR);
    CHECK_EQ(hsusb_device_claim(f.dev), HSUSB_OK);
    CHECK_EQ(mock_unit_counters(f.mu)->claims, 3);
    CHECK_EQ(mock_unit_slept_us(f.mu), 2 * HSUSB_CLAIM_RETRY_US);

    mock_unit_script_claim(f.mu, HSUSB_USB_ERROR);
    mock_unit_script_claim(f.mu, HSUSB_USB_ERROR);
    mock_unit_script_claim(f.mu, HSUSB_USB_ERROR);
    CHECK_EQ(hsusb_device_claim(f.dev), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_CLAIM);
    CHECK_EQ(mock_unit_counters(f.mu)->claims, 6);
    CHECK(!mock_unit_is_open(f.mu));
    teardown(&f);
}

HSUSB_TEST(test_unit_not_there)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);

    mock_unit_unplug(f.mu);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_GONE);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_NOT_CONNECTED);
    CHECK_EQ(hsusb_device_last_usb_result(f.dev), HSUSB_USB_NOT_FOUND);
    mock_unit_replug(f.mu);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    teardown(&f);
}

HSUSB_TEST(test_open_fails_whole_on_a_timeout_or_short_status)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);

    mock_unit_make_idle(f.mu, HSUSB_RING_BASE, 0);
    mock_unit_fail_next(f.mu, MOCK_IN, HSUSB_USB_TIMEOUT, 1);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_TRANSFER);
    CHECK_EQ(hsusb_device_last_usb_result(f.dev), HSUSB_USB_TIMEOUT);
    CHECK(!mock_unit_is_open(f.mu));

    mock_unit_script_in(f.mu, HSUSB_USB_OK, 10);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_SHORT_STATUS);
    teardown(&f);
}

HSUSB_TEST(test_open_reset_tried_again_after_a_timeout_or_busy)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0xF, 1);

    /* Four sockets: the reset is two packages; the first send times out. */
    mock_unit_make_idle(f.mu, HSUSB_RING_BASE, 0);
    mock_unit_fail_next(f.mu, MOCK_OUT, HSUSB_USB_TIMEOUT, 1);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    CHECK_EQ(hsusb_device_stats(f.dev)->timeouts, 1);
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, hsusb_device_stats(f.dev)->packages_sent);
    CHECK(hsusb_device_stats(f.dev)->packages_sent >= 2);
    CHECK(mock_unit_sleeps(f.mu) >= 1);
    CHECK(!hsusb_device_has_unsent(f.dev));
    teardown(&f);
}

/* A status that always reads eight in the unit. */
static void lie_full(void *context, uint8_t bytes[HSUSB_STATUS_SIZE])
{
    uint16_t circ = (uint16_t)(bytes[HSUSB_STATUS_OFFSET_CIRC_CURSOR]
                               | (bytes[HSUSB_STATUS_OFFSET_CIRC_CURSOR + 1] << 8));
    uint16_t play = (uint16_t)(HSUSB_RING_BASE
                               + ((unsigned)(circ - HSUSB_RING_BASE) + 8 * HSUSB_PACKAGE_SIZE)
                               % HSUSB_RING_SIZE);

    (void)context;
    bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR] = (uint8_t)(play & 0xFF);
    bytes[HSUSB_STATUS_OFFSET_PLAY_CURSOR + 1] = (uint8_t)(play >> 8);
    bytes[HSUSB_STATUS_OFFSET_PKG_COUNT] = 0;
    bytes[HSUSB_STATUS_OFFSET_PKG_COUNT + 1] = 0;
}

HSUSB_TEST(test_open_queue_stuck)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);
    int64_t start;

    mock_unit_make_idle(f.mu, HSUSB_RING_BASE, 0);
    /* 8 in the unit with pkg_count 0 isn't an empty queue: abort, then the
     * reset meets the same 8 for good. */
    mock_unit_set_status_hook(f.mu, lie_full, NULL);
    start = mock_unit_now_us(f.mu);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_FAILED);
    CHECK(hsusb_device_failure(f.dev) == HSUSB_FAILURE_ABORT_TIMEOUT
          || hsusb_device_failure(f.dev) == HSUSB_FAILURE_QUEUE_STUCK);
    CHECK(mock_unit_now_us(f.mu) - start >= 500000);
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* UPlay and Uno */

HSUSB_TEST(test_uno_power_on_and_off)
{
    static const uint8_t power_on[] = {
        0x04, 0xEE, 0x13, 0xEF, 0x88, 0xEE, 0x04, 0xF0,
        0xEA, 0xEF, 0x60, 0xEE, 0x02, 0xF0, 0x0A, 0xEE
    };
    static const uint8_t power_off[] = {
        0x13, 0xEF, 0x88, 0xEE, 0x06, 0xF0, 0xEA, 0xEF, 0x60, 0xEE, 0x07, 0xF0, 0xFF, 0xFF
    };
    fixture_t f = setup_model(HSUSB_PRODUCT_UNO);
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x1, 1);
    const mock_package_t *packages;
    const mock_event_t *events;
    size_t count;
    size_t i;
    int64_t landed;

    CHECK_EQ(hsusb_device_model(f.dev), HSUSB_MODEL_UNO);
    mock_unit_make_idle(f.mu, HSUSB_RING_BASE, 0);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_MEM(packages[0].bytes, power_on, sizeof power_on);
    landed = packages[0].time_us;

    /* Then the reset's writes, each as $80 | register. */
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 500), HSUSB_OK);
    events = mock_unit_events(f.mu, &count);
    CHECK(count > 2);
    if (count > 2) {
        /* 5 V on with the reset held at 4 + 5,000 cycles; let go 60,000
         * later. */
        CHECK_EQ(events[0].kind, MOCK_EVENT_CONTROL);
        CHECK_EQ(events[0].reg, HSUSB_CMD_POWER);
        CHECK_EQ(events[0].value, 0x04);
        CHECK_EQ(events[0].time_us, landed + 5004);
        CHECK_EQ(events[1].kind, MOCK_EVENT_CONTROL);
        CHECK_EQ(events[1].value, 0x02);
        CHECK_EQ(events[1].time_us, landed + 65004);
        for (i = 2; i < count; i++) {
            CHECK_EQ(events[i].kind, MOCK_EVENT_WRITE);
            CHECK_EQ(events[i].socket, 0);
        }
        CHECK(events[2].time_us >= landed + 65014);
    }

    /* Off at the close: muted, then 5 V off, behind what is queued. */
    mock_unit_clear_packages(f.mu);
    hsusb_device_power_off(f.dev);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    if (count == 1) {
        CHECK_MEM(packages[0].bytes, power_off, sizeof power_off);
    }
    count = (size_t)mock_unit_counters(f.mu)->transfers_out;
    hsusb_device_close(f.dev);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, count);   /* the close sends nothing */
    mock_unit_advance_us(f.mu, 100000);
    events = mock_unit_events(f.mu, &count);
    CHECK(count >= 2);
    if (count >= 2) {
        CHECK_EQ(events[count - 1].kind, MOCK_EVENT_CONTROL);
        CHECK_EQ(events[count - 1].value, 0x07);
    }
    teardown(&f);
}

HSUSB_TEST(test_4u_gets_no_power_words)
{
    fixture_t f = setup();
    uint64_t outs;

    open_warm(&f);
    outs = mock_unit_counters(f.mu)->transfers_out;
    hsusb_device_power_off(f.dev);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, outs);
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* The abort */

HSUSB_TEST(test_abort_only_when_something_is_there)
{
    fixture_t f = setup();

    open_warm(&f);
    /* Nothing received since the last abort: no block, and the unsent is
     * dropped. */
    CHECK_EQ(submit1(&f, hsusb_write_op(8, 2, 0x18, 0x0F)), HSUSB_OK);
    CHECK(hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_abort(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_last_abort_us(f.dev), -1);
    CHECK_EQ(count_kind(&f, MOCK_PACKAGE_ABORT), 0);
    CHECK(!hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 0);

    /* Queued: the block, then a poll to 0. */
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    CHECK_EQ(hsusb_device_abort(f.dev), HSUSB_OK);
    CHECK_EQ(count_kind(&f, MOCK_PACKAGE_ABORT), 1);
    CHECK_EQ(hsusb_device_last_abort_us(f.dev), 8000);
    CHECK_EQ(mock_unit_counters(f.mu)->dropped_by_abort, 2);
    CHECK_EQ(hsusb_device_position(f.dev), 200000);
    CHECK_EQ(hsusb_device_position(f.dev), hsusb_device_cycles_sent(f.dev));
    CHECK(hsusb_device_queue_empty(f.dev));
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 0);
    teardown(&f);
}

HSUSB_TEST(test_pkg_count_wrap_423)
{
    fixture_t f = setup();

    open_warm(&f);
    /* 65,535 packages since the last abort: 16 min 22 s of play. Refusing at
     * 0xFFFF stopped the unit for good, since nothing more went out to move
     * the count on. */
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    mock_unit_set_pkg_count(f.mu, 0xFFFE);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    CHECK_EQ(mock_unit_pkg_count(f.mu), 0xFFFF);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    CHECK_EQ(hsusb_device_last_status(f.dev)->pkg_count, 0xFFFF);
    CHECK_EQ(hsusb_device_stats(f.dev)->busy, 0);

    /* One more and it reads 0 with packages queued: an abort still sends
     * its block. */
    CHECK_EQ(mock_unit_pkg_count(f.mu), 0);
    CHECK_EQ(mock_unit_live(f.mu), 4);
    CHECK_EQ(hsusb_device_abort(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_stats(f.dev)->aborts, 1);
    CHECK_EQ(mock_unit_counters(f.mu)->dropped_by_abort, 4);
    teardown(&f);
}

HSUSB_TEST(test_plays_past_16_bits_423)
{
    fixture_t f = setup();
    unsigned sent = 0;
    const unsigned total = 65540;
    unsigned fewest = 99;

    open_warm(&f);
    while (sent < total) {
        hsusb_result_t result;
        int64_t busy_since = mock_unit_now_us(f.mu);
        CHECK_EQ(submit1(&f, hsusb_delay_op(1000)), HSUSB_OK);
        for (;;) {
            result = hsusb_device_flush(f.dev);
            if (result != HSUSB_BUSY) {
                break;
            }
            if (mock_unit_now_us(f.mu) - busy_since > 1000000) {
                /* Busy for a second with packages of 1 ms: stopped for good. */
                break;
            }
            mock_unit_advance_us(f.mu, HSUSB_POLL_INTERVAL_US);
            if (sent > 16 && mock_unit_live(f.mu) < fewest) {
                fewest = mock_unit_live(f.mu);
            }
        }
        if (result != HSUSB_OK) {
            CHECK_EQ(result, HSUSB_OK);
            break;
        }
        sent++;
    }
    CHECK_EQ(sent, total);
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, total);
    CHECK_EQ(mock_unit_pkg_count(f.mu), total & 0xFFFF);
    /* Never late: the unit didn't run empty while the stream went on. */
    CHECK(fewest >= 5);
    CHECK_EQ(mock_unit_counters(f.mu)->idle_periods, 0);
    CHECK(mock_unit_counters(f.mu)->most_in_unit <= HSUSB_MAX_PENDING_PACKAGES);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_OK);
    CHECK_EQ(hsusb_device_position(f.dev), (uint64_t)total * 1000);
    CHECK_EQ(mock_unit_executed_cycles(f.mu), (uint64_t)total * 1000);
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* The fill rule */

static void fill_rule_at(uint16_t circ)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0, 1);
    hsusb_op_t ops[2];
    uint8_t expected[1][HSUSB_PACKAGE_SIZE];
    size_t accepted = 0;
    const mock_package_t *packages;
    size_t count;

    mock_unit_make_idle(f.mu, circ, 0);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    ops[0] = hsusb_delay_op(5000);
    ops[1] = hsusb_write_op(8, 3, 0x04, 0x21);
    CHECK_EQ(encode(ops, 2, HSUSB_SHAPE_A, HSUSB_MODEL_4U, expected, 1), 1);

    /* Into the open package: no status read, no send. */
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 2, &accepted), HSUSB_OK);
    CHECK_EQ(accepted, 2);
    CHECK_EQ(hsusb_device_stats(f.dev)->status_reads, 1);

    /* Someone's eight packages of 100 ms: eight in the unit. */
    inject_delays(&f, 8, 100000);
    mock_unit_clear_packages(f.mu);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_BUSY);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 8);
    CHECK(hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_stats(f.dev)->busy, 1);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_READY);

    /* pkg_count stays at what was received: it plays no part. */
    mock_unit_advance_us(f.mu, 100000);
    CHECK_EQ(mock_unit_pkg_count(f.mu), 8);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 7);
    CHECK(!hsusb_device_has_unsent(f.dev));
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_MEM(packages[0].bytes, expected[0], HSUSB_PACKAGE_SIZE);
    CHECK_EQ(packages[0].in_unit, 8);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->cycles_sent, 5008);
    CHECK_EQ(hsusb_device_stats(f.dev)->writes_sent, 1);

    /* Nothing to send: no status read either. */
    count = (size_t)hsusb_device_stats(f.dev)->status_reads;
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_stats(f.dev)->status_reads, count);
    teardown(&f);
}

HSUSB_TEST(test_fill_rule_7_in_the_unit_and_not_8)
{
    fill_rule_at(HSUSB_RING_BASE);
    /* Across the ring's wrap from 0x3E00 to 0x2000. */
    fill_rule_at(0x3400);
}

HSUSB_TEST(test_submit_sends_as_packages_fill_and_stops_at_busy)
{
    fixture_t f = setup();
    hsusb_op_t ops[300];
    size_t first = 0;
    size_t second = 0;
    const mock_event_t *events;
    size_t count;
    size_t i;
    int in_order = 1;

    open_warm(&f);
    /* 127 writes with a delay each fill shape A's 254 words. */
    for (i = 0; i < 300; i++) {
        ops[i] = hsusb_write_op(8, 2, 0x02, (unsigned)(i & 0xFF));
    }
    inject_delays(&f, 7, 100000);
    /* The first package goes (eight in the unit then); the second is due
     * and refused. */
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 300, &first), HSUSB_BUSY);
    /* Two packages of 127, and the op that found the second one full: the
     * encoder holds it over for the third and never hands it back. */
    CHECK_EQ(first, 255);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 1);

    mock_unit_advance_us(f.mu, 100000);
    CHECK_EQ(hsusb_device_submit(f.dev, ops + first, 300 - first, &second), HSUSB_OK);
    CHECK_EQ(second, 45);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_BUSY);
    mock_unit_advance_us(f.mu, 100000);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_stats(f.dev)->writes_sent, 300);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 3);

    CHECK_EQ(hsusb_device_wait_empty(f.dev, 1000), HSUSB_OK);
    events = mock_unit_events(f.mu, &count);
    CHECK_EQ(count, 300);
    for (i = 0; i < count && i < 300; i++) {
        if (events[i].socket != 2 || events[i].reg != 2 || events[i].value != (i & 0xFF)) {
            in_order = 0;
        }
    }
    CHECK(in_order);
    teardown(&f);
}

HSUSB_TEST(test_reckoning_stops_a_ninth_package_whatever_the_status_says)
{
    fixture_t f = setup();
    int i;

    open_warm(&f);
    mock_unit_set_status_hook(f.mu, lie_idle, NULL);
    for (i = 0; i < 8; i++) {
        CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    }
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 8);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_BUSY);
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, 8);

    /* The first of them ends 100 ms after it was sent. */
    mock_unit_advance_us(f.mu, 100000);
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 7);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, 9);
    teardown(&f);

    /* Off: nine go. */
    f = setup();
    open_warm_shape(&f, HSUSB_SHAPE_A, 0);
    mock_unit_set_status_hook(f.mu, lie_idle, NULL);
    for (i = 0; i < 9; i++) {
        CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    }
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, 9);
    teardown(&f);
}

HSUSB_TEST(test_status_that_reads_low_cant_talk_the_guard_away)
{
    fixture_t f = setup();
    int i;

    open_warm(&f);
    mock_unit_set_status_hook(f.mu, lie_idle, NULL);
    /* Eight packages of a second each, to a unit whose status goes on
     * reading idle. */
    for (i = 0; i < 8; i++) {
        CHECK_EQ(send_delay(&f, 1000000), HSUSB_OK);
    }
    CHECK_EQ(submit1(&f, hsusb_delay_op(1000000)), HSUSB_OK);
    /* 100 polls over 200 ms, each allowed to move the end times by 15 us:
     * the first of the eight still has 0.8 s to run by the reckoning. */
    for (i = 0; i < 100; i++) {
        mock_unit_advance_us(f.mu, HSUSB_POLL_INTERVAL_US);
        CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_BUSY);
    }
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 8);
    CHECK_EQ(mock_unit_counters(f.mu)->packages_received, 8);
    teardown(&f);
}

HSUSB_TEST(test_shapes)
{
    fixture_t f;
    hsusb_op_t ops[4 * 128 + 10];
    size_t first = 0;
    size_t second = 0;
    const mock_package_t *packages;
    size_t count;
    size_t i;

    /* Shape B: 256 words and no end marker; the last word is a delay. */
    f = setup();
    open_warm_shape(&f, HSUSB_SHAPE_B, 1);
    ops[0] = hsusb_write_op(8, 3, 0x18, 0x0F);
    ops[1] = hsusb_delay_op(15000);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 2, &first), HSUSB_OK);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_EQ(packages[0].bytes[511], HSUSB_CMD_DELAY_LOW);
    CHECK_EQ(packages[0].cycles, 15008);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_OK);
    CHECK_EQ(mock_unit_executed_cycles(f.mu), 15008);
    CHECK_EQ(mock_unit_count_writes(f.mu, 3, 0x18), 1);
    teardown(&f);

    /* The vendor's: four at once. */
    f = setup();
    open_warm_shape(&f, HSUSB_SHAPE_STREAM, 1);
    for (i = 0; i < sizeof ops / sizeof ops[0]; i++) {
        ops[i] = hsusb_write_op(100, 2, 0x02, (unsigned)(i & 0xFF));
    }
    /* Four packages are four slots: room for them only with 4 in the unit
     * or fewer. */
    inject_delays(&f, 5, 100000);
    mock_unit_clear_packages(f.mu);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, sizeof ops / sizeof ops[0], &first), HSUSB_BUSY);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 0);
    mock_unit_advance_us(f.mu, 100000);
    CHECK_EQ(hsusb_device_submit(f.dev, ops + first, sizeof ops / sizeof ops[0] - first, &second),
             HSUSB_OK);
    CHECK_EQ(first + second, sizeof ops / sizeof ops[0]);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 1);
    CHECK_EQ(count_kind(&f, MOCK_PACKAGE_DATA), 4);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 4);
    /* The flush: the part-filled package alone, with its end marker. */
    mock_unit_advance_us(f.mu, 1000000);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 5);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 2);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 1000), HSUSB_OK);
    CHECK_EQ(mock_unit_count_writes(f.mu, 2, 2), sizeof ops / sizeof ops[0]);
    teardown(&f);
}

HSUSB_TEST(test_unsent_cycles)
{
    fixture_t f = setup();

    open_warm(&f);
    CHECK_EQ(hsusb_device_unsent_cycles(f.dev), 0);
    CHECK_EQ(submit1(&f, hsusb_delay_op(1000)), HSUSB_OK);
    CHECK_EQ(submit1(&f, hsusb_write_op(500, 0, 0x18, 0x0F)), HSUSB_OK);
    CHECK_EQ(hsusb_device_unsent_cycles(f.dev), 1500);
    CHECK(hsusb_device_has_unsent(f.dev));
    inject_delays(&f, 8, 100000);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_BUSY);
    /* Closed into the transfer buffer, still unsent. */
    CHECK_EQ(hsusb_device_unsent_cycles(f.dev), 1500);
    mock_unit_advance_us(f.mu, 100000);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_unsent_cycles(f.dev), 0);
    CHECK_EQ(hsusb_device_cycles_sent(f.dev), 1500);

    CHECK_EQ(submit1(&f, hsusb_delay_op(700)), HSUSB_OK);
    hsusb_device_discard_unsent(f.dev);
    CHECK(!hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_unsent_cycles(f.dev), 0);
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* Timeouts, unplugs, partial sends */

HSUSB_TEST(test_three_timeouts_in_a_row)
{
    fixture_t f;
    const mock_package_t *packages;
    size_t count;

    /* The third closes it. */
    f = setup();
    open_warm(&f);
    mock_unit_fail_next(f.mu, MOCK_IN, HSUSB_USB_TIMEOUT, 3);
    CHECK_EQ(read_status(&f), HSUSB_TIMEOUT);
    CHECK_EQ(read_status(&f), HSUSB_TIMEOUT);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_READY);
    CHECK_EQ(read_status(&f), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_NOT_RESPONDING);
    CHECK_EQ(hsusb_device_stats(f.dev)->timeouts, 3);
    CHECK(!mock_unit_is_open(f.mu));
    teardown(&f);

    /* An answer in between starts the count again. */
    f = setup();
    open_warm(&f);
    mock_unit_fail_next(f.mu, MOCK_IN, HSUSB_USB_TIMEOUT, 2);
    CHECK_EQ(read_status(&f), HSUSB_TIMEOUT);
    CHECK_EQ(read_status(&f), HSUSB_TIMEOUT);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    mock_unit_fail_next(f.mu, MOCK_IN, HSUSB_USB_TIMEOUT, 2);
    CHECK_EQ(read_status(&f), HSUSB_TIMEOUT);
    CHECK_EQ(read_status(&f), HSUSB_TIMEOUT);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_READY);
    teardown(&f);

    /* A send that times out with nothing sent keeps its package for the
     * next try. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(submit1(&f, hsusb_delay_op(1000)), HSUSB_OK);
    mock_unit_fail_next(f.mu, MOCK_OUT, HSUSB_USB_TIMEOUT, 2);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_TIMEOUT);
    CHECK(hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_TIMEOUT);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 1);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 3);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_EQ(packages[0].cycles, 1000);
    teardown(&f);

    /* Three sends time out while the status still answers. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(submit1(&f, hsusb_delay_op(1000)), HSUSB_OK);
    mock_unit_fail_next(f.mu, MOCK_OUT, HSUSB_USB_TIMEOUT, 3);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_TIMEOUT);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_TIMEOUT);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_NOT_RESPONDING);
    teardown(&f);
}

HSUSB_TEST(test_unplug_closes_the_device)
{
    fixture_t f;

    /* Seen by a status read. */
    f = setup();
    open_warm(&f);
    mock_unit_unplug(f.mu);
    CHECK_EQ(read_status(&f), HSUSB_GONE);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_NOT_CONNECTED);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_NOT_OPEN);
    teardown(&f);

    /* Seen in the middle of a send: the rest isn't tried. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(submit1(&f, hsusb_delay_op(1000)), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_GONE, 128);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_GONE);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_NOT_CONNECTED);
    CHECK(!hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 0);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 1);
    teardown(&f);

    /* Seen by the wait for an empty queue. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    mock_unit_fail_next(f.mu, MOCK_IN, HSUSB_USB_GONE, 1);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 500), HSUSB_GONE);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_NOT_CONNECTED);
    teardown(&f);
}

HSUSB_TEST(test_partial_send_gets_exactly_its_rest)
{
    fixture_t f;
    hsusb_op_t ops[3];
    uint8_t whole[1][HSUSB_PACKAGE_SIZE];
    size_t accepted;
    const mock_package_t *packages;
    size_t count;
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0, 1);

    ops[0] = hsusb_write_op(8, 2, 0x00, 0xD6);
    ops[1] = hsusb_write_op(8, 2, 0x01, 0x1C);
    ops[2] = hsusb_delay_op(15000);
    CHECK_EQ(encode(ops, 3, HSUSB_SHAPE_A, HSUSB_MODEL_4U, whole, 1), 1);

    /* A timeout that reports 200 bytes: the other 312 follow. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 3, &accepted), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_TIMEOUT, 200);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_MEM(packages[0].bytes, whole[0], HSUSB_PACKAGE_SIZE);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 2);
    CHECK_EQ(mock_unit_counters(f.mu)->bytes_out, 512);
    CHECK_EQ(hsusb_device_stats(f.dev)->partial_sends, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->timeouts, 0);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_READY);
    teardown(&f);

    /* A timeout that reports all 512 bytes: complete, and no empty transfer
     * follows (the mock counts a zero-length OUT as a protocol error). */
    f = setup();
    open_warm(&f);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 3, &accepted), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_TIMEOUT, 512);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->partial_sends, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->transfers_out, 1);
    CHECK_EQ(hsusb_device_stats(f.dev)->timeouts, 0);
    CHECK(!hsusb_device_has_unsent(f.dev));
    teardown(&f);

    /* A short transfer without an error: the same. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 3, &accepted), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_OK, 64);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_MEM(packages[0].bytes, whole[0], HSUSB_PACKAGE_SIZE);
    teardown(&f);

    /* The rest fails: failed and closed, with one try only. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 3, &accepted), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_TIMEOUT, 200);
    mock_unit_script_out(f.mu, HSUSB_USB_TIMEOUT, 100);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_PARTIAL_SEND);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_FAILED);
    CHECK(!hsusb_device_has_unsent(f.dev));
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 0);
    CHECK_EQ(mock_unit_counters(f.mu)->transfers_out, 2);
    CHECK(!mock_unit_is_open(f.mu));
    /* The way back is the whole open sequence. */
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_NONE);
    teardown(&f);

    /* The rest meets an unplug. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 3, &accepted), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_TIMEOUT, 200);
    mock_unit_script_out(f.mu, HSUSB_USB_GONE, 0);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_GONE);
    teardown(&f);

    /* A transfer error with nothing sent fails the device. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 3, &accepted), HSUSB_OK);
    mock_unit_script_out(f.mu, HSUSB_USB_STALL, 0);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_FAILED);
    CHECK_EQ(hsusb_device_failure(f.dev), HSUSB_FAILURE_TRANSFER);
    CHECK_EQ(hsusb_device_last_usb_result(f.dev), HSUSB_USB_STALL);
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* Position and the reckoning */

HSUSB_TEST(test_position_follows_the_play_cursor)
{
    fixture_t f = setup();

    open_warm(&f);
    CHECK_EQ(send_delay(&f, 1000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 2000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 3000), HSUSB_OK);
    CHECK_EQ(hsusb_device_cycles_sent(f.dev), 6000);
    /* As of the last status: read before the third package went out. */
    CHECK_EQ(hsusb_device_position(f.dev), 0);

    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 3);
    CHECK_EQ(hsusb_device_last_status(f.dev)->play_cursor, 0x2000);
    CHECK_EQ(hsusb_device_position(f.dev), 0);

    /* The cursor goes on to the second: the first counts as executed. */
    mock_unit_advance_us(f.mu, 1000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_position(f.dev), 1000);

    mock_unit_advance_us(f.mu, 2000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK_EQ(hsusb_device_position(f.dev), 3000);
    CHECK(!hsusb_device_queue_empty(f.dev));

    /* The cursor stays on the last package's slot when it ends, so only the
     * reckoning can say that it has: 3,000 cycles after it began. */
    mock_unit_advance_us(f.mu, 2999);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_position(f.dev), 3000);
    CHECK(!hsusb_device_queue_empty(f.dev));
    mock_unit_advance_us(f.mu, 1);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK_EQ(hsusb_device_position(f.dev), 6000);
    CHECK(hsusb_device_queue_empty(f.dev));
    CHECK_EQ(mock_unit_executed_cycles(f.mu), 6000);

    /* An abort drops what is queued; the timeline goes on from everything
     * sent. */
    CHECK_EQ(send_delay(&f, 4000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 5000), HSUSB_OK);
    CHECK_EQ(hsusb_device_abort(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_position(f.dev), 15000);
    CHECK_EQ(hsusb_device_position(f.dev), hsusb_device_cycles_sent(f.dev));
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 0);
    /* The abort block's own slot: one in the unit, and none of ours. */
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK(hsusb_device_queue_empty(f.dev));
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_position(f.dev), 15000);

    /* The first package after the abort takes the place of the abort's
     * slot. */
    CHECK_EQ(send_delay(&f, 700), HSUSB_OK);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK_EQ(hsusb_device_position(f.dev), 15000);
    CHECK(!hsusb_device_queue_empty(f.dev));
    teardown(&f);
}

HSUSB_TEST(test_position_never_steps_back)
{
    fixture_t f = setup();

    open_warm(&f);
    CHECK_EQ(send_delay(&f, 1000), HSUSB_OK);
    mock_unit_advance_us(f.mu, 1000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_position(f.dev), 1000);
    CHECK(hsusb_device_queue_empty(f.dev));

    /* The next package has arrived (circ moved at once), but this status
     * still has the play cursor on the slot it rested on: two in the unit,
     * one of them long executed. */
    CHECK_EQ(send_delay(&f, 2000), HSUSB_OK);
    mock_unit_set_status_hook(f.mu, lag_play, NULL);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 2);
    CHECK_EQ(hsusb_device_position(f.dev), 1000);
    CHECK(!hsusb_device_queue_empty(f.dev));
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 0);

    mock_unit_set_status_hook(f.mu, NULL, NULL);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK_EQ(hsusb_device_position(f.dev), 1000);
    teardown(&f);
}

HSUSB_TEST(test_what_another_process_left_is_not_ours)
{
    fixture_t f = setup();

    mock_unit_make_idle(f.mu, 0x2C00, 40);
    CHECK_EQ(hsusb_device_claim(f.dev), HSUSB_OK);
    inject_delays(&f, 3, 10000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 3);
    CHECK_EQ(hsusb_device_position(f.dev), 0);
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 0);
    CHECK(!hsusb_device_queue_empty(f.dev));

    /* With one left, the cursors can't tell a running package from a
     * finished one, and the reckoning knows nothing of it: "empty". The open
     * sequence doesn't go by this: pkg_count isn't 0, so it aborts. */
    mock_unit_advance_us(f.mu, 20000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK(hsusb_device_queue_empty(f.dev));
    teardown(&f);
}

HSUSB_TEST(test_queue_empty_with_one_slot_and_the_last_package_over)
{
    fixture_t f = setup();

    open_warm(&f);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK(hsusb_device_queue_empty(f.dev));

    CHECK_EQ(send_delay(&f, 10000), HSUSB_OK);
    /* No status since the send: the reckoning alone says no. */
    CHECK(!hsusb_device_queue_empty(f.dev));
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 1);
    CHECK(!hsusb_device_queue_empty(f.dev));
    mock_unit_advance_us(f.mu, 9999);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK(!hsusb_device_queue_empty(f.dev));
    mock_unit_advance_us(f.mu, 1);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK(hsusb_device_queue_empty(f.dev));
    teardown(&f);
}

HSUSB_TEST(test_cursor_still)
{
    fixture_t f = setup();

    open_warm(&f);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 0);

    /* One package in the unit: a cursor at rest is what an idle unit looks
     * like. */
    mock_unit_freeze(f.mu, 1);
    CHECK_EQ(send_delay(&f, 1000), HSUSB_OK);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    mock_unit_advance_us(f.mu, 900000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 0);

    /* Three: it counts until the cursor moves. */
    CHECK_EQ(send_delay(&f, 1000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 1000), HSUSB_OK);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 3);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 0);
    mock_unit_advance_us(f.mu, 300000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 300000);
    mock_unit_advance_us(f.mu, 300000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 600000);

    /* Thawed: it moves on. */
    mock_unit_freeze(f.mu, 0);
    mock_unit_advance_us(f.mu, 1000);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 2);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 0);
    mock_unit_advance_us(f.mu, 500);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 500);
    mock_unit_advance_us(f.mu, 500);
    CHECK_EQ(read_status(&f), HSUSB_OK);
    CHECK_EQ(hsusb_device_packages_in_unit(f.dev), 1);
    CHECK_EQ(hsusb_device_cursor_still_us(f.dev), 0);
    teardown(&f);
}

HSUSB_TEST(test_wait_empty)
{
    fixture_t f;
    int64_t start;

    /* It empties: by the cursors first, then by the reckoning. Polled every
     * 2 ms: two in the unit at 0 and at 2 ms; one, still running, at 4 ms;
     * over at 6 ms. */
    f = setup();
    open_warm(&f);
    CHECK_EQ(send_delay(&f, 3000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 3000), HSUSB_OK);
    start = mock_unit_now_us(f.mu);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 500), HSUSB_OK);
    CHECK_EQ(mock_unit_sleeps(f.mu), 3);
    CHECK_EQ(mock_unit_now_us(f.mu) - start, 6000);
    CHECK(hsusb_device_queue_empty(f.dev));
    CHECK_EQ(hsusb_device_position(f.dev), 6000);
    teardown(&f);

    /* It doesn't: a timeout, and the device stays open. */
    f = setup();
    open_warm(&f);
    mock_unit_freeze(f.mu, 1);
    CHECK_EQ(send_delay(&f, 3000), HSUSB_OK);
    CHECK_EQ(send_delay(&f, 3000), HSUSB_OK);
    start = mock_unit_now_us(f.mu);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_TIMEOUT);
    CHECK(mock_unit_now_us(f.mu) - start >= 100000);
    CHECK_EQ(hsusb_device_state(f.dev), HSUSB_DEVICE_READY);
    teardown(&f);

    /* Not open. */
    f = setup();
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_NOT_OPEN);
    CHECK_EQ(read_status(&f), HSUSB_NOT_OPEN);
    CHECK_EQ(hsusb_device_abort(f.dev), HSUSB_NOT_OPEN);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_NOT_OPEN);
    teardown(&f);
}

/* Sends packages of one 10,000-cycle delay as fast as the device lets them
 * go, polling every 2 ms while it says Busy. Returns the fewest packages the
 * unit had live at any poll after the first eight were in. */
static unsigned stream_to(fixture_t *f, int packages)
{
    unsigned fewest = HSUSB_RING_PACKAGES;
    int sent;

    for (sent = 0; sent < packages; sent++) {
        int64_t busy_since = mock_unit_now_us(f->mu);
        CHECK_EQ(submit1(f, hsusb_delay_op(10000)), HSUSB_OK);
        for (;;) {
            hsusb_result_t result = hsusb_device_flush(f->dev);
            if (result == HSUSB_OK) {
                break;
            }
            if (result != HSUSB_BUSY || mock_unit_now_us(f->mu) - busy_since > 1000000) {
                CHECK_EQ(result, HSUSB_OK);
                return 0;
            }
            mock_unit_advance_us(f->mu, HSUSB_POLL_INTERVAL_US);
            if (sent >= 8 && mock_unit_live(f->mu) < fewest) {
                fewest = mock_unit_live(f->mu);
            }
        }
    }
    return fewest;
}

static void reckoning_at_rate(int64_t cycle_ps, int packages, unsigned want_fewest,
                              int64_t early_us, int64_t late_us)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0, 1);
    unsigned fewest;
    int64_t off;

    mock_unit_set_cycle_ps(f.mu, cycle_ps);
    mock_unit_make_idle(f.mu, HSUSB_RING_BASE, 0);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    fewest = stream_to(&f, packages);
    CHECK(fewest >= want_fewest);
    CHECK_EQ(mock_unit_counters(f.mu)->most_in_unit, HSUSB_MAX_PENDING_PACKAGES);
    CHECK_EQ(mock_unit_counters(f.mu)->idle_periods, 0);
    /* And the end is told within a poll or two of the unit's. */
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 1000), HSUSB_OK);
    off = mock_unit_now_us(f.mu) - mock_unit_last_end_us(f.mu);
    CHECK(off >= -early_us);
    CHECK(off < late_us);
    CHECK_EQ(hsusb_device_position(f.dev), hsusb_device_cycles_sent(f.dev));
    teardown(&f);
}

HSUSB_TEST(test_reckoning_follows_a_unit_not_at_1mhz)
{
    /* 0.5 % fast: left alone, the reckoning would fall 100 ms behind it,
     * hold 8 packages for pending that the unit has long executed, and
     * starve it. 2,000 packages are 20 s: 0.5 % of it is ten packages. */
    reckoning_at_rate(995000, 2000, 6, 0, 10000);
    /* 0.5 % slow: left alone, the reckoning would be 100 ms ahead of it at
     * the end, and call the queue empty as soon as the cursors read one
     * package. */
    reckoning_at_rate(1005000, 2000, 7, 2200, 2200);
    /* Exactly 1 MHz: nothing is corrected. */
    reckoning_at_rate(1000000, 200, 7, 0, HSUSB_POLL_INTERVAL_US);
}

HSUSB_TEST(test_reopen_starts_the_reckoning_from_nothing)
{
    fixture_t f = setup();
    hsusb_open_params_t p = params_of(HSUSB_SHAPE_A, 0x4, 1);
    int64_t start;
    int i;

    open_warm(&f);
    /* Eight packages of 100 ms, all still in the unit by the host's
     * count. */
    for (i = 0; i < 8; i++) {
        CHECK_EQ(send_delay(&f, 100000), HSUSB_OK);
    }
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 8);

    /* The unit was switched off and on, and something else set its mode:
     * 30 ms later it reads idle with pkg_count 0, so no abort is sent, and
     * the old count must not hold the reset back. */
    mock_unit_advance_us(f.mu, 30000);
    mock_unit_power_cycle(f.mu);
    mock_unit_make_idle(f.mu, HSUSB_RING_BASE, 0);
    start = mock_unit_now_us(f.mu);
    CHECK_EQ(hsusb_device_open(f.dev, &p), HSUSB_OK);
    CHECK_EQ(mock_unit_now_us(f.mu), start);
    CHECK_EQ(hsusb_device_stats(f.dev)->busy, 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->aborts, 0);
    CHECK_EQ(hsusb_device_reckoned_pending(f.dev), 1);  /* the reset's own package */
    /* Counted since this open (flipSID's go on from the 800,000 before). */
    CHECK_EQ(hsusb_device_position(f.dev), 0);
    CHECK_EQ(hsusb_device_stats(f.dev)->packages_sent, 1);
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* When the writes play */

HSUSB_TEST(test_ops_play_at_their_times)
{
    fixture_t f = setup();
    hsusb_op_t ops[6];
    size_t accepted;
    const mock_event_t *e;
    const mock_package_t *packages;
    size_t count;
    int64_t t0;

    open_warm(&f);
    ops[0] = hsusb_write_op(100, 0, 0x18, 0x0F);
    ops[1] = hsusb_write_op(50, 1, 0x04, 0x21);
    ops[2] = hsusb_delay_op(1000);
    ops[3] = hsusb_write_op(8, 3, 0x01, 0x10);
    /* A long one: FF EF words first, across nothing. */
    ops[4] = hsusb_write_op(300000, 2, 0x0B, 0x41);
    ops[5] = hsusb_delay_op(20);
    mock_unit_advance_us(f.mu, 12345);
    CHECK_EQ(hsusb_device_submit(f.dev, ops, 6, &accepted), HSUSB_OK);
    CHECK_EQ(accepted, 6);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    packages = mock_unit_packages(f.mu, &count);
    CHECK_EQ(count, 1);
    t0 = packages[0].time_us;
    CHECK_EQ(t0, mock_unit_now_us(f.mu));

    /* Nothing yet, then each write at its own microsecond. */
    mock_unit_advance_us(f.mu, 99);
    mock_unit_events(f.mu, &count);
    CHECK_EQ(count, 0);
    mock_unit_advance_us(f.mu, 1);
    e = mock_unit_events(f.mu, &count);
    CHECK_EQ(count, 1);
    CHECK_EQ(e[0].time_us, t0 + 100);
    CHECK_EQ(e[0].socket, 0);
    CHECK_EQ(e[0].reg, 0x18);
    CHECK_EQ(e[0].value, 0x0F);
    CHECK_EQ(e[0].cycle, 100);

    CHECK_EQ(hsusb_device_wait_empty(f.dev, 1000), HSUSB_OK);
    e = mock_unit_events(f.mu, &count);
    CHECK_EQ(count, 4);
    if (count == 4) {
        CHECK_EQ(e[1].time_us, t0 + 150);
        CHECK_EQ(e[1].socket, 1);
        CHECK_EQ(e[1].reg, 0x04);
        CHECK_EQ(e[1].value, 0x21);
        CHECK_EQ(e[2].time_us, t0 + 1158);
        CHECK_EQ(e[2].socket, 3);
        CHECK_EQ(e[2].reg, 0x01);
        CHECK_EQ(e[3].time_us, t0 + 301158);
        CHECK_EQ(e[3].socket, 2);
        CHECK_EQ(e[3].reg, 0x0B);
        CHECK_EQ(e[3].value, 0x41);
    }
    CHECK_EQ(mock_unit_executed_cycles(f.mu), 301178);
    CHECK_EQ(hsusb_device_cycles_sent(f.dev), 301178);
    CHECK_EQ(mock_unit_last_end_us(f.mu), t0 + 301178);

    /* Two packages back to back: the second starts where the first ends,
     * not when it landed. */
    mock_unit_clear_events(f.mu);
    CHECK_EQ(submit1(&f, hsusb_write_op(5000, 0, 0x00, 0x01)), HSUSB_OK);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    t0 = mock_unit_now_us(f.mu);
    mock_unit_advance_us(f.mu, 1000);
    CHECK_EQ(submit1(&f, hsusb_write_op(5000, 0, 0x00, 0x02)), HSUSB_OK);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_OK);
    e = mock_unit_events(f.mu, &count);
    CHECK_EQ(count, 2);
    if (count == 2) {
        CHECK_EQ(e[0].time_us, t0 + 5000);
        CHECK_EQ(e[1].time_us, t0 + 10000);
    }
    teardown(&f);
}

HSUSB_TEST(test_transfers_that_take_time)
{
    fixture_t f = setup();
    const mock_event_t *e;
    size_t count;
    int64_t t0;

    /* A 512-byte OUT takes 3-4 ms and a status read about 1 ms, on a hub. */
    mock_unit_set_out_time_us(f.mu, 3500);
    mock_unit_set_in_time_us(f.mu, 1000);
    open_warm(&f);
    t0 = mock_unit_now_us(f.mu);
    CHECK_EQ(submit1(&f, hsusb_write_op(100, 0, 0x18, 0x0F)), HSUSB_OK);
    CHECK_EQ(hsusb_device_flush(f.dev), HSUSB_OK);
    /* A status read, then the send: the package lands 4.5 ms on. */
    CHECK_EQ(mock_unit_now_us(f.mu) - t0, 4500);
    CHECK_EQ(hsusb_device_wait_empty(f.dev, 100), HSUSB_OK);
    e = mock_unit_events(f.mu, &count);
    CHECK_EQ(count, 1);
    if (count == 1) {
        CHECK_EQ(e[0].time_us, t0 + 4600);
    }
    teardown(&f);
}

/* ------------------------------------------------------------------------ */
/* Names */

HSUSB_TEST(test_names)
{
    fixture_t f = setup();
    char text[256];

    CHECK(strcmp(hsusb_device_state_name(HSUSB_DEVICE_NOT_CONNECTED), "not connected") == 0);
    CHECK(strcmp(hsusb_result_name(HSUSB_BUSY), "busy") == 0);
    CHECK(strcmp(hsusb_result_name(HSUSB_NOT_OPEN), "not open") == 0);
    CHECK(strcmp(hsusb_failure_text(HSUSB_FAILURE_NOT_RESPONDING),
                 "not responding: switch the HardSID off and on") == 0);
    CHECK(strcmp(hsusb_failure_text(HSUSB_FAILURE_NONE), "no failure") == 0);
    CHECK(strcmp(hsusb_failure_text(HSUSB_FAILURE_QUEUE_STUCK), "the reset couldn't be queued") == 0);

    open_warm(&f);
    hsusb_device_state_text(f.dev, text, sizeof text);
    CHECK(strstr(text, "ready") != NULL);
    CHECK(strstr(text, "play 0x3E00, circ 0x2000") != NULL);
    CHECK(strstr(text, "1 in the unit") != NULL);
    mock_unit_fail_next(f.mu, MOCK_IN, HSUSB_USB_STALL, 1);
    CHECK_EQ(read_status(&f), HSUSB_FAILED);
    hsusb_device_state_text(f.dev, text, sizeof text);
    CHECK(strstr(text, "a USB transfer failed") != NULL);
    teardown(&f);
}

HSUSB_TEST_MAIN(
    HSUSB_TEST_ENTRY(test_mock_status_layout),
    HSUSB_TEST_ENTRY(test_open_cold),
    HSUSB_TEST_ENTRY(test_open_warm_idle),
    HSUSB_TEST_ENTRY(test_open_warm_idle_with_pkg_count),
    HSUSB_TEST_ENTRY(test_open_aborts_what_another_program_left),
    HSUSB_TEST_ENTRY(test_open_abort_goes_before_the_mode_block),
    HSUSB_TEST_ENTRY(test_open_mode_timeout),
    HSUSB_TEST_ENTRY(test_abort_timeout),
    HSUSB_TEST_ENTRY(test_claim_alone_sends_nothing),
    HSUSB_TEST_ENTRY(test_open_refused_with_an_owner_is_in_use),
    HSUSB_TEST_ENTRY(test_refused_claim_is_in_use_and_not_retried),
    HSUSB_TEST_ENTRY(test_claim_tried_three_times),
    HSUSB_TEST_ENTRY(test_unit_not_there),
    HSUSB_TEST_ENTRY(test_open_fails_whole_on_a_timeout_or_short_status),
    HSUSB_TEST_ENTRY(test_open_reset_tried_again_after_a_timeout_or_busy),
    HSUSB_TEST_ENTRY(test_open_queue_stuck),
    HSUSB_TEST_ENTRY(test_uno_power_on_and_off),
    HSUSB_TEST_ENTRY(test_4u_gets_no_power_words),
    HSUSB_TEST_ENTRY(test_abort_only_when_something_is_there),
    HSUSB_TEST_ENTRY(test_pkg_count_wrap_423),
    HSUSB_TEST_ENTRY(test_plays_past_16_bits_423),
    HSUSB_TEST_ENTRY(test_fill_rule_7_in_the_unit_and_not_8),
    HSUSB_TEST_ENTRY(test_submit_sends_as_packages_fill_and_stops_at_busy),
    HSUSB_TEST_ENTRY(test_reckoning_stops_a_ninth_package_whatever_the_status_says),
    HSUSB_TEST_ENTRY(test_status_that_reads_low_cant_talk_the_guard_away),
    HSUSB_TEST_ENTRY(test_shapes),
    HSUSB_TEST_ENTRY(test_unsent_cycles),
    HSUSB_TEST_ENTRY(test_three_timeouts_in_a_row),
    HSUSB_TEST_ENTRY(test_unplug_closes_the_device),
    HSUSB_TEST_ENTRY(test_partial_send_gets_exactly_its_rest),
    HSUSB_TEST_ENTRY(test_position_follows_the_play_cursor),
    HSUSB_TEST_ENTRY(test_position_never_steps_back),
    HSUSB_TEST_ENTRY(test_what_another_process_left_is_not_ours),
    HSUSB_TEST_ENTRY(test_queue_empty_with_one_slot_and_the_last_package_over),
    HSUSB_TEST_ENTRY(test_cursor_still),
    HSUSB_TEST_ENTRY(test_wait_empty),
    HSUSB_TEST_ENTRY(test_reckoning_follows_a_unit_not_at_1mhz),
    HSUSB_TEST_ENTRY(test_reopen_starts_the_reckoning_from_nothing),
    HSUSB_TEST_ENTRY(test_ops_play_at_their_times),
    HSUSB_TEST_ENTRY(test_transfers_that_take_time),
    HSUSB_TEST_ENTRY(test_names)
)
