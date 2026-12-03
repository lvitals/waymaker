# dockapps -- the dockapps of Waymaker
#
# Plain POSIX make; needs only a C99 compiler and libc (and libwings, built
# from ../../libwings). No cairo, no libwayland, no cmake.
#
#   make            build the dockapps (builds ../../libwings first)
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
WINGS = ../../libwings
# the programs link libwings.so (one copy in memory for them all), found beside them:
# PREFIX/lib once installed, ../lib in this tree (made with it); the tests libwings.a
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,'$$ORIGIN/../lib'

CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)

APPS = wayclock wayeyes waycpugraph waymemgraph waynetwork waybattery waycalendar waymatrix wayaudio waybluetooth

# drawing (on the canvas of libwings, WCanvas.h): the tests use these alone; and the
# translations of every dockapp (po/<language>.po, a table made by libwings' po2c)
DRAW_OBJS = segment.o clockface.o eyes.o catalog.o
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

HEADERS = segment.h clockface.h eyes.h \
	batterytext.h batteryface.h calface.h matrixrain.h sysmon.h monface.h monapp.h audioface.h

TESTS = tests/test_canvas tests/test_sysmon tests/test_power tests/test_calendar tests/test_audio tests/test_netconf tests/test_btconf

all: $(APPS) waynetgraph

# waynetwork was waynetgraph: a Waymaker run from the sources (its apps/ first in
# PATH) finds the new one for a Dock that keeps the old command, not an old install
waynetgraph: waynetwork
	ln -sf waynetwork $@

wayclock: wayclock.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ wayclock.o $(DRAW_OBJS) $(WINGS_LINK) $(LIBS)

wayeyes: wayeyes.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ wayeyes.o $(DRAW_OBJS) $(WINGS_LINK) $(LIBS)

MON_OBJS = monapp.o monface.o sysmon.o $(DRAW_OBJS)

waycpugraph: waycpugraph.o $(MON_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waycpugraph.o $(MON_OBJS) $(WINGS_LINK) $(LIBS)

waymemgraph: waymemgraph.o $(MON_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waymemgraph.o $(MON_OBJS) $(WINGS_LINK) $(LIBS)

waynetwork: waynetwork.o $(MON_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waynetwork.o $(MON_OBJS) $(WINGS_LINK) $(LIBS)

waybluetooth: waybluetooth.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waybluetooth.o monface.o sysmon.o $(DRAW_OBJS) \
		$(WINGS_LINK) $(LIBS)

wayaudio: wayaudio.o audioface.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ wayaudio.o audioface.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS_LINK) $(LIBS)

waybattery: waybattery.o batteryface.o batterytext.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waybattery.o batteryface.o batterytext.o $(DRAW_OBJS) \
		$(WINGS_LINK) $(LIBS)

waycalendar: waycalendar.o calface.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waycalendar.o calface.o $(DRAW_OBJS) $(WINGS_LINK) $(LIBS)

waymatrix: waymatrix.o matrixrain.o $(DRAW_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ waymatrix.o matrixrain.o $(DRAW_OBJS) $(WINGS_LINK) $(LIBS)

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE)

# the library and, beside the programs, ../lib: where they look for it (as installed)
$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so
	ln -sfn ../libwings ../lib

FORCE:

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c AppsCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/apps.pot *.c

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

segment.o clockface.o eyes.o monapp.o monface.o sysmon.o audioface.o wayaudio.o waybluetooth.o batterytext.o batteryface.o calface.o matrixrain.o \
wayclock.o wayeyes.o waycpugraph.o waymemgraph.o waynetwork.o waybattery.o waycalendar.o \
waymatrix.o: $(HEADERS)

# --- tests ---------------------------------------------------------------

tests/test_canvas.o tests/test_sysmon.o tests/test_audio.o tests/test_netconf.o tests/test_power.o tests/test_calendar.o: $(HEADERS) \
	$(WINGS)/tests/test.h

tests/test_canvas: tests/test_canvas.o batteryface.o batterytext.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_canvas.o batteryface.o batterytext.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_sysmon: tests/test_sysmon.o sysmon.o monface.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_sysmon.o sysmon.o monface.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_calendar: tests/test_calendar.o calface.o matrixrain.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_calendar.o calface.o matrixrain.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_audio: tests/test_audio.o audioface.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_audio.o audioface.o monface.o sysmon.o $(DRAW_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_btconf: tests/test_btconf.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_btconf.o $(WINGS)/libwings.a $(LIBS)

tests/test_netconf: tests/test_netconf.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_netconf.o $(WINGS)/libwings.a $(LIBS)

tests/test_power: tests/test_power.o batterytext.o $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_power.o batterytext.o $(WINGS)/libwings.a $(LIBS)

test: check

check: $(TESTS)
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

install: $(APPS)
	# first the library it loads, its version (libwings.so.<sum>)
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	# put beside them, then renamed over them: those in the Dock are replaced too, and go on as they were
	for a in $(APPS); do b=$(DESTDIR)$(PREFIX)/bin/$$a; \
		cp $$a $$b.new && chmod 755 $$b.new && mv -f $$b.new $$b && \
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
