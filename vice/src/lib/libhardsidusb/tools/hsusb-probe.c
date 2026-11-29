/*
 * hsusb-probe.c - A small tool to try a HardSID USB unit by hand.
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

/** \file   hsusb-probe.c
 * \brief   Try a HardSID USB unit by hand, step by step
 *
 *   hsusb-probe list                  the units plugged in (opens nothing)
 *   hsusb-probe status [location]     open with no socket, read the status, close
 *   hsusb-probe note <socket 1-4> [location]
 *                                     a second of A4 (a sawtooth) on a socket,
 *                                     then the silence
 *   hsusb-probe silence [location]    open, silence every socket with $18 = 0,
 *                                     close (the remedy for a droning unit)
 *
 * The unit keeps its registers while it has power, so a note can sound on
 * after a crash; "silence" stops it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hsusb_device.h"
#include "hsusb_platform.h"
#include "hsusb_protocol.h"
#include "hsusb_sequences.h"
#include "hsusb_transport.h"

static void print_status(const hsusb_status_block_t *st)
{
    printf("  pkg_count 0x%04x, play 0x%04x, circ 0x%04x, sys_mode 0x%04x, %u in the unit\n",
           st->pkg_count, st->play_cursor, st->circ_cursor, st->sys_mode,
           hsusb_packages_in_unit(st->play_cursor, st->circ_cursor));
}

static int cmd_list(hsusb_host_t *host)
{
    hsusb_device_info_t units[8];
    int n = hsusb_host_list_units(host, units, 8);
    int i;
    int e;

    if (n < 0) {
        fprintf(stderr, "listing failed\n");
        return 1;
    }
    printf("%d unit(s)\n", n);
    for (i = 0; i < n && i < 8; i++) {
        printf("  %s at %s: %04x:%04x bcdDevice %04x, %s, %u mA\n",
               hsusb_model_name(hsusb_model_of(units[i].product_id)), units[i].location,
               units[i].vendor_id, units[i].product_id, units[i].bcd_device,
               units[i].has_configuration ? "configured" : "unconfigured",
               (unsigned)units[i].max_power_ma);
        for (e = 0; e < units[i].endpoint_count; e++) {
            printf("    endpoint 0x%02x attributes 0x%02x max %u\n",
                   units[i].endpoints[e].address, units[i].endpoints[e].attributes,
                   (unsigned)units[i].endpoints[e].max_packet_size);
        }
    }
    {
        hsusb_unusable_unit_t bad[4];
        int nb = hsusb_host_unusable_units(host, bad, 4);
        for (i = 0; i < nb && i < 4; i++) {
            printf("  unusable unit %04x: %s\n", bad[i].product_id,
                   bad[i].reason == HSUSB_UNUSABLE_NO_DRIVER
                   ? "no WinUSB driver (use Zadig)" : "no USB bandwidth");
        }
    }
    return 0;
}

static hsusb_device_t *open_unit(hsusb_host_t *host, const char *location, unsigned mask,
                                 hsusb_transport_t **transport)
{
    hsusb_open_params_t params;
    hsusb_device_t *dev;
    hsusb_result_t result;

    *transport = hsusb_host_transport(host, location);
    if (*transport == NULL) {
        fprintf(stderr, "no HardSID USB unit found%s%s\n", location ? " at " : "",
                location ? location : "");
        return NULL;
    }
    dev = hsusb_device_create(*transport, NULL);
    memset(&params, 0, sizeof params);
    params.shape = HSUSB_SHAPE_A;
    params.socket_mask = mask;
    params.reckon_guard = 1;
    printf("opening the %s at %s (sockets to reset: 0x%x)\n",
           hsusb_model_name(hsusb_device_model(dev)), (*transport)->info.location, mask);
    result = hsusb_device_open(dev, &params);
    if (result != HSUSB_OK) {
        fprintf(stderr, "open failed: %s (%s)%s%s\n", hsusb_result_name(result),
                hsusb_failure_text(hsusb_device_failure(dev)),
                hsusb_device_owner(dev)[0] ? ", in use by " : "", hsusb_device_owner(dev));
        hsusb_device_destroy(dev);
        (*transport)->ops->destroy(*transport);
        *transport = NULL;
        return NULL;
    }
    printf("open\n");
    print_status(hsusb_device_last_status(dev));
    return dev;
}

static void close_unit(hsusb_device_t *dev, hsusb_transport_t *transport)
{
    hsusb_device_power_off(dev);
    hsusb_device_close(dev);
    hsusb_device_destroy(dev);
    transport->ops->destroy(transport);
    printf("closed\n");
}

static int send_sequence(hsusb_device_t *dev, const hsusb_sequence_t *seq)
{
    size_t done = 0;
    int64_t start = hsusb_time_us();

    while (done < seq->size) {
        size_t accepted = 0;
        hsusb_result_t result = hsusb_device_submit(dev, seq->ops + done, seq->size - done,
                                                    &accepted);
        done += accepted;
        if (result == HSUSB_BUSY || result == HSUSB_TIMEOUT) {
            if (hsusb_time_us() - start > 2000000) {
                fprintf(stderr, "the unit took nothing for 2 s\n");
                return 1;
            }
            hsusb_sleep_us(2000);
            continue;
        }
        if (result != HSUSB_OK) {
            fprintf(stderr, "send failed: %s\n", hsusb_result_name(result));
            return 1;
        }
    }
    /* the open package too; the unit may be full for a while (the fill
       rule), which isn't a failure */
    for (;;) {
        hsusb_result_t result = hsusb_device_flush(dev);
        if (result == HSUSB_OK) {
            return 0;
        }
        if (result != HSUSB_BUSY && result != HSUSB_TIMEOUT) {
            fprintf(stderr, "flush failed: %s\n", hsusb_result_name(result));
            return 1;
        }
        if (hsusb_time_us() - start > 2000000) {
            fprintf(stderr, "the unit took nothing for 2 s\n");
            return 1;
        }
        hsusb_sleep_us(2000);
    }
}

static int silence(hsusb_device_t *dev, unsigned mask, unsigned control0)
{
    hsusb_socket_state_t sockets[4];
    hsusb_sequence_t seq;
    size_t n = 0;
    unsigned s;

    for (s = 0; s < 4; s++) {
        if (mask & (1u << s)) {
            memset(&sockets[n], 0, sizeof sockets[n]);
            sockets[n].socket = (uint8_t)s;
            sockets[n].control[0] = (uint8_t)control0;
            n++;
        }
    }
    hsusb_silence_sequence(sockets, n, 1, &seq);
    if (send_sequence(dev, &seq) != 0) {
        return 1;
    }
    if (hsusb_device_wait_empty(dev, 2000) != HSUSB_OK) {
        fprintf(stderr, "the silence wasn't confirmed: the queue didn't run empty\n");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    char error[160];
    hsusb_host_t *host;
    hsusb_transport_t *transport = NULL;
    hsusb_device_t *dev;
    const char *cmd = argc > 1 ? argv[1] : "list";
    int rc = 0;

    host = hsusb_host_create(error, sizeof error);
    if (host == NULL) {
        fprintf(stderr, "USB host: %s\n", error);
        return 1;
    }
    hsusb_host_describe(host, error, sizeof error);
    printf("USB host: %s\n", error);

    if (strcmp(cmd, "list") == 0) {
        rc = cmd_list(host);
    } else if (strcmp(cmd, "status") == 0) {
        dev = open_unit(host, argc > 2 ? argv[2] : NULL, 0, &transport);
        if (dev == NULL) {
            rc = 1;
        } else {
            hsusb_status_block_t st;
            if (hsusb_device_read_status(dev, &st) == HSUSB_OK) {
                print_status(&st);
            }
            close_unit(dev, transport);
        }
    } else if (strcmp(cmd, "note") == 0 && argc > 2) {
        int socket = atoi(argv[2]) - 1;
        if (socket < 0 || socket > 3) {
            fprintf(stderr, "socket 1-4\n");
            rc = 1;
        } else {
            dev = open_unit(host, argc > 3 ? argv[3] : NULL, 1u << socket, &transport);
            if (dev == NULL) {
                rc = 1;
            } else {
                hsusb_sequence_t seq;
                hsusb_op_t hold;
                int i;
                printf("A4 on socket %d for a second\n", socket + 1);
                hsusb_test_tone_sequence((unsigned)socket, &seq);
                rc = send_sequence(dev, &seq);
                /* hold the note: a second of delay in 15 ms packages */
                for (i = 0; rc == 0 && i < 66; i++) {
                    hold = hsusb_delay_op(15000);
                    seq.ops[0] = hold;
                    seq.size = 1;
                    rc = send_sequence(dev, &seq);
                }
                /* whatever happened above: never leave the note on */
                if (rc != 0) {
                    hsusb_device_abort(dev);
                }
                if (silence(dev, 1u << socket, HSUSB_TEST_TONE_CONTROL) != 0) {
                    rc = 1;
                    fprintf(stderr, "the note may still sound: run hsusb-probe silence\n");
                }
                print_status(hsusb_device_last_status(dev));
                close_unit(dev, transport);
            }
        }
    } else if (strcmp(cmd, "silence") == 0) {
        dev = open_unit(host, argc > 2 ? argv[2] : NULL, 0x0F, &transport);
        if (dev == NULL) {
            rc = 1;
        } else {
            rc = silence(dev, 0x0F, 0);
            printf(rc == 0 ? "every socket silent with $18 = 0\n" : "silence NOT confirmed\n");
            close_unit(dev, transport);
        }
    } else {
        fprintf(stderr, "usage: hsusb-probe list | status [loc] | note <1-4> [loc] | silence [loc]\n");
        rc = 2;
    }
    hsusb_host_destroy(host);
    return rc;
}
