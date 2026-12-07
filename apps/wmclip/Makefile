# wmclip -- the clipboard of Waymaker from the command line, on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from ../../libwings). No libwayland: libwings speaks the protocol.
#
#   make            wmclip (builds ../../libwings first)
#   make check      run the tests (also: make test)
#   make pot        po/wmclip.pot from the texts marked _() and N_()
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
WINGS = ../../libwings
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

OBJS = main.o catalog.o
PO_FILES = po/pt_BR.po

all: wmclip

wmclip: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMClipCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmclip.pot main.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

test: check

# against a real Waymaker, headless (needs ../../src built)
check: wmclip
	sh tests/headless.sh

install: wmclip
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/man/man1
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wmclip.new $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmclip.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wmclip.new $(DESTDIR)$(PREFIX)/bin/wmclip
	cp data/wmclip.1 $(DESTDIR)$(PREFIX)/share/man/man1/wmclip.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmclip $(DESTDIR)$(PREFIX)/share/man/man1/wmclip.1

clean:
	rm -f wmclip $(OBJS) catalog.c
	rm -rf tests/run

.PHONY: all test check pot install uninstall clean FORCE
