# wmsecrets -- the keyring of Waymaker's session (the freedesktop Secret Service), on libwings
#
# Plain POSIX make; needs a C99 compiler, libc, libwings (built from
# ../../libwings) and libsodium (the key from the password and the cipher:
# Arch's libsodium). D-Bus is spoken by libwings itself: nothing of libdbus.
#
#   make            wmsecrets (builds ../../libwings first)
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
LIBS = -lsodium -lm
PREFIX = /usr/local
SYSCONFDIR = /etc
WINGS = ../../libwings
# the programs link libwings.so (one copy in memory for them all), found beside them:
# PREFIX/lib once installed, ../lib in this tree (made with it); the tests libwings.a
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,'$$ORIGIN/../lib'

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

OBJS = main.o store.o service.o prompt.o control.o dh.o catalog.o
HEADERS = wmsecrets.h
PO_FILES = po/pt_BR.po
TESTS = tests/test_store tests/test_service

all: wmsecrets

wmsecrets: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

$(OBJS): $(HEADERS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMSecretsCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmsecrets.pot main.c prompt.c service.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

# the library and, beside the programs, ../lib: where they look for it (as installed)
$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so
	ln -sfn ../libwings ../lib

FORCE:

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

check: wmsecrets $(TESTS)
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

install: wmsecrets
	# first the library it loads, its version (libwings.so.<sum>)
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(SYSCONFDIR)/xdg/autostart $(DESTDIR)$(PREFIX)/lib/systemd/user \
		$(DESTDIR)$(PREFIX)/share/man/man1
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	cp wmsecrets $(DESTDIR)$(PREFIX)/bin/wmsecrets.new
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmsecrets.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wmsecrets.new $(DESTDIR)$(PREFIX)/bin/wmsecrets
	cp data/wmsecrets.desktop $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmsecrets.desktop
	sed -e 's|@BINDIR@|$(PREFIX)/bin|g' data/wmsecrets.service > $(DESTDIR)$(PREFIX)/lib/systemd/user/wmsecrets.service
	cp data/wmsecrets.1 $(DESTDIR)$(PREFIX)/share/man/man1/wmsecrets.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmsecrets $(DESTDIR)$(SYSCONFDIR)/xdg/autostart/wmsecrets.desktop \
		$(DESTDIR)$(PREFIX)/lib/systemd/user/wmsecrets.service $(DESTDIR)$(PREFIX)/share/man/man1/wmsecrets.1

clean:
	rm -f wmsecrets $(OBJS) catalog.c $(TESTS) tests/*.o

.PHONY: all test check pot install uninstall clean FORCE
