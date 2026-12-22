# DualBoot Engine Prime4 shim build
#
# All shims must be soft-float EABI5 and reference only GLIBC_2.4/2.7, because
# they are LD_PRELOADed into the XDJ-RX3 soft-float glibc-2.13 chroot.
#
# Usage:
#   make RX3=/path/to/extracted/XDJRX3-rootfs
#   make clean
#
# The RX3 rootfs is used as the sysroot for libc/libdl/librt/pthread so symbol
# versioning matches the target (modern host glibc would pull in GLIBC_2.17+).

CROSS   ?= arm-linux-gnueabi-
CC      := $(CROSS)gcc
STRIP   ?= $(CROSS)strip

RX3     ?= ../../extracted/XDJRX3-rootfs
RX3LIB  := $(RX3)/lib
RX3ULIB := $(RX3)/usr/lib

CFLAGS  := -O2 -march=armv5t -mfloat-abi=soft -fno-stack-protector -fPIC \
           -U_TIME_BITS -U_FILE_OFFSET_BITS \
           -Wall -Wextra -Wno-unused-parameter
LDFLAGS := -L$(RX3LIB) -L$(RX3ULIB) -Wl,-rpath-link,$(RX3LIB):$(RX3ULIB)

# Shared LD_PRELOAD libraries (soft-float, libc-only NEEDED)
SHARED  := knobshim2.so audioshim.so fbshim-tsc.so gpioshim.so tscshim.so crashcatch.so

# Static ARM helpers (have no soft-float runtime dependency)
STATIC  := seqinject2 udplog powerbtn eng2rb

.PHONY: all clean check
all: $(SHARED) $(STATIC)

# knobshim2 needs the ALSA sequencer headers; host headers are fine as the
# structs are ABI-stable.
knobshim2.so: knobshim2.c
	$(CC) $(CFLAGS) -shared -o $@ $< -lpthread -lc $(LDFLAGS)

# audioshim must bind dlopen/dlsym to libdl GLIBC_2.4 (the .symver directives
# are in the source); link the RX3 libdl explicitly.
audioshim.so: audioshim.c
	$(CC) $(CFLAGS) -shared -o $@ $< $(RX3LIB)/libdl.so.2 -lc $(LDFLAGS)

fbshim-tsc.so: fbshim-tsc.c
	$(CC) $(CFLAGS) -shared -o $@ $< -lpthread -lc $(LDFLAGS)

gpioshim.so: gpioshim.c
	$(CC) $(CFLAGS) -shared -o $@ $< -lc $(LDFLAGS)

tscshim.so: tscshim.c
	$(CC) $(CFLAGS) -shared -o $@ $< -lpthread -lc $(LDFLAGS)

crashcatch.so: crashcatch.c
	$(CC) $(CFLAGS) -shared -o $@ $< -lc $(LDFLAGS)

seqinject2: seqinject2.c
	$(CC) -O2 -march=armv5t -mfloat-abi=soft -static -o $@ $<

udplog: udplog.c
	$(CC) -O2 -march=armv5t -mfloat-abi=soft -static -o $@ $<

powerbtn: powerbtn.c
	$(CC) -O2 -march=armv5t -mfloat-abi=soft -static -o $@ $<

eng2rb: eng2rb.c eng2rb_sqlite.h eng2rb_audio.h eng2rb_rb.h
	$(CC) -O2 -std=gnu11 -march=armv5t -mfloat-abi=soft -static -Wall -Wextra -Wno-unused-parameter -o $@ eng2rb.c -lm

# Fail the build if any GLIBC version above 2.7, __isoc23_/time64 symbol, or hard-float tag sneaks in.
check: $(SHARED)
	@echo "== GLIBC symbol versions =="
	@rc=0; for f in $(SHARED); do \
	  echo "-- $$f"; \
	  $(CROSS)objdump -T $$f 2>/dev/null | grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sort -u; \
	  bad_v=$$($(CROSS)objdump -T $$f 2>/dev/null | grep -oE 'GLIBC_[0-9]+\.[0-9]+' | awk -F_ '{split($$2,v,"."); if (v[1]+0>2 || (v[1]+0==2 && v[2]+0>7)) print}' | sort -u); \
	  if [ -n "$$bad_v" ]; then echo "  !! UNSUPPORTED GLIBC > 2.7: $$bad_v"; rc=1; fi; \
	  bad_s=$$($(CROSS)nm -u -D $$f 2>/dev/null | grep -E '__isoc23_|_time64|__clock_.*64|__gettimeofday64|__nanosleep64|__select64|__pselect64|__ppoll64|__time64' || true); \
	  if [ -n "$$bad_s" ]; then echo "  !! UNSUPPORTED glibc 2.34+/2.38+/time64 SYMBOL: $$bad_s"; rc=1; fi; \
	  $(CROSS)readelf -A $$f | grep -i 'Tag_ABI_VFP_args' && { echo "  !! HARD-FLOAT"; rc=1; } || true; \
	done; exit $$rc

clean:
	rm -f $(SHARED) $(STATIC) *.o
