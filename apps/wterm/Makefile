# wterm -- terminal emulator of Waymaker, on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc.
#
#   make            build wterm (builds $(WINGS) first)
#   make check      run the tests (also: make test)
#   make pot        po/wterm.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local   (binary, .desktop file and icons)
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
DATADIR = $(PREFIX)/share
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I$(WINGS)/tests $(CPPFLAGS)

OBJS = main.o prefs.o termview.o vt.o sixel.o wcwidth.o pty.o show.o catalog.o

# the translations (po/<language>.po), a table made by libwings' po2c
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po
TESTS = tests/test_vt tests/test_termview
TEST_OBJS = tests/test_vt.o tests/test_termview.o

all: FORCE wterm

wterm: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WTermCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wterm.pot main.c prefs.c termview.c show.c

$(OBJS): vt.h termview.h pty.h prefs.h show.h
vt.o sixel.o: sixel.h
$(TEST_OBJS): vt.h termview.h

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

tests/test_vt: tests/test_vt.o vt.o sixel.o wcwidth.o
	$(CC) $(LDFLAGS) -o $@ tests/test_vt.o vt.o sixel.o wcwidth.o

tests/test_termview: tests/test_termview.o termview.o vt.o sixel.o wcwidth.o pty.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_termview.o termview.o vt.o sixel.o wcwidth.o pty.o $(WINGS)/libwings.a $(LIBS)

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

test: check

check: FORCE wterm $(TESTS)
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

install: FORCE wterm
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)/applications \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps \
		$(DESTDIR)$(DATADIR)/icons/hicolor/symbolic/apps
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wterm.new $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wterm.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wterm.new $(DESTDIR)$(PREFIX)/bin/wterm
	cp data/wterm.desktop $(DESTDIR)$(DATADIR)/applications/
	cp data/wterm.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/
	cp data/wterm-symbolic.svg $(DESTDIR)$(DATADIR)/icons/hicolor/symbolic/apps/

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wterm $(DESTDIR)$(DATADIR)/applications/wterm.desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/wterm.svg \
		$(DESTDIR)$(DATADIR)/icons/hicolor/symbolic/apps/wterm-symbolic.svg

clean:
	rm -f wterm $(OBJS) $(TESTS) $(TEST_OBJS) catalog.c

.PHONY: all test check pot install uninstall clean FORCE
