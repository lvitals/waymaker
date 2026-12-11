# wmcast -- xdg-desktop-portal-wmcast, the screen shared by the programs (ScreenCast),
# after xdg-desktop-portal-wlr, in libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). No libpipewire, no sd-bus, no libwayland.
#
#   make            build it (builds $(WINGS) first)
#   make check      the program answers (also: make test)
#   make install PREFIX=/usr/local
#   make uninstall PREFIX=/usr/local
#
# Installed: the program in $(PREFIX)/libexec, the D-Bus service that starts it
# ($(PREFIX)/share/dbus-1/services) and its portal file for xdg-desktop-portal
# ($(PREFIX)/share/xdg-desktop-portal/portals; waymaker-portals.conf, from the compositor (src),
# makes it the screen cast of Waymaker sessions).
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

PROGRAM = xdg-desktop-portal-wmcast
SERVICE = org.freedesktop.impl.portal.desktop.wmcast.service
OBJS = main.o pipewire.o

all: FORCE $(PROGRAM)

$(PROGRAM): $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

$(OBJS): pipewire.h

test: check

check: FORCE $(PROGRAM)
	./$(PROGRAM) --help >/dev/null && echo "all tests passed"

install: FORCE $(PROGRAM)
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(LIBEXECDIR) $(DESTDIR)$(DATADIR)/dbus-1/services \
		$(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals
	rm -f $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM) $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	sed 's|@LIBEXECDIR@|$(LIBEXECDIR)|' data/$(SERVICE).in > $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE)
	cp data/wmcast.portal $(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals/

uninstall:
	rm -f $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM) $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE) \
		$(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals/wmcast.portal

clean:
	rm -f $(PROGRAM) *.o

.PHONY: all test check install uninstall clean FORCE
