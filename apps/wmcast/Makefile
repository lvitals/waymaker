# wmcast -- xdg-desktop-portal-wmcast, the screen shared by the programs (ScreenCast),
# after xdg-desktop-portal-wlr, in libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from ../../libwings). No libpipewire, no sd-bus, no libwayland.
#
#   make            build it (builds ../../libwings first)
#   make check      the program answers (also: make test)
#   make install PREFIX=/usr/local
#   make uninstall PREFIX=/usr/local
#
# Installed: the program in $(PREFIX)/libexec, the D-Bus service that starts it
# ($(PREFIX)/share/dbus-1/services) and its portal file for xdg-desktop-portal
# ($(PREFIX)/share/xdg-desktop-portal/portals; waymaker-portals.conf, from ../../src,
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
WINGS = ../../libwings
# the programs link libwings.so (one copy in memory for them all), found beside them:
# PREFIX/lib once installed, ../lib in this tree (made with it); the tests libwings.a
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,'$$ORIGIN/../lib'

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

PROGRAM = xdg-desktop-portal-wmcast
SERVICE = org.freedesktop.impl.portal.desktop.wmcast.service
OBJS = main.o pipewire.o

all: $(PROGRAM)

$(PROGRAM): $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a

# the library and, beside the programs, ../lib: where they look for it (as installed)
$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so
	ln -sfn ../libwings ../lib

FORCE:

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

$(OBJS): pipewire.h

test: check

check: $(PROGRAM)
	./$(PROGRAM) --help >/dev/null && echo "all tests passed"

install: $(PROGRAM)
	# first the library it loads, its version (libwings.so.<sum>)
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(LIBEXECDIR) $(DESTDIR)$(DATADIR)/dbus-1/services \
		$(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals
	rm -f $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	cp $(PROGRAM) $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	chmod 755 $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM)
	sed 's|@LIBEXECDIR@|$(LIBEXECDIR)|' data/$(SERVICE).in > $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE)
	cp data/wmcast.portal $(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals/

uninstall:
	rm -f $(DESTDIR)$(LIBEXECDIR)/$(PROGRAM) $(DESTDIR)$(DATADIR)/dbus-1/services/$(SERVICE) \
		$(DESTDIR)$(DATADIR)/xdg-desktop-portal/portals/wmcast.portal

clean:
	rm -f $(PROGRAM) *.o

.PHONY: all test check install uninstall clean FORCE
