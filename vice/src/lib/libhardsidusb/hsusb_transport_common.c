/*
 * hsusb_transport_common.c - The parts of the USB seam that need no USB library.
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

/* Names, the location text and the owner text: compiled on every platform,
 * whichever transport the platform has. */

#include <stdio.h>
#include <string.h>

#include "hsusb_protocol.h"
#include "hsusb_transport.h"

/* The owner text is cut at this many bytes, as flipSID does. */
#define OWNER_TEXT_MAX  64

const char *hsusb_usb_result_name(hsusb_usb_result_t result)
{
    switch (result) {
        case HSUSB_USB_OK:
            return "ok";
        case HSUSB_USB_TIMEOUT:
            return "timeout";
        case HSUSB_USB_GONE:
            return "gone";
        case HSUSB_USB_ACCESS:
            return "access denied";
        case HSUSB_USB_BUSY:
            return "busy";
        case HSUSB_USB_NOT_FOUND:
            return "not found";
        case HSUSB_USB_STALL:
            return "stall";
        case HSUSB_USB_ERROR:
            return "error";
    }
    return "?";
}

void hsusb_device_info_make_location(hsusb_device_info_t *info)
{
    size_t used;
    size_t i;
    int n;

    n = snprintf(info->location, sizeof info->location, "%u", (unsigned)info->bus);
    used = n > 0 ? (size_t)n : 0;
    for (i = 0; i < info->port_count && i < HSUSB_MAX_PORTS; i++) {
        if (used >= sizeof info->location) {
            break;
        }
        n = snprintf(info->location + used, sizeof info->location - used, "%c%u",
                     i == 0 ? '-' : '.', (unsigned)info->ports[i]);
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
}

int hsusb_is_supported_product(unsigned product_id)
{
    /* The family's three models (flipSID #304). */
    return product_id == HSUSB_PRODUCT_4U
        || product_id == HSUSB_PRODUCT_UPLAY
        || product_id == HSUSB_PRODUCT_UNO;
}

/* Whether text[0..len) is one or more decimal digits. */
static int all_digits(const char *text, size_t len)
{
    size_t i;

    if (len == 0) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        if (text[i] < '0' || text[i] > '9') {
            return 0;
        }
    }
    return 1;
}

void hsusb_owner_text(const char *raw, char *out, size_t size)
{
    static const char prefix[] = "pid ";
    const size_t prefix_len = sizeof prefix - 1;
    char text[OWNER_TEXT_MAX + 1];
    size_t len = 0;
    size_t first;
    const char *comma;

    if (out == NULL || size == 0) {
        return;
    }
    out[0] = '\0';
    if (raw == NULL) {
        return;
    }

    /* Without control characters, cut at 64 bytes. */
    for (; *raw != '\0'; raw++) {
        unsigned char c = (unsigned char)*raw;
        if (c >= 0x20 && c != 0x7F && len < OWNER_TEXT_MAX) {
            text[len++] = (char)c;
        }
    }
    text[len] = '\0';

    /* Trimmed of spaces at both ends; nothing left is no owner. */
    first = 0;
    while (first < len && text[first] == ' ') {
        first++;
    }
    if (first == len) {
        return;
    }
    while (len > first && text[len - 1] == ' ') {
        len--;
    }
    text[len] = '\0';
    memmove(text, text + first, len - first + 1);
    len -= first;

    /* macOS: "pid <number>, <process name>" -> "<process name> (pid <number>)". */
    comma = strstr(text, ", ");
    if (strncmp(text, prefix, prefix_len) == 0 && comma != NULL) {
        size_t at = (size_t)(comma - text);
        if (at > prefix_len && at + 2 < len
            && all_digits(text + prefix_len, at - prefix_len)) {
            snprintf(out, size, "%s (pid %.*s)", text + at + 2,
                     (int)(at - prefix_len), text + prefix_len);
            return;
        }
    }
    snprintf(out, size, "%s", text);
}
