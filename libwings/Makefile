# libwings -- widget toolkit of Waymaker
#
# Plain POSIX make; needs only a C99 compiler and libc.
#
#   make                 build libwings.a and libwings.so
#   make check           build and run the test suite
#   make examples        build the example programs (docview and wmbrowser with the engines beside)
#   make check-examples  build and run the tests of docview and wmbrowser
#   make tools           build the maintainer tools (font and color generators)
#   make fontdata FONTDIR=/usr/share/fonts/gnu-free   regenerate src/fontdata.c
#   make fonts NOTODIR=... ADWAITADIR=... CJKDIR=...  regenerate data/fonts (Waymaker Sans, Mono, Sans CJK, Sans Hebrew)
#   make rgbtable RGB_H=.../WINGs/rgb.h               regenerate src/rgbtable.c
#   make bidiclass BIDI_CLASSES=.../DerivedBidiClass.txt   regenerate src/bidiclass.c (Unicode's extracted UCD)
#   make webpdata RFC6386=.../rfc6386.txt RFC9649=.../rfc9649.txt   regenerate src/webpdata.c (the WebP decoders' tables)
#   make brotlidata RFC7932=.../rfc7932.txt   regenerate src/brotlidata.c (the Brotli decoder's tables)
#   make pot             po/libwings.pot from the texts marked _() and N_()
#   make install PREFIX=/usr/local
#
# Sanitizers:  make clean check CFLAGS="-std=c99 -g -O1 -fsanitize=address,undefined" \
#                              LDFLAGS="-fsanitize=address,undefined"
#
# SPDX-License-Identifier: GPL-3.0-or-later

.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

CC = cc
AR = ar
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wpedantic
PIC = -fPIC
# only the API is exported: the public headers say so (#pragma GCC visibility); check-exports
VISIBILITY = -fvisibility=hidden
CPPFLAGS_ALL = -D_POSIX_C_SOURCE=200809L -Iinclude -Isrc $(CPPFLAGS)
LDFLAGS =
LIBS = -lm
PREFIX = /usr/local
LIBDIR = $(PREFIX)/lib
# libwings.so.$(VERSION), loaded as libwings.so.$(SOVERSION): SOVERSION goes up when a
# program built with the one before would not work with it (a function or structure of
# the headers changed)
VERSION = 0.1
SOVERSION = 0

UTIL_OBJS = src/memory.o src/string.o src/error.o src/findfile.o src/array.o \
	src/hashtable.o src/data.o src/notification.o src/handlers.o \
	src/proplist.o src/userdefaults.o src/i18n.o src/catalog.o

# the languages with translations: po/<language>.po (Waymaker's other components the same)
LANGUAGES = de es fr he ja pt_BR
PO_FILES = po/de.po po/es.po po/fr.po po/he.po po/ja.po po/pt_BR.po

RASTER_OBJS = src/flate.o src/crypto.o src/raster.o src/gradient.o src/transform.o src/rcolor.o \
	src/png.o src/jpeg.o src/jpegsave.o src/webp.o src/webpdata.o src/prefix.o src/brotli.o src/brotlidata.o \
	src/gif.o src/bmp.o src/tiff.o \
	src/jxl.o src/convert.o src/xml.o src/path.o src/svg.o src/load.o src/rgbtable.o

CORE_OBJS = src/fontdata.o src/effects.o src/docktile.o src/fontraster.o src/otfont.o src/type1.o src/fontnames.o src/fontdb.o src/bidi.o src/bidiclass.o src/desktop.o src/userdirs.o src/defaultterminal.o src/iconwatch.o src/mime.o src/desktopsessions.o src/desktopcolors.o src/xdgmenu.o src/sessionpower.o src/dbus.o src/vkeyboard.o src/wkeyboardview.o src/accessibility.o src/accounts.o src/accountchange.o src/icontheme.o src/sysimages.o src/vectoricons.o src/scalableicons.o src/wcolor.o src/wfont.o \
	src/wpixmap.o src/painter.o src/view.o src/event.o src/touch.o src/screen.o \
	src/headless.o src/widgets.o src/selection.o src/balloon.o \
	src/dragdrop.o src/wlwire.o src/wayland.o src/xkbmap.o src/keysymtab.o

WIDGET_OBJS = src/wwindow.o src/wframe.o src/decoration.o src/wlabel.o src/wbutton.o src/wscroller.o \
	src/wlist.o src/wtextfield.o src/wmenuitem.o src/wpopupbutton.o src/wmenu.o src/wmenueditor.o src/wmenufile.o src/texture.o src/wbox.o \
	src/wprogressindicator.o src/wslider.o src/wmenubar.o src/wtabbar.o src/wcolorwell.o src/wscrollview.o \
	src/wsplitview.o src/wtabview.o src/wbrowser.o src/wruler.o src/wtext.o src/layout.o \
	src/wosd.o src/wpanel.o src/wfilepanel.o src/wopenwith.o src/wfileops.o src/wfilewatch.o src/wfilejobs.o src/thumbnails.o src/devices.o src/remote.o src/secrets.o src/wfontpanel.o src/wcolorpanel.o src/wiconpanel.o \
	src/wscreenmap.o

# the dockapp API: a canvas to draw on, the host a dockapp runs in, programs run without a shell
DOCKAPP_OBJS = src/canvas.o src/dockapp.o src/cmdrun.o src/audio.o src/cmdjob.o src/netconf.o src/netpanel.o \
	src/btconf.o src/btpanel.o src/power.o src/dockapps.o src/backlight.o src/capture.o src/clipboard.o src/waymakerask.o

OBJS = $(UTIL_OBJS) $(RASTER_OBJS) $(CORE_OBJS) $(WIDGET_OBJS) $(DOCKAPP_OBJS)

# what libwings reads and writes of the formats it shares with the programs: compression,
# vector paths, font files, the system fonts, bidi, XML, digests
FORMAT_HEADERS = include/WINGs/WCompress.h include/WINGs/WPath.h include/WINGs/WFontFile.h include/WINGs/WSystemFonts.h include/WINGs/WBidi.h \
	include/WINGs/WXML.h include/WINGs/WCrypto.h

PUBLIC_HEADERS = include/WINGs/WUtil.h include/WINGs/WINGs.h \
	include/WINGs/WBackend.h include/WINGs/WDesktop.h include/WINGs/WEffects.h include/WINGs/WDock.h include/WINGs/WVirtualKeyboard.h include/WINGs/WAccessibility.h include/WINGs/WAccounts.h \
	include/WINGs/WCanvas.h include/WINGs/WDockApp.h include/WINGs/WCmdRun.h include/WINGs/WAudio.h include/WINGs/WCmdJob.h include/WINGs/WNetConf.h include/WINGs/WNetPanel.h \
	include/WINGs/WBtConf.h include/WINGs/WBtPanel.h include/WINGs/WPowerSupply.h include/WINGs/WDockApps.h include/WINGs/WBacklight.h include/WINGs/WScreenMap.h include/WINGs/WCapture.h include/WINGs/WWaymaker.h include/WINGs/WClipboard.h include/wraster.h $(FORMAT_HEADERS)
PRIVATE_HEADERS = src/wutilP.h src/rasterP.h src/type1.h src/WINGsP.h src/fontdata.h \
	src/sysimages.h src/bidi.h src/wlwire.h src/xkbmap.h

TESTS = tests/test_wutil tests/test_proplist tests/test_raster tests/test_crypto tests/test_core \
	tests/test_widgets tests/test_text tests/test_panels tests/test_fonts tests/test_desktop tests/test_effects tests/test_dock tests/test_canvas tests/test_vkeyboard tests/test_touch tests/test_bidi tests/test_language tests/test_layout tests/test_access tests/test_accounts tests/test_mime tests/test_secrets tests/test_dbus tests/test_path
TEST_OBJS = tests/test_wutil.o tests/test_proplist.o tests/test_raster.o tests/test_crypto.o tests/test_core.o \
	tests/test_widgets.o tests/test_text.o tests/test_panels.o tests/test_fonts.o tests/test_desktop.o tests/test_effects.o tests/test_dock.o tests/test_canvas.o tests/test_vkeyboard.o tests/test_touch.o tests/test_bidi.o tests/test_language.o tests/test_layout.o tests/test_access.o tests/test_accounts.o tests/test_mime.o tests/test_secrets.o tests/test_dbus.o tests/test_path.o

EXAMPLES = examples/gallery examples/colorpick examples/fontl examples/puzzle \
	examples/wmquery examples/wmfile examples/mywidget examples/wmapps examples/calc \
	examples/wmalert examples/basics examples/containers examples/fontpanel examples/textview \
	examples/imageview examples/dockapp examples/layout
EXAMPLE_OBJS = examples/gallery.o examples/colorpick.o examples/fontl.o examples/puzzle.o \
	examples/wmquery.o examples/wmfile.o examples/mywidget.o examples/wmapps.o examples/calc.o \
	examples/wmalert.o examples/basics.o examples/containers.o examples/fontpanel.o examples/textview.o \
	examples/imageview.o examples/dockapp.o examples/layout.o

# docview and wmbrowser: programs of documents and of the web, each with a widget and a
# platform of its own (examples/docview, examples/wmbrowser), libwings and the engines
# composed. The engines are linked from their trees, as libwings.a is
SEXTANT = ../libsextant
QUILL = ../libquill
ENGINE_CPPFLAGS = -D_POSIX_C_SOURCE=200809L -Iinclude -I$(SEXTANT)/include -I$(QUILL)/include $(CPPFLAGS)
ENGINE_EXAMPLES = examples/docview/docview examples/wmbrowser/wmbrowser
DOCVIEW_OBJS = examples/docview/documentview.o examples/docview/platform.o examples/docview/pictures.o \
	examples/docview/docfont.o
WMBROWSER_OBJS = examples/wmbrowser/webview.o examples/wmbrowser/platform.o examples/wmbrowser/docfont.o \
	examples/wmbrowser/fetch.o examples/wmbrowser/loader.o
DOCVIEW_TESTS = examples/docview/test_archive examples/docview/test_document examples/docview/test_docfont \
	examples/docview/test_doctext examples/docview/test_documentview
WMBROWSER_TESTS = examples/wmbrowser/test_csslayout examples/wmbrowser/test_webview examples/wmbrowser/test_fetch
DOCVIEW_LINK = libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a $(LIBS)
# TLS for https: (examples/wmbrowser/fetch.c): OpenSSL, as pkg-config openssl names it
OPENSSL_LIBS = -lssl -lcrypto
# the loads of wmbrowser run on threads (examples/wmbrowser/loader.c)
THREAD_LIBS = -pthread
WMBROWSER_LINK = libwings.a $(SEXTANT)/libsextant.a $(OPENSSL_LIBS) $(THREAD_LIBS) $(LIBS)

TEST_HEADERS = tests/test.h tests/testui.h

all: libwings.a libwings.so

libwings.a: $(OBJS)
	rm -f $@
	$(AR) rcs $@ $(OBJS)

# The programs of Waymaker link libwings.so: one copy in memory for all of them (the
# tests, wmpowerd and wdm-config link libwings.a)
libwings.so: libwings.so.$(VERSION)
	ln -sf libwings.so.$(VERSION) libwings.so.$(SOVERSION)
	ln -sf libwings.so.$(VERSION) $@

libwings.so.$(VERSION): $(OBJS)
	$(CC) $(LDFLAGS) -shared -Wl,-soname,libwings.so.$(SOVERSION) -o $@ $(OBJS) $(LIBS)

$(OBJS): $(PUBLIC_HEADERS) $(PRIVATE_HEADERS)

FORCE:

# the translations of libwings, a table made from the .po files (tools/po2c)
src/catalog.c: tools/po2c $(PO_FILES)
	tools/po2c W_LibwingsCatalogs $@ $(PO_FILES)

tools/po2c: tools/po2c.c
	$(CC) $(CFLAGS) -o $@ tools/po2c.c

pot: tools/po2c
	tools/po2c -x po/libwings.pot src/*.c
src/sysimages.o: data/Images.xpm data/defaultIcon.xpm
src/docktile.o: examples/logo.xpm

.c.o:
	$(CC) $(CFLAGS) $(PIC) $(VISIBILITY) $(CPPFLAGS_ALL) -c -o $@ $<

# --- tests ---------------------------------------------------------------

tests/test_wutil: tests/test_wutil.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_wutil.o libwings.a $(LIBS)
tests/test_proplist: tests/test_proplist.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_proplist.o libwings.a $(LIBS)
tests/test_crypto: tests/test_crypto.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_crypto.o libwings.a $(LIBS)
tests/test_raster: tests/test_raster.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_raster.o libwings.a $(LIBS)
tests/test_core: tests/test_core.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_core.o libwings.a $(LIBS)
tests/test_widgets: tests/test_widgets.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_widgets.o libwings.a $(LIBS)
tests/test_text: tests/test_text.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_text.o libwings.a $(LIBS)
tests/test_desktop: tests/test_desktop.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_desktop.o libwings.a $(LIBS)
tests/test_mime: tests/test_mime.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_mime.o libwings.a $(LIBS)

tests/test_secrets: tests/test_secrets.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_secrets.o libwings.a $(LIBS)

tests/test_dbus: tests/test_dbus.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_dbus.o libwings.a $(LIBS)

tests/test_path: tests/test_path.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_path.o libwings.a $(LIBS)

tests/test_fonts: tests/test_fonts.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_fonts.o libwings.a $(LIBS)

tests/test_panels: tests/test_panels.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_panels.o libwings.a $(LIBS)

tests/test_dock: tests/test_dock.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_dock.o libwings.a $(LIBS)

tests/test_language: tests/test_language.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_language.o libwings.a $(LIBS)

tests/test_bidi: tests/test_bidi.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_bidi.o libwings.a $(LIBS)

tests/test_vkeyboard: tests/test_vkeyboard.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_vkeyboard.o libwings.a $(LIBS)
tests/test_effects: tests/test_effects.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_effects.o libwings.a $(LIBS)
tests/test_canvas: tests/test_canvas.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_canvas.o libwings.a $(LIBS)
tests/test_touch: tests/test_touch.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_touch.o libwings.a $(LIBS)

tests/test_layout: tests/test_layout.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_layout.o libwings.a $(LIBS)
tests/test_access: tests/test_access.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_access.o libwings.a $(LIBS)
tests/test_accounts: tests/test_accounts.o libwings.a tests/fakepasswd
	$(CC) $(LDFLAGS) -o $@ tests/test_accounts.o libwings.a $(LIBS)
# passwd as the test sees it
tests/fakepasswd: tests/fakepasswd.c
	$(CC) $(CFLAGS) -o $@ tests/fakepasswd.c

# the tests of private parts include their headers too
$(TEST_OBJS): $(PUBLIC_HEADERS) $(PRIVATE_HEADERS) $(TEST_HEADERS)

test: check

check: $(TESTS) check-layers check-exports
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# libwings.so exports what its public headers declare, and all of it: the names inside
# (W_ of WINGsP.h and the others) hidden, and no public function hidden because the file
# that defines it does not see its declaration. The headers' names are read after the
# preprocessor (their comments name internals too)
check-exports: libwings.so libwings.a
	@for h in $(PUBLIC_HEADERS); do echo "#include \"$$h\""; done | \
		$(CC) -E -P $(CPPFLAGS_ALL) -I. - | grep -o '[A-Za-z_][A-Za-z0-9_]*' | sort -u > .public-names
	@nm -D --defined-only libwings.so.$(VERSION) | awk '{ print $$3 }' | sort -u > .exported-names
	@nm --defined-only libwings.a 2>/dev/null | awk '$$2 ~ /^[TDBR]$$/ { print $$3 }' | sort -u > .defined-names
	@if comm -23 .exported-names .public-names | grep .; then \
		rm -f .public-names .exported-names .defined-names; \
		echo "libwings.so exports names no public header declares"; exit 1; fi
	@if comm -12 .public-names .defined-names | comm -23 - .exported-names | grep .; then \
		rm -f .public-names .exported-names .defined-names; \
		echo "libwings.so hides a public name: its file does not include the header that declares it"; exit 1; fi
	@rm -f .public-names .exported-names .defined-names

# libwings is the toolkit alone: no file of it, of its tests or of its examples of widgets
# includes the engines (Sextant/, Quill/). docview and wmbrowser (examples/docview,
# examples/wmbrowser) are programs that link them beside it
check-layers:
	@if grep -n -E '#include *[<"](Sextant|Quill)/' src/*.c src/*.h include/*.h include/WINGs/*.h \
		tests/*.c tests/*.h examples/*.c; then \
		echo "libwings includes an engine"; exit 1; fi

# --- examples -----------------------------------------------------------

examples: $(EXAMPLES) $(ENGINE_EXAMPLES)

examples/gallery: examples/gallery.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/gallery.o libwings.a $(LIBS)
examples/colorpick: examples/colorpick.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/colorpick.o libwings.a $(LIBS)
examples/fontl: examples/fontl.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/fontl.o libwings.a $(LIBS)
examples/puzzle: examples/puzzle.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/puzzle.o libwings.a $(LIBS)
examples/wmquery: examples/wmquery.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/wmquery.o libwings.a $(LIBS)
examples/wmfile: examples/wmfile.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/wmfile.o libwings.a $(LIBS)
examples/mywidget: examples/mywidget.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/mywidget.o libwings.a $(LIBS)
examples/calc: examples/calc.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/calc.o libwings.a $(LIBS)

examples/wmapps: examples/wmapps.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/wmapps.o libwings.a $(LIBS)
examples/wmalert: examples/wmalert.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/wmalert.o libwings.a $(LIBS)
examples/basics: examples/basics.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/basics.o libwings.a $(LIBS)
examples/containers: examples/containers.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/containers.o libwings.a $(LIBS)
examples/fontpanel: examples/fontpanel.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/fontpanel.o libwings.a $(LIBS)
examples/textview: examples/textview.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/textview.o libwings.a $(LIBS)
examples/imageview: examples/imageview.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/imageview.o libwings.a $(LIBS)

examples/dockapp: examples/dockapp.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/dockapp.o libwings.a $(LIBS)
examples/layout: examples/layout.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/layout.o libwings.a $(LIBS)
examples/wmquery.o examples/wmfile.o examples/wmalert.o: examples/logo.h

$(EXAMPLE_OBJS): $(PUBLIC_HEADERS)

# renders every widget to PNG files in gallery/
gallery: examples/gallery
	mkdir -p gallery
	examples/gallery gallery

# --- tools ---------------------------------------------------------------

tools: tools/genfont tools/genrgb tools/genbidi tools/genkeysyms tools/genwebp tools/genbrotli tools/mkfonts tools/po2c

tools/genfont: tools/genfont.c
	$(CC) $(CFLAGS) -o $@ tools/genfont.c -lm
tools/genrgb: tools/genrgb.c
	$(CC) $(CFLAGS) -o $@ tools/genrgb.c
tools/genbidi: tools/genbidi.c
	$(CC) $(CFLAGS) -o $@ tools/genbidi.c
tools/genwebp: tools/genwebp.c
	$(CC) $(CFLAGS) -o $@ tools/genwebp.c
tools/genbrotli: tools/genbrotli.c
	$(CC) $(CFLAGS) -o $@ tools/genbrotli.c

tools/genkeysyms: tools/genkeysyms.c
	$(CC) $(CFLAGS) -o $@ tools/genkeysyms.c

fontdata: tools/genfont
	tools/genfont $(FONTDIR) > src/fontdata.c.new && mv src/fontdata.c.new src/fontdata.c

tools/mkfonts: tools/mkfonts.c
	$(CC) $(CFLAGS) -o $@ tools/mkfonts.c -lm

# the fonts of Waymaker (data/fonts): Noto Sans, Adwaita Mono, Noto Sans CJK JP (its SubsetOTF,
# github.com/notofonts/noto-cjk) and Noto Sans Hebrew (github.com/notofonts/hebrew) under their names
NOTODIR = /usr/share/fonts/noto
ADWAITADIR = /usr/share/fonts/Adwaita
CJKDIR = /usr/share/fonts/noto-cjk
fonts: tools/mkfonts
	for s in Regular Bold Italic BoldItalic; do \
		tools/mkfonts $(NOTODIR)/NotoSans-$$s.ttf data/fonts/WaymakerSans-$$s.ttf \
			"Noto Sans" "Waymaker Sans" NotoSans WaymakerSans || exit 1; \
		tools/mkfonts -icons $(ADWAITADIR)/AdwaitaMono-$$s.ttf data/fonts/WaymakerMono-$$s.ttf \
			"Adwaita Mono" "Waymaker Mono" AdwaitaMono WaymakerMono Adwaita-Mono Waymaker-Mono || exit 1; \
	done
	for s in Regular Bold; do \
		tools/mkfonts $(CJKDIR)/NotoSansJP-$$s.otf data/fonts/WaymakerSansCJK-$$s.otf \
			"Noto Sans JP" "Waymaker Sans CJK" NotoSansJP WaymakerSansCJK || exit 1; \
		tools/mkfonts $(NOTODIR)/NotoSansHebrew-$$s.ttf data/fonts/WaymakerSansHebrew-$$s.ttf \
			"Noto Sans Hebrew" "Waymaker Sans Hebrew" NotoSansHebrew WaymakerSansHebrew || exit 1; \
	done

bidiclass: tools/genbidi
	tools/genbidi $(BIDI_CLASSES) > src/bidiclass.c.new && mv src/bidiclass.c.new src/bidiclass.c

# the tables of the WebP decoders (src/webpdata.c) from the texts of RFC 6386 and RFC 9649 (www.rfc-editor.org)
webpdata: tools/genwebp
	tools/genwebp $(RFC6386) $(RFC9649) > src/webpdata.c.new && mv src/webpdata.c.new src/webpdata.c

# the tables of the Brotli decoder (src/brotlidata.c) from the text of RFC 7932 (www.rfc-editor.org)
brotlidata: tools/genbrotli
	tools/genbrotli $(RFC7932) > src/brotlidata.c.new && mv src/brotlidata.c.new src/brotlidata.c

rgbtable: tools/genrgb
	tools/genrgb $(RGB_H) > src/rgbtable.c.new && mv src/rgbtable.c.new src/rgbtable.c

KEYSYMDEF = /usr/include/X11/keysymdef.h
XF86KEYSYM = /usr/include/X11/XF86keysym.h
keysyms: tools/genkeysyms
	tools/genkeysyms $(KEYSYMDEF) $(XF86KEYSYM) > src/keysymtab.c.new && mv src/keysymtab.c.new src/keysymtab.c

# --- install -------------------------------------------------------------

install: libwings.a install-so
	mkdir -p $(DESTDIR)$(LIBDIR)/pkgconfig $(DESTDIR)$(PREFIX)/include/WINGs
	cp libwings.a $(DESTDIR)$(LIBDIR)/
	# -lwings
	ln -sf libwings.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwings.so.new
	mv -f $(DESTDIR)$(LIBDIR)/libwings.so.new $(DESTDIR)$(LIBDIR)/libwings.so
	# libwdoc of before, and the engines' headers libwings had (the engines are libquill and libsextant)
	rm -f $(DESTDIR)$(LIBDIR)/libwdoc.so $(DESTDIR)$(LIBDIR)/libwdoc.a $(DESTDIR)$(LIBDIR)/pkgconfig/libwdoc.pc \
		$(DESTDIR)$(PREFIX)/include/WINGs/WArchive.h $(DESTDIR)$(PREFIX)/include/WINGs/WDocument.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WDocumentView.h $(DESTDIR)$(PREFIX)/include/WINGs/WWebView.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WEngines.h
	# the system fonts (Noto Sans, Adwaita Mono): found in $XDG_DATA_DIRS/fonts
	mkdir -p $(DESTDIR)$(PREFIX)/share/fonts/waymaker
	# renamed over those there: the programs open have them mapped, one written over would end them
	for f in data/fonts/*.ttf data/fonts/*.otf data/fonts/OFL.txt; do \
		t=$(DESTDIR)$(PREFIX)/share/fonts/waymaker/$${f##*/}; \
		cp $$f $$t.new && chmod 644 $$t.new && mv -f $$t.new $$t || exit 1; done
	cp include/wraster.h $(DESTDIR)$(PREFIX)/include/
	cp include/WINGs/WUtil.h include/WINGs/WINGs.h include/WINGs/WBackend.h include/WINGs/WDesktop.h include/WINGs/WEffects.h include/WINGs/WDock.h include/WINGs/WVirtualKeyboard.h include/WINGs/WAccessibility.h include/WINGs/WAccounts.h \
		include/WINGs/WCanvas.h include/WINGs/WDockApp.h include/WINGs/WCmdRun.h \
		$(FORMAT_HEADERS) \
		$(DESTDIR)$(PREFIX)/include/WINGs/
	# for those who use pkg-config (the build here does not need it): -lwings is the shared
	# library, found where it is installed (PREFIX/lib, where the loader may not look)
	printf 'prefix=%s\nlibdir=%s\nincludedir=$${prefix}/include\n\nName: libwings\nDescription: The widget toolkit of Waymaker\nVersion: %s\nLibs: -L$${libdir} -Wl,-rpath,$${libdir} -lwings -lm\nCflags: -I$${includedir}\n' '$(PREFIX)' '$(LIBDIR)' '$(VERSION)' \
		> $(DESTDIR)$(LIBDIR)/pkgconfig/libwings.pc

# the library the programs load, put beside the one installed and renamed over it: the
# programs being run keep the one they loaded (the programs' installations do it too, a
# program installed alone finds it)
install-so: libwings.so
	mkdir -p $(DESTDIR)$(LIBDIR)
	cp libwings.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION).new
	chmod 755 $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION).new $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION)
	ln -sf libwings.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION).new $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION)
	# libwdoc of before: no program loads it now
	rm -f $(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwdoc.so.$(SOVERSION)

uninstall:
	rm -f $(DESTDIR)$(LIBDIR)/libwings.so $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION) \
		$(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION)
	rm -f $(DESTDIR)$(LIBDIR)/libwdoc.so $(DESTDIR)$(LIBDIR)/libwdoc.so.$(SOVERSION) \
		$(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwdoc.a $(DESTDIR)$(LIBDIR)/pkgconfig/libwdoc.pc \
		$(DESTDIR)$(PREFIX)/include/WINGs/WArchive.h $(DESTDIR)$(PREFIX)/include/WINGs/WDocument.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WDocumentView.h $(DESTDIR)$(PREFIX)/include/WINGs/WWebView.h $(DESTDIR)$(PREFIX)/include/WINGs/WEngines.h
	rm -f $(DESTDIR)$(PREFIX)/lib/libwings.a $(DESTDIR)$(PREFIX)/lib/pkgconfig/libwings.pc \
		$(DESTDIR)$(PREFIX)/include/wraster.h $(DESTDIR)$(PREFIX)/include/WINGs/WUtil.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WINGs.h $(DESTDIR)$(PREFIX)/include/WINGs/WBackend.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WDesktop.h $(DESTDIR)$(PREFIX)/include/WINGs/WEffects.h $(DESTDIR)$(PREFIX)/include/WINGs/WDock.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WCanvas.h $(DESTDIR)$(PREFIX)/include/WINGs/WDockApp.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WCmdRun.h $(DESTDIR)$(PREFIX)/include/WINGs/WVirtualKeyboard.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WAccessibility.h $(DESTDIR)$(PREFIX)/include/WINGs/WAccounts.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WCompress.h $(DESTDIR)$(PREFIX)/include/WINGs/WPath.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WFontFile.h $(DESTDIR)$(PREFIX)/include/WINGs/WSystemFonts.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WBidi.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WXML.h $(DESTDIR)$(PREFIX)/include/WINGs/WCrypto.h
	rm -rf $(DESTDIR)$(PREFIX)/share/fonts/waymaker
	-rmdir $(DESTDIR)$(PREFIX)/include/WINGs 2>/dev/null

clean:
	rm -f libwings.a libwings.so libwings.so.$(SOVERSION) libwings.so.$(VERSION) $(OBJS) \
		$(TESTS) $(TEST_OBJS) tests/fakepasswd tools/genfont tools/genrgb tools/genkeysyms tools/mkfonts tools/po2c src/catalog.c \
		$(EXAMPLES) $(EXAMPLE_OBJS) tests/*.png $(ENGINE_EXAMPLES) $(DOCVIEW_TESTS) $(WMBROWSER_TESTS) \
		examples/docview/*.o examples/wmbrowser/*.o
	rm -rf tests/accounts.tmp tests/sessions.tmp

.PHONY: all test check check-layers check-exports keysyms tools fontdata rgbtable bidiclass webpdata brotlidata fonts pot install install-so uninstall clean examples check-examples FORCE

# --- docview and wmbrowser ----------------------------------------------

check-examples: $(DOCVIEW_TESTS) $(WMBROWSER_TESTS)
	@failed=0; for t in $(DOCVIEW_TESTS) $(WMBROWSER_TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all example tests passed"

$(SEXTANT)/libsextant.a: FORCE
	cd $(SEXTANT) && $(MAKE) libsextant.a
$(QUILL)/libquill.a: FORCE
	cd $(QUILL) && $(MAKE) libquill.a
FORCE:

examples/docview/docview: examples/docview/docview.o $(DOCVIEW_OBJS) libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/docview/docview.o $(DOCVIEW_OBJS) $(DOCVIEW_LINK)
examples/wmbrowser/wmbrowser: examples/wmbrowser/wmbrowser.o $(WMBROWSER_OBJS) libwings.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/wmbrowser/wmbrowser.o $(WMBROWSER_OBJS) $(WMBROWSER_LINK)

examples/docview/test_archive: examples/docview/test_archive.o $(DOCVIEW_OBJS) libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/docview/test_archive.o $(DOCVIEW_OBJS) $(DOCVIEW_LINK)
examples/docview/test_document: examples/docview/test_document.o $(DOCVIEW_OBJS) libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/docview/test_document.o $(DOCVIEW_OBJS) $(DOCVIEW_LINK)
examples/docview/test_docfont: examples/docview/test_docfont.o $(DOCVIEW_OBJS) libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/docview/test_docfont.o $(DOCVIEW_OBJS) $(DOCVIEW_LINK)
examples/docview/test_doctext: examples/docview/test_doctext.o $(DOCVIEW_OBJS) libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/docview/test_doctext.o $(DOCVIEW_OBJS) $(DOCVIEW_LINK)
examples/docview/test_documentview: examples/docview/test_documentview.o $(DOCVIEW_OBJS) libwings.a $(QUILL)/libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/docview/test_documentview.o $(DOCVIEW_OBJS) $(DOCVIEW_LINK)
examples/wmbrowser/test_csslayout: examples/wmbrowser/test_csslayout.o $(WMBROWSER_OBJS) libwings.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/wmbrowser/test_csslayout.o $(WMBROWSER_OBJS) $(WMBROWSER_LINK)
examples/wmbrowser/test_webview: examples/wmbrowser/test_webview.o $(WMBROWSER_OBJS) libwings.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/wmbrowser/test_webview.o $(WMBROWSER_OBJS) $(WMBROWSER_LINK)
examples/wmbrowser/test_fetch: examples/wmbrowser/test_fetch.o $(WMBROWSER_OBJS) libwings.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ examples/wmbrowser/test_fetch.o $(WMBROWSER_OBJS) $(WMBROWSER_LINK)

# each program's own headers, the public ones of libwings and of the engines
# the engines' public headers: a change in them (a platform operation added) builds the programs again
SEXTANT_API = $(SEXTANT)/include/Sextant/Sextant.h $(SEXTANT)/include/Sextant/SXDOM.h \
	$(SEXTANT)/include/Sextant/SXGraphics.h $(SEXTANT)/include/Sextant/SXLayout.h \
	$(SEXTANT)/include/Sextant/SXPlatform.h $(SEXTANT)/include/Sextant/SXRaster.h \
	$(SEXTANT)/include/Sextant/SXStyle.h $(SEXTANT)/include/Sextant/SXText.h $(SEXTANT)/include/Sextant/SXUnicode.h
QUILL_API = $(QUILL)/include/Quill/Quill.h $(QUILL)/include/Quill/QLArchive.h $(QUILL)/include/Quill/QLThumbnail.h
DOCVIEW_HEADERS = examples/docview/documentview.h examples/docview/platform.h examples/docview/docfont.h \
	$(SEXTANT_API) $(QUILL_API)
WMBROWSER_HEADERS = examples/wmbrowser/webview.h examples/wmbrowser/platform.h examples/wmbrowser/docfont.h \
	examples/wmbrowser/fetch.h examples/wmbrowser/loader.h $(SEXTANT_API)
EXAMPLE_TEST_HEADERS = tests/test.h tests/testui.h tests/testfont.h
examples/docview/docview.o: examples/docview/docview.c $(DOCVIEW_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -c -o $@ examples/docview/docview.c
examples/docview/documentview.o: examples/docview/documentview.c $(DOCVIEW_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -c -o $@ examples/docview/documentview.c
examples/docview/platform.o: examples/docview/platform.c $(DOCVIEW_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -c -o $@ examples/docview/platform.c
examples/docview/pictures.o: examples/docview/pictures.c $(DOCVIEW_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -c -o $@ examples/docview/pictures.c
examples/docview/docfont.o: examples/docview/docfont.c $(DOCVIEW_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -c -o $@ examples/docview/docfont.c
examples/docview/test_archive.o: examples/docview/test_archive.c $(DOCVIEW_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -Itests -c -o $@ examples/docview/test_archive.c
examples/docview/test_document.o: examples/docview/test_document.c $(DOCVIEW_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -Itests -c -o $@ examples/docview/test_document.c
examples/docview/test_docfont.o: examples/docview/test_docfont.c $(DOCVIEW_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -Itests -c -o $@ examples/docview/test_docfont.c
examples/docview/test_doctext.o: examples/docview/test_doctext.c $(DOCVIEW_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -Itests -c -o $@ examples/docview/test_doctext.c
examples/docview/test_documentview.o: examples/docview/test_documentview.c $(DOCVIEW_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/docview -Itests -c -o $@ examples/docview/test_documentview.c
examples/wmbrowser/wmbrowser.o: examples/wmbrowser/wmbrowser.c $(WMBROWSER_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -c -o $@ examples/wmbrowser/wmbrowser.c
examples/wmbrowser/webview.o: examples/wmbrowser/webview.c $(WMBROWSER_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -c -o $@ examples/wmbrowser/webview.c
examples/wmbrowser/platform.o: examples/wmbrowser/platform.c $(WMBROWSER_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -c -o $@ examples/wmbrowser/platform.c
examples/wmbrowser/docfont.o: examples/wmbrowser/docfont.c $(WMBROWSER_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -c -o $@ examples/wmbrowser/docfont.c
examples/wmbrowser/test_csslayout.o: examples/wmbrowser/test_csslayout.c $(WMBROWSER_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -Itests -c -o $@ examples/wmbrowser/test_csslayout.c
examples/wmbrowser/test_webview.o: examples/wmbrowser/test_webview.c $(WMBROWSER_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -Itests -c -o $@ examples/wmbrowser/test_webview.c
examples/wmbrowser/fetch.o: examples/wmbrowser/fetch.c $(WMBROWSER_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -c -o $@ examples/wmbrowser/fetch.c
examples/wmbrowser/test_fetch.o: examples/wmbrowser/test_fetch.c $(WMBROWSER_HEADERS) $(EXAMPLE_TEST_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -Itests -c -o $@ examples/wmbrowser/test_fetch.c
examples/wmbrowser/loader.o: examples/wmbrowser/loader.c $(WMBROWSER_HEADERS)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Iexamples/wmbrowser -c -o $@ examples/wmbrowser/loader.c
