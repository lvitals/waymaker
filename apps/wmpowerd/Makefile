# wmpowerd -- the power profiles of the computer on the system bus
# (power-profiles-daemon's interface), on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). Nothing is linked: the bus is libwings' own D-Bus,
# /sys is read as files, the BSDs' sysctl(8) run as a program.
#
#   make            wmpowerd (builds $(WINGS) first)
#   make check      the drivers on a /sys and a sysctl of the tests, the service on a bus
#                   of its own where there is a dbus-daemon (also: make test)
#   make install PREFIX=/usr/local
#   make uninstall PREFIX=/usr/local
#
# Installed: the program in $(LIBEXECDIR); the D-Bus activation of both
# names of the interface ($(DATADIR)/dbus-1/system-services), the bus'
# policy that lets root own them (the system.d that the bus' own system.conf
# names: /etc/dbus-1 on Linux, /usr/local/etc/dbus-1 with FreeBSD's ports,
# /usr/pkg/etc/dbus-1 with pkgsrc, whatever PREFIX is; or BUSPOLICYDIR), polkit's
# actions ($(DATADIR)/polkit-1/actions) and the systemd unit
# ($(PREFIX)/lib/systemd/system). Where systemd does not run, the bus
# starts the program itself when it is first asked.
#
# Only one service may answer for the interface: install refuses while
# another one's activation file is there (power-profiles-daemon, tlp-pd).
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
SYSTEMDDIR = $(PREFIX)/lib/systemd/system
# the bus' policy: where the system bus reads it, whatever PREFIX is (see BUS_POLICY_DIR)
SYSCONFDIR = /etc
# empty: the absolute <includedir> of the bus' system.conf, else $(SYSCONFDIR)/dbus-1/system.d
BUSPOLICYDIR =
# the other installations that share the files of SYSCONFDIR (uninstall keeps them for those)
OTHER_PREFIXES = /usr /usr/local
STATEDIR = /var/lib/wmpowerd
VERSION = 0.1
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I$(WINGS)/tests -DWMPOWERD_VERSION='"$(VERSION)"' \
	-DWMPOWERD_STATE_DIR='"$(STATEDIR)"' $(CPPFLAGS)

OBJS = main.o drivers.o choice.o
HEADERS = wmpowerd.h
SERVICES = org.freedesktop.UPower.PowerProfiles.service net.hadess.PowerProfiles.service
BUS_POLICY = org.waymaker.PowerProfiles.conf
POLKIT_POLICY = org.waymaker.powerprofiles.policy
TESTS = tests/test_wmpowerd tests/test_service
TEST_TOOLS = tests/fakesysctl
# sets d to the directory of the bus' policies: the system bus' own system.conf names it
BUS_POLICY_DIR = d="$(BUSPOLICYDIR)"; \
	if [ -z "$$d" ]; then for c in /usr/share /usr/local/share /usr/pkg/share /etc /usr/local/etc /usr/pkg/etc; do \
		[ -f $$c/dbus-1/system.conf ] || continue; \
		d=`sed -n 's|.*<includedir>\(/[^<]*/system\.d\)</includedir>.*|\1|p' $$c/dbus-1/system.conf | sed -n 1p`; \
		[ -n "$$d" ] || d=$$c/dbus-1/system.d; break; done; fi; \
	[ -n "$$d" ] || d=$(SYSCONFDIR)/dbus-1/system.d

all: FORCE wmpowerd

wmpowerd: $(OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS)/libwings.a $(LIBS)

$(OBJS): $(HEADERS)

main.o: dirs.stamp

# the paths compiled in, as this make has them: changed (make, then make install
# with another PREFIX), what has them is compiled again
dirs.stamp: FORCE
	@echo '$(STATEDIR) $(VERSION)' > dirs.stamp.new; \
	if cmp -s dirs.stamp.new dirs.stamp; then rm -f dirs.stamp.new; else mv -f dirs.stamp.new dirs.stamp; fi

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

# --- tests ---------------------------------------------------------------

tests/test_wmpowerd.o: $(HEADERS) $(WINGS)/tests/test.h

tests/test_wmpowerd: tests/test_wmpowerd.o drivers.o choice.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_wmpowerd.o drivers.o choice.o $(WINGS)/libwings.a $(LIBS)

tests/test_service.o: $(WINGS)/tests/test.h

tests/test_service: tests/test_service.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_service.o $(WINGS)/libwings.a $(LIBS)

tests/fakesysctl: tests/fakesysctl.c
	$(CC) $(CFLAGS) -o $@ tests/fakesysctl.c

test: check

check: FORCE wmpowerd $(TESTS) $(TEST_TOOLS)
	./wmpowerd --help >/dev/null
	failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# --- install ---------------------------------------------------------------

install: FORCE wmpowerd
	@for dir in $(DESTDIR)$(DATADIR)/dbus-1/system-services /usr/share/dbus-1/system-services \
		    /usr/local/share/dbus-1/system-services; do \
		for s in $(SERVICES); do \
			if [ -f "$$dir/$$s" ] && ! grep -q wmpowerd "$$dir/$$s"; then \
				echo "$$dir/$$s belongs to another power profiles service:" \
				     "remove power-profiles-daemon or tlp-pd first"; \
				exit 1; \
			fi; \
		done; \
	done
	mkdir -p $(DESTDIR)$(LIBEXECDIR) $(DESTDIR)$(DATADIR)/dbus-1/system-services \
		$(DESTDIR)$(DATADIR)/polkit-1/actions $(DESTDIR)$(SYSTEMDDIR) $(DESTDIR)$(STATEDIR)
	rm -f $(DESTDIR)$(LIBEXECDIR)/wmpowerd
	cp wmpowerd $(DESTDIR)$(LIBEXECDIR)/wmpowerd
	chmod 755 $(DESTDIR)$(LIBEXECDIR)/wmpowerd
	for s in $(SERVICES); do \
		sed 's|@LIBEXECDIR@|$(LIBEXECDIR)|' data/$$s.in > $(DESTDIR)$(DATADIR)/dbus-1/system-services/$$s; \
	done
	@$(BUS_POLICY_DIR); echo "cp data/$(BUS_POLICY) $(DESTDIR)$$d/$(BUS_POLICY)"; \
	mkdir -p $(DESTDIR)$$d && cp data/$(BUS_POLICY) $(DESTDIR)$$d/$(BUS_POLICY)
	cp data/$(POLKIT_POLICY) $(DESTDIR)$(DATADIR)/polkit-1/actions/$(POLKIT_POLICY)
	sed 's|@LIBEXECDIR@|$(LIBEXECDIR)|' data/wmpowerd.service.in > $(DESTDIR)$(SYSTEMDDIR)/wmpowerd.service

uninstall:
	rm -f $(DESTDIR)$(LIBEXECDIR)/wmpowerd \
		$(DESTDIR)$(DATADIR)/polkit-1/actions/$(POLKIT_POLICY) $(DESTDIR)$(SYSTEMDDIR)/wmpowerd.service
	for s in $(SERVICES); do rm -f $(DESTDIR)$(DATADIR)/dbus-1/system-services/$$s; done
	# the bus' policy is shared with an installation in another PREFIX: kept while it is there
	@$(BUS_POLICY_DIR); other=; [ -n "$(DESTDIR)" ] || for p in $(OTHER_PREFIXES); do \
		[ "$$p" = "$(PREFIX)" ] || [ ! -e "$$p/libexec/wmpowerd" ] || other=$$p; done; \
	if [ -n "$$other" ]; then echo "wmpowerd: $$d/$(BUS_POLICY) kept, for $$other"; \
	else rm -f $(DESTDIR)$$d/$(BUS_POLICY); fi

clean:
	rm -f wmpowerd $(OBJS) $(TESTS) $(TEST_TOOLS) tests/*.o dirs.stamp dirs.stamp.new
	rm -rf tests/root.tmp tests/sysctl.tmp tests/service.tmp

.PHONY: all test check install uninstall clean FORCE
