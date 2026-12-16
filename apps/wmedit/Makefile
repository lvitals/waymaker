# wmedit -- the text editor of Waymaker, in two modes from the same text
# layer: wmed, the console, and wmedit, the window (libwings).
#
# Plain POSIX make; a C99 compiler and POSIX threads.
#
#   make            build wmed and wmedit (libwings built first)
#   make wmed       the console alone: libwings not linked
#   make check      run the tests
#   make pot        po/wmedit.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local   (wmedit, wmed, the icons, the .desktop file)
#   make uninstall PREFIX=/usr/local
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

CC = cc
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wpedantic
LDFLAGS = -pthread
LIBS = -lm
CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 $(CPPFLAGS)
PREFIX = /usr/local
BINDIR = $(PREFIX)/bin
DATADIR = $(PREFIX)/share
LIBDIR = $(PREFIX)/lib

# the text, with no screen: shared by both modes
CORE_OBJS = src/core/buf.o src/core/enc.o src/core/enc_data.o \
	src/core/mem.o src/core/regex.o src/core/utf8.o src/core/path.o
PLATFORM_OBJS = src/platform/posix/files.o src/platform/posix/run.o src/platform/posix/thread.o
LANG_OBJS = src/lang/lang.o src/lang/langs.o src/lang/syntax.o
LANGS = src/lang/langs/actionscript.o src/lang/langs/ada.o src/lang/langs/alef.o \
	src/lang/langs/antlr.o src/lang/langs/apdl.o src/lang/langs/apl.o \
	src/lang/langs/applescript.o src/lang/langs/asm.o src/lang/langs/asp.o \
	src/lang/langs/autohotkey.o src/lang/langs/autoit.o src/lang/langs/awk.o \
	src/lang/langs/bash.o src/lang/langs/batch.o src/lang/langs/bibtex.o \
	src/lang/langs/boo.o src/lang/langs/c.o src/lang/langs/caml.o \
	src/lang/langs/chuck.o src/lang/langs/clojure.o src/lang/langs/cmake.o \
	src/lang/langs/cobol.o src/lang/langs/coffeescript.o src/lang/langs/container.o \
	src/lang/langs/context.o src/lang/langs/cpp.o src/lang/langs/crystal.o \
	src/lang/langs/csharp.o src/lang/langs/css.o src/lang/langs/cuda.o \
	src/lang/langs/d.o src/lang/langs/dart.o src/lang/langs/desktop.o \
	src/lang/langs/diff.o src/lang/langs/django.o src/lang/langs/dockerfile.o \
	src/lang/langs/dot.o src/lang/langs/dsv.o src/lang/langs/eiffel.o \
	src/lang/langs/elixir.o src/lang/langs/elm.o src/lang/langs/erlang.o \
	src/lang/langs/factor.o src/lang/langs/fantom.o src/lang/langs/faust.o \
	src/lang/langs/fennel.o src/lang/langs/fish.o src/lang/langs/forth.o \
	src/lang/langs/fortran.o src/lang/langs/fsharp.o src/lang/langs/fstab.o \
	src/lang/langs/gap.o src/lang/langs/gemini.o src/lang/langs/gettext.o \
	src/lang/langs/gherkin.o src/lang/langs/git_rebase.o src/lang/langs/gleam.o \
	src/lang/langs/glsl.o src/lang/langs/gnuplot.o src/lang/langs/go.o \
	src/lang/langs/groovy.o src/lang/langs/gtkrc.o src/lang/langs/hare.o \
	src/lang/langs/haskell.o src/lang/langs/html.o src/lang/langs/icon.o \
	src/lang/langs/idl.o src/lang/langs/inform.o src/lang/langs/ini.o \
	src/lang/langs/io_lang.o src/lang/langs/janet.o src/lang/langs/java.o \
	src/lang/langs/javascript.o src/lang/langs/jq.o src/lang/langs/json.o \
	src/lang/langs/jsp.o src/lang/langs/julia.o src/lang/langs/latex.o \
	src/lang/langs/ledger.o src/lang/langs/less.o src/lang/langs/lilypond.o \
	src/lang/langs/lisp.o src/lang/langs/litcoffee.o src/lang/langs/logtalk.o \
	src/lang/langs/lua.o src/lang/langs/makefile.o src/lang/langs/man.o \
	src/lang/langs/markdown.o src/lang/langs/matlab.o src/lang/langs/mediawiki.o \
	src/lang/langs/meson.o src/lang/langs/moonscript.o src/lang/langs/myrddin.o \
	src/lang/langs/nemerle.o src/lang/langs/networkd.o src/lang/langs/nim.o \
	src/lang/langs/nix.o src/lang/langs/nsis.o src/lang/langs/objeck.o \
	src/lang/langs/objective_c.o src/lang/langs/org.o src/lang/langs/output.o \
	src/lang/langs/pascal.o src/lang/langs/perl.o src/lang/langs/php.o \
	src/lang/langs/pico8.o src/lang/langs/pike.o src/lang/langs/pkgbuild.o \
	src/lang/langs/pony.o src/lang/langs/powershell.o src/lang/langs/prolog.o \
	src/lang/langs/props.o src/lang/langs/protobuf.o src/lang/langs/ps.o \
	src/lang/langs/pure.o src/lang/langs/python.o src/lang/langs/r.o \
	src/lang/langs/rails.o src/lang/langs/rc.o src/lang/langs/reason.o \
	src/lang/langs/rebol.o src/lang/langs/rest.o src/lang/langs/rexx.o \
	src/lang/langs/rhtml.o src/lang/langs/routeros.o src/lang/langs/rpmspec.o \
	src/lang/langs/ruby.o src/lang/langs/rust.o src/lang/langs/sass.o \
	src/lang/langs/scala.o src/lang/langs/scheme.o src/lang/langs/smalltalk.o \
	src/lang/langs/sml.o src/lang/langs/snobol4.o src/lang/langs/spin.o \
	src/lang/langs/sql.o src/lang/langs/strace.o src/lang/langs/systemd.o \
	src/lang/langs/taskpaper.o src/lang/langs/tcl.o src/lang/langs/tex.o \
	src/lang/langs/texinfo.o src/lang/langs/todotxt.o src/lang/langs/toml.o \
	src/lang/langs/troff.o src/lang/langs/txt2tags.o src/lang/langs/typescript.o \
	src/lang/langs/vala.o src/lang/langs/vb.o src/lang/langs/vcard.o \
	src/lang/langs/verilog.o src/lang/langs/vhdl.o src/lang/langs/wsf.o \
	src/lang/langs/xml.o src/lang/langs/xs.o src/lang/langs/xtend.o \
	src/lang/langs/yaml.o src/lang/langs/zig.o
TEXT_OBJS = src/text/blocks.o src/text/commands.o src/text/complete.o src/text/cursors.o \
	src/text/doc.o src/text/edit.o src/text/filter.o src/text/finder.o \
	src/text/fuzzy.o src/text/highlight.o src/text/jumps.o \
	src/text/numbers.o src/text/palette.o src/text/preview.o src/text/rows.o \
	src/text/scan.o src/text/search.o src/text/settings.o src/text/start.o \
	src/text/tree.o src/text/vcs.o src/text/objects.o src/text/diff.o src/text/walk.o
TEXT_ALL = $(CORE_OBJS) $(PLATFORM_OBJS) $(LANG_OBJS) $(LANGS) $(TEXT_OBJS)

# the console mode
CONSOLE_OBJS = src/console/colours.o src/console/dialogs.o src/console/diffview.o src/console/explorer.o \
	src/console/filterbox.o src/console/findbar.o src/console/finder.o src/console/i18n.o \
	src/console/main.o src/console/menu.o src/console/menus.o \
	src/console/picker.o src/console/pickfile.o src/console/popmenu.o src/console/reloadbar.o src/console/screen.o \
	src/console/start.o src/console/status.o src/console/tabs.o src/console/term.o \
	src/console/ui.o src/console/uilist.o src/console/view.o \
	src/console/wordlist.o

# the window mode, on libwings: the programs link libwings.so (one copy in
# memory for them all), here the one built in $(WINGS)
# the libwings tree, given by the top Makefile (or: make WINGS=/path/to/libwings)
WINGS =
WINGS_LINK = -L$(WINGS) -lwings -Wl,-rpath,`cd $(WINGS) && pwd`
WINGS_CPPFLAGS = $(CPPFLAGS_ALL) -I$(WINGS)/include
WINGS_OBJS = src/wings/actions.o src/wings/app.o src/wings/complete.o \
	src/wings/dialogs.o src/wings/editview.o src/wings/findbar.o \
	src/wings/finder.o src/wings/icons.o src/wings/menus.o \
	src/wings/diffview.o src/wings/prefs.o src/wings/previewview.o src/wings/reloadbar.o src/wings/sidebar.o src/wings/statusbar.o src/wings/tabs.o
WINGS_HEADERS = src/wings/wmedit.h src/wings/editview.h src/wings/previewview.h \
	src/text/text.h src/text/project.h src/core/buf.h src/core/utf8.h src/lang/lang.h

# the translations (po/<language>.po), a table made by libwings' po2c
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po
MAIN_OBJS = src/wings/main.o src/wings/catalog.o

all: FORCE wmed wmedit icons

# the icons of the languages (the Explorer's), made from their table:
# one SVG each in data/icons/langs; the other kinds are drawn in
# data/icons/files
tools/mkicons: tools/mkicons.c src/lang/langs.o $(LANGS) src/lang/syntax.h
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) $(LDFLAGS) -o $@ tools/mkicons.c src/lang/langs.o $(LANGS) $(LIBS)

icons: data/icons/langs/c.svg

data/icons/langs/c.svg: tools/mkicons
	mkdir -p data/icons/langs
	./tools/mkicons data/icons/langs

# the console's texts translated from the same tables as the window's (no
# libwings linked: of it, only the type of a table and po2c, at build time)
wmed: $(TEXT_ALL) $(CONSOLE_OBJS) src/wings/catalog.o
	$(CC) $(LDFLAGS) -o $@ $(TEXT_ALL) $(CONSOLE_OBJS) src/wings/catalog.o $(LIBS)

src/console/i18n.o: src/console/i18n.c src/console/console.h
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/console/i18n.c

wmedit: $(TEXT_ALL) $(WINGS_OBJS) $(MAIN_OBJS) $(WINGS)/libwings.so
	$(CC) $(LDFLAGS) -o $@ $(TEXT_ALL) $(WINGS_OBJS) $(MAIN_OBJS) $(WINGS_LINK) $(LIBS)


src/wings/catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c WMEditCatalogs $@ $(PO_FILES)
src/wings/catalog.o: src/wings/catalog.c
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/catalog.c

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: FORCE $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/wmedit.pot src/wings/*.c src/console/*.c src/text/commands.c src/text/doc.c src/text/tree.c

$(WINGS)/libwings.so: FORCE
	cd $(WINGS) && $(MAKE) libwings.so

src/wings/actions.o: src/wings/actions.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/actions.c
src/wings/app.o: src/wings/app.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/app.c
src/wings/complete.o: src/wings/complete.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/complete.c
src/wings/dialogs.o: src/wings/dialogs.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/dialogs.c
src/wings/diffview.o: src/wings/diffview.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/diffview.c
src/wings/editview.o: src/wings/editview.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/editview.c
src/wings/findbar.o: src/wings/findbar.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/findbar.c
src/wings/reloadbar.o: src/wings/reloadbar.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/reloadbar.c
src/wings/finder.o: src/wings/finder.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/finder.c
src/wings/icons.o: src/wings/icons.c $(WINGS_HEADERS) src/lang/lang.h
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/icons.c
src/wings/main.o: src/wings/main.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/main.c
src/wings/menus.o: src/wings/menus.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/menus.c
src/wings/prefs.o: src/wings/prefs.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/prefs.c
src/wings/previewview.o: src/wings/previewview.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/previewview.c
src/wings/sidebar.o: src/wings/sidebar.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/sidebar.c
src/wings/statusbar.o: src/wings/statusbar.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/statusbar.c
src/wings/tabs.o: src/wings/tabs.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -c -o $@ src/wings/tabs.c

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<

$(CORE_OBJS) $(PLATFORM_OBJS) $(LANG_OBJS) $(TEXT_OBJS) $(CONSOLE_OBJS): \
	src/platform/platform.h src/core/buf.h src/core/utf8.h src/lang/lang.h
$(TEXT_OBJS) $(CONSOLE_OBJS): src/text/text.h
$(CONSOLE_OBJS): src/console/console.h src/console/ui.h src/console/screen.h src/console/term.h

TESTS = tests/test_core tests/test_text tests/test_wings

tests/test_core: tests/test_core.o $(CORE_OBJS) $(PLATFORM_OBJS) $(LANG_OBJS) $(LANGS)
	$(CC) $(LDFLAGS) -o $@ tests/test_core.o $(CORE_OBJS) $(PLATFORM_OBJS) $(LANG_OBJS) $(LANGS) $(LIBS)

tests/test_text: tests/test_text.o $(TEXT_ALL)
	$(CC) $(LDFLAGS) -o $@ tests/test_text.o $(TEXT_ALL) $(LIBS)

tests/test_core.o tests/test_text.o: src/text/text.h src/core/buf.h

# the window on libwings' headless backend (the static library, as its own tests)
tests/test_wings: tests/test_wings.o $(TEXT_ALL) $(WINGS_OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_wings.o $(TEXT_ALL) $(WINGS_OBJS) $(WINGS)/libwings.a $(LIBS)

tests/test_wings.o: tests/test_wings.c $(WINGS_HEADERS)
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) -I$(WINGS)/tests -c -o $@ tests/test_wings.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a

test: check

check: FORCE $(TESTS) icons
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# installed: the programs (wmedit linked to the libwings of LIBDIR, its icons
# looked for in DATADIR), the icons of the files, the .desktop file, its icon
install: FORCE wmed wmedit icons
	cd $(WINGS) && $(MAKE) install-so PREFIX=$(PREFIX)
	mkdir -p $(DESTDIR)$(BINDIR) $(DESTDIR)$(DATADIR)/applications \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps \
		$(DESTDIR)$(DATADIR)/waymaker/wmedit/icons/files $(DESTDIR)$(DATADIR)/waymaker/wmedit/icons/langs \
		$(DESTDIR)$(DATADIR)/waymaker/wmedit/icons/dialogs
	$(CC) $(CFLAGS) $(WINGS_CPPFLAGS) '-DWMEDIT_DATA="$(DATADIR)/waymaker/wmedit"' \
		-c -o src/wings/icons-installed.o src/wings/icons.c
	# put beside them, then renamed over them: one being run goes on as it was
	$(CC) $(LDFLAGS) -o $(DESTDIR)$(BINDIR)/wmedit.new $(TEXT_ALL) \
		`echo $(WINGS_OBJS) | sed 's|src/wings/icons.o|src/wings/icons-installed.o|'` $(MAIN_OBJS) \
		-L$(WINGS) -lwings -Wl,-rpath,$(LIBDIR) $(LIBS)
	cp wmed $(DESTDIR)$(BINDIR)/wmed.new
	chmod 755 $(DESTDIR)$(BINDIR)/wmedit.new $(DESTDIR)$(BINDIR)/wmed.new
	mv -f $(DESTDIR)$(BINDIR)/wmedit.new $(DESTDIR)$(BINDIR)/wmedit
	mv -f $(DESTDIR)$(BINDIR)/wmed.new $(DESTDIR)$(BINDIR)/wmed
	rm -f src/wings/icons-installed.o
	cp data/icons/files/*.svg $(DESTDIR)$(DATADIR)/waymaker/wmedit/icons/files/
	cp data/icons/langs/*.svg $(DESTDIR)$(DATADIR)/waymaker/wmedit/icons/langs/
	cp data/icons/dialogs/*.svg $(DESTDIR)$(DATADIR)/waymaker/wmedit/icons/dialogs/
	cp data/wmedit.desktop $(DESTDIR)$(DATADIR)/applications/
	cp data/wmedit.svg $(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/wmedit $(DESTDIR)$(BINDIR)/wmed \
		$(DESTDIR)$(DATADIR)/applications/wmedit.desktop \
		$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/wmedit.svg
	rm -rf $(DESTDIR)$(DATADIR)/waymaker/wmedit

clean:
	rm -rf data/icons/langs
	rm -f tools/mkicons wmed wmedit $(TEXT_ALL) $(CONSOLE_OBJS) $(WINGS_OBJS) $(MAIN_OBJS) src/wings/catalog.c $(TESTS) tests/*.o

.PHONY: all icons test check pot install uninstall clean FORCE
FORCE:
	@test -n "$(WINGS)" || { echo "WINGS is not set: build from the top Makefile, or make WINGS=/path/to/libwings" >&2; exit 1; }
