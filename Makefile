# RamJet - Rice clone in C
# Modified 2026-09-03: bug fixes and conservative robustness improvements.
# Modified 2026-11-07: optimization pass (PID cache, deterministic loading,
#                      runtime config, SIGHUP reload, CLI).

CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -Wpedantic -Os
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS  ?=

# Required to build at all: keep them when a packager supplies its own flags.
override CFLAGS   += -std=c11
override CPPFLAGS += -D_GNU_SOURCE

SRCDIR  = src
SOURCES = $(SRCDIR)/main.c \
          $(SRCDIR)/ramjet.c \
          $(SRCDIR)/rule.c \
          $(SRCDIR)/proc_type.c \
          $(SRCDIR)/parse.c \
          $(SRCDIR)/class.c \
          $(SRCDIR)/log.c
OBJECTS = $(SOURCES:.c=.o)
TARGET  = ramjet
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
CONFDIR ?= /etc/ananicy.d

.PHONY: all clean install install-bin install-config uninstall debug test analyze

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(SRCDIR)/%.o: $(SRCDIR)/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

# Struct layouts live in the headers: rebuild everything when one changes.
$(OBJECTS) tests/main_test.o: $(wildcard $(SRCDIR)/*.h)

# Binary + default configuration (rules/types are never overwritten).
install: $(TARGET) install-config
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)

install-bin: $(TARGET)
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)

install-config:
	install -d $(DESTDIR)$(CONFDIR)
	find 00-default -type f | while IFS= read -r f; do \
		dest="$(DESTDIR)$(CONFDIR)/$$f"; \
		[ -e "$$dest" ] || install -D -m 644 "$$f" "$$dest" || exit 1; \
	done
	[ -e $(DESTDIR)$(CONFDIR)/00-types.types ] || \
		install -m 644 00-types.types $(DESTDIR)$(CONFDIR)/
	install -d $(DESTDIR)/etc
	if [ ! -e $(DESTDIR)/etc/ananicy.conf ]; then \
		install -m 644 ananicy.conf $(DESTDIR)/etc/ananicy.conf; \
	fi

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)

clean:
	rm -f $(OBJECTS) $(TARGET) tests/main_test.o tests/test_core

# Two sub-makes so that "make -j debug" cannot run clean and all together.
debug:
	$(MAKE) clean
	$(MAKE) all CFLAGS="$(CFLAGS) -g -O0 -DDEBUG"

test: $(TARGET) tests/test_core
	./tests/test_core

tests/main_test.o: $(SRCDIR)/main.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Dmain=ramjet_main -c -o $@ $<

tests/test_core: tests/test_core.c tests/main_test.o $(filter-out $(SRCDIR)/main.o,$(OBJECTS))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

analyze:
	clang --analyze --analyzer-output text $(CPPFLAGS) $(CFLAGS) $(SOURCES)
