# wmpolkit -- the authentication agent of Waymaker's session (polkit), on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). Nothing of polkit is linked: it is spoken to on the
# system bus and through its helper.
#
#   make            wmpolkit (builds $(WINGS) first)
#   make pot        po/wmpolkit.pot from the texts marked _() and N_()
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
# the session starts it from /etc/xdg/autostart, whatever PREFIX is
SYSCONFDIR = /etc
# the other installations that share the files of SYSCONFDIR (uninstall keeps them for those)
OTHER_PREFIXES = /usr /usr/local
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

OBJS = main.o catalog.o
PO_FILES = po/pt_BR.po

all: FORCE wmpolkit

wmpolkit: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMPolkitCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmpolkit.pot main.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

test: check

check: FORCE wmpolkit

install: FORCE wmpolkit
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(SYSCONFDIR)/xdg/autostart $(DESTDIR)$(PREFIX)/lib/systemd/user
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wmpolkit.new $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmpolkit.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wmpolkit.new $(DESTDIR)$(PREFIX)/bin/wmpolkit
	cp data/wmpolkit.desktop $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmpolkit.desktop
	sed -e 's|@BINDIR@|$(PREFIX)/bin|g' data/wmpolkit.service > $(DESTDIR)$(PREFIX)/lib/systemd/user/wmpolkit.service

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmpolkit $(DESTDIR)$(PREFIX)/lib/systemd/user/wmpolkit.service
	# SYSCONFDIR's file is shared with an installation in another PREFIX: kept while it is there
	@other=; [ -n "$(DESTDIR)" ] || for p in $(OTHER_PREFIXES); do \
		[ "$$p" = "$(PREFIX)" ] || [ ! -e "$$p/bin/wmpolkit" ] || other=$$p; done; \
	if [ -n "$$other" ]; then echo "wmpolkit: $(SYSCONFDIR)/xdg/autostart/wmpolkit.desktop kept, for $$other"; \
	else rm -f $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmpolkit.desktop; fi

clean:
	rm -f wmpolkit $(OBJS) catalog.c

.PHONY: all test check pot install uninstall clean FORCE
