# make            build build/ecod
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
LINK    := -pie -Wl,-z,relro,-z,now
SAN     := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all

SRC     := $(wildcard src/core/*.c src/plugins/*.c src/plugins/*/*.c)
OBJ     := $(SRC:%.c=$(BUILD)/%.o)
LIBSRC  := $(filter-out src/core/main.c,$(SRC))
SANOBJ  := $(LIBSRC:%.c=$(BUILD)/san/%.o)
TESTS   := $(patsubst tests/%.c,$(BUILD)/san/%,$(wildcard tests/test_*.c))

.PHONY: all check install clean
.SECONDARY:

all: $(BUILD)/ecod

$(BUILD)/ecod: $(OBJ)
	$(CC) $(CFLAGS) $(LINK) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/san/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(BASE) $(SAN) -c -o $@ $<

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(BASE) $(HARDEN) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/san/test_%: $(BUILD)/san/tests/test_%.o $(SANOBJ)
	$(CC) $(SAN) -o $@ $^ $(LDLIBS)

check: $(TESTS)
	@for t in $(TESTS); do ./$$t || { echo "FAIL $$t"; exit 1; }; echo "ok   $$t"; done

install: all
	install -Dm755 $(BUILD)/ecod $(DESTDIR)$(PREFIX)/bin/ecod
	install -d $(DESTDIR)$(PREFIX)/share/systemd/user
	sed 's|@BINDIR@|$(PREFIX)/bin|' systemd/ecod.service.in \
		> $(DESTDIR)$(PREFIX)/share/systemd/user/ecod.service

clean:
	rm -rf $(BUILD)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
