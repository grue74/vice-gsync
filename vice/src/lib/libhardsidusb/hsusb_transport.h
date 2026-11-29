/*
 * hsusb_transport.h - The USB seam of libhardsidusb.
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

/** \file   hsusb_transport.h
 * \brief   The thin USB seam under the device logic
 *
 * Two real sides: IOKit on macOS (hsusb_transport_iokit.c), libusb on Linux
 * and Windows (hsusb_transport_libusb.c), and a mock in the tests. Nothing
 * above this header sees an IOKit or libusb type.
 *
 * Threading: one thread uses a host and the transports made from it. On
 * macOS this is a hard requirement: a claimed interface delivers its
 * completions to the run loop of the thread that claimed it. The one
 * exception is hsusb_host_list_units(), which opens nothing and may run on
 * any thread.
 *
 * Why not libusb on macOS: libusb's interface claim (1.0.28 and later)
 * calls GetEndpointPropertiesV3 on the unit's isochronous endpoints, which
 * panicked the kernel of macOS 26.3.1-26.6.2 (IOUSBHostFamily, libusb issue
 * #1762; flipSID's bring-up). The IOKit side never asks for pipe
 * properties.
 */

#ifndef HSUSB_TRANSPORT_H
#define HSUSB_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum hsusb_usb_result_e {
    HSUSB_USB_OK = 0,
    HSUSB_USB_TIMEOUT,
    HSUSB_USB_GONE,         /**< unplugged */
    HSUSB_USB_ACCESS,       /**< not permitted, or another program has it */
    HSUSB_USB_BUSY,
    HSUSB_USB_NOT_FOUND,
    HSUSB_USB_STALL,
    HSUSB_USB_ERROR
} hsusb_usb_result_t;

const char *hsusb_usb_result_name(hsusb_usb_result_t result);

/** \brief  The outcome of a bulk transfer
 *
 * \c transferred is valid whatever the result: a transfer that timed out
 * may still have moved all of its bytes (Linux usbfs, Darwin), and the
 * device logic counts that as a success.
 */
typedef struct hsusb_xfer_s {
    hsusb_usb_result_t result;
    size_t transferred;
} hsusb_xfer_t;

#define HSUSB_MAX_PORTS         7
#define HSUSB_MAX_ENDPOINTS     8
#define HSUSB_LOCATION_SIZE     32
#define HSUSB_OWNER_SIZE        128

typedef struct hsusb_endpoint_info_s {
    uint8_t address;
    uint8_t attributes;
    uint16_t max_packet_size;
} hsusb_endpoint_info_t;

/** \brief  What the system says about a unit, without opening it */
typedef struct hsusb_device_info_s {
    uint16_t vendor_id;
    uint16_t product_id;
    uint16_t bcd_device;
    uint16_t bcd_usb;
    uint8_t configurations;
    /** The bus and the chain of hub ports down to the unit. The 4U has no
     *  serial string, so this is all that tells two units apart. */
    uint8_t bus;
    uint8_t address;
    uint8_t ports[HSUSB_MAX_PORTS];
    uint8_t port_count;
    /** The first interface of the active configuration (of configuration
     *  index 0 when unconfigured); 0 when the system had none to give. */
    int has_configuration;
    uint8_t configuration_value;
    uint8_t interfaces;
    uint8_t interface_class;
    int self_powered;
    uint16_t max_power_ma;
    hsusb_endpoint_info_t endpoints[HSUSB_MAX_ENDPOINTS];
    uint8_t endpoint_count;
    /** "1-2.3": bus 1, port 2 of the root hub, port 3 of the hub there;
     *  "1" alone when the system gave no port path. Location strings differ
     *  between IOKit and libusb; each system uses one of them. */
    char location[HSUSB_LOCATION_SIZE];
} hsusb_device_info_t;

/** \brief  Fill \c location from \c bus and \c ports */
void hsusb_device_info_make_location(hsusb_device_info_t *info);

/** \brief  Whether the product id is one of the three models */
int hsusb_is_supported_product(unsigned product_id);

/** \brief  "pid 71004, flipSID" (macOS registry) -> "flipSID (pid 71004)";
 *          control characters stripped, cut at 64 characters */
void hsusb_owner_text(const char *raw, char *out, size_t size);

/* ------------------------------------------------------------------------ */
/* A transport: one unit */

typedef struct hsusb_transport_s hsusb_transport_t;

typedef struct hsusb_transport_ops_s {
    hsusb_usb_result_t (*open)(hsusb_transport_t *t);
    hsusb_usb_result_t (*get_configuration)(hsusb_transport_t *t, int *value);
    hsusb_usb_result_t (*set_configuration)(hsusb_transport_t *t, int value);
    /** Never detaches a kernel driver. */
    hsusb_usb_result_t (*claim)(hsusb_transport_t *t, int interface_number);
    hsusb_xfer_t (*bulk_out)(hsusb_transport_t *t, uint8_t endpoint,
                             const uint8_t *data, size_t size, unsigned timeout_ms);
    hsusb_xfer_t (*bulk_in)(hsusb_transport_t *t, uint8_t endpoint,
                            uint8_t *data, size_t size, unsigned timeout_ms);
    /** Safe when nothing is open; the transport can be opened again. */
    void (*close)(hsusb_transport_t *t);
    /** After an open refused with HSUSB_USB_ACCESS: who has the unit, as
     *  hsusb_owner_text() makes it, or "" when the system can't say. May be
     *  NULL. */
    void (*exclusive_owner)(hsusb_transport_t *t, char *out, size_t size);
    void (*destroy)(hsusb_transport_t *t);
} hsusb_transport_ops_t;

/** \brief  The base of every transport; a backend embeds it first */
struct hsusb_transport_s {
    const hsusb_transport_ops_t *ops;
    hsusb_device_info_t info;   /**< the unit this transport was made for */
};

/* ------------------------------------------------------------------------ */
/* A host: the system's USB, for finding units */

typedef struct hsusb_host_s hsusb_host_t;

/** \brief  Why a unit plugged in can't be used (Windows) */
typedef enum hsusb_unusable_reason_e {
    HSUSB_UNUSABLE_NO_DRIVER = 1,   /**< no WinUSB bound (no driver, or the vendor's) */
    HSUSB_UNUSABLE_NO_BANDWIDTH     /**< WinUSB failed to start for lack of bandwidth */
} hsusb_unusable_reason_t;

typedef struct hsusb_unusable_unit_s {
    uint16_t product_id;
    hsusb_unusable_reason_t reason;
} hsusb_unusable_unit_t;

/** \brief  Make the host (libusb: a context; IOKit: nothing much)
 *
 * \param[out]  error   why it failed, when it returns NULL
 */
hsusb_host_t *hsusb_host_create(char *error, size_t error_size);

/** \brief  A host only for hsusb_host_list_units(): on Windows it skips
 *          raising libusb's completion thread (which takes up to 200 ms and
 *          matters only for transfers). The same as hsusb_host_create()
 *          elsewhere. */
hsusb_host_t *hsusb_host_create_for_listing(char *error, size_t error_size);

void hsusb_host_destroy(hsusb_host_t *host);

/** \brief  The HardSID units plugged in, in the system's order
 *
 * Opens nothing and sends no request to a unit. Safe on any thread.
 *
 * \return  the number found (it may exceed \a max; only \a max are filled),
 *          or -1 on an error
 */
int hsusb_host_list_units(hsusb_host_t *host, hsusb_device_info_t *out, int max);

/** \brief  A transport for the unit at \a location (NULL or "" or "auto":
 *          the first supported unit found)
 *
 * \return  NULL when no such unit is plugged in
 */
hsusb_transport_t *hsusb_host_transport(hsusb_host_t *host, const char *location);

/** \brief  Units plugged in that the host can't open, and why (Windows;
 *          0 elsewhere)
 */
int hsusb_host_unusable_units(hsusb_host_t *host, hsusb_unusable_unit_t *out, int max);

/** \brief  The names of USB audio devices on the host controller of a
 *          started HardSID (Windows; a dropout warning). Names are separated
 *          by "; ". Returns the number found.
 */
int hsusb_host_audio_beside(hsusb_host_t *host, char *out, size_t size);

/** \brief  A line for the log about the host ("libusb 1.0.27.11882",
 *          "IOKit") and anything it did (thread priority raises) */
void hsusb_host_describe(hsusb_host_t *host, char *out, size_t size);

#ifdef __cplusplus
}
#endif

#endif
