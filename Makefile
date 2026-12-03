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
#                   manager (apps/wmfiles/), the power profiles service (apps/wmpowerd/) and
#                   the compositor; every program of Waymaker lives in apps/
#   make test       run every test suite (also: make check)
#   make run        the login screen (wdm --nested: your own password), then
#                   Waymaker as a window of the current desktop
#                   (GNOME, KDE...) with a wterm inside
#   make debug      Waymaker alone (no login screen) under gdb, with the wlroots debug log
#   make install PREFIX=/usr/local   waymaker, its session file, wterm, libwings
#                   (nothing needs to be closed: the programs being run are replaced, and go on as they were)
#   make outdated   the programs being run that were replaced, how each is renewed
#   make uninstall PREFIX=/usr/local
#   (display managers such as GDM and SDDM read /usr/share/wayland-sessions:
#    PREFIX=/usr puts Waymaker in their session list)
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:

PREFIX = /usr/local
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
	cd apps/wmpowerd && $(MAKE) check
	cd src && $(MAKE) check
	cd themes && $(MAKE) check

run: all
	cd src && PATH="$$PWD/../apps/wterm:$$PWD/../apps/wmfiles:$$PWD/../apps/WPrefs:$$PWD/../apps/dockapps:$$PWD/../apps/wmshot:$$PWD/../apps/wmpolkit:$$PWD/../apps/wmsecrets:$$PWD/../libwings/examples:$$PATH" \
		XDG_DATA_DIRS="$$PWD/../themes/share:$$PWD/data:$$PWD/../apps/portal/run:$$PWD/../apps/wmfiles/run:$$PWD/../apps/WPrefs/data:$$PWD/../apps/dockapps/data:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
		WDM_GREETER="$$PWD/../apps/wdm/wdm-greeter" ../apps/wdm/wdm --nested -- ./waymaker $(WAYMAKER_ARGS) -s wterm

debug: all
	cd src && PATH="$$PWD/../apps/wterm:$$PWD/../apps/wmfiles:$$PWD/../apps/WPrefs:$$PWD/../apps/dockapps:$$PWD/../apps/wmshot:$$PWD/../apps/wmpolkit:$$PWD/../apps/wmsecrets:$$PWD/../libwings/examples:$$PATH" WAYMAKER_DEBUG=1 \
		XDG_DATA_DIRS="$$PWD/../themes/share:$$PWD/data:$$PWD/../apps/portal/run:$$PWD/../apps/wmfiles/run:$$PWD/../apps/WPrefs/data:$$PWD/../apps/dockapps/data:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
		$(GDB) -ex run --args ./waymaker --debug $(WAYMAKER_ARGS) -s wterm

install:
	cd libwings && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wterm && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/WPrefs && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/dockapps && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/portal && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wmshot && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wmcast && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wdm && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wmpolkit && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wmsecrets && $(MAKE) install PREFIX=$(PREFIX)
	cd apps/wmfiles && $(MAKE) install PREFIX=$(PREFIX)
	cd src && $(MAKE) install PREFIX=$(PREFIX)
	cd themes && $(MAKE) install PREFIX=$(PREFIX)
	@$(MAKE) -s prune PREFIX=$(PREFIX)
	@if [ -z "$(DESTDIR)" ]; then $(MAKE) -s outdated PREFIX=$(PREFIX); fi
	# the last: where another power profiles service is in the way, it says so and all the rest is installed
	cd apps/wmpowerd && $(MAKE) install PREFIX=$(PREFIX)

# The versions of libwings.so no program of Waymaker installed names any more: removed (the
# programs being run keep theirs open, a file removed stays for them until they end)
prune:
	@so=`cat libwings/libwings.soname`; \
	for f in $(DESTDIR)$(PREFIX)/lib/libwings.so.[0-9]*; do \
		[ -f "$$f" ] || continue; n=$${f##*/}; [ "$$n" != "$$so" ] || continue; used=; \
		for p in src/waymaker apps/*/*; do \
			[ -f "$$p" ] && [ -x "$$p" ] || continue; b=$${p##*/}; \
			for d in bin sbin libexec; do \
				! grep -qsF "$$n" "$(DESTDIR)$(PREFIX)/$$d/$$b" || used=1; done; done; \
		[ -n "$$used" ] || rm -f "$$f"; done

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
	cd libwings && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wterm && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/WPrefs && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/dockapps && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/portal && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wmshot && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wmcast && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wdm && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wmpolkit && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wmsecrets && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wmfiles && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd apps/wmpowerd && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd src && $(MAKE) uninstall PREFIX=$(PREFIX)
	cd themes && $(MAKE) uninstall PREFIX=$(PREFIX)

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
	cd apps/wmpowerd && $(MAKE) clean
	cd src && $(MAKE) clean
	cd themes && $(MAKE) clean
	rm -f lib apps/lib

.PHONY: all test check run debug install prune outdated uninstall clean
