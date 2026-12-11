# Sextant, the web engine

Sextant reads HTML and XML into a tree, applies CSS to it and lays it
out, then paints the layout through a **graphics context**: a table of
drawing operations a program fills in. It is the project's own code, in
C99, on the C library alone. What depends on the system (the installed
fonts, the bytes behind a URL, the natural size of an image, the system
colors, the bidi classes of characters) Sextant asks of a **platform**,
an `SXPlatform` the program gives the cascade and the layout.

Sextant is a library of its own, `libsextant` (`libsextant.a`,
`libsextant.so`, `pkg-config libsextant`), in the tree `libsextant/`,
and knows nothing of a toolkit. Quill, the document engine, draws its
pages through Sextant's graphics context. A program of libwings links
Sextant beside libwings and gives it a platform made of libwings' API:
the libwings guide, [chapter 13](../../libwings/en/13-engines.md).

The plan of the engine is in
[`docs/07-web-engine.md`](../../07-web-engine.md).

## 1 First steps

```c
#include <Sextant/Sextant.h>

const char *html = "<h1>Hello</h1><p>A <a href='next.html'>link</a>.</p>";
SXNode *document = SXParseHTML(html, strlen(html), 0);
SXCascadeOptions cascadeOptions = {
	.media = { .type = "screen", .width = 800, .height = 600, .color = 8 },
	.platform = platform,
};
SXLayoutOptions layoutOptions = { 800, 600, "file:///home/me/page.html", platform };
SXCascade *cascade = SXNewCascade(&cascadeOptions);
SXLayout *layout;

SXCascadeAddHTMLStyle(cascade, document);              /* the user agent's sheet for HTML */
SXCascadeAddDocumentStyle(cascade, document, layoutOptions.base);   /* <style>, <link rel=stylesheet> */
layout = SXLayoutDocument(cascade, document, &layoutOptions);

SXPaintLayout(layout, device, SXIdentityMatrix);       /* one CSS px a unit of the device's page */

SXFreeLayout(layout);
SXFreeCascade(cascade);
SXFreeNode(document);
```

`platform` is the program's `SXPlatform`; `device` is an `SXDevice`:
pixels (`SXNewRasterDevice`, [section 5](#5-the-graphics-context)), the page's
text or its links (`SXText.h`), a recording. Build with
`cc -std=c99 program.c $(pkg-config --cflags --libs libsextant)`.

The complete example is `libsextant/examples/wmbrowser/`
(`make examples`): a viewer of web pages on a widget of its own, with links,
fragments, back and forward, and a mode without a display
(`-snapshot`).

## 2 Concepts

**Opaque types.** `SXNode` (a node of a tree: a document, an element, a
text...), `SXCascade` (the style sheets and the medium), `SXStyle` (the
computed values of an element), `SXLayout` (the boxes laid out). The
program holds pointers and asks through functions.

**Lifetimes.** A layout refers to its cascade and its document: both
outlive it and neither changes while it lives. A cascade outlives the
styles computed from it. `SXFreeNode` of a document frees its whole
tree.

**Units.** The layout is in CSS pixels, y down, from the top left of the
initial containing block (the viewport the options give). Painting
takes a matrix, `cssToPage`, from CSS pixels to the device's page.

**Platform.** Each operation of an `SXPlatform` may be missing; what
needs it then does without: no font, no character is drawn and none
takes room; no `load`, no style sheet is fetched and no image shows;
no `systemColor`, system colors are not known; no `bidiClass`, every
character is neutral. `data` is given back to every operation.

**Memory.** Strings and arrays Sextant hands out as new are the C
library's: `free()`. The bytes a platform's `load` returns are
`malloc`'ed: Sextant frees them.

**Text.** UTF-8 everywhere. `SXUnicode.h` decodes and encodes it
(`SXUtf8Decode`, `SXUtf8Encode`, `SX_UTF8_MAX`,
`SX_REPLACEMENT_CHARACTER`).

## 3 Reference

### Documents: `SXDOM.h`

| Declaration | Does |
|---|---|
| `SXNode *SXParseHTML(const char *text, size_t length, int scripting)` | HTML (UTF-8) parsed as the HTML Standard says; `scripting` 0: `noscript` shows its content |
| `SXNode *SXParseHTMLBytes(bytes, size, transportLabel, scripting)` | the same from bytes, the encoding sniffed (BOM, the transport's label, `<meta charset>`) |
| `SXNode *SXParseXML(bytes, size, url, transportLabel, error)` | XML 1.0 with namespaces; NULL and the fatal error when not well formed |
| `void SXFreeNode(SXNode *)` | a node and all under it |
| `SXGetNodeType`, `SXNodeParent`, `SXNodeFirstChild`, `SXNodeLastChild`, `SXNodePreviousSibling`, `SXNodeNextSibling`, `SXNodeFollowing`, `SXNodeOwnerDocument` | walking the tree |
| `SXNodeName`, `SXNodeNamespace`, `SXNodeData`, `SXNodeTextContent` | what a node is and holds |
| `SXElementAttribute`, `SXElementAttributeCount`, `SXElementAttributeAt`, `SXElementIsHTML` | attributes |
| `SXDocumentElement`, `SXGetElementById`, `SXQuerySelector`, `SXQuerySelectorAll` | finding elements (Selectors 4) |
| `SXDocumentIsXML`, `SXDocumentIsQuirks`, `SXDocumentEncoding`, `SXDocumentBaseURL` | about the document |
| `SXNewDocument`, `SXNewElement`, `SXNewText`, `SXNewComment`, `SXCloneNode`, `SXInsertBefore`, `SXAppendChild`, `SXRemoveNode`, `SXSetAttribute`, `SXSetAttributeNS`, `SXAppendData` | building and changing a tree |
| `char *SXSerializeXML(const SXNode *, size_t *length)` | a tree written as XML (DOM Parsing and Serialization) |

### Style: `SXStyle.h`

| Declaration | Does |
|---|---|
| `SXCascade *SXNewCascade(const SXCascadeOptions *)` | a cascade for a medium (`SXMedia`: type, viewport, device, resolution, color bits, discrete features such as `prefers-color-scheme`), with `env()` values and the platform |
| `SXCascadeAddStyleSheet(cascade, origin, text, url)` | a sheet of an origin (user agent, user, author), its `@import`s fetched through the platform |
| `SXCascadeAddDocumentStyle(cascade, document, url)` | the document's own: `<style>`, `<link rel=stylesheet>`, `style` attributes |
| `SXCascadeAddHTMLStyle(cascade, document)` | the user agent's sheet for HTML |
| `SXStyle *SXComputeStyle(cascade, element, parent, pseudo)` | an element's computed values, or a pseudo-element's |
| `SXStyleCache *SXNewStyleCache()`, `SXFreeStyleCache(cache)` | what the cascades of one page share (`SXCascadeOptions.cache`): its sheets parsed once, not again for each cascade a new width makes |
| `char *SXStyleValueText(const SXStyle *, const char *property)` | a computed value as CSS text |

### Layout: `SXLayout.h`

| Declaration | Does |
|---|---|
| `SXLayout *SXLayoutDocument(cascade, document, const SXLayoutOptions *)` | the document laid out: viewport, base URL, platform |
| `void SXLayoutSize(layout, double *width, double *height)` | how far the content reaches |
| `void SXPaintLayout(layout, SXDevice *, SXMatrix cssToPage)` | painted through a device, in the order of CSS 2.1, appendix E; each `a` with an `href` given to the device as a link (`addLink`), its address resolved |
| `void SXPaintLayoutScrolled(layout, SXDevice *, SXMatrix cssToPage, double scrollX, double scrollY)` | the same, as the viewport shows it scrolled to `scrollX`, `scrollY` CSS px: each `position: fixed` box moved with the viewport, each `sticky` one stuck to the edges its insets give, inside its containing block (Positioned Layout 3); `SXPaintLayout` is this unscrolled |
| `SXLayoutBorderBox`, `SXLayoutLineCount`, `SXLayoutLine`, `SXLayoutLineText`, `SXLayoutMarker` | an element's box, its lines and their text, a list item's marker |
| `int SXLayoutColor(layout, element, property, double rgba[4])` | a used color |
| `int SXPaginate(layout, double height, SXPage **pages)` | the layout cut into pages (lay it out with the medium "print", the page area as the viewport) |
| `void SXPaintPage(layout, const SXPage *, SXDevice *, SXMatrix)` | one page painted |
| `void SXPageGeometry(cascade, root, name, pseudos, w, h, SXPageBox *)` | the page box `@page` gives |

### Text and links: `SXText.h`

Two devices of Sextant's own keep what is drawn through them as text
and as links. Any drawer gives them its glyphs and links: a laid out
page, a page of a document of Quill.

| Declaration | Does |
|---|---|
| `SXDevice *SXNewTextDevice(void)`, `SXText *SXFinishTextDevice(SXDevice *)` | the glyphs drawn made text in reading order, the device freed; NULL out of memory |
| `SXTextString`, `SXTextLength`, `SXTextCharBox`, `SXTextCharOffset`, `SXCopyText` | the text as UTF-8, its characters (code points), each one's `SXBox` on the page |
| `int SXFindText(text, needle, from, options, int *length)` | search (`SXFindIgnoreCase`, `SXFindBackwards`, `SXFindWholeWords`); white space matches line ends |
| `SXTextCharAt`, `SXTextSelect`, `SXTextRangeBoxes` | the character at a point, what a drag selects, one box a line to highlight |
| `SXDevice *SXNewLinkDevice(void)`, `SXLinks *SXFinishLinkDevice(SXDevice *)` | the links given to it, kept (their strings copied) |
| `SXLinkCount`, `SXLinkAt`, `SXLinkAtPoint` | the links; the one under a point is the last drawn there |

Glyphs on one baseline make a line, a space put where a gap is as wide
as one; lines close together make a block. Each line ends with `"\n"`,
each block but the last with one more. The distances are in ems of the
glyphs, so they hold at any size and for turned text.

### The platform: `SXPlatform.h`

| Operation | Gives |
|---|---|
| `findFont(data, family, style, &mono)` | an installed font of a family and style (`SXFontBold`, `SXFontItalic`) as an `SXFont` |
| `fallbackFont(data, codepoint, mono, &glyph)` | a font that has a character none of the chosen ones has |
| `genericFamily(data, mono)` | the family `monospace` or the interface's stands for |
| `load(data, url, &size)` | the bytes of an absolute URL (`data:` URLs never come here) |
| `releaseLoaded(data, bytes)` | the bytes `load` gave, which the engine is done with: a platform that keeps them lends them without a copy and is told here; NULL: the engine frees them |
| `loading(data, url)` | whether bytes `load` did not give are on their way: the engine waits for them |
| `systemColor(data, which, rgba)` | a system color (CSS Color 4, 6.2) |
| `imageSize(data, bytes, size, &w, &h, ...)` | an image's natural size |
| `bidiClass(data, codepoint)` | a character's bidi class (UAX #9) |
| `inflate`, `inflatePrefix`, `deflate`, `crc32` | compression (RFC 1951) and CRC-32, at an `SXCompressLevel` |
| `brotliDecode(data, bytes, size, maxOut, &outSize)` | a Brotli stream (RFC 7932) decoded: WOFF 2 fonts |
| `imageFormat(data, bytes, size)` | an image's format by its bytes: "PNG", "JPEG"... |
| `turnImage(data, bytes, size, quarterTurns, &outSize)` | an image turned clockwise and encoded again |
| `decodeImage(data, bytes, size, w, h, maxPixels, &outW, &outH, &scalable)` | an image's RGBA pixels (a scalable one drawn at w × h) |
| `releaseImage(data, rgba)` | the pixels `decodeImage` gave, no longer drawn from: a platform that keeps them (a cache) lends them without a copy and is told here when the engine is done; NULL: the engine frees them |
| `encodeImage(data, rgba, w, h, &outSize)` | RGBA pixels encoded as a picture |
| `decodesImageType(data, mimeType)` | whether `decodeImage` decodes a MIME type: a `<picture>`'s `<source>` of another is passed over |
| `openFont(data, bytes, size)`, `closeFont(data, font)` | a document's font (`@font-face`) from the bytes of a TrueType or OpenType file (WOFF and WOFF 2 unpacked by the engine) |

Sextant itself asks the first seven, `loading`, `decodeImage`, `releaseImage`, `decodesImageType`, `openFont`, `closeFont`, `inflate` (WOFF fonts) and `brotliDecode` (WOFF 2 fonts); Quill the others too.

## 4 The tree of the engine

```
include/Sextant/   the public headers (Sextant.h includes the others)
api/               the thin functions of the API over the core
base/              Sextant's own allocation, strings and tables (webbaseP.h)
core/              encodings, URLs, HTML, XML, the DOM, CSS (syntax, values,
                   selectors, cascade, counters), line breaking, layout, painting
graphics/          the graphics context's vocabulary; the text and link devices
tools/             the generators of the tables
tests/             the tests, their data (each suite with its license) and the test platform
```

## 5 The graphics context

A drawer does not know where it draws. It calls the operations of the
device, those of the PDF imaging model, through `SXFillPath`,
`SXStrokePath`, `SXDrawImage`, `SXPushClip`, `SXFillGlyph`, `SXAddLink`
and the others of `SXGraphics.h`, which skip what a device leaves NULL:
a device that keeps no links leaves `addLink` out. Coordinates are page
units, y down; each operation takes the matrix from its own space to the
page (`ctm`, an `SXMatrix`). The vocabulary is Sextant's own:
`SXMatrix`, `SXPath` (verbs and points as said, never flattened),
`SXFillRule`, `SXStrokeStyle`, `SXColor`, `SXGradient`, `SXImage`.

| Operation | Draws |
|---|---|
| `fillPath(device, path, ctm, rule, paint)` | an `SXPath` filled, nonzero or even-odd |
| `strokePath(device, path, ctm, style, paint)` | its stroke; the `SXStrokeStyle` lengths in user space, width 0 a hairline |
| `drawImage(device, image, placement, alpha, blend)` | an `SXImage` (the bytes of a picture, which the device decodes, or RGBA pixels) in the unit square `placement` maps onto the page, as PDF places images |
| `pushClip(device, path, ctm, rule)` / `popClip(device)` | what follows clipped to the path too, until the matching pop |
| `beginGroup(device, alpha, blend)` / `endGroup(device)` | what follows composited as one isolated group |
| `fillGlyph(device, font, glyph, glyphToPage, paint, text)` | a glyph of an `SXFont`; `text` is what it stands for, for the devices that keep text |
| `addLink(device, link)` | an `SXLink`: its box and a `uri`, or with `uri` NULL a `page` of the same document and its point |
| `filterGroup(device, steps, count, ctm)` | the innermost open group filtered before it goes onto the page, step by step: an `SXFilter` is a color matrix (r, g, b, a of sRGB, not premultiplied), a Gaussian blur, or a shadow of the group's shape under it, its lengths in the user space `ctm` maps (Filter Effects 1; CSS `filter`, `box-shadow`); a device without it composites the group unfiltered |

An `SXPaint` is a solid color, an `SXGradient` (linear or radial, pad,
reflect or repeat) or a pattern tile repeated over the plane, filling
the unit square of its space: an `SXImage`, or a gradient seen through
the tile (`gradientToTile`), which the device samples at each pixel, so
the engine never makes pixels of its own; placed by `paintToPage`, with
a constant `alpha` and an `SXBlendMode`: normal, the separable modes and
the non-separable ones. `SXSolidPaint(r, g, b)` makes the common case.

A font is asked only through `SXFont`: a glyph for a character, a
glyph's outline and advance in ems, and its `SXFontMetrics` (ascent,
descent, line gap, x and cap heights, underline, strikeout, sub- and
superscript, in ems). Whoever makes a font fills in its operations: the
installed fonts come from the platform, already as `SXFont`. Text drawn
stroked or as a clip goes through `strokePath` and `pushClip` with the
glyph's outline.

A device is a struct whose first field is an `SXDevice` (its `ops` and
its `pageToDevice`); the operations cast the pointer back:

```c
typedef struct {
	SXDevice device;	/* first */
	int fills;
} Counter;

static void countFill(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule, const SXPaint *paint)
{
	((Counter *)d)->fills++;
}

static const SXDeviceOps counterOps = { .fillPath = countFill };	/* the others skipped */
```

### Pixels: `SXRaster.h`

Sextant's raster device draws every operation into RGBA pixels, 8 bits a
channel, not premultiplied, the buffer painted white first:

```c
unsigned char *rgba = malloc((size_t)width * height * 4);
SXDevice *device = SXNewRasterDevice(rgba, width, height, pixelsPerPoint, platform);

SXPaintLayout(layout, device, SXIdentityMatrix);
if (!SXFinishRasterDevice(device))        /* frees the device */
	;                                  /* memory ran out: the pixels are not whole */
```

`SXRasterSize(width, height, pixelsPerPoint, &w, &h)` gives the pixels of
a page of that size in points, or 0 when it is too large. Pictures come
to pixels through the platform's `decodeImage`, decoded again at the size
drawn when they are scalable (SVG). Shapes are covered exactly
(nonzero and even-odd), strokes built in user space, clips are masks,
groups transparent layers, and the 16 blend modes of PDF composite them.

## 6 Conventions of the engine

- **The engine asks only its platform.** The cascade and the layout
  take an `SXPlatform` in their options and nothing loose.
- **The engine keeps its own base.** The core allocates with
  `SX_Alloc`, `SX_Realloc`, `SX_Free`, `SX_Strdup`, `SX_Strndup` and
  keys tables by strings with `SX_StringTable` (`base/webbaseP.h`).
- **On the C library alone.** `make check-layers` fails if a file
  includes a header of anything else, or does not compile with no
  include path but Sextant's own; a public header includes only other
  public ones and the C library.
- **Only the API exported.** The library is built with
  `-fvisibility=hidden` and the public headers export what they
  declare; `make check-exports` fails if `libsextant.so` exports a name
  that is not `SX`. `make check-version` checks that the version in
  `Sextant.h` is the Makefile's.
- **Tests on a platform of their own.** `tests/testplatform.h`: bidi
  classes of the scripts the tests write in, a synthetic font of fixed
  metrics for every family (a square half an em wide), the files of a
  folder as the resources of a site (`testFolderPlatform`: a URL under
  `http://t/` is a file of `tests/data/site/`), and a device that keeps
  what it is asked to draw as lines of text (`TestDrawList`), to compare
  with what a test expects without a pixel. `tests/test_api.c` uses the
  API alone; the suites of html5lib, the WPT, xmlconf and the CSS
  parsing tests run on the core. Pixels are tested in libwings, where
  the device that makes them is.
- **No magic numbers.** Values of a specification are named and cited.
