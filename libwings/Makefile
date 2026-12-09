# libwings -- widget toolkit of Waymaker
#
# Plain POSIX make; needs only a C99 compiler and libc.
#
#   make                 build libwings.a and libwings.so, libwdoc.a and libwdoc.so (documents)
#   make check           build and run the test suite
#   make examples        build the example programs
#   make tools           build the maintainer tools (font and color generators)
#   make fontdata FONTDIR=/usr/share/fonts/gnu-free   regenerate src/fontdata.c
#   make fonts NOTODIR=... ADWAITADIR=... CJKDIR=...  regenerate data/fonts (Waymaker Sans, Mono, Sans CJK, Sans Hebrew)
#   make rgbtable RGB_H=.../WINGs/rgb.h               regenerate src/rgbtable.c
#   make bidiclass BIDI_CLASSES=.../DerivedBidiClass.txt   regenerate src/bidiclass.c (Unicode's extracted UCD)
#   make linebreakdata UCD=.../ucd                      regenerate src/linebreakdata.c (LineBreak, EastAsianWidth, emoji, categories)
#   make encodingdata ENCODINGS_DIR=...                regenerate src/encodingdata.c (encodings.json, index-*.txt)
#   make htmlentities ENTITIES_JSON=.../entities.json  regenerate src/htmlentities.c (the HTML Standard's)
#   make htmlstyle RENDERING_HTML=.../rendering.html   regenerate src/htmlstyle.c (the HTML Standard's section 15)
#   make counterstyles COUNTER_STYLES_HTML=.../css-counter-styles-3.html LISTS_HTML=.../css-lists-3.html
#                                                     regenerate src/csscounterdata.c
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
	src/png.o src/jpeg.o src/jpegsave.o src/jxl.o src/convert.o src/xml.o src/path.o src/svg.o src/load.o src/rgbtable.o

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

# libwdoc, the document engine (WDocument.h, WDocumentView.h, WArchive.h): a library of
# its own, on libwings, loaded only by the programs that read documents. The archives and
# LZMA they are built on, the encodings, HTML, the DOM and CSS, the model, its devices and
# formats, the view; the thumbnails of documents when a program asks for them
WDOC_OBJS = src/lzma.o src/archive.o src/archivezip.o src/archivetar.o src/archive7z.o \
	src/encoding.o src/encodingdata.o src/htmltokenizer.o src/htmlentities.o src/htmlparser.o src/xmlparser.o src/dom.o \
	src/csssyntax.o src/cssselector.o src/csscolor.o src/cssdefinitions.o src/cssgrammar.o src/cssmedia.o src/csscompute.o src/htmlstyle.o src/htmlhints.o src/csscascade.o src/csscounter.o src/csscounterdata.o src/linebreak.o src/linebreakdata.o src/cssfont.o src/csslayout.o src/cssgenerated.o src/cssinline.o src/csspaint.o src/csstable.o src/cssimage.o src/cssgradient.o src/csspage.o src/url.o src/webbase.o src/graphics.o src/webportwings.o src/document.o src/docraster.o src/docfont.o src/doctext.o src/doclinks.o src/doccomic.o \
	src/wdocumentview.o src/docthumbnails.o

# the interfaces the engines built on libwings (Sextant, the web engine; Quill, the documents)
# reach it through: nothing of libwings is copied into them, and no private header is used
ENGINE_HEADERS = include/WINGs/WCompress.h include/WINGs/WPath.h include/WINGs/WFontFile.h include/WINGs/WSystemFonts.h include/WINGs/WBidi.h \
	include/WINGs/WXML.h include/WINGs/WCrypto.h

PUBLIC_HEADERS = include/WINGs/WUtil.h include/WINGs/WINGs.h \
	include/WINGs/WBackend.h include/WINGs/WDesktop.h include/WINGs/WEffects.h include/WINGs/WDock.h include/WINGs/WVirtualKeyboard.h include/WINGs/WAccessibility.h include/WINGs/WAccounts.h \
	include/WINGs/WCanvas.h include/WINGs/WDockApp.h include/WINGs/WCmdRun.h include/WINGs/WAudio.h include/WINGs/WCmdJob.h include/WINGs/WNetConf.h include/WINGs/WNetPanel.h \
	include/WINGs/WBtConf.h include/WINGs/WBtPanel.h include/WINGs/WPowerSupply.h include/WINGs/WDockApps.h include/WINGs/WBacklight.h include/WINGs/WScreenMap.h include/WINGs/WCapture.h include/WINGs/WWaymaker.h include/WINGs/WClipboard.h include/wraster.h $(ENGINE_HEADERS)
WDOC_HEADERS = include/WINGs/WArchive.h include/WINGs/WDocument.h include/WINGs/WDocumentView.h
PRIVATE_HEADERS = src/wutilP.h src/rasterP.h src/type1.h src/WINGsP.h src/fontdata.h \
	src/sysimages.h src/bidi.h src/wlwire.h src/xkbmap.h
WDOC_PRIVATE_HEADERS = src/encodingP.h src/htmlP.h src/domP.h src/xmlparserP.h src/cssP.h src/cssselectorP.h src/csscolorP.h src/cssdefinitionsP.h src/cssgrammarP.h src/cssmediaP.h src/csscomputeP.h src/csscascadeP.h src/htmlstyleP.h src/csscounterP.h src/linebreakP.h src/csslayoutP.h src/cssfontP.h src/archiveP.h src/graphicsP.h src/rasterdeviceP.h src/docfontP.h src/rasterdeviceP.h src/webplatformP.h src/documentP.h src/urlP.h src/webbaseP.h

TESTS = tests/test_wutil tests/test_proplist tests/test_raster tests/test_crypto tests/test_core \
	tests/test_widgets tests/test_text tests/test_panels tests/test_fonts tests/test_desktop tests/test_effects tests/test_dock tests/test_canvas tests/test_vkeyboard tests/test_touch tests/test_bidi tests/test_language tests/test_layout tests/test_access tests/test_accounts tests/test_mime tests/test_secrets tests/test_dbus tests/test_archive tests/test_document tests/test_path tests/test_device tests/test_docfont tests/test_doctext tests/test_documentview tests/test_encoding tests/test_htmltokenizer tests/test_htmlparser tests/test_csssyntax tests/test_cssselector tests/test_csscolor tests/test_xmlparser tests/test_cssproperties tests/test_csscascade tests/test_linebreak tests/test_csscounter tests/test_csslayout tests/test_url tests/test_webbase
TEST_OBJS = tests/test_wutil.o tests/test_proplist.o tests/test_raster.o tests/test_crypto.o tests/test_core.o \
	tests/test_widgets.o tests/test_text.o tests/test_panels.o tests/test_fonts.o tests/test_desktop.o tests/test_effects.o tests/test_dock.o tests/test_canvas.o tests/test_vkeyboard.o tests/test_touch.o tests/test_bidi.o tests/test_language.o tests/test_layout.o tests/test_access.o tests/test_accounts.o tests/test_mime.o tests/test_secrets.o tests/test_dbus.o tests/test_archive.o tests/test_document.o tests/test_path.o tests/test_device.o tests/test_docfont.o tests/test_doctext.o tests/test_documentview.o tests/test_encoding.o tests/test_htmltokenizer.o tests/test_htmlparser.o tests/test_csssyntax.o tests/test_cssselector.o tests/test_csscolor.o tests/test_xmlparser.o tests/test_cssproperties.o tests/test_csscascade.o tests/test_linebreak.o tests/test_csscounter.o tests/test_csslayout.o tests/test_url.o tests/test_webbase.o

EXAMPLES = examples/gallery examples/colorpick examples/fontl examples/puzzle \
	examples/wmquery examples/wmfile examples/mywidget examples/wmapps examples/calc \
	examples/wmalert examples/basics examples/containers examples/fontpanel examples/textview \
	examples/imageview examples/dockapp examples/layout examples/docview
EXAMPLE_OBJS = examples/gallery.o examples/colorpick.o examples/fontl.o examples/puzzle.o \
	examples/wmquery.o examples/wmfile.o examples/mywidget.o examples/wmapps.o examples/calc.o \
	examples/wmalert.o examples/basics.o examples/containers.o examples/fontpanel.o examples/textview.o \
	examples/imageview.o examples/dockapp.o examples/layout.o examples/docview.o

TEST_HEADERS = tests/test.h tests/testui.h tests/jsreader.h

all: libwings.a libwings.so libwdoc.a libwdoc.so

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

libwdoc.a: $(WDOC_OBJS)
	rm -f $@
	$(AR) rcs $@ $(WDOC_OBJS)

# libwdoc.so needs libwings.so, and says so: a program links -lwdoc -lwings
libwdoc.so: libwdoc.so.$(VERSION)
	ln -sf libwdoc.so.$(VERSION) libwdoc.so.$(SOVERSION)
	ln -sf libwdoc.so.$(VERSION) $@

libwdoc.so.$(VERSION): $(WDOC_OBJS) libwings.so
	$(CC) $(LDFLAGS) -shared -Wl,-soname,libwdoc.so.$(SOVERSION) -o $@ $(WDOC_OBJS) -L. -lwings $(LIBS)

$(WDOC_OBJS): $(PUBLIC_HEADERS) $(PRIVATE_HEADERS) $(WDOC_HEADERS) $(WDOC_PRIVATE_HEADERS)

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
	$(CC) $(CFLAGS) $(PIC) $(CPPFLAGS_ALL) -c -o $@ $<

# --- tests ---------------------------------------------------------------

tests/test_wutil: tests/test_wutil.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_wutil.o libwings.a $(LIBS)
tests/test_proplist: tests/test_proplist.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_proplist.o libwings.a $(LIBS)
tests/test_crypto: tests/test_crypto.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_crypto.o libwings.a $(LIBS)
tests/test_raster: tests/test_raster.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_raster.o libwings.a $(LIBS)
tests/test_core: tests/test_core.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_core.o libwdoc.a libwings.a $(LIBS)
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

tests/test_archive: tests/test_archive.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_archive.o libwdoc.a libwings.a $(LIBS)

tests/test_document: tests/test_document.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_document.o libwdoc.a libwings.a $(LIBS)

tests/test_path: tests/test_path.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_path.o libwings.a $(LIBS)

tests/test_device: tests/test_device.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_device.o libwdoc.a libwings.a $(LIBS)

tests/test_docfont: tests/test_docfont.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_docfont.o libwdoc.a libwings.a $(LIBS)

tests/test_doctext: tests/test_doctext.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_doctext.o libwdoc.a libwings.a $(LIBS)

tests/test_documentview: tests/test_documentview.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_documentview.o libwdoc.a libwings.a $(LIBS)

tests/test_encoding: tests/test_encoding.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_encoding.o libwdoc.a libwings.a $(LIBS)

tests/test_htmltokenizer: tests/test_htmltokenizer.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_htmltokenizer.o libwdoc.a libwings.a $(LIBS)

tests/test_htmlparser: tests/test_htmlparser.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_htmlparser.o libwdoc.a libwings.a $(LIBS)

tests/test_csssyntax: tests/test_csssyntax.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csssyntax.o libwdoc.a libwings.a $(LIBS)

tests/test_cssselector: tests/test_cssselector.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_cssselector.o libwdoc.a libwings.a $(LIBS)
tests/test_cssproperties: tests/test_cssproperties.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_cssproperties.o libwdoc.a libwings.a $(LIBS)
tests/test_csscascade: tests/test_csscascade.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csscascade.o libwdoc.a libwings.a $(LIBS)

tests/test_linebreak: tests/test_linebreak.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_linebreak.o libwdoc.a libwings.a $(LIBS)

tests/test_url: tests/test_url.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_url.o libwdoc.a libwings.a $(LIBS)
tests/test_webbase: tests/test_webbase.o libwdoc.a
	$(CC) $(LDFLAGS) -o $@ tests/test_webbase.o libwdoc.a $(LIBS)

tests/test_csscounter: tests/test_csscounter.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csscounter.o libwdoc.a libwings.a $(LIBS)

tests/test_csslayout: tests/test_csslayout.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csslayout.o libwdoc.a libwings.a $(LIBS)

tests/test_csscolor: tests/test_csscolor.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csscolor.o libwdoc.a libwings.a $(LIBS)

tests/test_xmlparser: tests/test_xmlparser.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_xmlparser.o libwdoc.a libwings.a $(LIBS)

tests/test_fonts: tests/test_fonts.o libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_fonts.o libwings.a $(LIBS)

tests/test_panels: tests/test_panels.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ tests/test_panels.o libwdoc.a libwings.a $(LIBS)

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
$(TEST_OBJS): $(PUBLIC_HEADERS) $(PRIVATE_HEADERS) $(WDOC_HEADERS) $(WDOC_PRIVATE_HEADERS) $(TEST_HEADERS)

test: check

check: $(TESTS) check-layers
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# The core of the web engine (Sextant) and its graphics: built on the base of libwings (its
# ENGINE_HEADERS, WUtil, wraster) and on nothing that depends on where it runs (widgets, the
# installed fonts, the desktop, documents): those it asks of its platform (webplatformP.h,
# whose port on libwings is webportwings.c)
WEB_CORE_FILES = src/encoding.c src/encodingdata.c src/url.c src/htmltokenizer.c src/htmlentities.c \
	src/htmlparser.c src/htmlstyle.c src/htmlhints.c src/xmlparser.c src/dom.c src/css*.c src/linebreak.c \
	src/linebreakdata.c src/graphics.c src/encodingP.h src/htmlP.h src/domP.h src/xmlparserP.h \
	src/css*P.h src/htmlstyleP.h src/linebreakP.h src/urlP.h src/graphicsP.h src/webplatformP.h
WEB_CORE_FORBIDDEN = WINGs/|wraster\.h|"(WINGsP|wutilP|documentP|docfontP|rasterP|rasterdeviceP|fontdata|bidi|archiveP|otfont|type1|pathP|xmlP)\.h"

WEB_BASE_FILES = src/webbase.c src/webbaseP.h

check-layers:
	@if grep -n -E '#include *[<"]?($(WEB_CORE_FORBIDDEN))' $(WEB_CORE_FILES); then \
		echo "the web engine's core includes what only its platform may"; exit 1; fi
	@if grep -n -E '#include *[<"](WINGs/|wraster)' $(WEB_BASE_FILES); then \
		echo "the web engine's base includes libwings"; exit 1; fi
	@# built on the C library alone: no include path to libwings at all
	@for f in $(WEB_CORE_FILES) $(WEB_BASE_FILES); do case $$f in *.c) \
		$(CC) $(CFLAGS) -fsyntax-only -D_POSIX_C_SOURCE=200809L -Isrc $$f || { \
		echo "$$f does not build on the C library alone"; exit 1; };; esac; done

# --- examples -----------------------------------------------------------

examples: $(EXAMPLES)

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

examples/docview: examples/docview.o libwdoc.a libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/docview.o libwdoc.a libwings.a $(LIBS)
examples/dockapp: examples/dockapp.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/dockapp.o libwings.a $(LIBS)
examples/layout: examples/layout.o libwings.a
	$(CC) $(LDFLAGS) -o $@ examples/layout.o libwings.a $(LIBS)
examples/wmquery.o examples/wmfile.o examples/wmalert.o: examples/logo.h

$(EXAMPLE_OBJS): $(PUBLIC_HEADERS) $(WDOC_HEADERS)

# renders every widget to PNG files in gallery/
gallery: examples/gallery
	mkdir -p gallery
	examples/gallery gallery

# --- tools ---------------------------------------------------------------

tools: tools/genfont tools/genrgb tools/genbidi tools/genlinebreak tools/genencodings tools/genentities tools/gencssdefinitions tools/genuastyle tools/gencounterstyles tools/genkeysyms tools/mkfonts tools/po2c

tools/genfont: tools/genfont.c
	$(CC) $(CFLAGS) -o $@ tools/genfont.c -lm
tools/genrgb: tools/genrgb.c
	$(CC) $(CFLAGS) -o $@ tools/genrgb.c
tools/genbidi: tools/genbidi.c
	$(CC) $(CFLAGS) -o $@ tools/genbidi.c

tools/genlinebreak: tools/genlinebreak.c
	$(CC) $(CFLAGS) -o $@ tools/genlinebreak.c

tools/gencounterstyles: tools/gencounterstyles.c
	$(CC) $(CFLAGS) -o $@ tools/gencounterstyles.c
tools/genencodings: tools/genencodings.c src/encodingP.h
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -o $@ tools/genencodings.c
tools/genentities: tools/genentities.c
	$(CC) $(CFLAGS) -o $@ tools/genentities.c
tools/gencssdefinitions: tools/gencssdefinitions.c tests/json.h
	$(CC) $(CFLAGS) -o $@ tools/gencssdefinitions.c
tools/genuastyle: tools/genuastyle.c
	$(CC) $(CFLAGS) -o $@ tools/genuastyle.c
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

linebreakdata: tools/genlinebreak
	tools/genlinebreak $(UCD) > src/linebreakdata.c.new && mv src/linebreakdata.c.new src/linebreakdata.c

encodingdata: tools/genencodings
	tools/genencodings $(ENCODINGS_DIR) > src/encodingdata.c.new && mv src/encodingdata.c.new src/encodingdata.c

htmlentities: tools/genentities
	tools/genentities $(ENTITIES_JSON) > src/htmlentities.c.new && mv src/htmlentities.c.new src/htmlentities.c

htmlstyle: tools/genuastyle
	tools/genuastyle $(RENDERING_HTML) > src/htmlstyle.c.new && mv src/htmlstyle.c.new src/htmlstyle.c

counterstyles: tools/gencounterstyles
	tools/gencounterstyles $(COUNTER_STYLES_HTML) $(LISTS_HTML) > src/csscounterdata.c.new && mv src/csscounterdata.c.new src/csscounterdata.c

rgbtable: tools/genrgb
	tools/genrgb $(RGB_H) > src/rgbtable.c.new && mv src/rgbtable.c.new src/rgbtable.c

KEYSYMDEF = /usr/include/X11/keysymdef.h
XF86KEYSYM = /usr/include/X11/XF86keysym.h
keysyms: tools/genkeysyms
	tools/genkeysyms $(KEYSYMDEF) $(XF86KEYSYM) > src/keysymtab.c.new && mv src/keysymtab.c.new src/keysymtab.c

# --- install -------------------------------------------------------------

install: libwings.a libwdoc.a install-so
	mkdir -p $(DESTDIR)$(LIBDIR)/pkgconfig $(DESTDIR)$(PREFIX)/include/WINGs
	cp libwings.a libwdoc.a $(DESTDIR)$(LIBDIR)/
	# -lwings
	ln -sf libwings.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwings.so.new
	mv -f $(DESTDIR)$(LIBDIR)/libwings.so.new $(DESTDIR)$(LIBDIR)/libwings.so
	# -lwdoc
	ln -sf libwdoc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwdoc.so.new
	mv -f $(DESTDIR)$(LIBDIR)/libwdoc.so.new $(DESTDIR)$(LIBDIR)/libwdoc.so
	# the system fonts (Noto Sans, Adwaita Mono): found in $XDG_DATA_DIRS/fonts
	mkdir -p $(DESTDIR)$(PREFIX)/share/fonts/waymaker
	# renamed over those there: the programs open have them mapped, one written over would end them
	for f in data/fonts/*.ttf data/fonts/*.otf data/fonts/OFL.txt; do \
		t=$(DESTDIR)$(PREFIX)/share/fonts/waymaker/$${f##*/}; \
		cp $$f $$t.new && chmod 644 $$t.new && mv -f $$t.new $$t || exit 1; done
	cp include/wraster.h $(DESTDIR)$(PREFIX)/include/
	cp include/WINGs/WUtil.h include/WINGs/WINGs.h include/WINGs/WBackend.h include/WINGs/WDesktop.h include/WINGs/WEffects.h include/WINGs/WDock.h include/WINGs/WVirtualKeyboard.h include/WINGs/WAccessibility.h include/WINGs/WAccounts.h \
		include/WINGs/WCanvas.h include/WINGs/WDockApp.h include/WINGs/WCmdRun.h \
		$(ENGINE_HEADERS) $(WDOC_HEADERS) \
		$(DESTDIR)$(PREFIX)/include/WINGs/
	# for those who use pkg-config (the build here does not need it): -lwings is the shared
	# library, found where it is installed (PREFIX/lib, where the loader may not look)
	printf 'prefix=%s\nlibdir=%s\nincludedir=$${prefix}/include\n\nName: libwings\nDescription: The widget toolkit of Waymaker\nVersion: %s\nLibs: -L$${libdir} -Wl,-rpath,$${libdir} -lwings -lm\nCflags: -I$${includedir}\n' '$(PREFIX)' '$(LIBDIR)' '$(VERSION)' \
		> $(DESTDIR)$(LIBDIR)/pkgconfig/libwings.pc
	printf 'prefix=%s\nlibdir=%s\nincludedir=$${prefix}/include\n\nName: libwdoc\nDescription: The document engine of Waymaker\nVersion: %s\nRequires: libwings\nLibs: -L$${libdir} -Wl,-rpath,$${libdir} -lwdoc\nCflags: -I$${includedir}\n' '$(PREFIX)' '$(LIBDIR)' '$(VERSION)' \
		> $(DESTDIR)$(LIBDIR)/pkgconfig/libwdoc.pc

# the library the programs load, put beside the one installed and renamed over it: the
# programs being run keep the one they loaded (the programs' installations do it too, a
# program installed alone finds it)
install-so: libwings.so libwdoc.so
	mkdir -p $(DESTDIR)$(LIBDIR)
	cp libwings.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION).new
	chmod 755 $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION).new $(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION)
	ln -sf libwings.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION).new $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION)
	cp libwdoc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION).new
	chmod 755 $(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION).new $(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION)
	ln -sf libwdoc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwdoc.so.$(SOVERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libwdoc.so.$(SOVERSION).new $(DESTDIR)$(LIBDIR)/libwdoc.so.$(SOVERSION)

uninstall:
	rm -f $(DESTDIR)$(LIBDIR)/libwings.so $(DESTDIR)$(LIBDIR)/libwings.so.$(SOVERSION) \
		$(DESTDIR)$(LIBDIR)/libwings.so.$(VERSION)
	rm -f $(DESTDIR)$(LIBDIR)/libwdoc.so $(DESTDIR)$(LIBDIR)/libwdoc.so.$(SOVERSION) \
		$(DESTDIR)$(LIBDIR)/libwdoc.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libwdoc.a $(DESTDIR)$(LIBDIR)/pkgconfig/libwdoc.pc \
		$(DESTDIR)$(PREFIX)/include/WINGs/WArchive.h $(DESTDIR)$(PREFIX)/include/WINGs/WDocument.h \
		$(DESTDIR)$(PREFIX)/include/WINGs/WDocumentView.h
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
		libwdoc.a libwdoc.so libwdoc.so.$(SOVERSION) libwdoc.so.$(VERSION) $(WDOC_OBJS) $(TESTS) $(TEST_OBJS) tests/fakepasswd tools/genuastyle tools/gencounterstyles tools/genlinebreak tools/genfont tools/genrgb tools/genkeysyms tools/mkfonts tools/po2c src/catalog.c \
		$(EXAMPLES) $(EXAMPLE_OBJS) tests/*.png
	rm -rf tests/accounts.tmp tests/sessions.tmp

.PHONY: all test check check-layers keysyms tools fontdata rgbtable bidiclass linebreakdata encodingdata htmlentities htmlstyle counterstyles fonts pot install install-so uninstall clean examples
