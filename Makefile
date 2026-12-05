# Waymaker -- top level
#
# Plain POSIX make; needs only a C99 compiler and libc, plus wlroots 0.20,
# wayland-server and xkbcommon for the compositor (src/).
#
#   make            build libwings, its examples, wterm, WPrefs (apps/WPrefs/), the dockapps (apps/dockapps/),
#                   the file chooser of the programs (apps/portal/), the screenshots
#                   (apps/wmshot/), the screen shared by the programs (apps/wmcast/), the login
#                   manager (apps/wdm/), the authentication agent (apps/wmpolkit/), the keyring
#                   (apps/wmsecrets/: also libsodium), the file
#                   manager (apps/wmfiles/), the text editor (apps/wmedit/), the power profiles service (apps/wmpowerd/) and
#                   the compositor; every program of Waymaker lives in apps/
#   make test       run every test suite (also: make check)
#   make run        the login screen (wdm --nested: your own password), then
#                   Waymaker as a window of the current desktop
#                   (GNOME, KDE...) with a wterm inside
#   make debug      Waymaker alone (no login screen) under gdb, with the wlroots debug log
#   make install    everything, in PREFIX (default /usr/local) and SYSCONFDIR (default /etc)
#                   (nothing needs to be closed: the programs being run are replaced, and go on as they were)
#   make outdated   the programs being run that were replaced, how each is renewed
#   make uninstall  the same PREFIX and SYSCONFDIR as install
#
# Where it goes: programs, libraries and data under PREFIX (bin, sbin, lib,
# libexec, share); what the system reads from its configuration directory
# where it reads it, whatever PREFIX is: PAM in /etc/pam.d (PAMDIR), the
# system bus' policy in the system.d its system.conf names (BUSPOLICYDIR:
# /etc/dbus-1 on Linux, /usr/local/etc/dbus-1 on FreeBSD), and under
# SYSCONFDIR the XDG autostart and menu (xdg/), the login screen's settings
# (xdg/waymaker/WDM), the OpenRC/runit/NetBSD/OpenBSD services. DESTDIR stages it all.
#   (display managers such as GDM and SDDM read /usr/share/wayland-sessions:
#    PREFIX=/usr puts Waymaker in their session list; so does wdm for any PREFIX)
# A PREFIX whose files belong to a package (pacman, dpkg, rpm) is refused:
# remove the package first, or install it elsewhere (OVER_PACKAGE=1 forces it).
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:

PREFIX = /usr/local
# what the system reads only from /etc: not under PREFIX (see above)
SYSCONFDIR = /etc
# make install over the files of a package: OVER_PACKAGE=1
OVER_PACKAGE =
GDB = gdb
# arguments of waymaker for make run, e.g. make run WAYMAKER_ARGS="--size 1600x900 --outputs 2"
WAYMAKER_ARGS =

all:
	cd libwings && $(MAKE) all examples
	cd apps/wterm && $(MAKE)
	cd apps/WPrefs && $(MAKE)
	cd apps/dockapps && $(MAKE)
	cd apps/portal && $(MAKE)
	cd apps/wmshot && $(MAKE)
	cd apps/wmcast && $(MAKE)
	cd apps/wdm && $(MAKE)
	cd apps/wmpolkit && $(MAKE)
	cd apps/wmsecrets && $(MAKE)
	cd apps/wmfiles && $(MAKE)
	cd apps/wmedit && $(MAKE)
	cd apps/wmpowerd && $(MAKE)
	cd src && $(MAKE)

test: check

check:
	cd libwings && $(MAKE) check
	cd apps/wterm && $(MAKE) check
	cd apps/WPrefs && $(MAKE) check
	cd apps/dockapps && $(MAKE) check
	cd apps/portal && $(MAKE) check
	cd apps/wmshot && $(MAKE) check
	cd apps/wmcast && $(MAKE) check
	cd apps/wdm && $(MAKE) check
	cd apps/wmpolkit && $(MAKE) check
	cd apps/wmsecrets && $(MAKE) check
	cd apps/wmfiles && $(MAKE) check
	cd apps/wmedit && $(MAKE) check
	cd apps/wmpowerd && $(MAKE) check
	cd src && $(MAKE) check
	cd themes && $(MAKE) check

run: all
	cd src && PATH="$$PWD/../apps/wterm:$$PWD/../apps/wmfiles:$$PWD/../apps/wmedit:$$PWD/../apps/WPrefs:$$PWD/../apps/dockapps:$$PWD/../apps/wmshot:$$PWD/../apps/wmpolkit:$$PWD/../apps/wmsecrets:$$PWD/../libwings/examples:$$PATH" \
		XDG_DATA_DIRS="$$PWD/../themes/share:$$PWD/data:$$PWD/../apps/portal/run:$$PWD/../apps/wmfiles/run:$$PWD/../apps/WPrefs/data:$$PWD/../apps/dockapps/data:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
		WDM_GREETER="$$PWD/../apps/wdm/wdm-greeter" ../apps/wdm/wdm --nested -- ./waymaker $(WAYMAKER_ARGS) -s wterm

debug: all
	cd src && PATH="$$PWD/../apps/wterm:$$PWD/../apps/wmfiles:$$PWD/../apps/wmedit:$$PWD/../apps/WPrefs:$$PWD/../apps/dockapps:$$PWD/../apps/wmshot:$$PWD/../apps/wmpolkit:$$PWD/../apps/wmsecrets:$$PWD/../libwings/examples:$$PATH" WAYMAKER_DEBUG=1 \
		XDG_DATA_DIRS="$$PWD/../themes/share:$$PWD/data:$$PWD/../apps/portal/run:$$PWD/../apps/wmfiles/run:$$PWD/../apps/WPrefs/data:$$PWD/../apps/dockapps/data:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
		$(GDB) -ex run --args ./waymaker --debug $(WAYMAKER_ARGS) -s wterm

install: check-package
	cd libwings && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wterm && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/WPrefs && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/dockapps && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/portal && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmshot && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmcast && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wdm && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmpolkit && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmsecrets && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmfiles && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmedit && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd src && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd themes && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	@if [ -z "$(DESTDIR)" ]; then $(MAKE) -s outdated PREFIX=$(PREFIX); fi
	# the last: where another power profiles service is in the way, it says so and all the rest is installed
	cd apps/wmpowerd && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)

# PREFIX's waymaker belongs to a package of the system: install would write over its files
# (the package manager then thinks they are its own, and its next update writes over these)
check-package:
	@f=$(PREFIX)/bin/waymaker; owner=; \
	if [ -z "$(DESTDIR)" ] && [ -z "$(OVER_PACKAGE)" ] && [ -e "$$f" ]; then \
		if command -v pacman >/dev/null 2>&1; then owner=`pacman -Qqo "$$f" 2>/dev/null`; \
		elif command -v dpkg >/dev/null 2>&1; then owner=`dpkg -S "$$f" 2>/dev/null | cut -d: -f1`; \
		elif command -v rpm >/dev/null 2>&1; then owner=`rpm -qf "$$f" 2>/dev/null` || owner=; fi; \
	fi; \
	if [ -n "$$owner" ]; then \
		echo "$$f belongs to the package $$owner: make install would write over its files."; \
		echo "Remove the package first (pacman -R $$owner, apt remove $$owner...), or install in"; \
		echo "another PREFIX (make install PREFIX=/usr/local), or force it: make install OVER_PACKAGE=1"; \
		exit 1; \
	fi

# the programs of Waymaker being run that were replaced since they began (Linux: /proc tells), how each is renewed
outdated:
	@found=; for e in /proc/[0-9]*/exe; do \
		t=`readlink $$e 2>/dev/null` || continue; \
		case "$$t" in "$(PREFIX)"/*" (deleted)") ;; *) continue ;; esac; \
		f=$${t%" (deleted)"}; b=$${f##*/}; [ -f "$$f" ] || continue; \
		[ -f "apps/$$b/$$b" ] || [ -f "apps/dockapps/$$b" ] || [ -f "apps/wdm/$$b" ] || \
			[ -f "apps/portal/$$b" ] || [ -f "apps/wmcast/$$b" ] || [ -f "src/$$b" ] || continue; \
		p=$${e%/exe}; p=$${p##*/}; how="close it and open it again"; \
		case "$$b" in \
		waymaker) how="log out and in, or: waymaker --restart (closes the programs open)" ;; \
		wdm|wdm-greeter) how="the next time the computer starts" ;; \
		wmpowerd) how="restart its service, or the next time the computer starts" ;; \
		wmpolkit|wmsecrets|xdg-desktop-portal-*) how="the next time you log in" ;; \
		*) [ ! -f "apps/dockapps/$$b" ] || how="the Dock opens it again by itself (its window closed first)" ;; \
		esac; \
		if [ -z "$$found" ]; then echo; echo "Replaced, and still running as they were:"; found=1; fi; \
		printf '  %-27s pid %-8s %s\n' "$$b" "$$p" "$$how"; done; \
	if [ -z "$$found" ]; then echo "No program of Waymaker running is out of date."; fi

uninstall:
	cd libwings && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wterm && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/WPrefs && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/dockapps && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/portal && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmshot && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmcast && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wdm && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmpolkit && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmsecrets && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmfiles && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmedit && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd apps/wmpowerd && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd src && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	cd themes && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)

clean:
	cd libwings && $(MAKE) clean
	cd apps/wterm && $(MAKE) clean
	cd apps/WPrefs && $(MAKE) clean
	cd apps/dockapps && $(MAKE) clean
	cd apps/portal && $(MAKE) clean
	cd apps/wmshot && $(MAKE) clean
	cd apps/wmcast && $(MAKE) clean
	cd apps/wdm && $(MAKE) clean
	cd apps/wmpolkit && $(MAKE) clean
	cd apps/wmsecrets && $(MAKE) clean
	cd apps/wmfiles && $(MAKE) clean
	cd apps/wmedit && $(MAKE) clean
	cd apps/wmpowerd && $(MAKE) clean
	cd src && $(MAKE) clean
	cd themes && $(MAKE) clean

.PHONY: all test check run debug install check-package outdated uninstall clean
