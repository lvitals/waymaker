# themes -- the themes and the icons of Waymaker
#
#   share/icons/Waymaker            the icons (Waymaker-Dark: over them, for dark themes)
#   share/waymaker/Themes           the themes of Waymaker, light and dark
#   share/waymaker/Styles           the themes of Window Maker
#   share/waymaker/DesktopThemes    looks of other desktops, offered where those are installed
#   share/themes, share/color-schemes   the colors of Waymaker for GTK and Qt programs
#
# Nothing to build: share/ is what is installed, as it is, and what make run
# (the top Makefile) puts first in XDG_DATA_DIRS.
#
#   make check      every icon listed by its theme drawn by libwings
#   make install PREFIX=/usr/local
#   make uninstall PREFIX=/usr/local
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:
.SUFFIXES:
.SUFFIXES: .c

CC = cc
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wpedantic
PREFIX = /usr/local
DATADIR = $(PREFIX)/share
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
ICONS = $(DESTDIR)$(DATADIR)/icons
OWN = $(DESTDIR)$(DATADIR)/waymaker

all: FORCE

tests/test_icons: tests/test_icons.c $(WINGS)/libwings.a
	$(CC) $(CFLAGS) -D_XOPEN_SOURCE=700 -I$(WINGS)/include -o $@ tests/test_icons.c $(WINGS)/libwings.a -lm

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

test: check

check: FORCE tests/test_icons
	./tests/test_icons share

install: FORCE
	mkdir -p $(ICONS) $(OWN) $(DESTDIR)$(DATADIR)/themes $(DESTDIR)$(DATADIR)/color-schemes
	# replaced whole: an icon taken out of the collection goes
	rm -rf $(ICONS)/Waymaker $(ICONS)/Waymaker-Dark $(OWN)/Themes $(OWN)/Styles $(OWN)/DesktopThemes
	cp -R share/icons/Waymaker share/icons/Waymaker-Dark $(ICONS)/
	cp -R share/waymaker/Themes share/waymaker/Styles share/waymaker/DesktopThemes $(OWN)/
	cp -R share/themes/Waymaker share/themes/Waymaker-Dark $(DESTDIR)$(DATADIR)/themes/
	cp share/color-schemes/Waymaker.colors share/color-schemes/WaymakerDark.colors $(DESTDIR)$(DATADIR)/color-schemes/
	find $(ICONS)/Waymaker $(ICONS)/Waymaker-Dark $(OWN)/Themes $(OWN)/Styles $(OWN)/DesktopThemes \
		$(DESTDIR)$(DATADIR)/themes/Waymaker $(DESTDIR)$(DATADIR)/themes/Waymaker-Dark -exec chmod u+rw,go+rX,go-w {} +

uninstall:
	rm -rf $(ICONS)/Waymaker $(ICONS)/Waymaker-Dark $(OWN)/Themes $(OWN)/Styles $(OWN)/DesktopThemes \
		$(DESTDIR)$(DATADIR)/themes/Waymaker $(DESTDIR)$(DATADIR)/themes/Waymaker-Dark
	rm -f $(DESTDIR)$(DATADIR)/color-schemes/Waymaker.colors $(DESTDIR)$(DATADIR)/color-schemes/WaymakerDark.colors

clean:
	rm -f tests/test_icons

.PHONY: all test check install uninstall clean FORCE
