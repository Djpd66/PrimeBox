# Makefile — OpenPlatter v1.0.0 by DJPD66
# Inspired by AlphaTheta / Pioneer DJ XDJ-AZ & CDJ-3000
# Zero external build-time deps (ALSA & SQLite loaded dynamically via dlopen)

SRCS = openplatter_main.c pp_drives.c pp_library.c pp_dsp.c pp_hw.c pp_ui.c pp_updater.c
HDRS = pp_types.h pp_font.h pp_aafont.h pp_drives.h pp_library.h pp_dsp.h pp_hw.h pp_ui.h pp_updater.h
CFLAGS = -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -pthread
LDFLAGS = -pthread -lm -ldl

HOST_CC ?= gcc
ARM_CC ?= $(shell which arm-linux-gnueabi-gcc arm-linux-gnueabihf-gcc 2>/dev/null | head -n1)

.PHONY: all host arm test clean

all: host arm

host: openplatter-host

openplatter-host: $(SRCS) $(HDRS)
	$(HOST_CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

arm:
	@if [ -z "$(ARM_CC)" ]; then \
		echo "[openplatter] No ARM32 cross-compiler found (install gcc-arm-linux-gnueabi or gcc-arm-linux-gnueabihf)"; \
		exit 1; \
	fi
	@echo "[openplatter] Building ARM32 binary with $(ARM_CC)..."
	$(ARM_CC) $(CFLAGS) -o openplatter $(SRCS) $(LDFLAGS)
	chmod 0755 openplatter

test: openplatter-host
	@TDIR=$$(mktemp -d); trap 'rm -rf "$$TDIR"' EXIT; ./openplatter-host --self-test --cache-dir="$$TDIR/cache"

clean:
	rm -f openplatter-host openplatter
