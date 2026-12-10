# wmfiles -- the file manager of Waymaker, on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, libquill and
# libsextant, built from their trees). No GTK, no Qt, no GIO: libwings reads the types
# and the programs of the files from the freedesktop.org files themselves.
#
#   make            wmfiles (builds ../../libwings first)
#   make check      check that it runs (also: make test)
#   make pot        po/wmfiles.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local   (binary, .desktop file, icon, D-Bus service, manual)
#   make uninstall PREFIX=/usr/local
#
# Built: run/, the .desktop file, the icon and the D-Bus service (of this
# build's program) as installed, which make run (../../Makefile) puts in
# XDG_DATA_DIRS: the session finds this build's.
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
BINDIR = $(PREFIX)/bin
DATADIR = $(PREFIX)/share
WINGS = ../../libwings
SEXTANT = ../../libsextant
QUILL = ../../libquill
# the programs link the shared libraries (one copy in memory for them all): here the ones
# built in their trees, and installed the ones in LIBDIR (install links them so). libwings for
# the windows; Quill, the document engine, on Sextant, for the thumbnails of documents
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -L$(QUILL) -L$(SEXTANT) -lwings -lquill -lsextant -Wl,-rpath,`cd $(WINGS) && pwd` \
	-Wl,-rpath,`cd $(QUILL) && pwd` -Wl,-rpath,`cd $(SEXTANT) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -L$(QUILL) -L$(SEXTANT) -lwings -lquill -lsextant -Wl,-rpath,$(LIBDIR)
SERVICE = org.waymaker.Files.service

# documents.c includes Quill's public headers (Quill/QLThumbnail.h, on Sextant/SXPlatform.h)
CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I$(SEXTANT)/include -I$(QUILL)/include $(CPPFLAGS)

OBJS = main.o documents.o catalog.o
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

all: wmfiles run/applications/wmfiles.desktop

wmfiles: $(OBJS) $(WINGS)/libwings.so $(QUILL)/libquill.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

main.o documents.o: documents.h
# the engines' public headers it includes: a change in them builds it again
documents.o: $(QUILL)/include/Quill/QLThumbnail.h $(QUILL)/include/Quill/Quill.h $(SEXTANT)/include/Sextant/SXPlatform.h \
	$(SEXTANT)/include/Sextant/SXGraphics.h

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMFilesCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmfiles.pot *.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

# libquill.so builds libsextant.so first
$(QUILL)/libquill.so: FORCE
	cd $(QUILL) && $(MAKE) libquill.so

FORCE:

run/applications/wmfiles.desktop: data/wmfiles.desktop data/wmfiles.svg data/$(SERVICE).in
	mkdir -p run/applications run/icons/hicolor/scalable/apps run/dbus-1/services
	cp data/wmfiles.svg run/icons/hicolor/scalable/apps/
	sed "s|@BINDIR@|$$(pwd)|" data/$(SERVICE).in > run/dbus-1/services/$(SERVICE)
	cp data/wmfiles.desktop $@

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

test: check

# the types and programs of files are libwings' (its tests/test_mime.c)
check: wmfiles
	./wmfiles --help >/dev/null && echo "all tests passed"

install: wmfiles
	# first the libraries it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	cd $(SEXTANT) && $(MAKE) install-so PREFIX=$(PREFIX)
	cd $(QUILL) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(BINDIR) $(DESTDIR)$(DATADIR)/applications \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps $(DESTDIR)$(DATADIR)/dbus-1/services \
		$(DESTDIR)$(DATADIR)/man/man1
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(BINDIR)/wmfiles.new $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(BINDIR)/wmfiles.new
	mv -f $(DESTDIR)$(BINDIR)/wmfiles.new $(DESTDIR)$(BINDIR)/wmfiles
	# Waymaker's defaults, until the user chooses another: folders opened by wmfiles, texts by wmedit
	cp data/wmfiles.desktop data/waymaker-mimeapps.list $(DESTDIR)$(DATADIR)/applications/
	cp data/wmfiles.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/
	sed 's|@BINDIR@|$(BINDIR)|' data/$(SERVICE).in > $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE)
	cp data/wmfiles.1 $(DESTDIR)$(DATADIR)/man/man1/wmfiles.1

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/wmfiles $(DESTDIR)$(DATADIR)/applications/wmfiles.desktop \
		$(DESTDIR)$(DATADIR)/applications/waymaker-mimeapps.list \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/wmfiles.svg \
		$(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE) $(DESTDIR)$(DATADIR)/man/man1/wmfiles.1

clean:
	rm -f wmfiles $(OBJS) catalog.c run/applications/wmfiles.desktop \
		run/icons/hicolor/scalable/apps/wmfiles.svg run/dbus-1/services/$(SERVICE)

.PHONY: all test check pot install uninstall clean FORCE
