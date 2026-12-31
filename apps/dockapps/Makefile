# dockapps -- the dockapps of Waymaker
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from $(WINGS)). No cairo, no libwayland, no cmake.
#
#   make            build the dockapps (builds $(WINGS) first)
#   make check      run the tests (also: make test)
#   make pot        po/apps.pot from the texts marked _() and N_()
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
PREFIX = /usr/local
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
# the programs link libwings.so (one copy in memory for them all; the tests libwings.a):
# here the one built in $(WINGS), and installed the one in LIBDIR (install links them so)
LIBDIR = $(PREFIX)/lib
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_LINK_INSTALLED = -L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR)

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include -I$(WINGS)/tests $(CPPFLAGS)

APPS = wayclock wayeyes waycpugraph waymemgraph waynetwork waybattery waycalendar waymatrix wayaudio waybluetooth

# drawing (on the canvas of libwings, WCanvas.h): the tests use these alone; and the
# translations of every dockapp (po/<language>.po, a table made by libwings' po2c)
DRAW_OBJS = clockface.o eyes.o catalog.o
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

HEADERS = look.h clockface.h eyes.h \
	batterytext.h batteryface.h calface.h matrixrain.h sysmon.h monface.h monapp.h audioface.h audiowave.h

TESTS = tests/test_canvas tests/test_sysmon tests/test_power tests/test_calendar tests/test_audio tests/test_netconf tests/test_btconf

all: FORCE $(APPS) waynetgraph

# waynetwork was waynetgraph: a Waymaker run from the sources (its apps/ first in
# PATH) finds the new one for a Dock that keeps the old command, not an old install
waynetgraph: waynetwork
	ln -sf waynetwork $@

WAYCLOCK_OBJS = wayclock.o $(DRAW_OBJS)
wayclock: $(WAYCLOCK_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYCLOCK_OBJS) $(WINGS_LINK) $(LIBS)

WAYEYES_OBJS = wayeyes.o $(DRAW_OBJS)
wayeyes: $(WAYEYES_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYEYES_OBJS) $(WINGS_LINK) $(LIBS)

MON_OBJS = monapp.o monface.o sysmon.o $(DRAW_OBJS)

WAYCPUGRAPH_OBJS = waycpugraph.o $(MON_OBJS)
waycpugraph: $(WAYCPUGRAPH_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYCPUGRAPH_OBJS) $(WINGS_LINK) $(LIBS)

WAYMEMGRAPH_OBJS = waymemgraph.o $(MON_OBJS)
waymemgraph: $(WAYMEMGRAPH_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYMEMGRAPH_OBJS) $(WINGS_LINK) $(LIBS)

WAYNETWORK_OBJS = waynetwork.o $(MON_OBJS)
waynetwork: $(WAYNETWORK_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYNETWORK_OBJS) $(WINGS_LINK) $(LIBS)

WAYBLUETOOTH_OBJS = waybluetooth.o monface.o sysmon.o $(DRAW_OBJS)
waybluetooth: $(WAYBLUETOOTH_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYBLUETOOTH_OBJS) $(WINGS_LINK) $(LIBS)

WAYAUDIO_OBJS = wayaudio.o audioface.o audiowave.o monface.o sysmon.o $(DRAW_OBJS)
wayaudio: $(WAYAUDIO_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYAUDIO_OBJS) $(WINGS_LINK) $(LIBS)

WAYBATTERY_OBJS = waybattery.o batteryface.o batterytext.o $(DRAW_OBJS)
waybattery: $(WAYBATTERY_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYBATTERY_OBJS) $(WINGS_LINK) $(LIBS)

WAYCALENDAR_OBJS = waycalendar.o calface.o $(DRAW_OBJS)
waycalendar: $(WAYCALENDAR_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYCALENDAR_OBJS) $(WINGS_LINK) $(LIBS)

WAYMATRIX_OBJS = waymatrix.o matrixrain.o $(DRAW_OBJS)
waymatrix: $(WAYMATRIX_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(WAYMATRIX_OBJS) $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c AppsCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/apps.pot *.c

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

clockface.o eyes.o monapp.o monface.o sysmon.o audioface.o audiowave.o wayaudio.o waybluetooth.o batterytext.o batteryface.o calface.o matrixrain.o \
wayclock.o wayeyes.o waycpugraph.o waymemgraph.o waynetwork.o waybattery.o waycalendar.o \
waymatrix.o: $(HEADERS) $(WINGS)/include/WINGs/WDockLook.h $(WINGS)/include/WINGs/WDockApp.h

# the state of the sound read into their own structures: rebuilt when it changes
audioface.o audiowave.o wayaudio.o tests/test_audio.o: $(WINGS)/include/WINGs/WAudio.h

# --- tests ---------------------------------------------------------------

tests/test_canvas.o tests/test_sysmon.o tests/test_audio.o tests/test_netconf.o tests/test_power.o tests/test_calendar.o: $(HEADERS) \
	$(WINGS)/tests/test.h

tests/test_canvas: tests/test_canvas.o batteryface.o batterytext.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_canvas.o batteryface.o batterytext.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_sysmon: tests/test_sysmon.o sysmon.o monface.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_sysmon.o sysmon.o monface.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_calendar: tests/test_calendar.o calface.o matrixrain.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_calendar.o calface.o matrixrain.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_audio: tests/test_audio.o audioface.o audiowave.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_audio.o audioface.o audiowave.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_btconf: tests/test_btconf.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_btconf.o $(WINGS)/libwings.a $(LIBS)

tests/test_netconf: tests/test_netconf.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_netconf.o $(WINGS)/libwings.a $(LIBS)

tests/test_power: tests/test_power.o batterytext.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_power.o batterytext.o $(WINGS)/libwings.a $(LIBS)

test: check

check: FORCE $(TESTS)
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

install: FORCE $(APPS)
	# first the library it loads
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	# put beside them, then renamed over them: those in the Dock are replaced too, and go on as they were
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wayclock.new $(WAYCLOCK_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wayeyes.new $(WAYEYES_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waycpugraph.new $(WAYCPUGRAPH_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waymemgraph.new $(WAYMEMGRAPH_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waynetwork.new $(WAYNETWORK_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waybluetooth.new $(WAYBLUETOOTH_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/wayaudio.new $(WAYAUDIO_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waybattery.new $(WAYBATTERY_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waycalendar.new $(WAYCALENDAR_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(PREFIX)/bin/waymatrix.new $(WAYMATRIX_OBJS) $(WINGS_LINK_INSTALLED) $(LIBS)
	for a in $(APPS); do b=$(DESTDIR)$(PREFIX)/bin/$$a; \
		chmod 755 $$b.new && mv -f $$b.new $$b && \
		cp data/icons/hicolor/scalable/apps/$$a.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/ || \
		exit 1; done
	# waynetwork was waynetgraph: Docks that keep the old command still start it
	ln -sf waynetwork $(DESTDIR)$(PREFIX)/bin/waynetgraph

uninstall:
	for a in $(APPS); do rm -f $(DESTDIR)$(PREFIX)/bin/$$a \
		$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/$$a.svg; done
	rm -f $(DESTDIR)$(PREFIX)/bin/waynetgraph

clean:
	rm -f $(APPS) waynetgraph $(TESTS) *.o tests/*.o catalog.c

.PHONY: all test check pot install uninstall clean FORCE
