# libquill -- Quill, the document engine of Waymaker
#
# Plain POSIX make; needs only a C99 compiler, libc and Sextant, the web
# engine (../libsextant): its graphics context, its text and link devices,
# its XML and UTF-8. Nothing of libwings: what depends on where the engine
# runs (compression, pictures, pages drawn as pictures) it asks of the
# platform its embedder gives (Sextant/SXPlatform.h).
#
#   make                 build libquill.a and libquill.so (builds ../libsextant first)
#   make check           build and run the test suite (and check-layers, check-exports)
#   make check-layers    the engine builds on the C library and Sextant's public API alone
#   make examples        build the example program, docview (examples/docview: libwings beside, its own Makefile)
#   make check-examples  build and run its tests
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
SEXTANT = ../libsextant
CPPFLAGS_ALL = -D_POSIX_C_SOURCE=200809L -Iinclude -I$(SEXTANT)/include -Ibase -Isrc -Isrc/archive $(CPPFLAGS)
LDFLAGS =
LIBS = -lm
PREFIX = /usr/local
LIBDIR = $(PREFIX)/lib
# libquill.so.$(VERSION), loaded as libquill.so.$(SOVERSION)
VERSION = 0.1
SOVERSION = 0

# the engine's own base: memory and strings
BASE_OBJS = base/quillbase.o
# the archives: ZIP, tar, 7z and its LZMA
ARCHIVE_OBJS = src/archive/archive.o src/archive/zip.o src/archive/tar.o src/archive/7z.o src/archive/lzma.o
# the model (the table of formats, the checks, undo) and the formats
DOCUMENT_OBJS = src/document.o src/thumbnail.o src/formats/comic.o
OBJS = $(BASE_OBJS) $(ARCHIVE_OBJS) $(DOCUMENT_OBJS)

PUBLIC_HEADERS = include/Quill/Quill.h include/Quill/QLArchive.h include/Quill/QLThumbnail.h
HEADERS = $(PUBLIC_HEADERS) base/quillbaseP.h src/documentP.h src/archive/archiveP.h \
	$(SEXTANT)/include/Sextant/SXPlatform.h $(SEXTANT)/include/Sextant/SXGraphics.h \
	$(SEXTANT)/include/Sextant/SXText.h $(SEXTANT)/include/Sextant/SXRaster.h $(SEXTANT)/include/Sextant/SXDOM.h $(SEXTANT)/include/Sextant/SXUnicode.h

TESTS = tests/test_quill
TEST_OBJS = tests/test_quill.o
TEST_HEADERS = tests/test.h tests/testplatform.h

all: libquill.a libquill.so

libquill.a: $(OBJS)
	rm -f $@
	$(AR) rcs $@ $(OBJS)

libquill.so: libquill.so.$(VERSION)
	ln -sf libquill.so.$(VERSION) libquill.so.$(SOVERSION)
	ln -sf libquill.so.$(VERSION) $@

# libquill.so needs libsextant.so, and says so: a program links -lquill -lsextant
libquill.so.$(VERSION): $(OBJS) $(SEXTANT)/libsextant.so
	$(CC) $(LDFLAGS) -shared -Wl,-soname,libquill.so.$(SOVERSION) -o $@ $(OBJS) -L$(SEXTANT) -lsextant \
		-Wl,-rpath,`cd $(SEXTANT) && pwd` $(LIBS)

$(SEXTANT)/libsextant.a: FORCE
	cd $(SEXTANT) && $(MAKE) libsextant.a
$(SEXTANT)/libsextant.so: FORCE
	cd $(SEXTANT) && $(MAKE) libsextant.so

FORCE:

$(OBJS): $(HEADERS)

.c.o:
	$(CC) $(CFLAGS) $(PIC) $(VISIBILITY) $(CPPFLAGS_ALL) -c -o $@ $<

# --- tests ---------------------------------------------------------------

test: check

check: $(TESTS) check-layers check-exports
	@failed=0; for t in $(TESTS); do ./$$t || failed=1; done; \
	if [ $$failed -ne 0 ]; then echo "FAILED"; exit 1; fi; echo "all tests passed"

# the public API alone, with the test platform of this tree: no include path but the public ones
tests/test_quill.o: tests/test_quill.c $(HEADERS) $(TEST_HEADERS)
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Iinclude -I$(SEXTANT)/include -c -o $@ tests/test_quill.c
tests/test_quill: tests/test_quill.o libquill.a $(SEXTANT)/libsextant.a
	$(CC) $(LDFLAGS) -o $@ tests/test_quill.o libquill.a $(SEXTANT)/libsextant.a $(LIBS)

# The engine and its tests build on the C library and Sextant's public API: no header of
# libwings nor a private one of Sextant is included, and every file compiles with no include
# path but the engine's own and Sextant's public one
FORBIDDEN = WINGs/|wraster\.h|"(WINGsP|wutilP|docfontP|rasterdeviceP|fontdata|bidi|otfont|type1|pathP|xmlP|webbaseP|graphicsP|[a-z]*P)\.h"
OWN_PRIVATE = "(quillbaseP|documentP|archiveP)\.h"

check-layers:
	@if grep -n -E '#include *[<"]?($(FORBIDDEN))' include/Quill/* base/* src/*.c src/*.h src/*/*.c src/*/*.h \
		tests/*.c tests/*.h | grep -v -E '#include *$(OWN_PRIVATE)'; then \
		echo "the document engine includes libwings or a private header of Sextant"; exit 1; fi
	@if grep -n -E '#include *"' include/Quill/*; then \
		echo "a public header includes a private one"; exit 1; fi
	@for f in $(OBJS); do \
		$(CC) $(CFLAGS) -fsyntax-only -D_POSIX_C_SOURCE=200809L -Iinclude -I$(SEXTANT)/include -Ibase -Isrc \
		-Isrc/archive $${f%.o}.c || { echo "$${f%.o}.c does not build on the C library and Sextant alone"; exit 1; }; done

# only the names of the API leave libquill.so: QL followed by a capital letter
check-exports: libquill.so
	@if nm -D --defined-only libquill.so.$(VERSION) | awk '$$2 ~ /^[TDRB]$$/ { print $$3 }' | \
		grep -v -E '^QL[A-Z]'; then echo "libquill.so exports names that are not its API"; exit 1; fi

# --- install -------------------------------------------------------------

# the library the programs load, put beside the one installed and renamed over it: the
# programs being run keep the one they loaded. Linked again to find libsextant.so where it is
# installed
install-so: libquill.so
	mkdir -p $(DESTDIR)$(LIBDIR)
	$(CC) $(LDFLAGS) -shared -Wl,-soname,libquill.so.$(SOVERSION) -o $(DESTDIR)$(LIBDIR)/libquill.so.$(VERSION).new \
		$(OBJS) -L$(SEXTANT) -lsextant -Wl,-rpath,$(LIBDIR) $(LIBS)
	chmod 755 $(DESTDIR)$(LIBDIR)/libquill.so.$(VERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libquill.so.$(VERSION).new $(DESTDIR)$(LIBDIR)/libquill.so.$(VERSION)
	ln -sf libquill.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libquill.so.$(SOVERSION).new
	mv -f $(DESTDIR)$(LIBDIR)/libquill.so.$(SOVERSION).new $(DESTDIR)$(LIBDIR)/libquill.so.$(SOVERSION)

install: libquill.a install-so
	mkdir -p $(DESTDIR)$(LIBDIR)/pkgconfig $(DESTDIR)$(PREFIX)/include/Quill
	cp $(PUBLIC_HEADERS) $(DESTDIR)$(PREFIX)/include/Quill/
	cp libquill.a $(DESTDIR)$(LIBDIR)/
	ln -sf libquill.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libquill.so.new
	mv -f $(DESTDIR)$(LIBDIR)/libquill.so.new $(DESTDIR)$(LIBDIR)/libquill.so
	printf 'prefix=%s\nlibdir=%s\nincludedir=$${prefix}/include\n\nName: libquill\nDescription: Quill, the document engine of Waymaker\nVersion: %s\nRequires: libsextant\nLibs: -L$${libdir} -Wl,-rpath,$${libdir} -lquill\nCflags: -I$${includedir}\n' '$(PREFIX)' '$(LIBDIR)' '$(VERSION)' \
		> $(DESTDIR)$(LIBDIR)/pkgconfig/libquill.pc

uninstall:
	rm -f $(DESTDIR)$(LIBDIR)/libquill.so $(DESTDIR)$(LIBDIR)/libquill.so.$(SOVERSION) \
		$(DESTDIR)$(LIBDIR)/libquill.so.$(VERSION) $(DESTDIR)$(LIBDIR)/libquill.a \
		$(DESTDIR)$(LIBDIR)/pkgconfig/libquill.pc
	for h in $(PUBLIC_HEADERS); do rm -f $(DESTDIR)$(PREFIX)/include/Quill/$${h##*/}; done
	-rmdir $(DESTDIR)$(PREFIX)/include/Quill 2>/dev/null

clean: clean-examples
	rm -f libquill.a libquill.so libquill.so.$(SOVERSION) libquill.so.$(VERSION) $(OBJS) $(TESTS) $(TEST_OBJS)

.PHONY: all test check check-layers check-exports install install-so uninstall clean examples check-examples clean-examples FORCE

# --- the example program ------------------------------------------------
# docview, the viewer of documents: a program on the engine and libwings, with its own
# Makefile (the libraries it links) and tests.
# The engine never depends on it (check-layers reads no file of examples/)
EXAMPLE_PROGRAMS = examples/docview

examples: FORCE
	@for d in $(EXAMPLE_PROGRAMS); do (cd $$d && $(MAKE)) || exit 1; done

check-examples: FORCE
	@for d in $(EXAMPLE_PROGRAMS); do (cd $$d && $(MAKE) check) || exit 1; done

clean-examples: FORCE
	@for d in $(EXAMPLE_PROGRAMS); do (cd $$d && $(MAKE) clean) || exit 1; done
