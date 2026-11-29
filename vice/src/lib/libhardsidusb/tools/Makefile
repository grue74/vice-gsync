# hsusb-probe: try a HardSID USB unit by hand (not part of VICE's build).
#
#   make -C src/lib/libhardsidusb/tools
#
# macOS uses IOKit; Linux and Windows (MinGW) use libusb-1.0.

CC ?= cc
CFLAGS ?= -std=c99 -O1 -g -Wall -Wextra -Wpedantic -Wmissing-prototypes \
          -Wstrict-prototypes -Wshadow
CPPFLAGS += -I.. -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE

SRC = hsusb-probe.c ../hsusb_device.c ../hsusb_platform.c ../hsusb_protocol.c \
      ../hsusb_sequences.c ../hsusb_transport_common.c

UNAME := $(shell uname -s)
ifeq ($(UNAME),Darwin)
SRC += ../hsusb_transport_iokit.c
LDLIBS += -framework IOKit -framework CoreFoundation
else ifneq (,$(findstring MINGW,$(UNAME)))
SRC += ../hsusb_transport_libusb.c ../hsusb_windows.c
CPPFLAGS += $(shell pkg-config --cflags libusb-1.0)
LDLIBS += $(shell pkg-config --libs libusb-1.0) -lcfgmgr32 -lwinmm
else
SRC += ../hsusb_transport_libusb.c
CPPFLAGS += $(shell pkg-config --cflags libusb-1.0)
LDLIBS += $(shell pkg-config --libs libusb-1.0) -lpthread
endif

hsusb-probe: $(SRC)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -rf hsusb-probe hsusb-probe.exe *.dSYM

.PHONY: clean
