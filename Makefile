# SPDX-License-Identifier: GPL-3.0-or-later
PREFIX ?= $(HOME)/.local
BINDIR ?= $(PREFIX)/bin
CC ?= cc
PKG_CONFIG ?= pkg-config
SANITIZE ?=

CFLAGS ?= -O2 -g
override CFLAGS += -std=c11 -D_GNU_SOURCE -Wall -Wextra -Wpedantic -Wswitch-enum
override CFLAGS += $(SANITIZE)
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libusb-1.0)
override LDFLAGS += $(SANITIZE)
LDLIBS += $(shell $(PKG_CONFIG) --libs libusb-1.0)

BUILD := build
TARGET := $(BUILD)/alien-lights-ctl
CLI_TEST := $(BUILD)/alien-lights-test
STATE_TEST := $(BUILD)/state-test
OBJECTS := $(BUILD)/main.o $(BUILD)/state.o $(BUILD)/awelc.o

.PHONY: all clean install test check

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(BUILD)/%.o: src/%.c src/awelc.h src/state.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(CLI_TEST): $(BUILD)/main.o $(BUILD)/state.o tests/fake_awelc.c src/awelc.h src/state.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc -o $@ $(BUILD)/main.o $(BUILD)/state.o tests/fake_awelc.c

$(STATE_TEST): tests/state_test.c src/state.c src/state.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc -o $@ tests/state_test.c src/state.c

$(BUILD):
	mkdir -p $@

install: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 0755 $(TARGET) $(DESTDIR)$(BINDIR)/alien-lights-ctl

test: $(CLI_TEST) $(STATE_TEST)
	ALIEN_LIGHTS_CTL=$(CLI_TEST) STATE_TEST=$(STATE_TEST) ./tests/run.sh

check: all test
	bash -n install.sh tests/run.sh

clean:
	rm -rf $(BUILD)
