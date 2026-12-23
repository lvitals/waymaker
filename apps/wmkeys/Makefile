# wmkeys -- the keys and passwords of the session, on libwings
#
# Plain POSIX make; needs a C99 compiler, libc and libwings (built from
# $(WINGS)). The window and the command line (wmkeys) need nothing else;
# the keyring's helper (wmkeys-broker, started by wmsecrets) also links
# OpenSSL (Arch: openssl), for the OAuth providers: nothing else does.
#
#   make            wmkeys and wmkeys-broker (builds $(WINGS) first)
#   make check      the JSON, the grants and the broker against wmsecrets and a provider of the test's
#   make pot        po/wmkeys.pot from the texts marked _() and N_()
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
# TLS for the providers (https.c): OpenSSL, as pkg-config openssl names it
OPENSSL_LIBS = -lssl -lcrypto -lpthread
# the key of a backup from its passphrase, and its cipher (Arch: libsodium); the broker alone
# (the system's on Linux, the packages' on the BSDs: /usr/local, NetBSD's /usr/pkg)
SODIUM_PREFIX = $$(case "$$(uname -s)" in (FreeBSD|DragonFly|OpenBSD) echo /usr/local ;; (NetBSD) echo /usr/pkg ;; esac)
SODIUM_CFLAGS = $$(p=$(SODIUM_PREFIX); [ -z "$$p" ] || echo -I$$p/include)
SODIUM_LIBS = $$(p=$(SODIUM_PREFIX); [ -z "$$p" ] || echo -L$$p/lib -Wl,-rpath,$$p/lib) -lsodium
PREFIX = /usr/local
LIBEXECDIR = $(PREFIX)/libexec
DATADIR = $(PREFIX)/share/wmkeys
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I. $(SODIUM_CFLAGS) $(CPPFLAGS)
DATA_FLAGS = -DWMKEYS_DATADIR='"$(DATADIR)"'

OBJS = main.o view.o gui.o cli.o tools.o ssh.o pgp.o keyservers.o project.o proto.o catalog.o
BROKER_OBJS = broker.o backup.o proxy.o keyringfile.o oauth.o https.o json.o keyring.o confirm.o proto.o catalog.o
HEADERS = wmkeys.h broker.h gui.h
PO_FILES = po/pt_BR.po
TESTS = tests/test_json tests/test_env tests/test_broker

all: FORCE wmkeys wmkeys-broker

wmkeys: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

wmkeys-broker: $(BROKER_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(BROKER_OBJS) $(WINGS_LINK) $(OPENSSL_LIBS) $(SODIUM_LIBS) $(LIBS)

$(OBJS) $(BROKER_OBJS): $(HEADERS)

oauth.o: oauth.c $(HEADERS)
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) $(DATA_FLAGS) -c -o $@ oauth.c

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMKeysCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmkeys.pot main.c view.c gui.c cli.c project.c tools.c ssh.c pgp.c keyservers.c proto.c broker.c backup.c proxy.c keyringfile.c oauth.c https.c keyring.c confirm.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

# --- tests ---------------------------------------------------------------

tests/test_json.o: tests/test_json.c $(HEADERS) $(WINGS)/tests/test.h
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -I$(WINGS)/tests -c -o $@ tests/test_json.c

tests/test_json: tests/test_json.o json.o proto.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_json.o json.o proto.o $(WINGS)/libwings.a $(LIBS)

tests/test_env.o: tests/test_env.c $(HEADERS) $(WINGS)/tests/test.h
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -I$(WINGS)/tests -c -o $@ tests/test_env.c

tests/test_env: tests/test_env.o project.o proto.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_env.o project.o proto.o $(WINGS)/libwings.a $(LIBS)

tests/test_broker.o: tests/test_broker.c $(HEADERS) $(WINGS)/tests/test.h
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -I$(WINGS)/tests -c -o $@ tests/test_broker.c

tests/test_broker: tests/test_broker.o proto.o json.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_broker.o proto.o json.o $(WINGS)/libwings.a -lcrypto $(LIBS)

# the broker of the tests: the person always allows (no screen to click on); never installed
TEST_BROKER_OBJS = broker.o backup.o proxy.o keyringfile.o oauth.o https.o json.o keyring.o tests/confirm_allow.o proto.o catalog.o

tests/confirm_allow.o: tests/confirm_allow.c $(HEADERS)
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ tests/confirm_allow.c

tests/wmkeys-broker-test: $(TEST_BROKER_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(TEST_BROKER_OBJS) $(WINGS_LINK) $(OPENSSL_LIBS) $(SODIUM_LIBS) $(LIBS)

test: check

# the broker is run by the wmsecrets of the tree (TOP, given by the top Makefile)
check: FORCE wmkeys wmkeys-broker tests/wmkeys-broker-test $(TESTS)
	@failed=0; for t in $(TESTS); do WMSECRETS="$(TOP)/apps/wmsecrets/wmsecrets" ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

install: FORCE wmkeys wmkeys-broker
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(LIBEXECDIR) \
		$(DESTDIR)$(PREFIX)/share/applications $(DESTDIR)$(PREFIX)/share/man/man1 \
		$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) $(DATA_FLAGS) -c -o oauth.installed.o oauth.c
	# put beside them, then renamed over them: those being run are replaced too, and go on as they were
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wmkeys.new $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(LIBEXECDIR)/wmkeys-broker.new `echo $(BROKER_OBJS) | sed s/oauth.o/oauth.installed.o/` \
		$(WINGS_LINK_INSTALLED) $(OPENSSL_LIBS) $(SODIUM_LIBS) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/wmkeys.new $(DESTDIR)$(LIBEXECDIR)/wmkeys-broker.new
	mv -f $(DESTDIR)$(PREFIX)/bin/wmkeys.new $(DESTDIR)$(PREFIX)/bin/wmkeys
	mv -f $(DESTDIR)$(LIBEXECDIR)/wmkeys-broker.new $(DESTDIR)$(LIBEXECDIR)/wmkeys-broker
	cp data/wmkeys.desktop $(DESTDIR)$(PREFIX)/share/applications/wmkeys.desktop
	cp data/wmkeys.1 $(DESTDIR)$(PREFIX)/share/man/man1/wmkeys.1
	cp data/icons/hicolor/scalable/apps/wmkeys.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/wmkeys.svg

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/wmkeys $(DESTDIR)$(LIBEXECDIR)/wmkeys-broker \
		$(DESTDIR)$(PREFIX)/share/applications/wmkeys.desktop $(DESTDIR)$(PREFIX)/share/man/man1/wmkeys.1 \
		$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/wmkeys.svg

clean:
	rm -f wmkeys wmkeys-broker $(OBJS) $(BROKER_OBJS) oauth.installed.o catalog.c $(TESTS) tests/wmkeys-broker-test tests/*.o

.PHONY: all test check pot install uninstall clean FORCE
