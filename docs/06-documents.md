# 06 — The document engine of libwings

libwings already reads and writes pictures without external libraries
(PNG, JPEG, lossless JPEG XL, SVG, PNM, XPM). The document engine extends
that to documents and books: it **reads, edits and creates** PDF,
PostScript, XPS, ODT, Markdown, DVI, CHM, DjVu, fax, HTML5, EPUB,
FictionBook, Mobipocket, Plucker and comic books (CBZ, CBR, CB7, CBT).

The guide for programmers using the engine is
[libwings/en/13-documents.md](libwings/en/13-documents.md)
([pt-BR](libwings/pt-BR/13-documentos.md)).

## 1. Principles

1. **Native.** C99 and libc, like the rest of libwings (ADR-1, chapter
   03). No library linked and no external program, not even as a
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
                                   │
 widget           WMDocumentView (pages, zoom, selection, search, links)
                                   │
 document         WINGs/WDocument.h — WMDocument, formats, pages, metadata, saving
                  ├─ fixed-page handlers:  PDF, XPS, PS/EPS, DVI, DjVu, fax, comic books
                  └─ reflowable handlers:  HTML5, EPUB, FB2, MOBI, Plucker, CHM, MD, ODT
                                   │                       │
 devices          SXDevice: raster · text ·               HTML5/CSS engine (DOM, cascade,
                  boxes · PDF · PostScript                 block layout, pagination)
                                   │
 base             WCompress.h (deflate, zlib, CRC) · WArchive.h (ZIP, tar, 7z, RAR)
                  wraster (pictures, paths: path.c, fonts) · xml.c · WUtil
```

### 2.0 Two libraries — libwings and libwdoc

The engine is a library of its own, **libwdoc** (`libwdoc.so`, `libwdoc.a`),
built on libwings. The compositor, the dock apps and the programs that
never open a document load only libwings; only those that read documents
(docview, wmbrowser, wmfiles for its thumbnails) link `-lwdoc -lwings`.

| library | holds |
|---|---|
| libwings | WUtil, wraster (pictures, paths, fonts with Type 1 and their standard names), deflate (`WCompress.h`: PNG needs it), XML, widgets, panels, thumbnails |
| libwdoc | LZMA and the archives (`WArchive.h`), encodings, HTML, DOM, CSS, the document model, devices and formats (`WDocument.h`), `WMDocumentView` (`WDocumentView.h`) |

libwings makes the thumbnails of the file panel without knowing the
engine: it asks the readers a program added (`W_AddThumbnailReader`),
then the installed `.thumbnailer` files. A program that links libwdoc
and calls `WMReadDocumentThumbnails()` once adds the engine there; one
that does not gets the documents' thumbnails from the thumbnailers.

**Tables without relocations.** The data tables of both libraries hold
no pointers: names are kept in arrays of characters (one per name, or
one array with the names separated by NULs and integer offsets into
it), indexes by their row. A shared library then maps them as they are,
read-only and shared by every program, instead of relocating them into
private pages of each process. The generators (`tools/genentities`,
`tools/genencodings`) write them that way and check that every name
fits.

### 2.1 Compression — `WINGs/WCompress.h`

CRC-32, Adler-32, deflate and inflate (RFC 1951) and zlib (RFC 1950), in
`src/flate.c`. Its users are PNG, ZIP, PDF (`FlateDecode`) and Plucker.
LZMA and LZMA2 (`src/lzma.c`, for 7z) are decoded and encoded the same
way; they belong to libwdoc and are declared in `WArchive.h`. LZW (PDF), LZX (CHM), BZZ (DjVu) and RAR decompression join as
sibling modules with the same shape of API: an input buffer, an
output bound, a new output buffer.

The document engine does not call `WCompress.h`: the archives ask the
platform they were given (`SXPlatform`: `crc32`, `inflate`,
`inflatePrefix`, `deflate`, with `SXCompressLevel`), and libwings'
platform, `WMSextantPlatform()` of `WEngines.h`, answers with
`flate.c`. LZMA stays the engine's own: only 7z needs it.

The pictures of the books come through the platform too: their format
(`imageFormat`) and size (`imageSize`) told from their bytes, a page
turned decoded, turned and encoded again (`turnImage`). libwings
answers with wraster (a JPEG turned stays a JPEG, any other picture
becomes a PNG); without them no archive opens as a book. Pages made
from an `RImage` are libwings' (`WMInsertDocumentRImage`,
`src/docpictures.c`), not the engine's.

### 2.2 Archives — `WINGs/WArchive.h`

`WMArchive` reads, `WMArchiveWriter` writes. Each archive format is a
backend with a table of operations (`src/archiveP.h`):

| Backend | Read | Write | Documents built on it |
|---|---|---|---|
| ZIP (`archivezip.c`) | stored, deflate, ZIP64 | stored, deflate, ZIP64 | CBZ, EPUB, ODT, XPS, FB2.zip |
| tar (`archivetar.c`) | ustar, pax, GNU | ustar, pax | CBT |
| 7z (`archive7z.c`) | copy, LZMA, LZMA2, deflate, delta, BCJ x86; solid; packed headers | copy, LZMA | CB7 |
| RAR | RAR 4, RAR 5 | stored | CBR |

The file is mapped into memory (`mmap`). Entries are read on demand, with
their declared size as the bound of their decompression.

### 2.3 The document model — `WINGs/WDocument.h`

- **`WMDocumentFormat`**: the description of a format (name, description,
  MIME type, extensions, capabilities and the metadata fields it keeps).
  It is public and read-only. Inside it is the handler: the format's
  table of operations (`src/documentP.h`).
- **`WMDocument`**: a document opened or new. It holds the format, the
  handler's state, the path and whether it changed.
- **Coordinates**: pages in **points** (1/72 inch, the unit of PDF and
  PostScript), origin at the top left corner, y going down. A page that
  is a picture without a resolution of its own takes one CSS pixel
  (1/96 inch) per pixel.
- **Rendering**: `WMRenderDocumentPage(doc, page, pixelsPerPoint)` gives
  an `RImage`. The handler does not know where it draws: it calls the
  device it is given.
- **Editing**: generic operations (insert a picture as a page, remove,
  move, metadata). Operations of one format, such as PDF annotations, get
  a header of their own (`WDocumentPDF.h`) over the same `WMDocument`.
- **Saving and converting**: `WMSaveDocument(doc, path, format)`. The
  writer of the destination format reads the source document through the
  public API, so any readable format can be saved in any writable one.
  When the source is of the same format, the writer reuses what did not
  change (pictures not re-encoded, unknown parts kept).

### 2.4 Telling the format

Each handler has a `probe` that gives a confidence:

1. `W_DocMatchSignature`: a signature of its own (`%PDF-`, `AT&TFORM`, an
   EPUB's `mimetype` of `application/epub+zip`).
2. `W_DocMatchContainer`: a generic container holding the right things (a
   ZIP of pictures is a CBZ).
3. `W_DocMatchName`: only the extension.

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

Fonts (`src/docfont.c`) are font files read by `src/otfont.c`, from
memory as documents embed them: TrueType, OpenType, bare CFF (PDF's
Type1C and CIDFontType0C) and Type 1 (PFA with a binary or hexadecimal
private part, as PDF embeds it, and PFB; `src/type1.c`: eexec and
charstring decryption, Subrs, flex and hint replacement OtherSubrs,
seac), with the tables subset fonts lack (cmap, hhea, hmtx, post)
optional. A document maps its codes to glyphs through
any cmap subtable, glyph names (CFF charsets, `post` tables), a CFF
font's own encoding or CIDs; seac accented characters are drawn. The
standard names these refer to by number are in `src/fontnames.c`.
Outlines are kept as `SXPath` in ems, made the first time a glyph is
drawn.

The context says its geometry in its own words (`SXMatrix`,
`SXPath`: `libsextant/graphics/graphics.c`); the raster device draws it with
`src/path.c` (public header `WPath.h`), the one SVG icons were already
drawn with. A path keeps segments as drawn, in user space, curves as
cubics (what a PDF or PostScript device writes out); `W_FlattenPath`
takes it through a matrix to straight pieces within a tolerance in
device pixels. Strokes (caps, joins, dashes) are
built in user space and transformed after, so a matrix that stretches
one way shapes the pen as PDF does. A scanline rasterizer gives exact
horizontal coverage, nonzero and even-odd.

The raster device (`src/docraster.c`) turns every operation into the
same step: shape coverage times clip coverage times opacity, the
paint's colour, and the general compositing formula of ISO 32000-2,
11.3.6. Clips are a stack of masks (`W_ClipMask` of `path.c`), each the
one below times a path's coverage; SVG's `<clipPath>` is made of the same
masks, the union of its shapes, in user space or in fractions of the
element's box, intersected with the clipPath's own clip-path. A group is a transparent layer the target's size, put onto
the one below when it ends. A page that leaves groups or clips open
still comes out whole, and running out of memory is reported, never
fatal.

| Device | For |
|---|---|
| raster | pixels (`RImage`): screen, thumbnails, export to pictures |
| text (`doctext.c`) | extraction in reading order, search, selection, copy (shown by `WMDocumentView`, `wdocumentview.c`) |
| boxes (`doclinks.c`) | links and clickable areas |
| PDF, PostScript | creation: any document written as PDF or PS |

### 2.6 The HTML5/CSS engine

A layout engine of its own. dillo is the reference for its architecture:
`dw/` keeps style, layout widgets and platform apart.

Other programs (libwings, the document engine) use it only through its
public headers, `<Sextant/Sextant.h>`: documents (`SXDOM.h`), UTF-8
(`SXUnicode.h`), style
(`SXStyle.h`), layout, pages and painting (`SXLayout.h`), the graphics
context (`SXGraphics.h`) and the platform (`SXPlatform.h`), on opaque
types; the thin layer over the core is `libsextant/api/`.

1. **Input**: the bytes decoded by the WHATWG Encoding Standard
   (`libsextant/core/encoding.c`: labels, byte order marks, UTF-8, UTF-16 and the
   single-byte encodings, tables generated by `tools/genencodings`; the
   HTML prescan of `<meta charset>`), then the HTML5 tokenizer
   (`libsextant/core/htmltokenizer.c`: every state of the HTML Living Standard,
   processing instructions included, the named character references in
   `libsextant/core/htmlentities.c` made by `tools/genentities`, parse errors by their
   codes; measured by the tokenizer tests of html5lib-tests in
   `libsextant/tests/data/html5lib`), then tree construction (`libsextant/core/htmlparser.c`:
   every insertion mode of the current standard, the adoption agency,
   foster parenting, templates, SVG and MathML content, quirks modes, and
   the fragment parsing algorithm) building the nodes of `libsextant/core/dom.c`;
   measured by the tree construction tests of web-platform-tests in
   `libsextant/tests/data/wpt-html-parsing`. XHTML goes through the XML parser
   (`libsextant/core/xmlparser.c`: a conforming non-validating processor of XML 1.0
   Fifth Edition and Namespaces in XML 1.0, building the same nodes; the
   bytes decoded by their byte order mark, the XML declaration or the
   transport; the DTD, internal and external, with parameter entities,
   conditional sections, attribute defaults and the normalization their
   types ask for; external entities read through the caller, against
   the "billion laughs" and recursion; the HTML named character
   references for the XHTML public identifiers, as browsers have them;
   the first well-formedness error ends it, with its code and where it
   is; measured by the W3C XML Conformance Test Suite, the parts under
   the W3C Software License, in `libsextant/tests/data/xmlconf`). A tree is written back by the
   XML serialization of DOM Parsing and Serialization
   (`libsextant/core/xmlserializer.c`: prefixes kept, declarations left
   out where in scope and added where missing); the document engine
   writes ComicInfo.xml with it. The small reader of `src/xml.c` stays
   for SVG icons and menus.
2. **Style**: CSS parsed by the CSS Syntax Module Level 3, which reads
   style sheets of every level (`libsextant/core/csssyntax.c`: the bytes decoded by
   their BOM, the transport, `@charset` or the referring document; the
   tokenizer, the parser's entry points and its block contents with
   nested rules, the An+B microsyntax; every piece keeps where it was in
   the text, so an editor can write back what the parser dropped;
   measured by css-parsing-tests in `libsextant/tests/data/css-parsing-tests`),
   then selectors (`libsextant/core/cssselector.c`: Selectors Level 4, which holds
   those of CSS1, CSS 2.1 and CSS3, read from the component values with
   the namespaces of `@namespace` and the "&" of CSS Nesting; the
   specificity of each; matched from the subject leftwards, giving up
   early where no other ancestor or sibling can match, so a deep tree
   costs one walk up; :is(), :where(), :not(), :has(), :nth-child(of S);
   the pseudo-classes of the HTML Standard matched by what the document
   says, links, forms, :lang() by extended filtering, :dir() by the first
   strong character; what only a running page knows, hovering, focus, a
   visited link, a form's validity, given by the caller; the shadow tree
   selectors of CSS Scoping read but matching nothing, as the tree has no
   shadow trees; written back as CSSOM serializes them; measured by the
   Selectors API suite, its HTML and XHTML halves, and the selector
   parsing tests of web-platform-tests in `libsextant/tests/data/wpt-selectors`),
   colors (`libsextant/core/csscolor.c`: the `<color>` of Color Level 4, which holds those
   of CSS1, CSS 2.1 and Color 3, and the values of Color 5 that stand
   alone, `color(--profile ...)`, `device-cmyk()` and `light-dark()`;
   the legacy syntaxes kept as sRGB, the others in their own space with
   `none` and out-of-range values as written; written back as Color 4
   serializes them; turned into the sRGB a device draws with by the
   conversions of the specification and its gamut mapping in OKLCh,
   currentcolor, the system colors the platform gives, and
   `light-dark()` by the used color scheme (`color-scheme` and
   `prefers-color-scheme`, Color Adjust 1, 2.2); measured by
   the color files of css-parsing-tests), the grammars of the values
   (`libsextant/core/cssgrammar.c`: the value definition syntax of Values and Units 4
   read into a tree and the values matched against it every way it
   allows, the commas between optional terms by its rules; the grammars
   of the properties, types, functions and descriptors are the
   specifications', as webref consolidates them, generated into a table
   without relocations by `tools/gencssdefinitions`; what the
   specifications say in prose is code: the numbers and dimensions with
   their units and ranges, `<custom-ident>` none of the keywords of its
   grammar, strings, URLs, `<declaration-value>`, `<opentype-tag>`, and
   `<color>` by csscolor.c; the math functions typed as Values 4 says, so
   that `calc(1px + 2)` is refused; a CSS-wide keyword alone, a value
   with `var()` or another substitution function, and custom properties
   kept; a matching too long or too deep refused, against hostile files;
   measured by the `-valid` and `-invalid` parsing files of
   web-platform-tests in `libsextant/tests/data/wpt-css-parsing`; shorthands set as
   their longhands, each part of the value to the longhand the grammar
   names there or whose grammar takes it, the sides of a box by the rule
   of CSS 2.1, layered shorthands layer by layer, and the rules their
   specifications give in prose: `flex: none`, a unitless zero refused as
   `flex-basis` unless last, a lone `center` in a position, the copies of
   `grid-area` and the `place-*` shorthands, the properties `font` and
   `border` reset, a `<position>` of one to four values given to its `-x`
   and `-y` longhands layer by layer, the legacy shorthands
   `page-break-before`, `-after` and `-inside` of Fragmentation 3 (3.4)
   setting `break-before`, `-after` and `-inside`, `always` as `page`), media queries and
   `@supports` (`libsextant/core/cssmedia.c`: Media Queries 4 and the features of
   Level 5, three-valued, against an environment the caller describes;
   a declaration supported when it is valid), and the cascade
   (`libsextant/core/csscascade.c`: Cascade 5 over the user agent, user and author
   style sheets, with `@import` and `<link>` read through the platform
   (`data:` URLs by the engine) and decoded by the engine, `@media`,
   `@supports`, `@layer`, `@namespace`, `@property`, nested rules and the
   style attribute; the URLs in the values (`url()`, `src()`,
   `image-set()` strings) made absolute as a sheet is read, against the
   sheet's URL, the style attribute's and the presentational hints'
   against the document's base URL (its first `<base href>`, HTML
   Standard 2.4.1), as Values 4 computes them; the resolution of
   RFC 3986, 5.2, with the WHATWG URL Standard's clean-up of what it is
   given, and `data:` URLs read by the Fetch Standard's processor, in
   `libsextant/core/url.c`; `@scope` (roots, limits, proximity), `@container`
   (size queries against the sizes the caller's layout gives, style
   queries against the container's style), `@starting-style` (a style
   of its own), `@page` with its pseudo-classes, descriptors and margin
   boxes, and the at-rules of descriptors (`@font-face`, `@keyframes`,
   `@counter-style`, `@font-palette-values`...) kept in the cascade's
   order for those who use them; the rules found by the id, classes and
   tag of the element through an index, which also says whether any rule
   names a pseudo-element of the element (its style not computed when
   none does); each style starting from a copy of the initial values
   (computed once where they compute the same everywhere) and the
   parent's inherited ones, so only the properties the rules name are
   worked out; sorted by origin and importance, the style attribute,
   layers, specificity, scope proximity and order; `revert` and
   `revert-layer` rolled back;
   a logical property and the physical one it stands for by the
   element's `writing-mode` and `direction` one property, the last
   declared winning (CSS Logical 1, 4);
   inherited and initial values by defaulting; custom properties worked
   out first, their cycles invalid, then `var()`, `env()` and `attr()`
   substituted and the values checked again), and the computed values
   (`libsextant/core/csscompute.c`: dimensions in their canonical units, lengths in
   px from the element's font size, the root's, the line height, the
   viewport and the nearest container, the font's metrics through the
   caller (the fallbacks of Values 4 without one); math functions
   evaluated, a percentage with nothing to resolve it kept as
   `calc(50% + 10px)`; colors in their computed form, `currentcolor` and
   system colors as keywords; the keywords of `font-size` and
   `font-weight`, `line-height`, border and outline widths snapped and
   zero without a style; registered custom properties by their syntax;
   an initial value the element cannot change computed once), and the
   rendering of HTML (HTML Standard, 15: the user agent style sheet in
   `libsextant/core/htmlstyle.c`, generated by `tools/genuastyle` from the CSS blocks
   of the standard's rendering section, each with the condition its
   lead-in gives: always, quirks mode, HTML documents, ISO-8859-8, the
   presentational hints, a widget's own; the hints given in prose in
   `libsextant/core/htmlhints.c`, with the microsyntaxes they are read by: integers,
   dimension values, legacy colors, legacy font sizes; the hints at the
   author level under every author layer with zero specificity, the rules
   "only if border is not equivalent to zero" by the table's attribute,
   the margin collapsing quirks and the centered `th` as user agent rules
   of their element). The engine covers
   **CSS1**, **CSS 2.1** (and its revision 2.2: generated content,
   positioning, tables, paged media) and the **CSS3** modules (Selectors
   3/4, Values and Units, Color, Backgrounds and Borders, Fonts, Text,
   Media Queries, Custom Properties, Cascade layers, Flexbox, Grid,
   Multi-column, Transforms, Paged Media; Transitions and Animations after
   the static layout). The W3C CSS test suites measure it.
3. **Layout**: block, inline, list, table, float and positioned boxes, at
   a given width. Lines end where the Unicode Line Breaking Algorithm
   lets them (`libsextant/core/linebreak.c`: UAX #14 of Unicode 16, LB1 to LB31,
   each text worked out in one pass whatever its runs of spaces, digits
   or flags; the classes, East Asian widths, quotation marks and
   pictographs of each code point in `libsextant/core/linebreakdata.c`, made by
   `tools/genlinebreak` from the Unicode Character Database; tailored by
   `line-break` and `word-break` as CSS Text 3 says; measured by the
   database's `LineBreakTest.txt` in `libsextant/tests/data/unicode`). The boxes
   (`libsextant/core/csslayout.c`): the box tree of Display 3, anonymous block boxes
   around inline content among blocks, a block inside an inline box
   cutting it, `::before` and `::after` of their content's strings and
   counters, a list item's `::marker` (inside: an inline box; outside: a
   box beside its first line), elements nested deeper than any document
   their text in the box around (no recursion however deep a hostile
   file goes); before the boxes, one walk in tree order computes the
   styles and applies the counters of CSS Lists 3 (`libsextant/core/cssgenerated.c`:
   scopes as a stack indexed by name, the implicit `list-item`, a
   reversed counter's start resolved when its scope ends, so no part of
   the document is walked twice), the texts written by the counter
   styles of CSS Counter Styles 3 (`libsextant/core/csscounter.c`: every system,
   `extends`, ranges, padding, negative signs, fallbacks, `symbols()`,
   loops ending in decimal; the predefined styles and the rule for
   `::marker` in `libsextant/core/csscounterdata.c`, made by `tools/gencounterstyles`
   from the two specifications, the Chinese longhand and Ethiopic ones
   as their algorithms); the widths, margins and
   heights of CSS 2.1 (10.3.3, 10.4, 10.6.3, 10.7) with `box-sizing`,
   margins collapsing (8.3.1) carried as a strut until content resolves
   it; positioning (9.3, 9.4.3, 9.6, 10.3.7, 10.6.4): `relative` moved
   from its place in the flow (inline boxes too), `absolute` and `fixed`
   out of the flow and laid out after it in the padding box of the
   nearest positioned box or the viewport, from their static position
   (the place in a line or after the block they followed) where their
   offsets are auto, `sticky` without an offset (nothing scrolls). Floats
   (9.5, 9.5.1, 9.5.2, 10.6.7): shrink-to-fit, placed by the rules of
   9.5.1 in their block formatting context, lines shortened beside them
   (or moved below them), `clear` with clearance, boxes that establish a
   block formatting context beside them or below, such a box as tall as
   its floats; the floats of a context indexed by their tops, so a line
   looks only at those around it. Tables (`libsextant/core/csstable.c`; CSS 2.1, 17;
   CSS Tables 3): a wrapper box holding the table box and its captions
   above or below it, the anonymous row groups, rows, cells and tables
   that are missing made (17.2.1); the slots of the cells by the HTML
   table model (`colspan`, `rowspan`, the first header group first and
   the first footer group last); column widths by the fixed layout or the
   automatic one (each column's minimum and the width it asks, spanning
   cells spread over their columns, percentages, the table's width shared
   by the four guesses of Tables 3); row heights from their cells,
   spanning cells spread over their rows, the table's height over all of
   them; cells aligned on their row's baseline, top, middle or bottom;
   rows and columns of `visibility: collapse` taking no room;
   `border-spacing`, or collapsing borders resolved along each grid line
   by the rules of 17.6.2.1 (the cells and the table taking half of the
   widest), the lines swept once each so a grid of many empty slots costs
   only its cells. The lines (`libsextant/core/cssinline.c`): white space processed (Text 3, 4),
   each character its glyph in the font its style chooses, lines broken
   greedily, inline boxes and `inline-block` on line boxes aligned by
   `vertical-align` (`alignment-baseline`, `baseline-shift`) with each
   box's half-leading, `text-align`, `text-align-last`, `text-indent`,
   justification at word separators. The fonts (`libsextant/core/cssfont.c`): the
   families of `font-family` among the fonts the platform has installed
   (as `SXFont`), the generic ones its monospace and interface
   families, the nearest weight and style, then its fallback for a
   character no family has; the cascade takes `ex`, `cap`, `ch`, `ic`
   and `line-height: normal` from the same fonts.
   Replaced elements (CSS 2.1, 10.3.2, 10.6.2; Images 3, 5): an `<img>`
   whose `src` is an image (its text alternative when it is not), an
   outermost `<svg>` of an HTML document written back as XML for the SVG
   renderer; images loaded through the platform, each URL once, `data:`
   ones read by the engine (`libsextant/core/cssimage.c`); which bytes are images,
   and their natural size and ratio, asked of the platform
   (`imageSize`: from the header or the SVG root, so that laying out
   decodes nothing); the bytes handed to the graphics context as they
   are, decoded by the device that draws them (the raster one: any
   format wraster reads, a header asking for more pixels than a
   photograph has taken as broken). Sized from `width` and `height`,
   what they leave auto from the natural size, the ratio
   (`aspect-ratio`, `auto && <ratio>` under the natural one), the
   containing block's width for a ratio alone, then the default object
   size of 300 by 150; min and max by the table of 10.4 when both were
   auto; inline ones atomic on their lines with their baseline at the
   bottom margin edge; floated, positioned and in table cells alike.
4. **Output**: the boxes drawn through the device (`libsextant/core/csspaint.c`) in
   the order of CSS 2.1, appendix E: the canvas's background (the root's
   or the body's, its images placed as on that box and painted over the
   whole canvas), backgrounds and borders (every border style), text
   and its decorations (the flow's blocks, then its floats, then its
   lines); a table's column groups, columns, row groups and rows behind
   its cells (17.5.1), `empty-cells`, its collapsed borders after them;
   stacking contexts (the root, positioned boxes of an integer
   `z-index`, `opacity` below 1, painted as a group) each with their
   layers below the flow, then their positioned boxes and layers above
   it by `z-index` and tree order; scrolled as one (a browser) or
   paginated (book readers). Backgrounds (Backgrounds 3, 3): the layers of
   `background-image`, the first on top, the color under them clipped as
   the last one; each sized by `background-size` (`cover`, `contain`,
   lengths and `auto` from the image's natural size and ratio), placed
   by `background-position` in the box `background-origin` names (the
   viewport when `fixed`), repeated by `background-repeat` (`space`
   spreading whole tiles, `round` resizing them), clipped to
   `background-clip`'s box; touching tiles one pattern fill, spaced ones
   drawn one by one. Gradients (`libsextant/core/cssgradient.c`; Images 3, 3):
   `linear-gradient()` and `radial-gradient()` and their repeating forms
   made into the devices' gradients, the line or ray sized by the
   angle, side or corner and the ending shape's extent, the stops fixed
   up (3.5.3), a repeating radial one's stops turned to start at the
   center; a repeated one a pattern of the gradient seen through its
   tile, which the device samples at each pixel. The content of a
   replaced element sized by `object-fit` in its content box, placed by
   `object-position`, clipped to it; a vector image rendered at the size
   it is drawn at in device pixels.
   Pages (`libsextant/core/csspage.c`; Paged Media 3, Fragmentation 3): the document
   laid out once at the width of the page area, then cut into slices
   where Fragmentation 3 lets a page end: between sibling block-level
   boxes (table rows among them) and between line boxes; a page ends at
   the bottom border edge of what is before the break, the next starts at
   the top border edge of what follows, the margins at the break
   truncated; boxes broken across pages sliced. The first forced break on
   a page ends it (`break-before` and `break-after` `page`, `left`,
   `right`, `recto`, `verso`, carried out from first and last children; a
   change of the `page` property), a left or right one landing on the
   wrong side leaving a blank page; else the last break point that fits,
   orphans, widows and `break-inside: avoid` dropped first and
   `break-before`/`break-after: avoid` last when nothing fits keeping
   them (4.4); a box no point lets through sliced at the page's end.
   Each page knows its pseudo-classes (`:first`, `:left`, `:right`,
   `:blank`) and its page type; its page box comes from `@page`: `size`
   (lengths, the page sizes of 7.2.1, an orientation, `auto` the
   caller's) and the margins of the page's style. A page is painted as
   its slice moved to the top of the page area and clipped, what lies
   wholly outside it skipped, so a page of a PDF holds only its own.

EPUB, FB2, MOBI, Plucker, CHM and Markdown become HTML/XHTML and go
through this engine. ODT does too when it is read; it is edited in WMText.

## 3. Formats and phases

| Format | R | E | C | Built on | Phase |
|---|---|---|---|---|---|
| CBZ / CBT / CB7 | ✓ | ✓ | ✓ | ZIP / tar / 7z + pictures | 1 (done) |
| CBR | ✓ | ✓ | ✓ | RAR + pictures | 1 |
| shared graphics and text: paths, glyphs, Type 1 fonts, `WMDocumentView` | | | | `svg.c`, `otfont.c` | 2 |
| HTML5 | ✓ | ✓ | ✓ | HTML5/CSS engine | 3 |
| EPUB (OPF, XHTML) | ✓ | ✓ | ✓ | ZIP + XML + HTML/CSS | 4 |
| FB2, MOBI/PRC, Plucker, CHM | ✓ | ✓ | ✓ | HTML/CSS | 4 |
| Markdown, ODT | ✓ | ✓ | ✓ | HTML/CSS, WMText | 4 |
| PDF reading | ✓ | | | objects, filters, fonts, device | 5 |
| PDF editing, creation, signatures | | ✓ | ✓ | incremental save, PDF device, X.509/CMS | 6 |
| XPS/OXPS, fax G3, PS/EPS, DVI, DjVu | ✓ | ✓ | ✓ | paths, CCITT, PostScript interpreter, TFM/PK, IW44/JB2 | 7 |

Phase 1 also brings pictures decoded from memory (PNG, JPEG and SVG
today; PNM, XPM and JPEG XL next; WebP, GIF, BMP and TIFF natively, which
`convert.c` reads through a program today).

JavaScript, `<canvas>` driven by scripts, `<audio>` and `<video>` are
separate, large items after the HTML5 layout.

## 4. Examples

- `libwings/examples/docview.c`: viewer and editor of every registered
  format. It has no code per format: a new format shows up in it without
  a change.
- `libwings/examples/wmbrowser.c`: a browser on the HTML5/CSS engine
  (phase 3).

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
