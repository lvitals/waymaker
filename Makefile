# Waymaker -- top level
#
# Plain POSIX make; needs only a C99 compiler and libc, plus wlroots 0.20,
# wayland-server and xkbcommon for the compositor (src/).
#
#   make            build libwings, the examples of the widgets, wterm, WPrefs (apps/WPrefs/), the dockapps (apps/dockapps/),
#                   the file chooser of the programs (apps/portal/), the screenshots
#                   (apps/wmshot/), the clipboard from the command line (apps/wmclip/),
#                   the screen shared by the programs (apps/wmcast/), the login
#                   manager (apps/wdm/), the authentication agent (apps/wmpolkit/), the keyring
#                   (apps/wmsecrets/: also libsodium), its passwords and keys (apps/wmkeys/: its helper
#                   also OpenSSL), the file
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
#   make compile_commands   compile_commands.json, for the editors (clangd...): every file with
#                   the flags make builds it with (nothing is built)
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
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:

# the compiler of every part (each says the same; make CC=... changes them all)
CC = cc
PREFIX = /usr/local
# what the system reads only from /etc: not under PREFIX (see above)
SYSCONFDIR = /etc
GDB = gdb
# arguments of waymaker for make run, e.g. make run WAYMAKER_ARGS="--size 1600x900 --outputs 2"
WAYMAKER_ARGS =
# every part is given the tree's folders as full paths (WINGS: libwings; TOP: the tree):
# no part knows where the others are
IN = top=`pwd` &&
PASS = WINGS="$$top/libwings" TOP="$$top"

all:
	cd libwings && $(MAKE) all examples
	$(IN) cd themes && $(MAKE) $(PASS)
	$(IN) cd apps/wterm && $(MAKE) $(PASS)
	$(IN) cd apps/WPrefs && $(MAKE) $(PASS)
	$(IN) cd apps/dockapps && $(MAKE) $(PASS)
	$(IN) cd apps/portal && $(MAKE) $(PASS)
	$(IN) cd apps/wmshot && $(MAKE) $(PASS)
	$(IN) cd apps/wmclip && $(MAKE) $(PASS)
	$(IN) cd apps/wmcast && $(MAKE) $(PASS)
	$(IN) cd apps/wdm && $(MAKE) $(PASS)
	$(IN) cd apps/wmpolkit && $(MAKE) $(PASS)
	$(IN) cd apps/wmsecrets && $(MAKE) $(PASS)
	$(IN) cd apps/wmkeys && $(MAKE) $(PASS)
	$(IN) cd apps/wmfiles && $(MAKE) $(PASS)
	$(IN) cd apps/wmedit && $(MAKE) $(PASS)
	$(IN) cd apps/wmpowerd && $(MAKE) $(PASS)
	$(IN) cd src && $(MAKE) $(PASS)

test: check

check:
	cd libwings && $(MAKE) check
	$(IN) cd apps/wterm && $(MAKE) $(PASS) check
	$(IN) cd apps/WPrefs && $(MAKE) $(PASS) check
	$(IN) cd apps/dockapps && $(MAKE) $(PASS) check
	$(IN) cd apps/portal && $(MAKE) $(PASS) check
	$(IN) cd apps/wmshot && $(MAKE) $(PASS) check
	$(IN) cd apps/wmclip && $(MAKE) $(PASS) check
	$(IN) cd apps/wmcast && $(MAKE) $(PASS) check
	$(IN) cd apps/wdm && $(MAKE) $(PASS) check
	$(IN) cd apps/wmpolkit && $(MAKE) $(PASS) check
	$(IN) cd apps/wmsecrets && $(MAKE) $(PASS) check
	$(IN) cd apps/wmkeys && $(MAKE) $(PASS) check
	$(IN) cd apps/wmfiles && $(MAKE) $(PASS) check
	$(IN) cd apps/wmedit && $(MAKE) $(PASS) check
	$(IN) cd apps/wmpowerd && $(MAKE) $(PASS) check
	$(IN) cd src && $(MAKE) $(PASS) check
	$(IN) cd themes && $(MAKE) $(PASS) check

run: all
	$(IN) cd src && PATH="$$top/apps/wterm:$$top/apps/wmfiles:$$top/apps/wmedit:$$top/apps/WPrefs:$$top/apps/dockapps:$$top/apps/wmshot:$$top/apps/wmclip:$$top/apps/wmpolkit:$$top/apps/wmsecrets:$$top/apps/wmkeys:$$top/libwings/examples:$$PATH" \
		XDG_DATA_DIRS="$$top/themes/share:$$top/src/data:$$top/apps/portal/run:$$top/apps/wmfiles/run:$$top/apps/WPrefs/data:$$top/apps/dockapps/data:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
		WDM_GREETER="$$top/apps/wdm/wdm-greeter" $$top/apps/wdm/wdm --nested -- ./waymaker $(WAYMAKER_ARGS) -s wterm

debug: all
	$(IN) cd src && PATH="$$top/apps/wterm:$$top/apps/wmfiles:$$top/apps/wmedit:$$top/apps/WPrefs:$$top/apps/dockapps:$$top/apps/wmshot:$$top/apps/wmclip:$$top/apps/wmpolkit:$$top/apps/wmsecrets:$$top/apps/wmkeys:$$top/libwings/examples:$$PATH" WAYMAKER_DEBUG=1 \
		XDG_DATA_DIRS="$$top/themes/share:$$top/src/data:$$top/apps/portal/run:$$top/apps/wmfiles/run:$$top/apps/WPrefs/data:$$top/apps/dockapps/data:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
		$(GDB) -ex run --args ./waymaker --debug $(WAYMAKER_ARGS) -s wterm

install:
	cd libwings && $(MAKE) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wterm && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/WPrefs && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/dockapps && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/portal && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmshot && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmclip && $(MAKE) $(PASS) install PREFIX=$(PREFIX)
	$(IN) cd apps/wmcast && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wdm && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmpolkit && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmsecrets && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmkeys && $(MAKE) $(PASS) install PREFIX=$(PREFIX)
	$(IN) cd apps/wmfiles && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmedit && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd src && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd themes && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	@if [ -z "$(DESTDIR)" ]; then $(MAKE) -s outdated PREFIX=$(PREFIX); fi
	# the last: where another power profiles service is in the way, it says so and all the rest is installed
	$(IN) cd apps/wmpowerd && $(MAKE) $(PASS) install PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)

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
		wmclip) how="it ends by itself at the next copy" ;; \
		wmpolkit|wmsecrets|xdg-desktop-portal-*) how="the next time you log in" ;; \
		*) [ ! -f "apps/dockapps/$$b" ] || how="the Dock opens it again by itself (its window closed first)" ;; \
		esac; \
		if [ -z "$$found" ]; then echo; echo "Replaced, and still running as they were:"; found=1; fi; \
		printf '  %-27s pid %-8s %s\n' "$$b" "$$p" "$$how"; done; \
	if [ -z "$$found" ]; then echo "No program of Waymaker running is out of date."; fi

uninstall:
	cd libwings && $(MAKE) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wterm && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/WPrefs && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/dockapps && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/portal && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmshot && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmclip && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX)
	$(IN) cd apps/wmcast && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wdm && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmpolkit && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmsecrets && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmkeys && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX)
	$(IN) cd apps/wmfiles && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmedit && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd apps/wmpowerd && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd src && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)
	$(IN) cd themes && $(MAKE) $(PASS) uninstall PREFIX=$(PREFIX) SYSCONFDIR=$(SYSCONFDIR)

# what make would run (-n: nothing built but the tool; -B: every file), each command with the
# directory it runs in: LC_ALL=C keeps make's messages as the tool reads them
compile_commands:
	cd libwings && $(MAKE) tools/compdb
	LC_ALL=C $(MAKE) -n -B all check | libwings/tools/compdb "$(CC)" >compile_commands.json.new
	mv -f compile_commands.json.new compile_commands.json

clean:
	cd libwings && $(MAKE) clean
	$(IN) cd apps/wterm && $(MAKE) $(PASS) clean
	$(IN) cd apps/WPrefs && $(MAKE) $(PASS) clean
	$(IN) cd apps/dockapps && $(MAKE) $(PASS) clean
	$(IN) cd apps/portal && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmshot && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmclip && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmcast && $(MAKE) $(PASS) clean
	$(IN) cd apps/wdm && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmpolkit && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmsecrets && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmkeys && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmfiles && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmedit && $(MAKE) $(PASS) clean
	$(IN) cd apps/wmpowerd && $(MAKE) $(PASS) clean
	$(IN) cd src && $(MAKE) $(PASS) clean
	$(IN) cd themes && $(MAKE) $(PASS) clean

.PHONY: all test check run debug install outdated uninstall compile_commands clean
