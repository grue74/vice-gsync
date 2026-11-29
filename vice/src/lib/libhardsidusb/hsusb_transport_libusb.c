/*
 * hsusb_transport_libusb.c - The libusb host and transport of libhardsidusb (Linux, Windows).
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

/** \file   hsusb_transport_libusb.c
 * \brief   hsusb_transport.h over libusb: the only file that includes libusb.h
 *
 * Synchronous transfers on the caller's thread, each with a timeout. There
 * is no asynchronous path; the "completion thread" exists only inside
 * libusb on Windows (hsusb_windows.h says why it matters).
 *
 * Never compiled for macOS: libusb's interface claim (1.0.28 and later)
 * asks for the properties of the unit's isochronous endpoints, which
 * panicked the kernel of macOS 26 with a 4U (hsusb_transport.h). macOS has
 * hsusb_transport_iokit.c.
 *
 * Works with libusb 1.0.21 and later (the system's libusb: Ubuntu 22.04
 * has 1.0.25, Debian 12 1.0.26). libusb_init_context() is used when the
 * header has it (1.0.27 and later), libusb_init() otherwise.
 *
 * What the comments say about libusb's behaviour was read in its source,
 * not measured. No hotplug: VICE lists the units again every 2 seconds,
 * and stock libusb has no hotplug on Windows anyway.
 */

#if !defined(__APPLE__)

/* libusb.h includes <windows.h>, whose min and max macros are not wanted.
 * Not WIN32_LEAN_AND_MEAN: libusb.h's prototypes need struct timeval, which
 * MSVC has only from the winsock.h that the full <windows.h> includes. So
 * libusb.h comes before the library's own headers, one of which includes
 * <windows.h> lean. */
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <libusb.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "hsusb_platform.h"
#include "hsusb_protocol.h"
#include "hsusb_transport.h"
#include "hsusb_windows.h"

#if defined(LIBUSB_API_VERSION) && LIBUSB_API_VERSION >= 0x0100010A
# define HSUSB_HAVE_LIBUSB_INIT_CONTEXT 1
#else
# define HSUSB_HAVE_LIBUSB_INIT_CONTEXT 0
#endif

/** How long the completion thread of libusb gets to reach its wait (ms) */
#define HSUSB_RAISE_PATIENCE_MS 200

struct hsusb_host_s {
    libusb_context *context;
    /** Windows: how many threads of libusb were raised; -1 elsewhere */
    int raised;
};

typedef struct hsusb_libusb_transport_s {
    hsusb_transport_t base;     /**< must be first */
    libusb_context *context;
    /** The unit's location; "" for the first supported unit */
    char location[HSUSB_LOCATION_SIZE];
    libusb_device_handle *handle;
    int claimed;                /**< the claimed interface, or -1 */
} hsusb_libusb_transport_t;


static hsusb_usb_result_t from_libusb(int code)
{
    switch (code) {
        case LIBUSB_SUCCESS:
            return HSUSB_USB_OK;
        case LIBUSB_ERROR_TIMEOUT:
            return HSUSB_USB_TIMEOUT;
        case LIBUSB_ERROR_NO_DEVICE:
            return HSUSB_USB_GONE;
        case LIBUSB_ERROR_ACCESS:
            return HSUSB_USB_ACCESS;
        case LIBUSB_ERROR_BUSY:
            return HSUSB_USB_BUSY;
        case LIBUSB_ERROR_NOT_FOUND:
            return HSUSB_USB_NOT_FOUND;
        case LIBUSB_ERROR_PIPE:
            return HSUSB_USB_STALL;
        default:
            return HSUSB_USB_ERROR;
    }
}

/* libusb reads 0 as "no timeout", which nothing here may ask for. */
static unsigned int bounded_timeout(unsigned int timeout_ms)
{
    return timeout_ms > 0 ? timeout_ms : 1;
}

/** \brief  Describe a device of the HardSID family
 *
 * Whether a device is of the HardSID family comes from the copy of the
 * device descriptor that libusb made when it found the device. Everything
 * else on the bus is left alone: nothing more is read of it.
 *
 * The configuration descriptor comes from the operating system's cache
 * (Linux: sysfs), so nothing in here sends a request to the device. No
 * string descriptor is read (that needs the device open) and no BOS
 * descriptor ever (it would stall on this bcdUSB 2.00 device).
 *
 * \return  1 when \a device is a HardSID (any product id) and \a info was
 *          filled, 0 otherwise
 */
static int describe(libusb_device *device, hsusb_device_info_t *info)
{
    struct libusb_device_descriptor descriptor;
    struct libusb_config_descriptor *config = NULL;
    int ports;

    memset(&descriptor, 0, sizeof(descriptor));
    if (libusb_get_device_descriptor(device, &descriptor) != LIBUSB_SUCCESS
            || descriptor.idVendor != HSUSB_VENDOR_ID) {
        return 0;
    }
    memset(info, 0, sizeof(*info));
    info->vendor_id = descriptor.idVendor;
    info->product_id = descriptor.idProduct;
    info->bcd_device = descriptor.bcdDevice;
    info->bcd_usb = descriptor.bcdUSB;
    info->configurations = descriptor.bNumConfigurations;
    info->bus = libusb_get_bus_number(device);
    info->address = libusb_get_device_address(device);
    ports = libusb_get_port_numbers(device, info->ports, HSUSB_MAX_PORTS);
    info->port_count = ports > 0 ? (uint8_t)ports : 0;
    hsusb_device_info_make_location(info);

    if (libusb_get_active_config_descriptor(device, &config) != LIBUSB_SUCCESS) {
        /* Unconfigured: the first configuration says what it will look like. */
        config = NULL;
        if (libusb_get_config_descriptor(device, 0, &config) != LIBUSB_SUCCESS) {
            config = NULL;
        }
    }
    if (config != NULL) {
        info->has_configuration = 1;
        info->configuration_value = config->bConfigurationValue;
        info->interfaces = config->bNumInterfaces;
        info->self_powered = (config->bmAttributes & 0x40) != 0;
        /* In 2 mA units below super speed, which is all a HardSID is. */
        info->max_power_ma = (uint16_t)(config->MaxPower * 2);
        if (config->bNumInterfaces > 0 && config->interface[0].num_altsetting > 0) {
            const struct libusb_interface_descriptor *first =
                &config->interface[0].altsetting[0];
            int count = first->bNumEndpoints;
            int i;

            if (count > HSUSB_MAX_ENDPOINTS) {
                count = HSUSB_MAX_ENDPOINTS;
            }
            info->interface_class = first->bInterfaceClass;
            for (i = 0; i < count; i++) {
                info->endpoints[i].address = first->endpoint[i].bEndpointAddress;
                info->endpoints[i].attributes = first->endpoint[i].bmAttributes;
                info->endpoints[i].max_packet_size = first->endpoint[i].wMaxPacketSize;
            }
            info->endpoint_count = (uint8_t)count;
        }
        libusb_free_config_descriptor(config);
    }
    return 1;
}

/** \brief  Whether a unit is the one asked for (\a location "" = any) */
static int matches(const hsusb_device_info_t *info, const char *location)
{
    if (!hsusb_is_supported_product(info->product_id)) {
        return 0;
    }
    return location[0] == '\0' || strcmp(info->location, location) == 0;
}

/** \brief  Find the unit asked for; fills \a info
 *
 * \return  HSUSB_USB_OK, HSUSB_USB_NOT_FOUND, or the list's error; with
 *          \a open_handle, the result of libusb_open() on the unit
 */
static hsusb_usb_result_t find_unit(libusb_context *context, const char *location,
                                    hsusb_device_info_t *info,
                                    libusb_device_handle **open_handle)
{
    libusb_device **devices = NULL;
    hsusb_usb_result_t result = HSUSB_USB_NOT_FOUND;
    ssize_t count;
    ssize_t i;

    count = libusb_get_device_list(context, &devices);
    if (count < 0) {
        return from_libusb((int)count);
    }
    for (i = 0; i < count; i++) {
        hsusb_device_info_t found;

        if (!describe(devices[i], &found) || !matches(&found, location)) {
            continue;
        }
        *info = found;
        result = HSUSB_USB_OK;
        if (open_handle != NULL) {
            /* Succeeds while another program holds the unit: that shows at
             * the claim (ACCESS, or BUSY on Linux). Never followed by a
             * kernel-driver detach. */
            result = from_libusb(libusb_open(devices[i], open_handle));
            if (result != HSUSB_USB_OK) {
                *open_handle = NULL;
            }
        }
        break;
    }
    libusb_free_device_list(devices, 1);
    return result;
}

/* ------------------------------------------------------------------------ */
/* The transport */

static void transport_close(hsusb_transport_t *t)
{
    hsusb_libusb_transport_t *self = (hsusb_libusb_transport_t *)t;

    if (self->handle == NULL) {
        return;
    }
    if (self->claimed >= 0) {
        /* Fails when the unit is gone, which changes nothing here. */
        libusb_release_interface(self->handle, self->claimed);
        self->claimed = -1;
    }
    libusb_close(self->handle);
    self->handle = NULL;
#ifdef _WIN32
    hsusb_fine_timer_end();
#endif
}

static hsusb_usb_result_t transport_open(hsusb_transport_t *t)
{
    hsusb_libusb_transport_t *self = (hsusb_libusb_transport_t *)t;
    hsusb_device_info_t info;
    hsusb_usb_result_t result;

    transport_close(t);
    result = find_unit(self->context, self->location, &info, &self->handle);
    if (result == HSUSB_USB_OK) {
        self->base.info = info;
#ifdef _WIN32
        /* 1 ms timer, also while minimised (flipSID #361) */
        hsusb_fine_timer_begin();
#endif
    }
    return result;
}

static hsusb_usb_result_t transport_get_configuration(hsusb_transport_t *t, int *value)
{
    hsusb_libusb_transport_t *self = (hsusb_libusb_transport_t *)t;

    if (self->handle == NULL) {
        return HSUSB_USB_GONE;
    }
    return from_libusb(libusb_get_configuration(self->handle, value));
}

static hsusb_usb_result_t transport_set_configuration(hsusb_transport_t *t, int value)
{
    hsusb_libusb_transport_t *self = (hsusb_libusb_transport_t *)t;

    if (self->handle == NULL) {
        return HSUSB_USB_GONE;
    }
    return from_libusb(libusb_set_configuration(self->handle, value));
}

/* Never libusb_detach_kernel_driver() and never auto-detach (off by
 * default in libusb): a driver bound to the unit is someone else's. */
static hsusb_usb_result_t transport_claim(hsusb_transport_t *t, int interface_number)
{
    hsusb_libusb_transport_t *self = (hsusb_libusb_transport_t *)t;
    hsusb_usb_result_t result;

    if (self->handle == NULL) {
        return HSUSB_USB_GONE;
    }
    result = from_libusb(libusb_claim_interface(self->handle, interface_number));
    if (result == HSUSB_USB_OK) {
        self->claimed = interface_number;
    }
    return result;
}

/* transferred is returned whatever the result: on Linux a transfer
 * cancelled on its timeout can still have completed in full. */
static hsusb_xfer_t transfer(hsusb_libusb_transport_t *self, uint8_t endpoint,
                             unsigned char *data, size_t size, unsigned int timeout_ms)
{
    hsusb_xfer_t xfer;
    int transferred = 0;
    int code;

    xfer.transferred = 0;
    if (self->handle == NULL) {
        xfer.result = HSUSB_USB_GONE;
        return xfer;
    }
    if (size > (size_t)INT_MAX) {
        xfer.result = HSUSB_USB_ERROR;
        return xfer;
    }
    code = libusb_bulk_transfer(self->handle, endpoint, data, (int)size, &transferred,
                                bounded_timeout(timeout_ms));
    xfer.result = from_libusb(code);
    xfer.transferred = transferred > 0 ? (size_t)transferred : 0;
    return xfer;
}

static hsusb_xfer_t transport_bulk_out(hsusb_transport_t *t, uint8_t endpoint,
                                       const uint8_t *data, size_t size,
                                       unsigned int timeout_ms)
{
    /* libusb's buffer parameter isn't const, but an OUT transfer only reads
     * it. */
    return transfer((hsusb_libusb_transport_t *)t, endpoint, (unsigned char *)data, size,
                    timeout_ms);
}

static hsusb_xfer_t transport_bulk_in(hsusb_transport_t *t, uint8_t endpoint,
                                      uint8_t *data, size_t size, unsigned int timeout_ms)
{
    return transfer((hsusb_libusb_transport_t *)t, endpoint, data, size, timeout_ms);
}

/* libusb can't say who holds a unit. */
static void transport_exclusive_owner(hsusb_transport_t *t, char *out, size_t size)
{
    (void)t;
    if (out != NULL && size > 0) {
        out[0] = '\0';
    }
}

static void transport_destroy(hsusb_transport_t *t)
{
    if (t == NULL) {
        return;
    }
    transport_close(t);
    free(t);
}

static const hsusb_transport_ops_t libusb_transport_ops = {
    transport_open,
    transport_get_configuration,
    transport_set_configuration,
    transport_claim,
    transport_bulk_out,
    transport_bulk_in,
    transport_close,
    transport_exclusive_owner,
    transport_destroy
};

/* ------------------------------------------------------------------------ */
/* The host */

static hsusb_host_t *host_create(char *error, size_t error_size, int raise);

hsusb_host_t *hsusb_host_create(char *error, size_t error_size)
{
    return host_create(error, error_size, 1);
}

hsusb_host_t *hsusb_host_create_for_listing(char *error, size_t error_size)
{
    return host_create(error, error_size, 0);
}

static hsusb_host_t *host_create(char *error, size_t error_size, int raise)
{
    hsusb_host_t *host;
    libusb_context *context = NULL;
    char scratch[64];
    int code;
#ifdef _WIN32
    hsusb_win_threads_t before;
#endif

    if (error == NULL || error_size == 0) {
        error = scratch;
        error_size = sizeof(scratch);
    }
    error[0] = '\0';
    host = malloc(sizeof(*host));
    if (host == NULL) {
        hsusb_format(error, error_size, "libusb: out of memory");
        return NULL;
    }
#ifdef _WIN32
    hsusb_win_thread_snapshot(&before);
#endif
    /* No options: device discovery stays on, and libusb logs only what
     * LIBUSB_DEBUG asks for. */
#if HSUSB_HAVE_LIBUSB_INIT_CONTEXT
    code = libusb_init_context(&context, NULL, 0);
#else
    code = libusb_init(&context);
#endif
    if (code != LIBUSB_SUCCESS) {
        hsusb_format(error, error_size, "libusb: %s", libusb_error_name(code));
        free(host);
        return NULL;
    }
    host->context = context;
#ifdef _WIN32
    /* Its completion thread, which every transfer waits for
     * (hsusb_windows.h says why). */
    host->raised = raise ? hsusb_win_raise_new_completion_threads(&before, HSUSB_RAISE_PATIENCE_MS)
                         : -1;
#else
    (void)raise;
    host->raised = -1;
#endif
    return host;
}

void hsusb_host_destroy(hsusb_host_t *host)
{
    if (host == NULL) {
        return;
    }
    libusb_exit(host->context);
    free(host);
}

int hsusb_host_list_units(hsusb_host_t *host, hsusb_device_info_t *out, int max)
{
    libusb_device **devices = NULL;
    ssize_t count;
    ssize_t i;
    int found = 0;

    if (host == NULL) {
        return -1;
    }
    count = libusb_get_device_list(host->context, &devices);
    if (count < 0) {
        return -1;
    }
    for (i = 0; i < count; i++) {
        hsusb_device_info_t info;

        if (describe(devices[i], &info)) {
            if (out != NULL && found < max) {
                out[found] = info;
            }
            found++;
        }
    }
    libusb_free_device_list(devices, 1);
    return found;
}

hsusb_transport_t *hsusb_host_transport(hsusb_host_t *host, const char *location)
{
    hsusb_libusb_transport_t *self;
    hsusb_device_info_t info;

    if (host == NULL) {
        return NULL;
    }
    if (location == NULL || strcmp(location, "auto") == 0) {
        location = "";
    }
    if (strlen(location) >= HSUSB_LOCATION_SIZE) {
        return NULL;
    }
    if (find_unit(host->context, location, &info, NULL) != HSUSB_USB_OK) {
        return NULL;
    }
    self = malloc(sizeof(*self));
    if (self == NULL) {
        return NULL;
    }
    memset(self, 0, sizeof(*self));
    self->base.ops = &libusb_transport_ops;
    self->base.info = info;
    self->context = host->context;
    /* As asked: "" stays the first supported unit at every open. */
    strcpy(self->location, location);
    self->handle = NULL;
    self->claimed = -1;
    return &self->base;
}

int hsusb_host_unusable_units(hsusb_host_t *host, hsusb_unusable_unit_t *out, int max)
{
    (void)host;
#ifdef _WIN32
    return hsusb_win_unusable_units(out, max);
#else
    (void)out;
    (void)max;
    return 0;
#endif
}

int hsusb_host_audio_beside(hsusb_host_t *host, char *out, size_t size)
{
    (void)host;
#ifdef _WIN32
    return hsusb_win_audio_beside(out, size);
#else
    if (out != NULL && size > 0) {
        out[0] = '\0';
    }
    return 0;
#endif
}

void hsusb_host_describe(hsusb_host_t *host, char *out, size_t size)
{
    const struct libusb_version *version = libusb_get_version();
    char text[64];

    if (out == NULL || size == 0) {
        return;
    }
    hsusb_format(text, sizeof(text), "libusb %u.%u.%u.%u%s",
                 (unsigned int)version->major, (unsigned int)version->minor,
                 (unsigned int)version->micro, (unsigned int)version->nano,
                 version->rc != NULL ? version->rc : "");
    if (host == NULL || host->raised < 0) {
        hsusb_format(out, size, "%s", text);
    } else if (host->raised == 1) {
        hsusb_format(out, size, "%s, libusb's completion thread at TIME_CRITICAL", text);
    } else if (host->raised == 0) {
        hsusb_format(out, size, "%s, libusb's completion thread not found", text);
    } else {
        hsusb_format(out, size,
                     "%s, %d threads of libusb raised to TIME_CRITICAL, where 1 was expected",
                     text, host->raised);
    }
}

#else

/* ISO C wants something in every translation unit. */
typedef int hsusb_transport_libusb_unused_t;

#endif /* !__APPLE__ */
