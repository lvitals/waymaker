# WPrefs -- the preferences of Waymaker, on libwings (Window Maker's WPrefs.app)
#
# Plain POSIX make; needs only a C99 compiler and libc.
#
#   make            build WPrefs (builds $(WINGS) first)
#   make check      render every section headless (also: make test)
#   make pot        po/WPrefs.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local   (binary, section icons, .desktop file)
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
DATADIR = $(PREFIX)/share
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)
# the icons of the pages: a square tile as the Dock's, in the theme's colors, a sign on it
ICONS = icons/windows.svg icons/focus.svg icons/workspaces.svg icons/hot-corners.svg icons/menu.svg \
	icons/applications-menu.svg icons/dock.svg icons/icons.svg icons/display.svg icons/appearance.svg \
	icons/textures.svg icons/themes.svg icons/fonts.svg icons/mouse.svg icons/touchpad.svg icons/touchscreen.svg \
	icons/keyboard.svg icons/effects.svg icons/shortcuts.svg icons/paths.svg icons/switching.svg icons/region.svg \
	icons/sound.svg icons/notifications.svg icons/disks.svg icons/session.svg icons/screenshots.svg icons/network.svg icons/bluetooth.svg icons/power.svg icons/dockapps.svg \
	icons/wired.svg icons/vpn.svg icons/about.svg icons/system.svg icons/users.svg icons/default-apps.svg \
	icons/default-apps-add.svg icons/default-apps-edit.svg icons/default-apps-remove.svg icons/default-apps-alert.svg \
	icons/default-apps-choose.svg icons/default-apps-revert.svg icons/users-add.svg icons/users-edit.svg \
	icons/users-alert.svg icons/users-password.svg icons/workspaces-alert.svg icons/shortcuts-alert.svg \
	icons/applications-menu-alert.svg icons/applications-menu-remove.svg icons/display-choose.svg \
	icons/speaker.svg icons/speaker-playing.svg
# the layouts, models and options offered (xkeyboard-config's rules): in the
# packages' prefix, /usr on Linux, /usr/local on FreeBSD, DragonFly and OpenBSD,
# /usr/pkg on NetBSD (make XKB_ROOT=/opt/share/X11/xkb for another one);
# XKB_CONFIG_ROOT at run time still changes it, as for xkbcommon
XKB_ROOT = $$(case "$$(uname -s)" in (FreeBSD|DragonFly|OpenBSD) echo /usr/local ;; (NetBSD) echo /usr/pkg ;; (*) echo /usr ;; esac)/share/X11/xkb
VERSION = 0.1

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -DWPREFS_DATADIR='"$(DATADIR)/WPrefs"' \
	-DWDM_CONFIG_PROGRAM='"$(PREFIX)/libexec/wdm-config"' \
	-DWAYMAKER_VERSION='"$(VERSION)"' -DXKB_ROOT="\"$(XKB_ROOT)\"" $(CPPFLAGS)

OBJS = main.o catalog.o

# the translations (po/<language>.po), a table made by libwings' po2c
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

all: FORCE WPrefs

WPrefs: $(OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WPrefsCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/WPrefs.pot main.c

main.o: dirs.stamp

# the paths compiled in, as this make has them: changed (make, then make install
# with another PREFIX), what has them is compiled again
dirs.stamp: FORCE
	@echo "$(DATADIR) $(PREFIX) $(VERSION) $(XKB_ROOT)" > dirs.stamp.new; \
	if cmp -s dirs.stamp.new dirs.stamp; then rm -f dirs.stamp.new; else mv -f dirs.stamp.new dirs.stamp; fi

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

test: check

# every page drawn without a display, by its id (the command that opens it: WPrefs mouse...):
# it opens, lays out and reads the defaults; a name that is no page is refused
check: FORCE WPrefs
	@n=0; for s in `./WPrefs --list | awk '{print $$1}'`; do \
		XDG_CONFIG_HOME=/nonexistent ./WPrefs -snapshot /tmp/wprefs-check-$$$$-$$s.png $$s || exit 1; \
		rm -f /tmp/wprefs-check-$$$$-$$s.png; n=`expr $$n + 1`; \
	done; test $$n -gt 0 && echo "WPrefs: $$n pages rendered"
	@n=0; for s in `./WPrefs --list | awk '{print $$1}'`; do \
		WPREFS_TEST_REBUILD=1 XDG_CONFIG_HOME=/nonexistent ./WPrefs -snapshot /tmp/wprefs-check-$$$$-$$s.png $$s || exit 1; \
		rm -f /tmp/wprefs-check-$$$$-$$s.png; n=`expr $$n + 1`; \
	done; test $$n -gt 0 && echo "WPrefs: $$n pages made again (another language) and rendered"
	@if XDG_CONFIG_HOME=/nonexistent ./WPrefs -snapshot /tmp/wprefs-check-$$$$-none.png no-such-page 2>/dev/null; then \
		echo "WPrefs: an unknown page opened"; exit 1; fi; echo "WPrefs: an unknown page refused"
	@LANG=C LANGUAGE= ./WPrefs --find refresh rate | grep -q '^ *display ' && \
	 LANG=C LANGUAGE= ./WPrefs --find FocusMode | grep -q '^ *focus ' && \
	 LANG=C LANGUAGE= ./WPrefs --find tap | grep -q '^ *touchpad ' && \
	 LANG=C LANGUAGE= ./WPrefs --find catarin | grep -q '^ *about ' && \
	 ! ./WPrefs --find zzqqx >/dev/null && echo "WPrefs: the search finds the pages"

install: FORCE WPrefs
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(DATADIR)/WPrefs $(DESTDIR)$(DATADIR)/applications \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps
	# put beside it, then renamed over it: one being run is replaced too, and goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/WPrefs.new $(OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	chmod 755 $(DESTDIR)$(PREFIX)/bin/WPrefs.new
	mv -f $(DESTDIR)$(PREFIX)/bin/WPrefs.new $(DESTDIR)$(PREFIX)/bin/WPrefs
	mkdir -p $(DESTDIR)$(DATADIR)/pixmaps
	cp $(ICONS) $(DESTDIR)$(DATADIR)/WPrefs/
	mkdir -p $(DESTDIR)$(DATADIR)/WPrefs/faces
	cp faces/*.svg $(DESTDIR)$(DATADIR)/WPrefs/faces/
	rm -rf $(DESTDIR)$(DATADIR)/WPrefs/logos	# a logo renamed or taken away goes from there too
	mkdir -p $(DESTDIR)$(DATADIR)/WPrefs/logos
	cp logos/*.svg $(DESTDIR)$(DATADIR)/WPrefs/logos/
	cp data/DefaultApps $(DESTDIR)$(DATADIR)/WPrefs/
	cp xpm/WPrefs.xpm $(DESTDIR)$(DATADIR)/WPrefs/
	cp xpm/WPrefs.xpm $(DESTDIR)$(DATADIR)/pixmaps/
	cp data/applications/WPrefs.desktop $(DESTDIR)$(DATADIR)/applications/
	cp data/icons/hicolor/scalable/apps/WPrefs.svg data/icons/hicolor/scalable/apps/WPrefs-classic.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/

uninstall:
	rm -rf $(DESTDIR)$(PREFIX)/bin/WPrefs $(DESTDIR)$(DATADIR)/WPrefs $(DESTDIR)$(DATADIR)/applications/WPrefs.desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/WPrefs.svg \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/WPrefs-classic.svg $(DESTDIR)$(DATADIR)/pixmaps/WPrefs.xpm

clean:
	rm -f WPrefs $(OBJS) catalog.c dirs.stamp dirs.stamp.new

.PHONY: all test check pot install uninstall clean FORCE
