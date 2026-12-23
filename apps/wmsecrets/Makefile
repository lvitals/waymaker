# wmsecrets -- the keyring of Waymaker's session (the freedesktop Secret Service), on libwings
#
# Plain POSIX make; needs a C99 compiler, libc, libwings (built from
# $(WINGS)) and libsodium (the key from the password and the cipher:
# Arch's libsodium). D-Bus is spoken by libwings itself: nothing of libdbus.
#
#   make            wmsecrets (builds $(WINGS) first)
#   make check      the keyring file, and the service on a dbus-daemon of its own
#   make pot        po/wmsecrets.pot from the texts marked _() and N_()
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
# libsodium: the system's on Linux, the packages' on the BSDs (/usr/local, NetBSD's /usr/pkg)
SODIUM_PREFIX = $$(case "$$(uname -s)" in (FreeBSD|DragonFly|OpenBSD) echo /usr/local ;; (NetBSD) echo /usr/pkg ;; esac)
SODIUM_CFLAGS = $$(p=$(SODIUM_PREFIX); [ -z "$$p" ] || echo -I$$p/include)
SODIUM_LIBS = $$(p=$(SODIUM_PREFIX); [ -z "$$p" ] || echo -L$$p/lib -Wl,-rpath,$$p/lib) -lsodium
LIBS = $(SODIUM_LIBS) -lm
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

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I$(WINGS)/src -I$(WINGS)/tests $(SODIUM_CFLAGS) $(CPPFLAGS)

OBJS = main.o store.o service.o prompt.o control.o dh.o helper.o catalog.o
# where the keyring's helper is (wmkeys-broker, of apps/wmkeys): the only program given sealed items
LIBEXECDIR = $(PREFIX)/libexec
HELPER_FLAGS = -DWMSECRETS_HELPER='"$(LIBEXECDIR)/wmkeys-broker"'
HEADERS = wmsecrets.h
PO_FILES = po/pt_BR.po
TESTS = tests/test_store tests/test_service

all: FORCE wmsecrets

wmsecrets: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

$(OBJS): $(HEADERS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMSecretsCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmsecrets.pot main.c prompt.c service.c helper.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

helper.o: helper.c $(HEADERS)
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) $(HELPER_FLAGS) -I. -c -o $@ helper.c

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -I. -c -o $@ $<

# --- tests ---------------------------------------------------------------

tests/test_store.o: $(HEADERS) $(WINGS)/tests/test.h

tests/test_store: tests/test_store.o store.o dh.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_store.o store.o dh.o $(WINGS)/libwings.a $(LIBS)

tests/test_service.o: $(HEADERS) $(WINGS)/tests/test.h

tests/test_service: tests/test_service.o dh.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_service.o dh.o $(WINGS)/libwings.a $(LIBS)

test: check

check: FORCE wmsecrets $(TESTS)
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

install: FORCE wmsecrets
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(SYSCONFDIR)/xdg/autostart $(DESTDIR)$(PREFIX)/lib/systemd/user \
		$(DESTDIR)$(PREFIX)/share/man/man1 $(DESTDIR)$(PREFIX)/share/dbus-1/services
	# the helper where this PREFIX puts it
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) $(HELPER_FLAGS) -I. -c -o helper.installed.o helper.c
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wmsecrets.new `echo $(OBJS) | sed s/helper.o/helper.installed.o/` $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmsecrets.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wmsecrets.new $(DESTDIR)$(PREFIX)/bin/wmsecrets
	cp data/wmsecrets.desktop $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmsecrets.desktop
	sed -e 's|@BINDIR@|$(PREFIX)/bin|g' data/wmsecrets.service > $(DESTDIR)$(PREFIX)/lib/systemd/user/wmsecrets.service
	# asked for before it runs (or after it ended): the bus starts it, not another keyring
	sed -e 's|@BINDIR@|$(PREFIX)/bin|g' data/org.freedesktop.secrets.service > \
		$(DESTDIR)$(PREFIX)/share/dbus-1/services/org.freedesktop.secrets.service
	cp data/wmsecrets.1 $(DESTDIR)$(PREFIX)/share/man/man1/wmsecrets.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmsecrets \
		$(DESTDIR)$(PREFIX)/lib/systemd/user/wmsecrets.service $(DESTDIR)$(PREFIX)/share/man/man1/wmsecrets.1 \
		$(DESTDIR)$(PREFIX)/share/dbus-1/services/org.freedesktop.secrets.service
	# SYSCONFDIR's file is shared with an installation in another PREFIX: kept while it is there
	@other=; [ -n "$(DESTDIR)" ] || for p in $(OTHER_PREFIXES); do \
		[ "$$p" = "$(PREFIX)" ] || [ ! -e "$$p/bin/wmsecrets" ] || other=$$p; done; \
	if [ -n "$$other" ]; then echo "wmsecrets: $(SYSCONFDIR)/xdg/autostart/wmsecrets.desktop kept, for $$other"; \
	else rm -f $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmsecrets.desktop; fi

clean:
	rm -f wmsecrets $(OBJS) helper.installed.o catalog.c $(TESTS) tests/*.o

.PHONY: all test check pot install uninstall clean FORCE
