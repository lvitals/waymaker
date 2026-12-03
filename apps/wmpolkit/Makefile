# wmpolkit -- the authentication agent of Waymaker's session (polkit), on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from ../../libwings). Nothing of polkit is linked: it is spoken to on the
# system bus and through its helper.
#
#   make            wmpolkit (builds ../../libwings first)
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
SYSCONFDIR = /etc
WINGS = ../../libwings
# the programs link libwings.so (one copy in memory for them all), found beside them:
# PREFIX/lib once installed, ../lib in this tree (made with it); the tests libwings.a
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,'$$ORIGIN/../lib'

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

OBJS = main.o catalog.o
PO_FILES = po/pt_BR.po

all: wmpolkit

wmpolkit: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMPolkitCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmpolkit.pot main.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

# the library and, beside the programs, ../lib: where they look for it (as installed)
$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so
	ln -sfn ../libwings ../lib

FORCE:

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

test: check

check: wmpolkit

install: wmpolkit
	# first the library it loads, its version (libwings.so.<sum>)
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(SYSCONFDIR)/xdg/autostart $(DESTDIR)$(PREFIX)/lib/systemd/user
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	cp wmpolkit $(DESTDIR)$(PREFIX)/bin/wmpolkit.new
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmpolkit.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wmpolkit.new $(DESTDIR)$(PREFIX)/bin/wmpolkit
	cp data/wmpolkit.desktop $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmpolkit.desktop
	sed -e 's|@BINDIR@|$(PREFIX)/bin|g' data/wmpolkit.service > $(DESTDIR)$(PREFIX)/lib/systemd/user/wmpolkit.service

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmpolkit $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmpolkit.desktop \
		$(DESTDIR)$(PREFIX)/lib/systemd/user/wmpolkit.service

clean:
	rm -f wmpolkit $(OBJS) catalog.c

.PHONY: all test check pot install uninstall clean FORCE
