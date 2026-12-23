# wdm -- the login manager of Waymaker, on libwings
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). PAM is opened at run time (dlopen): its header,
# <security/pam_appl.h>, is all the build reads of it; nothing is linked.
# OpenBSD has no PAM: BSD Authentication, in its libc. The BSDs' libutil
# (setusercontext, login) is part of their base system.
#
#   make            wdm, wdm-greeter, wdm-config (builds $(WINGS) first)
#   make check      run the tests (also: make test)
#   make nested     wdm --nested: the login screen in a window of this desktop,
#                   then wterm as you (make run at the top runs Waymaker)
#   make pot        po/wdm.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local
#                   the programs, and the service of this system: systemd,
#                   OpenRC or runit on Linux; rc.d on FreeBSD, DragonFly, NetBSD
#                   and OpenBSD (INIT=systemd|openrc|runit|freebsd|netbsd|openbsd
#                   to choose); the user wdm made when missing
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
# dlopen: in libc on glibc 2.34 and later, musl and the BSDs; older glibc wants -ldl
DL_LIBS =
PREFIX = /usr/local
# the init scripts and the settings (xdg/waymaker/WDM) are read from /etc, whatever PREFIX is
SYSCONFDIR = /etc
# the other installations that share the files of SYSCONFDIR (uninstall keeps them for those)
OTHER_PREFIXES = /usr /usr/local
LIBEXECDIR = $(PREFIX)/libexec
SBINDIR = $(PREFIX)/sbin
# PAM reads /etc/pam.d on every system (Linux-PAM, OpenPAM), whatever PREFIX and SYSCONFDIR
# are: $(PREFIX)/etc/pam.d is read by no Linux PAM nor NetBSD's (wdm could log no one in)
PAMDIR = /etc/pam.d
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)
# the service manager: empty, the one this system runs
INIT =
# the login screen's user, as the settings name it (GreeterUser)
GREETER_USER = wdm
GREETER_COMMENT = Waymaker login screen

DIRS = -DWDM_LIBEXEC_DIR=\"$(LIBEXECDIR)\" -DWDM_PAM_DIR=\"$(PAMDIR)\"
CPPFLAGS_ALL = -I$(WINGS)/include -I$(WINGS)/src -I$(WINGS)/tests $(DIRS) $(CPPFLAGS)

COMMON_OBJS = config.o sessions.o proto.o keyboard.o
DAEMON_OBJS = daemon.o auth.o worker.o vt.o $(COMMON_OBJS)
GREETER_OBJS = greeter.o catalog.o $(COMMON_OBJS)
CONFIG_OBJS = wdm-config.o config.o proto.o
SOURCES = greeter.c daemon.c
PO_FILES = po/pt_BR.po
TESTS = tests/test_wdm tests/test_greeter
PAM_FILES = wdm-password wdm-fingerprint wdm-smartcard wdm-autologin wdm-greeter

all: FORCE wdm wdm-greeter wdm-config

# the BSDs' setusercontext, login and logout are in their libutil
wdm: $(DAEMON_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(DAEMON_OBJS) $(WINGS_LINK) $(LIBS) $(DL_LIBS) \
		`case "\`uname -s\`" in *BSD|DragonFly) echo -lutil ;; esac`

wdm-greeter: $(GREETER_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(GREETER_OBJS) $(WINGS_LINK) $(LIBS)

wdm-config: $(CONFIG_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ $(CONFIG_OBJS) $(WINGS)/libwings.a $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WDMCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wdm.pot $(SOURCES)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

$(DAEMON_OBJS) $(GREETER_OBJS) wdm-config.o: wdm.h dirs.stamp

# the paths compiled in, as this make has them: changed (make, then make install
# with another PREFIX), what has them is compiled again
dirs.stamp: FORCE
	@echo '$(LIBEXECDIR) $(PAMDIR)' > dirs.stamp.new; \
	if cmp -s dirs.stamp.new dirs.stamp; then rm -f dirs.stamp.new; else mv -f dirs.stamp.new dirs.stamp; fi

# --- tests ---------------------------------------------------------------

tests/test_wdm.o tests/test_greeter.o: wdm.h $(WINGS)/tests/test.h

tests/test_wdm: tests/test_wdm.o $(COMMON_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_wdm.o $(COMMON_OBJS) $(WINGS)/libwings.a $(LIBS)

# the login screen drawn off screen by ./wdm-greeter
tests/test_greeter: tests/test_greeter.o wdm-greeter $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_greeter.o $(WINGS)/libwings.a $(LIBS)

test: check

check: FORCE $(TESTS) wdm wdm-config
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# the login screen in a window of this desktop, your password, then wterm
nested: all
	WDM_GREETER="$$PWD/wdm-greeter" ./wdm --nested -- $${WDM_NESTED_COMMAND:-wterm}

# --- install -------------------------------------------------------------

install: FORCE all install-programs install-service

install-programs: all
	# first the library they load
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(SBINDIR) $(DESTDIR)$(LIBEXECDIR) \
		$(DESTDIR)$(PREFIX)/share/polkit-1/actions $(DESTDIR)$(PREFIX)/share/polkit-1/rules.d \
		$(DESTDIR)$(PREFIX)/share/man/man8 $(DESTDIR)$(SYSCONFDIR)/xdg/waymaker
	# put beside them, then renamed over them: those being run are replaced too, and go on as they were
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(SBINDIR)/wdm.new $(DAEMON_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS) $(DL_LIBS) \
		`case "\`uname -s\`" in *BSD|DragonFly) echo -lutil ;; esac`
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(LIBEXECDIR)/wdm-greeter.new $(GREETER_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	cp wdm-config $(DESTDIR)$(LIBEXECDIR)/wdm-config.new
	chmod 755 $(DESTDIR)$(SBINDIR)/wdm.new $(DESTDIR)$(LIBEXECDIR)/wdm-greeter.new $(DESTDIR)$(LIBEXECDIR)/wdm-config.new
	mv -f $(DESTDIR)$(SBINDIR)/wdm.new $(DESTDIR)$(SBINDIR)/wdm
	mv -f $(DESTDIR)$(LIBEXECDIR)/wdm-greeter.new $(DESTDIR)$(LIBEXECDIR)/wdm-greeter
	mv -f $(DESTDIR)$(LIBEXECDIR)/wdm-config.new $(DESTDIR)$(LIBEXECDIR)/wdm-config
	sed -e 's|@LIBEXECDIR@|$(LIBEXECDIR)|g' data/org.waymaker.wdm.policy > \
		$(DESTDIR)$(PREFIX)/share/polkit-1/actions/org.waymaker.wdm.policy
	cp data/wdm.rules $(DESTDIR)$(PREFIX)/share/polkit-1/rules.d/50-wdm.rules
	cp data/wdm.8 $(DESTDIR)$(PREFIX)/share/man/man8/wdm.8
	[ -f $(DESTDIR)$(SYSCONFDIR)/xdg/waymaker/WDM ] || cp data/WDM $(DESTDIR)$(SYSCONFDIR)/xdg/waymaker/WDM

# the service manager of this system (or INIT)
install-service:
	@init="$(INIT)"; \
	if [ -z "$$init" ]; then \
		case "`uname -s`" in \
		FreeBSD|DragonFly) init=freebsd ;; \
		NetBSD) init=netbsd ;; \
		OpenBSD) init=openbsd ;; \
		Linux) if [ -d /run/systemd/system ] || command -v systemctl >/dev/null 2>&1; then init=systemd; \
		       elif command -v openrc-run >/dev/null 2>&1; then init=openrc; \
		       elif command -v runsv >/dev/null 2>&1; then init=runit; fi ;; \
		esac; \
	fi; \
	if [ -z "$$init" ]; then \
		echo "wdm: no service manager known here: start $(SBINDIR)/wdm --syslog at boot"; \
	else \
		$(MAKE) install-$$init PREFIX="$(PREFIX)" DESTDIR="$(DESTDIR)" SYSCONFDIR="$(SYSCONFDIR)"; \
	fi

# PAM's files, kept when they are there (the administrator's)
install-pam-linux:
	mkdir -p $(DESTDIR)$(PAMDIR)
	for f in $(PAM_FILES); do \
		[ -f $(DESTDIR)$(PAMDIR)/$$f ] || cp data/pam/linux/$$f $(DESTDIR)$(PAMDIR)/$$f; done

install-pam-openpam:
	mkdir -p $(DESTDIR)$(PAMDIR)
	for f in $(PAM_FILES); do \
		[ -f $(DESTDIR)$(PAMDIR)/$$f ] || cp data/pam/openpam/$$f $(DESTDIR)$(PAMDIR)/$$f; done

install-systemd: install-pam-linux
	mkdir -p $(DESTDIR)$(PREFIX)/lib/systemd/system $(DESTDIR)$(PREFIX)/lib/sysusers.d
	sed -e 's|@SBINDIR@|$(SBINDIR)|g' data/systemd/wdm.service > $(DESTDIR)$(PREFIX)/lib/systemd/system/wdm.service
	cp data/systemd/wdm.sysusers $(DESTDIR)$(PREFIX)/lib/sysusers.d/wdm.conf
	if [ -z "$(DESTDIR)" ] && [ "`id -u`" = 0 ]; then systemd-sysusers; fi
	@echo "wdm: systemctl disable display-manager; systemctl enable wdm"

install-openrc: install-pam-linux
	mkdir -p $(DESTDIR)$(SYSCONFDIR)/init.d
	sed -e 's|@SBINDIR@|$(SBINDIR)|g' data/openrc/wdm > $(DESTDIR)$(SYSCONFDIR)/init.d/wdm
	chmod 755 $(DESTDIR)$(SYSCONFDIR)/init.d/wdm
	$(MAKE) install-user-linux DESTDIR="$(DESTDIR)"
	@echo "wdm: rc-update add wdm default"

install-runit: install-pam-linux
	mkdir -p $(DESTDIR)$(SYSCONFDIR)/sv/wdm
	sed -e 's|@SBINDIR@|$(SBINDIR)|g' data/runit/run > $(DESTDIR)$(SYSCONFDIR)/sv/wdm/run
	chmod 755 $(DESTDIR)$(SYSCONFDIR)/sv/wdm/run
	$(MAKE) install-user-linux DESTDIR="$(DESTDIR)"
	@echo "wdm: ln -s $(SYSCONFDIR)/sv/wdm /var/service/"

install-user-linux:
	if [ -z "$(DESTDIR)" ] && [ "`id -u`" = 0 ] && ! id $(GREETER_USER) >/dev/null 2>&1; then \
		useradd -r -d /var/lib/wdm -s /sbin/nologin -c "$(GREETER_COMMENT)" $(GREETER_USER); \
		for g in video seat; do getent group $$g >/dev/null && usermod -a -G $$g $(GREETER_USER); done; true; fi

# FreeBSD and DragonFly: rc.d of the packages' prefix, /etc/rc.d for PREFIX=/usr
# (rc reads /etc/rc.d and local_startup's directories, /usr/local/etc/rc.d by
# default: never /usr/etc/rc.d); seatd's group video.
# Another installation's script (the other prefix) would start its own wdm: said.
install-freebsd: install-pam-openpam
	@rcdir=$(PREFIX)/etc/rc.d; [ "$(PREFIX)" != /usr ] || rcdir=$(SYSCONFDIR)/rc.d; \
	set -x; mkdir -p $(DESTDIR)$$rcdir; \
	sed -e 's|@SBINDIR@|$(SBINDIR)|g' data/rc.d/freebsd > $(DESTDIR)$$rcdir/wdm; \
	chmod 755 $(DESTDIR)$$rcdir/wdm; set +x; \
	if [ -z "$(DESTDIR)" ] && [ "$$rcdir" != $(SYSCONFDIR)/rc.d ] && command -v sysrc >/dev/null 2>&1; then \
		case " `sysrc -n local_startup 2>/dev/null` " in \
		*" $$rcdir "*) ;; \
		*) echo "wdm: rc does not read $$rcdir: sysrc local_startup+=\" $$rcdir\"" ;; \
		esac; fi; \
	[ -n "$(DESTDIR)" ] || for f in $(SYSCONFDIR)/rc.d/wdm /usr/local/etc/rc.d/wdm; do \
		[ "$$f" = "$$rcdir/wdm" ] || [ ! -f "$$f" ] || \
		echo "wdm: $$f starts another installation's wdm too: make uninstall PREFIX=<its prefix>"; done
	if [ -z "$(DESTDIR)" ] && [ "`id -u`" = 0 ] && ! id $(GREETER_USER) >/dev/null 2>&1; then \
		pw useradd $(GREETER_USER) -d /var/db/wdm -s /usr/sbin/nologin -c "$(GREETER_COMMENT)"; \
		pw groupshow video >/dev/null 2>&1 && pw groupmod video -m $(GREETER_USER); true; fi
	@echo "wdm: sysrc wdm_enable=YES seatd_enable=YES dbus_enable=YES"

install-netbsd: install-pam-openpam
	mkdir -p $(DESTDIR)$(SYSCONFDIR)/rc.d
	sed -e 's|@SBINDIR@|$(SBINDIR)|g' data/rc.d/netbsd > $(DESTDIR)$(SYSCONFDIR)/rc.d/wdm
	chmod 755 $(DESTDIR)$(SYSCONFDIR)/rc.d/wdm
	if [ -z "$(DESTDIR)" ] && [ "`id -u`" = 0 ] && ! id $(GREETER_USER) >/dev/null 2>&1; then \
		useradd -d /var/db/wdm -s /sbin/nologin -c "$(GREETER_COMMENT)" $(GREETER_USER); fi
	@echo "wdm: echo wdm=YES >> /etc/rc.conf"

# OpenBSD: BSD Authentication, no PAM files
install-openbsd:
	mkdir -p $(DESTDIR)$(SYSCONFDIR)/rc.d
	sed -e 's|@SBINDIR@|$(SBINDIR)|g' data/rc.d/openbsd > $(DESTDIR)$(SYSCONFDIR)/rc.d/wdm
	chmod 555 $(DESTDIR)$(SYSCONFDIR)/rc.d/wdm
	if [ -z "$(DESTDIR)" ] && [ "`id -u`" = 0 ] && ! id $(GREETER_USER) >/dev/null 2>&1; then \
		useradd -d /var/db/wdm -s /sbin/nologin -c "$(GREETER_COMMENT)" -L daemon $(GREETER_USER); fi
	@echo "wdm: rcctl enable wdm"

# the PAM files, the settings and the user stay: the administrator's
uninstall:
	rm -f $(DESTDIR)$(SBINDIR)/wdm $(DESTDIR)$(LIBEXECDIR)/wdm-greeter $(DESTDIR)$(LIBEXECDIR)/wdm-config \
		$(DESTDIR)$(PREFIX)/share/polkit-1/actions/org.waymaker.wdm.policy \
		$(DESTDIR)$(PREFIX)/share/polkit-1/rules.d/50-wdm.rules $(DESTDIR)$(PREFIX)/share/man/man8/wdm.8 \
		$(DESTDIR)$(PREFIX)/lib/systemd/system/wdm.service $(DESTDIR)$(PREFIX)/lib/sysusers.d/wdm.conf \
		$(DESTDIR)$(PREFIX)/etc/rc.d/wdm
	# SYSCONFDIR's services are shared with an installation in another PREFIX: kept while it is there
	@other=; [ -n "$(DESTDIR)" ] || for p in $(OTHER_PREFIXES); do \
		[ "$$p" = "$(PREFIX)" ] || { [ ! -e "$$p/sbin/wdm" ] && [ ! -e "$$p/bin/wdm" ]; } || other=$$p; done; \
	if [ -n "$$other" ]; then echo "wdm: the services in $(SYSCONFDIR) kept, for $$other"; \
	else rm -f $(DESTDIR)$(SYSCONFDIR)/init.d/wdm $(DESTDIR)$(SYSCONFDIR)/sv/wdm/run $(DESTDIR)$(SYSCONFDIR)/rc.d/wdm; fi

clean:
	rm -f wdm wdm-greeter wdm-config *.o catalog.c dirs.stamp dirs.stamp.new $(TESTS) tests/*.o tests/*.png
	rm -f tests/state/WDM tests/state/LastUser tests/state/passwd tests/state/users/ana/State

.PHONY: all test check nested pot install install-programs install-service install-pam-linux install-pam-openpam \
	install-systemd install-openrc install-runit install-user-linux install-freebsd install-netbsd install-openbsd \
	uninstall clean FORCE
