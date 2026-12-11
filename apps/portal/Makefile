# portal -- xdg-desktop-portal-waymaker, the file chooser of the programs (browsers,
# Flatpak) from libwings' open and save panels
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). No GTK, no Qt, no libdbus.
#
#   make            build it (builds $(WINGS) first)
#   make pot        po/portal.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local
#   make uninstall PREFIX=/usr/local
#
# Installed: the program in $(PREFIX)/libexec, the D-Bus service that starts it
# ($(PREFIX)/share/dbus-1/services) and its portal file for xdg-desktop-portal
# ($(PREFIX)/share/xdg-desktop-portal/portals; waymaker-portals.conf, from src/,
# makes it the file chooser of Waymaker sessions), and its .desktop file
# ($(PREFIX)/share/applications, hidden from the menus: what names its
# windows and gives them their icon, by their app_id).
#
# Built: run/, the same D-Bus service, portal and .desktop files for this build's
# program, which make run (the top Makefile) puts first in XDG_DATA_DIRS: the
# bus of the nested session starts this portal, not an older installed one.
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
LIBEXECDIR = $(PREFIX)/libexec
DATADIR = $(PREFIX)/share
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

PROGRAM = xdg-desktop-portal-waymaker
SERVICE = org.freedesktop.impl.portal.desktop.waymaker.service
DESKTOP = $(PROGRAM).desktop
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

all: FORCE $(PROGRAM) run/dbus-1/services/$(SERVICE)

$(PROGRAM): $(PROGRAM).o catalog.o $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(PROGRAM).o catalog.o $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

run/dbus-1/services/$(SERVICE): data/$(SERVICE).in data/waymaker.portal data/$(DESKTOP).in
	mkdir -p run/dbus-1/services run/xdg-desktop-portal/portals run/applications
	sed "s|@LIBEXECDIR@|$$(pwd)|" data/$(SERVICE).in > $@
	sed "s|@LIBEXECDIR@|$$(pwd)|" data/$(DESKTOP).in > run/applications/$(DESKTOP)
	cp data/waymaker.portal run/xdg-desktop-portal/portals/

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c PortalCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/portal.pot *.c

test: check

check: FORCE $(PROGRAM)
	./$(PROGRAM) --help >/dev/null && echo "all tests passed"

install: FORCE $(PROGRAM)
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(LIBEXECDIR) $(DESTDIR)$(DATADIR)/dbus-1/services \
		$(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals $(DESTDIR)$(DATADIR)/applications
	rm -f $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM) $(PROGRAM).o catalog.o $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	sed 's|@LIBEXECDIR@|$(LIBEXECDIR)|' data/$(SERVICE).in > $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE)
	cp data/waymaker.portal $(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals/
	sed 's|@LIBEXECDIR@|$(LIBEXECDIR)|' data/$(DESKTOP).in > $(DESTDIR)$(DATADIR)/applications/$(DESKTOP)

uninstall:
	rm -f $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM) $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE) \
		$(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals/waymaker.portal \
		$(DESTDIR)$(DATADIR)/applications/$(DESKTOP)

clean:
	rm -f $(PROGRAM) *.o catalog.c run/dbus-1/services/$(SERVICE) run/xdg-desktop-portal/portals/waymaker.portal \
		run/applications/$(DESKTOP)

.PHONY: all test check pot install uninstall clean FORCE
