# wmshot -- the screenshots of Waymaker: grim's capture and swappy's editor, in libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). No cairo, no GTK, no libwayland, no pixman.
#
#   make            build wmshot (builds $(WINGS) first)
#   make check      run the tests (also: make test)
#   make check-headless  against a real Waymaker, headless (make TOP=... with src, apps/wterm built)
#   make pot        po/wmshot.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local
#   make uninstall PREFIX=/usr/local
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

CC = cc
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wpedantic
LDFLAGS =
LIBS = -lm
PREFIX = /usr/local
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

# the tests read libwings' private headers (its Wayland wire)
CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I$(WINGS)/src -I$(WINGS)/tests $(CPPFLAGS)

OBJS = main.o paint.o editor.o files.o pin.o record.o catalog.o
SOURCES = main.c editor.c files.c pin.c record.c paint.c
# the translations (po/<language>.po), a table made by libwings' po2c
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po
HEADERS = paint.h editor.h record.h
TESTS = tests/test_capture tests/test_paint tests/test_editor

all: FORCE wmshot

wmshot: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMShotCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmshot.pot $(SOURCES)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

$(OBJS): $(HEADERS)

# --- tests ---------------------------------------------------------------

tests/test_capture.o tests/test_paint.o tests/test_editor.o tests/fakebus.o: $(HEADERS) $(WINGS)/tests/test.h

tests/test_capture: tests/test_capture.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_capture.o $(WINGS)/libwings.a $(LIBS)

tests/test_paint: tests/test_paint.o paint.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_paint.o paint.o $(WINGS)/libwings.a $(LIBS)

# a notification server and a file manager on a private bus (the buttons of "Screenshot saved")
tests/fakebus: tests/fakebus.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/fakebus.o $(WINGS)/libwings.a $(LIBS)

# the editor drawn off screen by ./wmshot, every tool used once
tests/test_editor: tests/test_editor.o wmshot tests/fakebus $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_editor.o $(WINGS)/libwings.a $(LIBS)

test: check

check: FORCE $(TESTS)
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# against a real Waymaker, headless, on a bus of its own (needs TOP, Waymaker's tree, with src and apps/wterm built)
TOP =
check-headless: FORCE wmshot
	TOP="$(TOP)" sh tests/headless.sh

install: FORCE wmshot
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/applications $(DESTDIR)$(PREFIX)/share/man/man1 \
		$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	rm -f $(DESTDIR)$(PREFIX)/bin/wmshot
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wmshot $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmshot
	cp data/wmshot.desktop $(DESTDIR)$(PREFIX)/share/applications/wmshot.desktop
	cp data/wmshot.1 $(DESTDIR)$(PREFIX)/share/man/man1/wmshot.1
	cp data/icons/wmshot.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/wmshot.svg

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmshot $(DESTDIR)$(PREFIX)/share/applications/wmshot.desktop \
		$(DESTDIR)$(PREFIX)/share/man/man1/wmshot.1 $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/wmshot.svg

clean:
	rm -f wmshot $(OBJS) catalog.c $(TESTS) tests/fakebus tests/*.o tests/*.png tests/*.out tests/*.ppm
	rm -rf tests/state tests/config tests/config-notify tests/config-share tests/bin tests/bus.log

.PHONY: all test check check-headless pot install uninstall clean FORCE
