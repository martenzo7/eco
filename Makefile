# make            build build/ecod and build/ecoctl
# make check      run tests with address and undefined-behaviour sanitizers
# make install    install to PREFIX (default ~/.local)

CC      ?= gcc
PREFIX  ?= $(HOME)/.local
BUILD   := build
CFLAGS  ?= -O2 -g
WARN    := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes \
           -Wmissing-prototypes -Wvla
BASE    := -std=c17 -D_GNU_SOURCE -Iinclude -MMD -MP $(WARN)
HARDEN  := -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE
PKGS    := avahi-client xcb xcb-xfixes
ifneq ($(MAKECMDGOALS),clean)
ifneq ($(shell pkg-config --exists $(PKGS) && echo ok),ok)
$(error Missing libraries. On Debian: sudo apt install libssl-dev libavahi-client-dev libxcb1-dev libxcb-xfixes0-dev)
endif
endif
LDLIBS  += -lssl -lcrypto $(shell pkg-config --libs $(PKGS))
CPPFLAGS += $(shell pkg-config --cflags $(PKGS))
LINK    := -pie -Wl,-z,relro,-z,now
SAN     := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all

SRC     := $(wildcard src/core/*.c src/plugins/*.c src/plugins/*/*.c)
CTLSRC  := $(wildcard src/ctl/*.c) src/core/util.c
OBJ     := $(SRC:%.c=$(BUILD)/%.o)
LIBSRC  := $(filter-out src/core/main.c,$(SRC))
SANOBJ  := $(LIBSRC:%.c=$(BUILD)/san/%.o)
TESTS   := $(patsubst tests/%.c,$(BUILD)/san/%,$(wildcard tests/test_*.c))

.PHONY: all check check-unit check-daemon check-tui check-discovery check-search check-clipboard install clean
.SECONDARY:

all: $(BUILD)/ecod $(BUILD)/ecoctl

$(BUILD)/ecod: $(OBJ)
	$(CC) $(CFLAGS) $(LINK) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/ecoctl: $(CTLSRC:%.c=$(BUILD)/%.o)
	$(CC) $(CFLAGS) $(LINK) $(LDFLAGS) -o $@ $^

$(BUILD)/san/ecod: $(SRC:%.c=$(BUILD)/san/%.o)
	$(CC) $(SAN) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/san/ecoctl: $(CTLSRC:%.c=$(BUILD)/san/%.o)
	$(CC) $(SAN) $(LDFLAGS) -o $@ $^

$(BUILD)/san/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(BASE) $(CPPFLAGS) $(SAN) -c -o $@ $<

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(BASE) $(HARDEN) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/san/test_%: $(BUILD)/san/tests/test_%.o $(SANOBJ)
	$(CC) $(SAN) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# "make -j check" runs the groups at the same time.
check: check-unit check-daemon check-tui check-discovery check-search check-clipboard

check-unit: $(TESTS)
	@for t in $(TESTS); do ./$$t || { echo "FAIL $$t"; exit 1; }; echo "ok   $$t"; done

check-daemon: $(BUILD)/san/ecod $(BUILD)/san/ecoctl
	python3 tests/test_daemon.py $(BUILD)/san

check-tui: $(BUILD)/san/ecod $(BUILD)/san/ecoctl
	python3 tests/test_tui.py $(BUILD)/san

# Uses the Avahi service of this PC, but only on the loopback interface.
check-discovery: $(BUILD)/san/ecod $(BUILD)/san/ecoctl
	python3 tests/test_discovery.py $(BUILD)/san

check-search: $(BUILD)/san/ecod $(BUILD)/san/ecoctl
	python3 tests/test_search.py $(BUILD)/san

# Needs Xvfb and xclip. Never uses the real display.
check-clipboard: $(BUILD)/san/ecod $(BUILD)/san/ecoctl
	python3 tests/test_clipboard.py $(BUILD)/san

install: all
	install -Dm755 $(BUILD)/ecod $(DESTDIR)$(PREFIX)/bin/ecod
	install -Dm755 $(BUILD)/ecoctl $(DESTDIR)$(PREFIX)/bin/ecoctl
	install -d $(DESTDIR)$(PREFIX)/share/systemd/user
	sed 's|@BINDIR@|$(PREFIX)/bin|' systemd/ecod.service.in \
		> $(DESTDIR)$(PREFIX)/share/systemd/user/ecod.service

clean:
	rm -rf $(BUILD)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
