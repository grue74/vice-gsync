/*
 * hsusb_transport_iokit.c - The macOS side of the USB seam: IOKit's IOUSBLib, no libusb.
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

/** \file   hsusb_transport_iokit.c
 * \brief   The macOS side of the USB seam: IOKit's IOUSBLib directly
 *
 * Why not libusb here: on macOS 26.6.2 libusb 1.0.30's interface claim
 * panicked the kernel with a HardSID 4U (flipSID docs/hardsid-usb.md, "The
 * claim panics macOS"). libusb lists every endpoint of an interface when it
 * claims it, through GetPipePropertiesV3 and GetEndpointPropertiesV3, and the
 * second call took IOUSBHostFamily down (libusb issue #1762: a full-speed
 * device with an isochronous endpoint, the 4U's 0x83, makes the kernel read a
 * SuperSpeed companion descriptor that isn't there). This transport asks
 * IOKit nothing about a pipe: the pipe numbers come from the order of the
 * endpoint descriptors in the cached configuration descriptor (pipe 1 is the
 * first endpoint), which held on the unit (flipSID
 * docs/hardsid-bringup-log.md, run 3). Keep it that way: no
 * GetPipeProperties, GetPipePropertiesV3, GetEndpointProperties or
 * GetEndpointPropertiesV3 call may be added here.
 *
 * Transfers are asynchronous underneath (WritePipeAsyncTO, ReadPipeAsyncTO)
 * and waited for on the calling thread's run loop in a private mode, because
 * only the completion callback says how many bytes a transfer that timed out
 * did move, which the partial-send rule needs. The kernel enforces the
 * timeouts.
 *
 * Threading: the claim attaches the interface's event source to the run loop
 * of the thread that claims. Every call on a transport (open, configuration,
 * claim, transfers, close) must come from that one thread: a transfer waited
 * for on another thread's run loop never sees its completion. Only
 * hsusb_host_list_units() may run on any thread; it opens nothing.
 *
 * Unlike flipSID there are no hotplug notifications and no run loop timer
 * here: VICE lists the units again every 2 s instead.
 *
 * Ported from flipSID src/hardsid/transport_iokit.cpp.
 */

#ifdef __APPLE__

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>

#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hsusb_protocol.h"
#include "hsusb_transport.h"

/* A run loop mode of our own: waiting in it runs our sources and nobody
 * else's. */
#define RUN_LOOP_MODE   CFSTR("net.sf.vice.libhardsidusb")

/* IOKit's default port. kIOMainPortDefault is the name for it from macOS 12
 * on and kIOMasterPortDefault is deprecated there; both are MACH_PORT_NULL,
 * and this builds for 11 too. */
#define DEFAULT_PORT    MACH_PORT_NULL

/* How much longer than its own timeout a transfer is waited for before the
 * pipe is aborted by hand; the kernel's timeout should always come first. */
#define ABORT_GRACE_MS  1000u

/* How long one turn of the run loop waits for a completion, in seconds. */
#define WAIT_SLICE_S    0.25

/* ------------------------------------------------------------------------ */
/* The journal */

/* A crash trail for bring-ups: with HSUSB_USB_JOURNAL set to a file path,
 * every IOKit call that reaches the unit writes a line there before it is
 * made and another after, each forced to the disk (F_FULLFSYNC; fsync()
 * alone leaves it in the drive's cache on macOS). After a kernel panic the
 * last "BEGIN" without an "END" names the call. Unset, which is the normal
 * case, this does nothing: it must never be set while playing, since a full
 * sync takes milliseconds (it made a tune run 18 % slow in flipSID). */
static int journal_fd(void)
{
    /* -2: not looked at yet. Only the transport's one thread journals. */
    static int fd = -2;

    if (fd == -2) {
        const char *path = getenv("HSUSB_USB_JOURNAL");
        fd = (path != NULL && *path != '\0')
             ? open(path, O_WRONLY | O_CREAT | O_APPEND, 0644) : -1;
    }
    return fd;
}

static void journal(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void journal(const char *format, ...)
{
    char text[256];
    struct timespec now;
    struct tm local;
    size_t used;
    int n;
    va_list args;
    int fd = journal_fd();

    if (fd < 0) {
        return;
    }
    clock_gettime(CLOCK_REALTIME, &now);
    localtime_r(&now.tv_sec, &local);
    used = strftime(text, sizeof text, "%H:%M:%S", &local);
    n = snprintf(text + used, sizeof text - used, ".%03ld  ", now.tv_nsec / 1000000);
    if (n > 0) {
        used += (size_t)n;
    }
    if (used < sizeof text - 1) {
        va_start(args, format);
        n = vsnprintf(text + used, sizeof text - used - 1, format, args);
        va_end(args);
        if (n > 0) {
            used += (size_t)n;
        }
    }
    if (used > sizeof text - 2) {
        used = sizeof text - 2;
    }
    text[used++] = '\n';
    if (write(fd, text, used) < 0) {
        return;
    }
    if (fcntl(fd, F_FULLFSYNC) != 0) {
        fsync(fd);
    }
}

/* ------------------------------------------------------------------------ */
/* Registry and descriptors */

static hsusb_usb_result_t from_io_return(IOReturn result)
{
    switch (result) {
        case kIOReturnSuccess:
        case kIOReturnUnderrun:     /* a short read is a read */
            return HSUSB_USB_OK;
        case kIOUSBTransactionTimeout:
        case kIOReturnTimeout:
            return HSUSB_USB_TIMEOUT;
        case kIOReturnNoDevice:
        case kIOReturnNotAttached:
        case kIOReturnOffline:
            return HSUSB_USB_GONE;
        case kIOReturnExclusiveAccess:
        case kIOReturnNotPermitted:
        case kIOReturnNotPrivileged:
            return HSUSB_USB_ACCESS;
        case kIOUSBPipeStalled:
            return HSUSB_USB_STALL;
        case kIOUSBUnknownPipeErr:
            return HSUSB_USB_NOT_FOUND;
        default:
            return HSUSB_USB_ERROR;
    }
}

/* Every USB device. A dictionary with idVendor alone matches nothing: IOKit's
 * USB matching takes the vendor id only together with a product id or a
 * class, and we want the whole family, so the vendor is checked on each
 * service instead (is_hardsid()). */
static io_iterator_t match_usb_devices(void)
{
    io_iterator_t iterator = IO_OBJECT_NULL;
    CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");

    if (match == NULL) {
        return IO_OBJECT_NULL;
    }
    /* Consumes match. */
    if (IOServiceGetMatchingServices(DEFAULT_PORT, match, &iterator) != kIOReturnSuccess) {
        return IO_OBJECT_NULL;
    }
    return iterator;
}

/* The device interface for a service; NULL when IOKit gives none. Makes a
 * user client, but opens nothing and sends nothing to the device. */
static IOUSBDeviceInterface182 **device_interface(io_service_t service)
{
    IOCFPlugInInterface **plugin = NULL;
    IOUSBDeviceInterface182 **device = NULL;
    SInt32 score = 0;

    if (IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID,
                                          kIOCFPlugInInterfaceID, &plugin, &score)
            != kIOReturnSuccess
        || plugin == NULL) {
        return NULL;
    }
    (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID182),
                              (LPVOID *)&device);
    (*plugin)->Release(plugin);
    return device;
}

static int registry_number(io_service_t service, CFStringRef key, SInt32 *value)
{
    int ok;
    CFTypeRef property = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);

    if (property == NULL) {
        return 0;
    }
    ok = CFGetTypeID(property) == CFNumberGetTypeID()
         && CFNumberGetValue((CFNumberRef)property, kCFNumberSInt32Type, value);
    CFRelease(property);
    return ok;
}

/* Who has the device open, as the registry entry says ("pid 71004, flipSID");
 * "" when nobody has, or the property isn't there. A registry read: nothing
 * goes to the device. Seen for another flipSID holding the unit (flipSID
 * bring-up run 23); other holders weren't. */
static void registry_owner(io_service_t service, char *out, size_t size)
{
    CFTypeRef property;

    out[0] = '\0';
    property = IORegistryEntryCreateCFProperty(service, CFSTR("UsbExclusiveOwner"),
                                               kCFAllocatorDefault, 0);
    if (property == NULL) {
        return;
    }
    if (CFGetTypeID(property) == CFStringGetTypeID()) {
        if (!CFStringGetCString((CFStringRef)property, out, (CFIndex)size,
                                kCFStringEncodingUTF8)) {
            out[0] = '\0';
        }
    }
    CFRelease(property);
}

/* From the registry, so that no plug-in is made for the other devices on the
 * bus. */
static int is_hardsid(io_service_t service)
{
    SInt32 vendor = 0;

    return registry_number(service, CFSTR("idVendor"), &vendor) && vendor == HSUSB_VENDOR_ID;
}

/* The location id is the bus in its top byte and one hub port per nibble
 * below it, root first: 0x00120000 is bus 0, port 1, then port 2 of the hub
 * there. */
static void set_location(hsusb_device_info_t *info, UInt32 location)
{
    int shift;

    info->bus = (uint8_t)(location >> 24);
    info->port_count = 0;
    for (shift = 20; shift >= 0 && info->port_count < HSUSB_MAX_PORTS; shift -= 4) {
        uint8_t port = (uint8_t)((location >> shift) & 0x0F);
        if (port == 0) {
            break;
        }
        info->ports[info->port_count++] = port;
    }
    hsusb_device_info_make_location(info);
}

/* Fills info from what IOKit already holds: registry properties and the
 * cached configuration descriptor. No open and no request to the device. */
static int describe(io_service_t service, IOUSBDeviceInterface182 **device,
                    hsusb_device_info_t *info)
{
    UInt16 vendor = 0;
    UInt16 product = 0;
    UInt16 release = 0;
    SInt32 number = 0;
    UInt8 byte = 0;
    USBDeviceAddress address = 0;
    UInt32 location = 0;
    IOUSBConfigurationDescriptorPtr config = NULL;
    const uint8_t *bytes;
    size_t total;
    size_t at;
    int in_first_interface = 0;
    int seen_interface = 0;

    memset(info, 0, sizeof *info);
    if ((*device)->GetDeviceVendor(device, &vendor) != kIOReturnSuccess
        || (*device)->GetDeviceProduct(device, &product) != kIOReturnSuccess
        || vendor != HSUSB_VENDOR_ID) {
        return 0;
    }
    (*device)->GetDeviceReleaseNumber(device, &release);
    info->vendor_id = vendor;
    info->product_id = product;
    info->bcd_device = release;
    if (registry_number(service, CFSTR("bcdUSB"), &number)) {
        info->bcd_usb = (uint16_t)number;
    }
    if ((*device)->GetNumberOfConfigurations(device, &byte) == kIOReturnSuccess) {
        info->configurations = byte;
    }
    if ((*device)->GetDeviceAddress(device, &address) == kIOReturnSuccess) {
        info->address = (uint8_t)address;
    }
    if ((*device)->GetLocationID(device, &location) == kIOReturnSuccess) {
        set_location(info, location);
    } else {
        hsusb_device_info_make_location(info);
    }

    if ((*device)->GetConfigurationDescriptorPtr(device, 0, &config) != kIOReturnSuccess
        || config == NULL) {
        return 1;
    }
    bytes = (const uint8_t *)config;
    total = (size_t)(bytes[2] | (bytes[3] << 8));
    info->has_configuration = 1;
    info->interfaces = bytes[4];
    info->configuration_value = bytes[5];
    info->self_powered = (bytes[7] & 0x40) != 0;
    info->max_power_ma = (uint16_t)(bytes[8] * 2);
    for (at = 0; at + 2 <= total && bytes[at] >= 2; at += bytes[at]) {
        uint8_t type = bytes[at + 1];
        if (type == kUSBInterfaceDesc && at + 9 <= total) {
            /* Only the first interface descriptor (interface 0, alternate 0). */
            in_first_interface = !seen_interface;
            if (in_first_interface) {
                info->interface_class = bytes[at + 5];
            }
            seen_interface = 1;
        } else if (type == kUSBEndpointDesc && at + 7 <= total && in_first_interface
                   && info->endpoint_count < HSUSB_MAX_ENDPOINTS) {
            hsusb_endpoint_info_t *endpoint = &info->endpoints[info->endpoint_count++];
            endpoint->address = bytes[at + 2];
            endpoint->attributes = bytes[at + 3];
            endpoint->max_packet_size = (uint16_t)(bytes[at + 4] | (bytes[at + 5] << 8));
        }
    }
    return 1;
}

/* Whether location asks for any unit: NULL, "" or "auto". */
static int is_any_location(const char *location)
{
    return location == NULL || *location == '\0' || strcmp(location, "auto") == 0;
}

/* ------------------------------------------------------------------------ */
/* The transport */

typedef struct iokit_transport_s {
    hsusb_transport_t base;     /* first */
    /** The unit's location, or "" for the first supported unit found */
    char location[HSUSB_LOCATION_SIZE];
    /** The registry's owner text at the last open that was refused */
    char owner[HSUSB_OWNER_SIZE];
    IOUSBDeviceInterface182 **device;
    IOUSBInterfaceInterface190 **interface;
    CFRunLoopSourceRef source;
    CFRunLoopRef run_loop;
    uint8_t pipes[HSUSB_MAX_ENDPOINTS];
    size_t pipe_count;
} iokit_transport_t;

/* What a completion callback leaves for the waiting thread. */
typedef struct completion_s {
    int done;
    IOReturn result;
    size_t transferred;
} completion_t;

static void on_transfer_done(void *context, IOReturn result, void *transferred)
{
    completion_t *completion = context;

    completion->result = result;
    completion->transferred = (size_t)(uintptr_t)transferred;
    completion->done = 1;
    CFRunLoopStop(CFRunLoopGetCurrent());
}

static void release_interface(iokit_transport_t *t)
{
    if (t->source != NULL) {
        if (t->run_loop != NULL) {
            CFRunLoopRemoveSource(t->run_loop, t->source, RUN_LOOP_MODE);
        }
        /* Owned by the interface: not ours to release. */
        t->source = NULL;
    }
    if (t->run_loop != NULL) {
        CFRelease(t->run_loop);
        t->run_loop = NULL;
    }
    if (t->interface != NULL) {
        journal("BEGIN USBInterfaceClose");
        (*t->interface)->USBInterfaceClose(t->interface);
        journal("END   USBInterfaceClose");
        (*t->interface)->Release(t->interface);
        t->interface = NULL;
    }
    t->pipe_count = 0;
}

static void iokit_close(hsusb_transport_t *base)
{
    iokit_transport_t *t = (iokit_transport_t *)base;

    release_interface(t);
    if (t->device != NULL) {
        journal("BEGIN USBDeviceClose");
        (*t->device)->USBDeviceClose(t->device);
        journal("END   USBDeviceClose");
        (*t->device)->Release(t->device);
        t->device = NULL;
    }
}

static hsusb_usb_result_t iokit_open(hsusb_transport_t *base)
{
    iokit_transport_t *t = (iokit_transport_t *)base;
    hsusb_usb_result_t result = HSUSB_USB_NOT_FOUND;
    io_iterator_t iterator;
    io_service_t service;

    iokit_close(base);
    t->owner[0] = '\0';
    iterator = match_usb_devices();
    if (iterator == IO_OBJECT_NULL) {
        return HSUSB_USB_NOT_FOUND;
    }
    while ((service = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        IOUSBDeviceInterface182 **device = is_hardsid(service) ? device_interface(service) : NULL;
        hsusb_device_info_t info;
        char owner[HSUSB_OWNER_SIZE];
        int wanted;
        IOReturn kr;

        wanted = device != NULL && describe(service, device, &info)
                 && hsusb_is_supported_product(info.product_id)
                 && (t->location[0] == '\0' || strcmp(info.location, t->location) == 0);
        /* Before the open, which makes us the owner: who has it now, for a
         * refusal. */
        owner[0] = '\0';
        if (wanted) {
            registry_owner(service, owner, sizeof owner);
        }
        IOObjectRelease(service);
        if (!wanted) {
            if (device != NULL) {
                (*device)->Release(device);
            }
            continue;
        }
        /* USBDeviceOpen, not USBDeviceOpenSeize. It succeeds while other
         * programs hold device user clients (browsers do, for every device):
         * only another open is refused, with kIOReturnExclusiveAccess. */
        journal("BEGIN USBDeviceOpen (%s)", info.location);
        kr = (*device)->USBDeviceOpen(device);
        journal("END   USBDeviceOpen -> 0x%08x", (unsigned)kr);
        result = from_io_return(kr);
        if (result == HSUSB_USB_OK) {
            t->device = device;
            t->base.info = info;
        } else {
            (*device)->Release(device);
            memcpy(t->owner, owner, sizeof t->owner);
        }
        break;
    }
    IOObjectRelease(iterator);
    return result;
}

static hsusb_usb_result_t iokit_get_configuration(hsusb_transport_t *base, int *value)
{
    iokit_transport_t *t = (iokit_transport_t *)base;
    UInt8 current = 0;
    IOReturn kr;

    if (t->device == NULL) {
        return HSUSB_USB_GONE;
    }
    /* A cached value: no request goes to the unit. */
    journal("BEGIN GetConfiguration");
    kr = (*t->device)->GetConfiguration(t->device, &current);
    journal("END   GetConfiguration -> 0x%08x, value %u", (unsigned)kr, (unsigned)current);
    *value = current;
    return from_io_return(kr);
}

static hsusb_usb_result_t iokit_set_configuration(hsusb_transport_t *base, int value)
{
    iokit_transport_t *t = (iokit_transport_t *)base;
    IOReturn kr;

    if (t->device == NULL) {
        return HSUSB_USB_GONE;
    }
    journal("BEGIN SetConfiguration(%d)", value);
    kr = (*t->device)->SetConfiguration(t->device, (UInt8)value);
    journal("END   SetConfiguration -> 0x%08x", (unsigned)kr);
    return from_io_return(kr);
}

static hsusb_usb_result_t iokit_claim(hsusb_transport_t *base, int interface_number)
{
    iokit_transport_t *t = (iokit_transport_t *)base;
    IOUSBFindInterfaceRequest request;
    io_iterator_t iterator = IO_OBJECT_NULL;
    io_service_t service;
    IOUSBInterfaceInterface190 **found = NULL;
    IOReturn kr;
    size_t i;

    if (t->device == NULL) {
        return HSUSB_USB_GONE;
    }
    release_interface(t);

    request.bInterfaceClass = kIOUSBFindInterfaceDontCare;
    request.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
    request.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
    request.bAlternateSetting = kIOUSBFindInterfaceDontCare;
    journal("BEGIN claim(%d): CreateInterfaceIterator, plug-in, GetInterfaceNumber",
            interface_number);
    kr = (*t->device)->CreateInterfaceIterator(t->device, &request, &iterator);
    if (kr != kIOReturnSuccess) {
        journal("END   CreateInterfaceIterator -> 0x%08x", (unsigned)kr);
        return from_io_return(kr);
    }
    while (found == NULL && (service = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        IOCFPlugInInterface **plugin = NULL;
        IOUSBInterfaceInterface190 **candidate = NULL;
        SInt32 score = 0;
        UInt8 number = 0xFF;

        kr = IOCreatePlugInInterfaceForService(service, kIOUSBInterfaceUserClientTypeID,
                                               kIOCFPlugInInterfaceID, &plugin, &score);
        IOObjectRelease(service);
        if (kr != kIOReturnSuccess || plugin == NULL) {
            continue;
        }
        (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID190),
                                  (LPVOID *)&candidate);
        (*plugin)->Release(plugin);
        if (candidate == NULL) {
            continue;
        }
        if ((*candidate)->GetInterfaceNumber(candidate, &number) == kIOReturnSuccess
            && number == interface_number) {
            found = candidate;
        } else {
            (*candidate)->Release(candidate);
        }
    }
    IOObjectRelease(iterator);
    journal("END   interface %s", found != NULL ? "found" : "not found");
    if (found == NULL) {
        /* An unconfigured unit has no interface yet. */
        return HSUSB_USB_NOT_FOUND;
    }

    journal("BEGIN USBInterfaceOpen");
    kr = (*found)->USBInterfaceOpen(found);
    journal("END   USBInterfaceOpen -> 0x%08x", (unsigned)kr);
    if (kr != kIOReturnSuccess) {
        (*found)->Release(found);
        return from_io_return(kr);
    }
    t->interface = found;

    /* The completion callbacks arrive through this source, on the run loop of
     * the thread that claims: every transfer must run on this thread. */
    journal("BEGIN CreateInterfaceAsyncEventSource");
    kr = (*t->interface)->CreateInterfaceAsyncEventSource(t->interface, &t->source);
    journal("END   CreateInterfaceAsyncEventSource -> 0x%08x", (unsigned)kr);
    if (kr != kIOReturnSuccess || t->source == NULL) {
        t->source = NULL;
        release_interface(t);
        return from_io_return(kr == kIOReturnSuccess ? kIOReturnError : kr);
    }
    t->run_loop = CFRunLoopGetCurrent();
    CFRetain(t->run_loop);
    CFRunLoopAddSource(t->run_loop, t->source, RUN_LOOP_MODE);

    /* Pipe n is the n-th endpoint descriptor of the interface. Asking IOKit
     * instead is what panicked the kernel: see the top of the file. */
    memset(t->pipes, 0, sizeof t->pipes);
    for (i = 0; i < t->base.info.endpoint_count && i < HSUSB_MAX_ENDPOINTS; i++) {
        t->pipes[i] = t->base.info.endpoints[i].address;
    }
    t->pipe_count = i;
    return HSUSB_USB_OK;
}

static UInt8 pipe_for(const iokit_transport_t *t, uint8_t endpoint)
{
    size_t i;

    for (i = 0; i < t->pipe_count; i++) {
        if (t->pipes[i] == endpoint) {
            return (UInt8)(i + 1);
        }
    }
    return 0;
}

static hsusb_xfer_t transfer(iokit_transport_t *t, uint8_t endpoint, uint8_t *data,
                             size_t size, unsigned timeout_ms, int in)
{
    hsusb_xfer_t xfer;
    completion_t completion;
    CFAbsoluteTime give_up;
    UInt32 timeout;
    UInt8 pipe;
    IOReturn kr;
    int aborted = 0;

    xfer.result = HSUSB_USB_OK;
    xfer.transferred = 0;
    if (t->interface == NULL) {
        xfer.result = HSUSB_USB_GONE;
        return xfer;
    }
    pipe = pipe_for(t, endpoint);
    if (pipe == 0) {
        xfer.result = HSUSB_USB_NOT_FOUND;
        return xfer;
    }
    if (size > UINT32_MAX) {
        xfer.result = HSUSB_USB_ERROR;
        return xfer;
    }
    /* 0 would mean "no timeout" to IOKit, which nothing here may ask for. */
    timeout = timeout_ms > 0 ? (UInt32)timeout_ms : 1u;
    completion.done = 0;
    completion.result = kIOReturnSuccess;
    completion.transferred = 0;
    journal("BEGIN %s pipe %u, %zu bytes, %u ms", in ? "ReadPipeAsyncTO" : "WritePipeAsyncTO",
            (unsigned)pipe, size, (unsigned)timeout);
    if (in) {
        kr = (*t->interface)->ReadPipeAsyncTO(t->interface, pipe, data, (UInt32)size,
                                              timeout, timeout, on_transfer_done, &completion);
    } else {
        kr = (*t->interface)->WritePipeAsyncTO(t->interface, pipe, data, (UInt32)size,
                                               timeout, timeout, on_transfer_done, &completion);
    }
    if (kr != kIOReturnSuccess) {
        journal("END   submit -> 0x%08x", (unsigned)kr);
        xfer.result = from_io_return(kr);
        return xfer;
    }
    /* completion is on this stack, so this can't return before the callback
     * ran. */
    give_up = CFAbsoluteTimeGetCurrent() + (double)(timeout + ABORT_GRACE_MS) / 1000.0;
    while (!completion.done) {
        CFRunLoopRunInMode(RUN_LOOP_MODE, WAIT_SLICE_S, true);
        if (!completion.done && !aborted && CFAbsoluteTimeGetCurrent() > give_up) {
            journal("      AbortPipe(%u): the kernel's timeout never came", (unsigned)pipe);
            (*t->interface)->AbortPipe(t->interface, pipe);
            aborted = 1;
        }
    }
    journal("END   completion 0x%08x, %zu bytes%s", (unsigned)completion.result, completion.transferred,
            aborted ? " (aborted by hand)" : "");
    xfer.result = from_io_return(completion.result);
    if (aborted && completion.result == kIOReturnAborted) {
        xfer.result = HSUSB_USB_TIMEOUT;
    }
    xfer.transferred = completion.transferred;
    return xfer;
}

static hsusb_xfer_t iokit_bulk_out(hsusb_transport_t *base, uint8_t endpoint,
                                   const uint8_t *data, size_t size, unsigned timeout_ms)
{
    /* IOKit takes a non-const buffer; an OUT transfer only reads it. */
    return transfer((iokit_transport_t *)base, endpoint, (uint8_t *)(uintptr_t)data, size,
                    timeout_ms, 0);
}

static hsusb_xfer_t iokit_bulk_in(hsusb_transport_t *base, uint8_t endpoint,
                                  uint8_t *data, size_t size, unsigned timeout_ms)
{
    return transfer((iokit_transport_t *)base, endpoint, data, size, timeout_ms, 1);
}

static void iokit_exclusive_owner(hsusb_transport_t *base, char *out, size_t size)
{
    iokit_transport_t *t = (iokit_transport_t *)base;

    hsusb_owner_text(t->owner, out, size);
}

static void iokit_destroy(hsusb_transport_t *base)
{
    if (base == NULL) {
        return;
    }
    iokit_close(base);
    free(base);
}

static const hsusb_transport_ops_t iokit_ops = {
    iokit_open,
    iokit_get_configuration,
    iokit_set_configuration,
    iokit_claim,
    iokit_bulk_out,
    iokit_bulk_in,
    iokit_close,
    iokit_exclusive_owner,
    iokit_destroy
};

/* ------------------------------------------------------------------------ */
/* The host */

struct hsusb_host_s {
    /* IOKit needs no state for listing; the struct is only a handle. */
    int unused;
};

hsusb_host_t *hsusb_host_create_for_listing(char *error, size_t error_size)
{
    return hsusb_host_create(error, error_size);
}

hsusb_host_t *hsusb_host_create(char *error, size_t error_size)
{
    hsusb_host_t *host = calloc(1, sizeof *host);

    if (host == NULL) {
        if (error != NULL && error_size > 0) {
            snprintf(error, error_size, "out of memory");
        }
        return NULL;
    }
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }
    return host;
}

void hsusb_host_destroy(hsusb_host_t *host)
{
    free(host);
}

int hsusb_host_list_units(hsusb_host_t *host, hsusb_device_info_t *out, int max)
{
    io_iterator_t iterator;
    io_service_t service;
    int count = 0;

    (void)host;
    iterator = match_usb_devices();
    if (iterator == IO_OBJECT_NULL) {
        return -1;
    }
    while ((service = IOIteratorNext(iterator)) != IO_OBJECT_NULL) {
        IOUSBDeviceInterface182 **device = is_hardsid(service) ? device_interface(service) : NULL;
        if (device != NULL) {
            hsusb_device_info_t info;
            if (describe(service, device, &info)) {
                if (out != NULL && count < max) {
                    out[count] = info;
                }
                count++;
            }
            (*device)->Release(device);
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(iterator);
    return count;
}

hsusb_transport_t *hsusb_host_transport(hsusb_host_t *host, const char *location)
{
    hsusb_device_info_t units[16];
    iokit_transport_t *t;
    int count;
    int i;
    int pick = -1;

    count = hsusb_host_list_units(host, units, (int)(sizeof units / sizeof units[0]));
    if (count > (int)(sizeof units / sizeof units[0])) {
        count = (int)(sizeof units / sizeof units[0]);
    }
    for (i = 0; i < count && pick < 0; i++) {
        if (hsusb_is_supported_product(units[i].product_id)
            && (is_any_location(location) || strcmp(units[i].location, location) == 0)) {
            pick = i;
        }
    }
    if (pick < 0) {
        return NULL;
    }
    t = calloc(1, sizeof *t);
    if (t == NULL) {
        return NULL;
    }
    t->base.ops = &iokit_ops;
    t->base.info = units[pick];
    /* "Any" stays "any": open() takes the first supported unit then, as
     * flipSID does, so a unit plugged into another port is still found. */
    if (!is_any_location(location)) {
        snprintf(t->location, sizeof t->location, "%s", location);
    }
    return &t->base;
}

int hsusb_host_unusable_units(hsusb_host_t *host, hsusb_unusable_unit_t *out, int max)
{
    (void)host;
    (void)out;
    (void)max;
    return 0;
}

int hsusb_host_audio_beside(hsusb_host_t *host, char *out, size_t size)
{
    (void)host;
    if (out != NULL && size > 0) {
        out[0] = '\0';
    }
    return 0;
}

void hsusb_host_describe(hsusb_host_t *host, char *out, size_t size)
{
    (void)host;
    if (out != NULL && size > 0) {
        snprintf(out, size, "IOKit");
    }
}

#else

/* ISO C wants a declaration in every translation unit. */
typedef int hsusb_transport_iokit_empty_t;

#endif /* __APPLE__ */
