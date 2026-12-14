# SPDX-License-Identifier: GPL-3.0-or-later
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
CC ?= cc
PKG_CONFIG ?= pkg-config

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wpedantic
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libusb-1.0)
LDLIBS += $(shell $(PKG_CONFIG) --libs libusb-1.0)

BUILD := build
TARGET := $(BUILD)/alien-lights-ctl
SOURCES := src/main.c src/state.c src/awelc.c
OBJECTS := $(SOURCES:src/%.c=$(BUILD)/%.o)

.PHONY: all clean install install-udev test check tla

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(BUILD)/%.o: src/%.c src/awelc.h src/state.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 0755 $(TARGET) $(DESTDIR)$(BINDIR)/alien-lights-ctl

install-udev:
	install -m 0644 udev/60-alienware-aw-elc.rules /etc/udev/rules.d/60-alienware-aw-elc.rules
	udevadm control --reload-rules
	udevadm trigger --action=change --subsystem-match=usb \
		--attr-match=idVendor=187c --attr-match=idProduct=0550

test: $(TARGET)
	./tests/simulate.sh

check: test
	$(MAKE) tla

tla:
	./spec/run-tlc.sh

clean:
	rm -rf $(BUILD)
