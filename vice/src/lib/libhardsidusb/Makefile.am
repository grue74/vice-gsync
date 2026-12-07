## Vice Automake file
# Makefile.am for `libhardsidusb.a': HardSID USB units (4U, UPlay, Uno)
# driven directly over USB. IOKit on macOS, libusb elsewhere.

AM_CPPFLAGS = \
	@VICE_CPPFLAGS@ \
	-I$(top_srcdir)/src/lib/libhardsidusb

AM_CFLAGS = @VICE_CFLAGS@

AM_LDFLAGS = @VICE_LDFLAGS@

noinst_LIBRARIES = libhardsidusb.a

# Built on every platform
HSUSB_OBJS = \
	hsusb_adapter.o \
	hsusb_device.o \
	hsusb_platform.o \
	hsusb_protocol.o \
	hsusb_ring.o \
	hsusb_sched.o \
	hsusb_sequences.o \
	hsusb_service.o \
	hsusb_transport_common.o

# The transport: IOKit on macOS (never libusb there), libusb elsewhere
if MACOS_COMPILE
HSUSB_OBJS += hsusb_transport_iokit.o
else
HSUSB_OBJS += hsusb_transport_libusb.o
if WINDOWS_COMPILE
HSUSB_OBJS += hsusb_windows.o
endif
endif

# All sources are listed, so `make dist' is the same whatever is built
EXTRA_libhardsidusb_a_SOURCES = \
	hsusb_adapter.c \
	hsusb_device.c \
	hsusb_platform.c \
	hsusb_protocol.c \
	hsusb_ring.c \
	hsusb_sched.c \
	hsusb_sequences.c \
	hsusb_service.c \
	hsusb_transport_common.c \
	hsusb_transport_iokit.c \
	hsusb_transport_libusb.c \
	hsusb_windows.c

libhardsidusb_a_SOURCES =

libhardsidusb_a_LIBADD = $(HSUSB_OBJS)

libhardsidusb_a_DEPENDENCIES = $(HSUSB_OBJS)

noinst_HEADERS = \
	hsusb.h \
	hsusb_adapter.h \
	hsusb_device.h \
	hsusb_platform.h \
	hsusb_protocol.h \
	hsusb_ring.h \
	hsusb_sched.h \
	hsusb_sequences.h \
	hsusb_transport.h \
	hsusb_windows.h

EXTRA_DIST = \
	README.md \
	70-hardsid.rules \
	tests/Makefile \
	tests/hsusb_test.h \
	tests/mock_transport.c \
	tests/mock_transport.h \
	tests/test_adapter.c \
	tests/test_device.c \
	tests/test_protocol.c \
	tests/test_ring.c \
	tests/test_sched.c \
	tests/test_sequences.c \
	tests/test_windows.c \
	tools/Makefile \
	tools/hsusb-probe.c
