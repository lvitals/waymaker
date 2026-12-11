# 06 — Quill, the document engine

libwings already reads and writes pictures without external libraries
(PNG, JPEG, lossless JPEG XL, SVG, PNM, XPM). Quill, the document
engine, extends that to documents and books: it **reads, edits and creates** PDF,
PostScript, XPS, ODT, Markdown, DVI, CHM, DjVu, fax, HTML5, EPUB,
FictionBook, Mobipocket, Plucker and comic books (CBZ, CBR, CB7, CBT).

The guide for programmers using the engine is
[libquill/en/01-quill.md](libquill/en/01-quill.md)
([pt-BR](libquill/pt-BR/01-quill.md)); how a program of libwings
composes it (the platform, the pages as pixels, a view of its own) is
[libwings/en/13-engines.md](libwings/en/13-engines.md)
([pt-BR](libwings/pt-BR/13-motores.md)).

## 1. Principles

1. **Native.** C99 and libc, like the rest of Waymaker (ADR-1, chapter
   03); Quill builds on the C library and Sextant alone. No library linked and no external program, not even as a
   fallback. The projects in `~/workspaces/window-manager/pdf-document`
   (mupdf, pdfio, PDFGen) and `~/workspaces/window-manager/dillo` are read
   as references only: no code is copied from them (mupdf is AGPL, dillo
   GPL-3). The specifications (ISO 32000, RFC 1951, the ZIP APPNOTE, the
   HTML Living Standard, CSS, EPUB 3, OpenDocument…) are the source.
2. **Read, edit and create** every format. Where part of a format has no
   free specification (the RAR compressor), the engine writes the part
   that has one (stored RAR) and the plan records the limit.
3. **Layers with contracts.** Each layer knows only the one below it,
   through a header that states each function's contract. A new format
   is a new file that fills in a table of operations. No `if` on a
   format's name lives outside its handler.
4. **No magic numbers.** Values of a specification are named and cited
   (`#define LOCAL_HEADER_SIGNATURE 0x04034b50u`, APPNOTE 4.3.7). Tuning
   parameters live in tables with named fields and a comment on why. No
   fixed file names, programs or paths: data comes from the specification,
   the content or the user.
5. **Safe with hostile files.** Every size read from a file is checked
   against the buffer. Decompression has an output bound (against
   compression bombs). No path inside an archive is used as a path on the
   disk unless the caller has checked it. The tests run under
   AddressSanitizer and UBSan.
6. **Atomic writes.** A saved document goes to a temporary file in the
   same folder, which replaces the original by `rename` only once it is
   complete.

## 2. Layers

```
 applications     docview · wmbrowser · wmfiles (thumbnails) · wmedit
                                   │   (each composes the libraries it needs)
 libwings         the widgets; a program's own views of documents and pages
                  (libquill/examples/docview, libsextant/examples/wmbrowser), WMAddThumbnailReader
                                   │
 Quill            Quill/Quill.h — QLDocument, formats, pages, metadata, saving
 (libquill)       ├─ fixed-page handlers:  PDF, XPS, PS/EPS, DVI, DjVu, fax, comic books
                  ├─ reflowable handlers:  HTML5, EPUB, FB2, MOBI, Plucker, CHM, MD, ODT
                  └─ Quill/QLArchive.h (ZIP, tar, 7z, RAR) · LZMA
                                   │
 Sextant          SXGraphics.h: the graphics context (SXDevice) · SXRaster.h: pixels ·
 (libsextant)     SXText.h: the text and link devices · the HTML5/CSS engine · SXPlatform.h
                                   │
 platform         what the program gives: fonts, files, colors, compression, pictures
                  (a program of libwings fills it with libwings' public API)
```

### 2.0 Three libraries — libsextant, libquill, libwings

Quill is a library of its own, **libquill** (`libquill.so`,
`libquill.a`, tree `libquill/`), on **libsextant**, the web engine
(`libsextant/`), whose graphics context it draws through and whose XML
it reads and writes. Neither knows libwings: what depends on the system
they ask of the `SXPlatform` they are given. libwings knows neither of
them: a program links them beside it and composes the three
(`-lwings -lquill -lsextant`).

| library | holds |
|---|---|
| libsextant | encodings, URLs, HTML, XML, the DOM, CSS, layout, pagination, the graphics context, the raster device (`SXRaster.h`), the text and link devices |
| libquill | the document model, its formats, the archives (`QLArchive.h`), LZMA, pages as pixels (`QLRenderDocumentPage`), the thumbnails of documents (`QLThumbnail.h`) |
| libwings | WUtil, wraster (pictures, paths, fonts with Type 1 and their standard names), deflate (`WCompress.h`), XML, widgets, panels, thumbnails (`WMAddThumbnailReader`) |

libwings makes the thumbnails of the file panel asking the readers a
program added (`WMAddThumbnailReader`), then the installed
`.thumbnailer` files. wmfiles adds one made of Quill's
(`QLReadsDocumentFile`, `QLDocumentThumbnail`; `apps/wmfiles/documents.c`).

**Tables without relocations.** The data tables of the libraries hold
no pointers: names are kept in arrays of characters (one per name, or
one array with the names separated by NULs and integer offsets into
it), indexes by their row. A shared library then maps them as they are,
read-only and shared by every program, instead of relocating them into
private pages of each process. The generators (`tools/genentities`,
`tools/genencodings`) write them that way and check that every name
fits.

### 2.1 Compression

CRC-32, Adler-32, deflate and inflate (RFC 1951) and zlib (RFC 1950) are
libwings' (`WINGs/WCompress.h`, `libwings/src/flate.c`). Their users are
PNG, ZIP, PDF (`FlateDecode`) and Plucker. LZMA and LZMA2
(`libquill/src/archive/lzma.c`, for 7z) are decoded and encoded the same
way; they are Quill's and declared in `QLArchive.h`. LZW (PDF), LZX (CHM), BZZ (DjVu) and RAR decompression join as
sibling modules with the same shape of API: an input buffer, an
output bound, a new output buffer.

Quill does not call `WCompress.h`: the archives ask the
platform they were given (`SXPlatform`: `crc32`, `inflate`,
`inflatePrefix`, `deflate`, with `SXCompressLevel`), and a program of
libwings answers with `WCompress.h`. LZMA stays the engine's own: only 7z needs it.

The pictures of the books come through the platform too: their format
(`imageFormat`) and size (`imageSize`) told from their bytes, a page
turned decoded, turned and encoded again (`turnImage`). A program of
libwings answers with wraster (a JPEG turned stays a JPEG, any other
picture becomes a PNG); without them no archive opens as a book. A page
of another format written into a book is drawn by Sextant's raster
device and encoded by the platform (`encodeImage`); pictures the device
draws come to pixels through `decodeImage`.

### 2.2 Archives — `Quill/QLArchive.h`

`QLArchive` reads, `QLArchiveWriter` writes. Each archive format is a
backend with a table of operations (`libquill/src/archive/archiveP.h`):

| Backend | Read | Write | Documents built on it |
|---|---|---|---|
| ZIP (`zip.c`) | stored, deflate, ZIP64 | stored, deflate, ZIP64 | CBZ, EPUB, ODT, XPS, FB2.zip |
| tar (`tar.c`) | ustar, pax, GNU | ustar, pax | CBT |
| 7z (`7z.c`) | copy, LZMA, LZMA2, deflate, delta, BCJ x86; solid; packed headers | copy, LZMA | CB7 |
| RAR | RAR 4, RAR 5 | stored | CBR |

The file is mapped into memory (`mmap`). Entries are read on demand, with
their declared size as the bound of their decompression.

### 2.3 The document model — `Quill/Quill.h`

- **`QLDocumentFormat`**: the description of a format (name, description,
  MIME type, extensions, capabilities and the metadata fields it keeps).
  It is public and read-only. Inside it is the handler: the format's
  table of operations (`libquill/src/documentP.h`).
- **`QLDocument`**: a document opened or new. It holds the format, the
  handler's state, the path and whether it changed.
- **Coordinates**: pages in **points** (1/72 inch, the unit of PDF and
  PostScript), origin at the top left corner, y going down. A page that
  is a picture without a resolution of its own takes one CSS pixel
  (1/96 inch) per pixel.
- **Drawing**: `QLDrawDocumentPage(doc, page, device)` draws a page
  through a device of Sextant's graphics context; the handler does not
  know where it draws. `QLRenderDocumentPage(doc, page,
  pixelsPerPoint, &width, &height, &status)` gives RGBA pixels through
  Sextant's raster device (`SXRaster.h`).
- **Editing**: generic operations (insert a picture as a page, remove,
  move, metadata). Operations of one format, such as PDF annotations, get
  a header of their own (`QLDocumentPDF.h`) over the same `QLDocument`.
- **Saving and converting**: `QLSaveDocument(doc, path, format)`. The
  writer of the destination format reads the source document through the
  public API, so any readable format can be saved in any writable one.
  When the source is of the same format, the writer reuses what did not
  change (pictures not re-encoded, unknown parts kept).

### 2.4 Telling the format

Each handler has a `probe` that gives a confidence:

1. `QL_DocMatchSignature`: a signature of its own (`%PDF-`, `AT&TFORM`, an
   EPUB's `mimetype` of `application/epub+zip`).
2. `QL_DocMatchContainer`: a generic container holding the right things (a
   ZIP of pictures is a CBZ).
3. `QL_DocMatchName`: only the extension.

The highest confidence wins. A tie goes to the extension of the name. The
content always comes before the name.

### 2.5 Devices

`SXDevice` is the interface a handler draws through. Its operations
are those of the PDF imaging model (ISO 32000-2, chapters 8 and 11),
which also hold SVG, XPS, PostScript and CSS: fill and stroke a path
with a paint (a colour, a linear or radial gradient, a pattern tile),
draw an image under any affine matrix, push and pop a clip path, and
begin and end an isolated transparency group with an opacity and one of
the 16 blend modes, and fill a glyph of a font. Each paint also carries
a constant opacity and a blend mode.

Fonts (`libquill/examples/docview/docfont.c`) are font files read by `libwings/src/otfont.c`, from
memory as documents embed them: TrueType, OpenType, bare CFF (PDF's
Type1C and CIDFontType0C) and Type 1 (PFA with a binary or hexadecimal
private part, as PDF embeds it, and PFB; `libwings/src/type1.c`: eexec and
charstring decryption, Subrs, flex and hint replacement OtherSubrs,
seac), with the tables subset fonts lack (cmap, hhea, hmtx, post)
optional. A document maps its codes to glyphs through
any cmap subtable, glyph names (CFF charsets, `post` tables), a CFF
font's own encoding or CIDs; seac accented characters are drawn. The
standard names these refer to by number are in `libwings/src/fontnames.c`.
Outlines are kept as `SXPath` in ems, made the first time a glyph is
drawn.

The context says its geometry in its own words (`SXMatrix`,
`SXPath`: `libsextant/graphics/graphics.c`); the raster device draws it with
its own rasterizer (`libsextant/graphics/rasterizer.c`). A path keeps segments as drawn, in user space, curves as
cubics (what a PDF or PostScript device writes out); `SX_FlattenPath`
takes it through a matrix to straight pieces within a tolerance in
device pixels. Strokes (caps, joins, dashes) are
built in user space and transformed after, so a matrix that stretches
one way shapes the pen as PDF does. A scanline rasterizer gives exact
horizontal coverage, nonzero and even-odd.

The raster device (`libsextant/graphics/rasterdevice.c`, `Sextant/SXRaster.h`) turns every operation into the
same step: shape coverage times clip coverage times opacity, the
paint's colour, and the general compositing formula of ISO 32000-2,
11.3.6. Clips are a stack of masks (`SX_ClipMask` of `rasterizer.c`), each the
one below times a path's coverage (libwings' SVG `<clipPath>`, in
`libwings/src/path.c`, is made of masks the same way: the union of its shapes, in user space or in fractions of the
element's box, intersected with the clipPath's own clip-path). A group is a transparent layer the target's size, put onto
the one below when it ends. A page that leaves groups or clips open
still comes out whole, and running out of memory is reported, never
fatal.

| Device | For |
|---|---|
| raster (libwings') | pixels (`RImage`): screen, thumbnails, export to pictures |
| text (Sextant's, `libsextant/graphics/textdevice.c`, `SXText.h`) | extraction in reading order, search, selection, copy (shown by docview's document view) |
| links (Sextant's, `libsextant/graphics/linkdevice.c`) | links and clickable areas (of a document's page and of a web page) |
| PDF, PostScript | creation: any document written as PDF or PS |

### 2.6 The HTML5/CSS engine

Sextant, a library of its own, with a plan of its own:
[07 — Sextant, the web engine](07-web-engine.md). EPUB, FB2, MOBI,
Plucker, CHM and Markdown become HTML/XHTML and go through it. ODT does
too when it is read; it is edited in WMText.

## 3. Formats and phases

| Format | R | E | C | Built on | Phase |
|---|---|---|---|---|---|
| CBZ / CBT / CB7 | ✓ | ✓ | ✓ | ZIP / tar / 7z + pictures | 1 (done) |
| CBR | ✓ | ✓ | ✓ | RAR + pictures | 1 |
| shared graphics and text: paths, glyphs, Type 1 fonts, the document view of docview | | | | `svg.c`, `otfont.c` | 2 |
| HTML5 | ✓ | ✓ | ✓ | HTML5/CSS engine | 3 |
| EPUB (OPF, XHTML) | ✓ | ✓ | ✓ | ZIP + XML + HTML/CSS | 4 |
| FB2, MOBI/PRC, Plucker, CHM | ✓ | ✓ | ✓ | HTML/CSS | 4 |
| Markdown, ODT | ✓ | ✓ | ✓ | HTML/CSS, WMText | 4 |
| PDF reading | ✓ | | | objects, filters, fonts, device | 5 |
| PDF editing, creation, signatures | | ✓ | ✓ | incremental save, PDF device, X.509/CMS | 6 |
| XPS/OXPS, fax G3, PS/EPS, DVI, DjVu | ✓ | ✓ | ✓ | paths, CCITT, PostScript interpreter, TFM/PK, IW44/JB2 | 7 |

Phase 1 also brings pictures decoded from memory (PNG, JPEG, WebP, GIF,
BMP, TIFF and SVG today; PNM, XPM and JPEG XL next; what `convert.c` still
reads through a program: lossy JPEG XL, AVIF, HEIC and TIFF files of JPEG
or fax data).

JavaScript, `<canvas>` driven by scripts, `<audio>` and `<video>` are
separate, large items after the HTML5 layout.

## 4. Examples

- `libquill/examples/docview/`: viewer and editor of every registered
  format, with a widget of its own (`documentview.c`). It has no code per
  format: a new format shows up in it without a change.
- `libsextant/examples/wmbrowser/`: a viewer of web pages on Sextant, with
  a widget of its own (`webview.c`): links, fragments, back and forward.

## 5. References read

| Subject | Specification | Reference project |
|---|---|---|
| deflate, zlib | RFC 1950, RFC 1951 | — |
| LZMA, LZMA2 | lzma-specification.txt (LZMA SDK), xz file format 5.3.2 | — |
| ZIP | PKWARE APPNOTE 6.3.x | — |
| tar | POSIX.1-2008 `pax` | — |
| 7z | 7zFormat.txt | — |
| ComicInfo.xml | ComicInfo 2.0 schema | — |
| PDF | ISO 32000-2 | mupdf `source/pdf`, pdfio, PDFGen |
| XPS | ECMA-388 | mupdf `source/xps` |
| HTML5, CSS | HTML Living Standard, CSS1, CSS 2.1/2.2, CSS3 modules (Selectors 4, CSSOM, Nesting, Scoping, Color 4/5), RFC 4647 | dillo `dw/`, `src/html.cc`, `src/css*.cc` |
| EPUB | EPUB 3.3 (OPF, XHTML, nav) | mupdf `source/html/epub-doc.c` |
| MOBI | MOBI/PalmDOC (MobileRead wiki) | mupdf `source/html/mobi.c` |
