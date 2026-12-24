# waymaker -- the compositor
#
# Plain POSIX make. The compositor is the one part with external libraries
# (wlroots 0.20, wayland-server, xkbcommon: ADR-10); their flags are make
# variables, no pkg-config call, so any prefix works (by default /usr on Linux,
# /usr/local on FreeBSD, DragonFly and OpenBSD, /usr/pkg on NetBSD):
#
#   make
#   make WLR_PREFIX=/opt/wlroots                                       (another prefix)
#   make WLR_CFLAGS="-DWLR_USE_UNSTABLE -I/opt/include/wlroots-0.20 -I/opt/include \
#        -I/opt/include/pixman-1" WLR_LIBS="-L/opt/lib -lwlroots-0.20 -lpixman-1 \
#        -lwayland-server -lxkbcommon"                                 (every flag by hand)
#   make pot      po/waymaker.pot from the texts marked _() and N_()
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

CC = cc
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wno-unused-parameter
LDFLAGS =
PREFIX = /usr/local
DATADIR = $(PREFIX)/share
# the applications menu goes where XDG_CONFIG_DIRS looks first (/etc/xdg), whatever
# PREFIX is: $(PREFIX)/etc/xdg is read by nothing
SYSCONFDIR = /etc
# the other installations that share the files of SYSCONFDIR (uninstall keeps them for those)
OTHER_PREFIXES = /usr /usr/local
# where the libraries are: /usr on Linux, the packages' prefix on the BSDs (/usr/local, NetBSD's /usr/pkg)
WLR_PREFIX = $$(case "$$(uname -s)" in (FreeBSD|DragonFly|OpenBSD) echo /usr/local ;; (NetBSD) echo /usr/pkg ;; (*) echo /usr ;; esac)
WLR_CFLAGS = -DWLR_USE_UNSTABLE $$(p=$(WLR_PREFIX); echo -I$$p/include/wlroots-0.20 -I$$p/include/pixman-1 \
	-I$$p/include/libdrm; [ $$p = /usr ] || echo -I$$p/include)
WLR_LIBS = $$(p=$(WLR_PREFIX); [ $$p = /usr ] || echo -L$$p/lib -Wl,-rpath,$$p/lib) \
	-lwlroots-0.20 -lpixman-1 -lwayland-server -lwayland-client -lxkbcommon -linput -ldrm -lxcb
# backtrace(3) for the crash report (main.c): in the C library of glibc, libexecinfo on the BSDs
EXECINFO_LIBS = $$(case "$$(uname -s)" in (FreeBSD|DragonFly|OpenBSD|NetBSD) echo -lexecinfo ;; esac)
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_POSIX_C_SOURCE=200809L -I. -I$(WINGS)/include $(WLR_CFLAGS) $(CPPFLAGS)

OBJS = main.o newuser.o output.o view.o input.o frame.o script.o nested.o switcher.o embed.o rootmenu.o winmenu.o workspace.o defaults.o kbdmove.o selection.o background.o prefs.o clip.o sound.o dock.o hider.o snap.o constraint.o iconmgr.o reopen.o layer.o effects.o shake.o keys.o arrange.o moveresize.o hotcorners.o balloons.o session.o touch.o osk.o imrelay.o catalog.o osd.o mediakeys.o powerkey.o idle.o lid.o screensaver.o notify.o filemanager.o shot.o sysevents.o sysbus.o xwayland.o attributes.o toplevelsession.o

# the translations (po/<language>.po), a table made by libwings' po2c
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

all: FORCE waymaker

waymaker: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(WLR_LIBS) $(EXECINFO_LIBS) -lm

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WaymakerCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/waymaker.pot *.c

WINGS_HEADERS = $(WINGS)/include/WINGs/WINGs.h $(WINGS)/include/WINGs/WBackend.h $(WINGS)/include/WINGs/WUtil.h \
	$(WINGS)/include/WINGs/WDesktop.h $(WINGS)/include/WINGs/WDock.h $(WINGS)/include/WINGs/WEffects.h

$(OBJS): waymaker.h $(WINGS_HEADERS)

tests/test_session: tests/test_session.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_session.o $(WINGS)/libwings.a -lm

tests/test_session.o: tests/test_session.c
	$(CC) $(CFLAGS) -I$(WINGS)/include -c -o $@ tests/test_session.c

tests/test_frames: tests/test_frames.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_frames.o $(WINGS)/libwings.a -lm

tests/test_frames.o: tests/test_frames.c
	$(CC) $(CFLAGS) -I$(WINGS)/include -c -o $@ tests/test_frames.c

test: check

tests/wlglobals: tests/wlglobals.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ tests/wlglobals.c

tests/imclient: tests/imclient.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ tests/imclient.c

tests/sessionclient: tests/sessionclient.c
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ tests/sessionclient.c

check: FORCE waymaker tests/test_frames tests/test_session tests/wlglobals tests/imclient tests/sessionclient
	./tests/test_frames
	./tests/test_session

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

install: FORCE waymaker
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)/wayland-sessions \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps
	rm -f $(DESTDIR)$(PREFIX)/bin/waymaker
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waymaker $(OBJS) $(WINGS_LINK_INSTALLED) $(WLR_LIBS) $(EXECINFO_LIBS) -lm
	cp waymaker.desktop $(DESTDIR)$(DATADIR)/wayland-sessions/
	cp data/icons/hicolor/scalable/apps/waymaker.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/
	mkdir -p $(DESTDIR)$(DATADIR)/waymaker/Backgrounds
	cp data/waymaker/Backgrounds/* $(DESTDIR)$(DATADIR)/waymaker/Backgrounds/
	mkdir -p $(DESTDIR)$(SYSCONFDIR)/xdg/menus
	cp data/waymaker-applications.menu $(DESTDIR)$(SYSCONFDIR)/xdg/menus/
	mkdir -p $(DESTDIR)$(DATADIR)/xdg-desktop-portal
	cp data/xdg-desktop-portal/waymaker-portals.conf $(DESTDIR)$(DATADIR)/xdg-desktop-portal/

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/waymaker $(DESTDIR)$(DATADIR)/wayland-sessions/waymaker.desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/waymaker.svg
	rm -rf $(DESTDIR)$(DATADIR)/waymaker/Backgrounds
	rm -f $(DESTDIR)$(DATADIR)/xdg-desktop-portal/waymaker-portals.conf
	# SYSCONFDIR's file is shared with an installation in another PREFIX: kept while it is there
	@other=; [ -n "$(DESTDIR)" ] || for p in $(OTHER_PREFIXES); do \
		[ "$$p" = "$(PREFIX)" ] || [ ! -e "$$p/bin/waymaker" ] || other=$$p; done; \
	if [ -n "$$other" ]; then echo "waymaker: $(SYSCONFDIR)/xdg/menus/waymaker-applications.menu kept, for $$other"; \
	else rm -f $(DESTDIR)$(SYSCONFDIR)/xdg/menus/waymaker-applications.menu; fi

clean:
	rm -f waymaker $(OBJS) catalog.c tests/test_frames tests/test_frames.o tests/test_session tests/test_session.o tests/wlglobals tests/imclient tests/sessionclient

.PHONY: all test check pot install uninstall clean FORCE
