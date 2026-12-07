# Standalone tests of libhardsidusb (not part of VICE's build).
#
#   make -C src/lib/libhardsidusb/tests        build and run every test
#   make -C src/lib/libhardsidusb/tests CC=gcc
#
# The tests need no unit and no USB library: the device and the scheduler
# run against a mock transport and a simulated unit with a fake clock.
# On Windows (MinGW) test_windows runs the Win32 code for real as well.

CC ?= cc
CFLAGS ?= -std=c99 -O1 -g -Wall -Wextra -Wpedantic -Wmissing-prototypes \
          -Wstrict-prototypes -Wshadow -Wundef
CPPFLAGS += -I.. -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE
LDLIBS += -lpthread -lm

LIB = ../hsusb_protocol.c ../hsusb_sequences.c ../hsusb_adapter.c \
      ../hsusb_platform.c

TESTS = test_protocol test_sequences test_adapter test_device test_ring test_sched

# Windows (MinGW): hsusb_platform.c's fine timer needs winmm, and the Win32
# side of the library (hsusb_platform.c's, hsusb_windows.c) has tests of its
# own, run for real rather than against the fake clock.
ifneq (,$(findstring MINGW,$(shell uname -s)))
LDLIBS += -lwinmm
TESTS += test_windows
endif

all: run

test_protocol: test_protocol.c $(LIB) hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_protocol.c $(LIB) $(LDLIBS)

test_sequences: test_sequences.c $(LIB) hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_sequences.c $(LIB) $(LDLIBS)

test_adapter: test_adapter.c $(LIB) hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_adapter.c $(LIB) $(LDLIBS)

test_device: test_device.c mock_transport.c mock_transport.h $(LIB) ../hsusb_device.c \
             ../hsusb_transport_common.c hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_device.c mock_transport.c $(LIB) \
	      ../hsusb_device.c ../hsusb_transport_common.c $(LDLIBS)

test_ring: test_ring.c ../hsusb_ring.c $(LIB) hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_ring.c ../hsusb_ring.c $(LIB) $(LDLIBS)

test_sched: test_sched.c mock_transport.c mock_transport.h $(LIB) \
            ../hsusb_device.c ../hsusb_transport_common.c ../hsusb_ring.c ../hsusb_sched.c \
            hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_sched.c mock_transport.c $(LIB) \
	      ../hsusb_device.c ../hsusb_transport_common.c ../hsusb_ring.c ../hsusb_sched.c \
	      $(LDLIBS)

test_windows: test_windows.c ../hsusb_windows.c ../hsusb_windows.h ../hsusb_transport_common.c \
              $(LIB) hsusb_test.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_windows.c ../hsusb_windows.c \
	      ../hsusb_transport_common.c $(LIB) \
	      $(LDLIBS) -lcfgmgr32

run: $(TESTS)
	@set -e; for t in $(TESTS); do ./$$t; done

clean:
	rm -rf $(TESTS) $(TESTS:=.exe) *.dSYM

.PHONY: all run clean
