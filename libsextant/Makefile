# libsextant -- Sextant, the web engine of Waymaker
#
# Plain POSIX make; needs only a C99 compiler and libc. Nothing of libwings:
# what depends on where the engine runs (fonts, files, colors, pictures,
# bidi classes) it asks of the platform its embedder gives
# (include/Sextant/SXPlatform.h).
#
#   make                 build libsextant.a and libsextant.so
#   make check           build and run the test suite (and check-layers, check-version, check-exports)
#   make check-layers    the engine builds on the C library alone
#   make examples        build the example program, wmbrowser (examples/wmbrowser: libwings and
#                        OpenSSL beside, its own Makefile)
#   make check-examples  build and run its tests
#   make tools           build the maintainer tools (the generators of the tables)
#   make linebreakdata UCD=.../ucd                      regenerate core/linebreakdata.c (LineBreak, EastAsianWidth, emoji, categories)
#   make casemapdata UCD=.../ucd                       regenerate core/casemapdata.c (UnicodeData, SpecialCasing)
#   make jsidentdata UCD=.../ucd                       regenerate script/jsidentdata.c (ID_Start, ID_Continue, Zs)
#   make encodingdata ENCODINGS_DIR=...                regenerate core/encodingdata.c (encodings.json, index-*.txt)
#   make htmlentities ENTITIES_JSON=.../entities.json  regenerate core/htmlentities.c (the HTML Standard's)
#   make htmlstyle RENDERING_HTML=.../rendering.html   regenerate core/htmlstyle.c (the HTML Standard's section 15)
#   make counterstyles COUNTER_STYLES_HTML=.../css-counter-styles-3.html LISTS_HTML=.../css-lists-3.html
#                                                     regenerate core/csscounterdata.c
#   make cssdefinitions CSS_JSON=.../css.json          regenerate core/cssdefinitions.c (@webref/css)
#   make woff2data WOFF2_HTML=.../WOFF2.html             regenerate core/woff2data.c (the WOFF 2.0 Recommendation's tables)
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
# only the API is exported: the public headers say so (#pragma GCC visibility)
VISIBILITY = -fvisibility=hidden
CPPFLAGS_ALL = -D_POSIX_C_SOURCE=200809L -Iinclude -Ibase -Icore -Igraphics -Iscript $(CPPFLAGS)
LDFLAGS =
LIBS = -lm
PREFIX = /usr/local
LIBDIR = $(PREFIX)/lib
# libsextant.so.$(VERSION), loaded as libsextant.so.$(SOVERSION)
VERSION = 0.1
SOVERSION = 0

# the engine's own base: memory, strings, UTF-8, a table keyed by strings
BASE_OBJS = base/webbase.o
# the vocabulary of the graphics context it paints through, the devices that keep a page's text and links, and
# the raster device, which draws it into pixels with the engine's own rasterizer
GRAPHICS_OBJS = graphics/graphics.o graphics/textdevice.o graphics/linkdevice.o graphics/rasterizer.o \
	graphics/rasterdevice.o
# encodings, URLs, HTML, XML, the DOM, CSS, line breaking, layout, painting
CORE_OBJS = core/encoding.o core/encodingdata.o core/url.o core/htmltokenizer.o core/htmlentities.o \
	core/htmlparser.o core/htmlstyle.o core/htmlhints.o core/xmlparser.o core/xmlserializer.o core/dom.o \
	core/csssyntax.o core/cssselector.o core/csscolor.o core/cssdefinitions.o core/cssgrammar.o \
	core/cssmedia.o core/csscompute.o core/csscascade.o core/csscounter.o core/csscounterdata.o \
	core/linebreak.o core/linebreakdata.o core/casemap.o core/casemapdata.o core/woff.o core/woff2.o core/woff2data.o core/cssfont.o core/csslayout.o core/cssgenerated.o \
	core/cssinline.o core/csspaint.o core/csstable.o core/cssalign.o core/cssflex.o core/cssgrid.o core/cssimage.o core/cssgradient.o core/csstransform.o core/cssfilter.o core/cssshape.o core/csspage.o
# ECMAScript: its lexical grammar and the values of its literals (B.5)
SCRIPT_OBJS = script/jslexer.o script/jsnumber.o script/jsidentdata.o script/jsast.o script/jsparser.o
# the public API (include/Sextant) on the core
API_OBJS = api/sextant.o api/sxdom.o api/sxstyle.o api/sxlayout.o
OBJS = $(BASE_OBJS) $(GRAPHICS_OBJS) $(CORE_OBJS) $(SCRIPT_OBJS) $(API_OBJS)

PUBLIC_HEADERS = include/Sextant/Sextant.h include/Sextant/SXDOM.h include/Sextant/SXStyle.h \
	include/Sextant/SXLayout.h include/Sextant/SXGraphics.h include/Sextant/SXPlatform.h \
	include/Sextant/SXUnicode.h include/Sextant/SXText.h include/Sextant/SXRaster.h
HEADERS = $(PUBLIC_HEADERS) base/webbaseP.h graphics/rasterizerP.h core/encodingP.h core/htmlP.h core/domP.h \
	core/xmlparserP.h core/xmlserializerP.h core/cssP.h core/cssselectorP.h core/csscolorP.h core/cssdefinitionsP.h \
	core/cssgrammarP.h core/cssmediaP.h core/csscomputeP.h core/csscascadeP.h core/htmlstyleP.h \
	core/csscounterP.h core/linebreakP.h core/casemapP.h core/woffP.h core/csslayoutP.h core/cssfontP.h core/urlP.h \
	script/jsP.h

TESTS = tests/test_api tests/test_raster tests/test_webbase tests/test_encoding tests/test_url tests/test_htmltokenizer \
	tests/test_htmlparser tests/test_xmlparser tests/test_csssyntax tests/test_cssselector \
	tests/test_csscolor tests/test_cssproperties tests/test_csscascade tests/test_csscounter \
	tests/test_linebreak tests/test_jslexer tests/test_jsparser
TEST_OBJS = tests/test_api.o tests/test_raster.o tests/test_webbase.o tests/test_encoding.o tests/test_url.o tests/test_htmltokenizer.o \
	tests/test_htmlparser.o tests/test_xmlparser.o tests/test_csssyntax.o tests/test_cssselector.o \
	tests/test_csscolor.o tests/test_cssproperties.o tests/test_csscascade.o tests/test_csscounter.o \
	tests/test_linebreak.o tests/test_jslexer.o tests/test_jsparser.o
TEST_HEADERS = tests/test.h tests/json.h tests/jsreader.h tests/testplatform.h

TOOLS = tools/genlinebreak tools/genencodings tools/genentities tools/gencssdefinitions \
	tools/genuastyle tools/gencounterstyles tools/gencasemap tools/genwoff2 tools/genjsidentifiers

all: libsextant.a libsextant.so

libsextant.a: $(OBJS)
	rm -f $@
	$(AR) rcs $@ $(OBJS)

libsextant.so: libsextant.so.$(VERSION)
	ln -sf libsextant.so.$(VERSION) libsextant.so.$(SOVERSION)
	ln -sf libsextant.so.$(VERSION) $@

libsextant.so.$(VERSION): $(OBJS)
	$(CC) $(LDFLAGS) -shared -Wl,-soname,libsextant.so.$(SOVERSION) -o $@ $(OBJS) $(LIBS)

$(OBJS): $(HEADERS)

.c.o:
	$(CC) $(CFLAGS) $(PIC) $(VISIBILITY) $(CPPFLAGS_ALL) -c -o $@ $<

# --- tests ---------------------------------------------------------------

# the tests of private parts include their headers too
$(TEST_OBJS): $(HEADERS) $(TEST_HEADERS)

test: check

check: $(TESTS) check-layers check-version check-exports
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# the public API alone: no include path but include/
tests/test_api.o: tests/test_api.c $(PUBLIC_HEADERS) tests/test.h tests/testplatform.h
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Iinclude -c -o $@ tests/test_api.c
tests/test_api: tests/test_api.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_api.o libsextant.a $(LIBS)
tests/test_raster.o: tests/test_raster.c $(PUBLIC_HEADERS) tests/test.h
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Iinclude -c -o $@ tests/test_raster.c
tests/test_raster: tests/test_raster.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_raster.o libsextant.a $(LIBS)
tests/test_webbase: tests/test_webbase.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_webbase.o libsextant.a $(LIBS)
tests/test_encoding: tests/test_encoding.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_encoding.o libsextant.a $(LIBS)
tests/test_url: tests/test_url.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_url.o libsextant.a $(LIBS)
tests/test_htmltokenizer: tests/test_htmltokenizer.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_htmltokenizer.o libsextant.a $(LIBS)
tests/test_htmlparser: tests/test_htmlparser.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_htmlparser.o libsextant.a $(LIBS)
tests/test_xmlparser: tests/test_xmlparser.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_xmlparser.o libsextant.a $(LIBS)
tests/test_csssyntax: tests/test_csssyntax.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csssyntax.o libsextant.a $(LIBS)
tests/test_cssselector: tests/test_cssselector.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_cssselector.o libsextant.a $(LIBS)
tests/test_csscolor: tests/test_csscolor.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csscolor.o libsextant.a $(LIBS)
tests/test_cssproperties: tests/test_cssproperties.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_cssproperties.o libsextant.a $(LIBS)
tests/test_csscascade: tests/test_csscascade.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csscascade.o libsextant.a $(LIBS)
tests/test_csscounter: tests/test_csscounter.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_csscounter.o libsextant.a $(LIBS)
tests/test_linebreak: tests/test_linebreak.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_linebreak.o libsextant.a $(LIBS)
tests/test_jslexer: tests/test_jslexer.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_jslexer.o libsextant.a $(LIBS)

tests/test_jsparser: tests/test_jsparser.o libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_jsparser.o libsextant.a $(LIBS)

# The engine and its tests build on the C library alone: no header of libwings is
# included, and every file compiles with no include path but the engine's own
CORE_FORBIDDEN = WINGs/|wraster\.h|"(WINGsP|wutilP|documentP|docfontP|rasterP|rasterdeviceP|fontdata|bidi|archiveP|otfont|type1|pathP|xmlP)\.h"

check-layers:
	@if grep -n -E '#include *[<"]?($(CORE_FORBIDDEN))' include/Sextant/* api/* base/* core/* graphics/* script/* tests/*.c tests/*.h tools/*.c; then \
		echo "the web engine includes libwings"; exit 1; fi
	@if grep -n -E '#include *"' include/Sextant/*; then \
		echo "a public header includes a private one"; exit 1; fi
	@for f in $(OBJS); do \
		$(CC) $(CFLAGS) -fsyntax-only -D_POSIX_C_SOURCE=200809L -Iinclude -Ibase -Icore -Igraphics -Iscript $${f%.o}.c || { \
		echo "$${f%.o}.c does not build on the C library alone"; exit 1; }; done

# only the names of the API leave libsextant.so: SX followed by a capital letter
check-exports: libsextant.so
	@if nm -D --defined-only libsextant.so.$(VERSION) | awk '$$2 ~ /^[TDRB]$$/ { print $$3 }' | \
		grep -v -E '^SX[A-Z]'; then echo "libsextant.so exports names that are not its API"; exit 1; fi

# the version the headers say (Sextant.h) is the library's
check-version:
	@major=$$(sed -n 's/^#define SX_VERSION_MAJOR //p' include/Sextant/Sextant.h); \
	minor=$$(sed -n 's/^#define SX_VERSION_MINOR //p' include/Sextant/Sextant.h); \
	if [ "$$major.$$minor" != "$(VERSION)" ]; then \
		echo "Sextant.h says $$major.$$minor, the Makefile $(VERSION)"; exit 1; fi

# --- maintainer tools ------------------------------------------------------

tools: $(TOOLS)

tools/genlinebreak: tools/genlinebreak.c
	$(CC) $(CFLAGS) -o $@ tools/genlinebreak.c
tools/gencasemap: tools/gencasemap.c
	$(CC) $(CFLAGS) -o $@ tools/gencasemap.c
tools/gencounterstyles: tools/gencounterstyles.c
	$(CC) $(CFLAGS) -o $@ tools/gencounterstyles.c
tools/genencodings: tools/genencodings.c core/encodingP.h
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -o $@ tools/genencodings.c
tools/genentities: tools/genentities.c
	$(CC) $(CFLAGS) -o $@ tools/genentities.c
tools/gencssdefinitions: tools/gencssdefinitions.c tests/json.h
	$(CC) $(CFLAGS) -o $@ tools/gencssdefinitions.c
tools/genuastyle: tools/genuastyle.c
	$(CC) $(CFLAGS) -o $@ tools/genuastyle.c
tools/genwoff2: tools/genwoff2.c
	$(CC) $(CFLAGS) -o $@ tools/genwoff2.c
tools/genjsidentifiers: tools/genjsidentifiers.c
	$(CC) $(CFLAGS) -o $@ tools/genjsidentifiers.c

linebreakdata: tools/genlinebreak
	tools/genlinebreak $(UCD) > core/linebreakdata.c.new && mv core/linebreakdata.c.new core/linebreakdata.c

casemapdata: tools/gencasemap
	tools/gencasemap $(UCD) > core/casemapdata.c.new && mv core/casemapdata.c.new core/casemapdata.c

jsidentdata: tools/genjsidentifiers
	tools/genjsidentifiers $(UCD) > script/jsidentdata.c.new && mv script/jsidentdata.c.new script/jsidentdata.c

encodingdata: tools/genencodings
	tools/genencodings $(ENCODINGS_DIR) > core/encodingdata.c.new && mv core/encodingdata.c.new core/encodingdata.c

htmlentities: tools/genentities
	tools/genentities $(ENTITIES_JSON) > core/htmlentities.c.new && mv core/htmlentities.c.new core/htmlentities.c

htmlstyle: tools/genuastyle
	tools/genuastyle $(RENDERING_HTML) > core/htmlstyle.c.new && mv core/htmlstyle.c.new core/htmlstyle.c

counterstyles: tools/gencounterstyles
	tools/gencounterstyles $(COUNTER_STYLES_HTML) $(LISTS_HTML) > core/csscounterdata.c.new && \
		mv core/csscounterdata.c.new core/csscounterdata.c

cssdefinitions: tools/gencssdefinitions
	tools/gencssdefinitions $(CSS_JSON) > core/cssdefinitions.c.new && mv core/cssdefinitions.c.new core/cssdefinitions.c

woff2data: tools/genwoff2
	tools/genwoff2 $(WOFF2_HTML) > core/woff2data.c.new && mv core/woff2data.c.new core/woff2data.c

# --- install -------------------------------------------------------------

# the library the programs load, put beside the one installed and renamed over it: the
# programs being run keep the one they loaded
install-so: libsextant.so
	mkdir -p $(DESTDIR)$(LIBDIR)
	cp libsextant.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libsextant.so.$(VERSION).new
	chmod 755 $(DESTDIR)$(LIBDIR)/libsextant.so.$(VERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libsextant.so.$(VERSION).new $(DESTDIR)$(LIBDIR)/libsextant.so.$(VERSION)
	ln -sf libsextant.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libsextant.so.$(SOVERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libsextant.so.$(SOVERSION).new $(DESTDIR)$(LIBDIR)/libsextant.so.$(SOVERSION)

install: libsextant.a install-so
	mkdir -p $(DESTDIR)$(LIBDIR)/pkgconfig $(DESTDIR)$(PREFIX)/include/Sextant
	cp $(PUBLIC_HEADERS) $(DESTDIR)$(PREFIX)/include/Sextant/
	cp libsextant.a $(DESTDIR)$(LIBDIR)/
	ln -sf libsextant.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libsextant.so.new
	mv -f $(DESTDIR)$(LIBDIR)/libsextant.so.new $(DESTDIR)$(LIBDIR)/libsextant.so
	printf 'prefix=%s\nlibdir=%s\nincludedir=$${prefix}/include\n\nName: libsextant\nDescription: Sextant, the web engine of Waymaker\nVersion: %s\nLibs: -L$${libdir} -Wl,-rpath,$${libdir} -lsextant -lm\nCflags: -I$${includedir}\n' '$(PREFIX)' '$(LIBDIR)' '$(VERSION)' \
		> $(DESTDIR)$(LIBDIR)/pkgconfig/libsextant.pc

uninstall:
	rm -f $(DESTDIR)$(LIBDIR)/libsextant.so $(DESTDIR)$(LIBDIR)/libsextant.so.$(SOVERSION) \
		$(DESTDIR)$(LIBDIR)/libsextant.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libsextant.a \
		$(DESTDIR)$(LIBDIR)/pkgconfig/libsextant.pc
	for h in $(PUBLIC_HEADERS); do rm -f $(DESTDIR)$(PREFIX)/include/Sextant/$${h##*/}; done
	-rmdir $(DESTDIR)$(PREFIX)/include/Sextant 2>/dev/null

clean: clean-examples
	rm -f libsextant.a libsextant.so libsextant.so.$(SOVERSION) libsextant.so.$(VERSION) $(OBJS) \
		$(TESTS) $(TEST_OBJS) $(TOOLS)

.PHONY: all test check check-layers check-version tools linebreakdata casemapdata encodingdata htmlentities htmlstyle counterstyles woff2data jsidentdata \
	cssdefinitions check-exports install install-so uninstall clean examples check-examples clean-examples FORCE

# --- the example program ------------------------------------------------
# wmbrowser, the web browser: a program on the engine and libwings, with its own
# Makefile (the libraries it links) and tests.
# The engine never depends on it (check-layers reads no file of examples/)
EXAMPLE_PROGRAMS = examples/wmbrowser

examples: FORCE
	@for d in $(EXAMPLE_PROGRAMS); do (cd $$d && $(MAKE)) || exit 1; done

check-examples: FORCE
	@for d in $(EXAMPLE_PROGRAMS); do (cd $$d && $(MAKE) check) || exit 1; done

clean-examples: FORCE
	@for d in $(EXAMPLE_PROGRAMS); do (cd $$d && $(MAKE) clean) || exit 1; done
FORCE:
