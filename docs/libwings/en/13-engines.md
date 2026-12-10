# 13. The engines in libwings

Waymaker has two engines of its own, each a library of its own that
knows nothing of libwings:

- **Sextant**, the web engine (`libsextant/`): HTML and XML, the DOM,
  CSS, layout, and a graphics context to paint through. Its guide:
  [`docs/libsextant/en`](../../libsextant/en/01-sextant.md).
- **Quill**, the document engine (`libquill/`): documents and books
  (CBZ, CBT, CB7 today), archives (ZIP, tar, 7z) and LZMA, on Sextant.
  Its guide: [`docs/libquill/en`](../../libquill/en/01-quill.md).

libwings joins them to its own world in `libwings/src/engines/`, inside
`libwings.so`, and only by their public APIs: what the engines ask of
the system is answered with libwings' fonts, files, colors, compression
and images; their pages become pixels by libwings' rasterizer; and two
widgets show them. A program of libwings links `-lwings` alone:
`libwings.so` brings `libquill.so` and `libsextant.so` with it (they are
installed beside it, and `libwings.pc` names them in `Requires.private`).

```
program ── WEngines.h, WDocumentView.h, WWebView.h ──┐
                                                       ▼
                         libwings.so: src/engines/ ── Quill.h ──► libquill.so
                               │                   └─ Sextant/ ─► libsextant.so
                               ▼
                    the rest of libwings (fonts, wraster, WPath.h, WCompress.h...)
```

## 13.1 The platform: `WEngines.h`

```c
#include <WINGs/WEngines.h>

const SXPlatform *platform = WMSextantPlatform();     /* one for the life of the program */
QLDocument *doc = QLOpenDocument("book.cbz", platform, &status);
```

`WMSextantPlatform()` is the `SXPlatform` of libwings: the installed
fonts of its font database (`findFont`, `fallbackFont`,
`genericFamily`), `file:` URLs (`load`), the colors of its palette
(`systemColor`: those of the screen as they are, high contrast included,
or without a screen those the defaults give; read again at each
`WMPaletteDidChangeNotification`), images through wraster (`imageSize`,
`imageFormat`, `turnImage`: a JPEG turned stays JPEG at quality 90, any
other becomes PNG), the bidi classes of `WBidi.h`, the deflate and
CRC-32 of `WCompress.h`, and `drawPicture`: a picture drawn by the
raster device below and encoded as PNG.

| Declaration | Does |
|---|---|
| `const SXPlatform *WMSextantPlatform(void)` | the platform of libwings (never freed) |
| `RImage *WMRenderDocumentPage(QLDocument *, int page, double pixelsPerPoint, QLDocumentStatus *)` | a page drawn on white paper (`QLDrawDocumentPage` into the raster device); `RReleaseImage` |
| `RImage *WMRenderDocumentPageToFit(QLDocument *, int page, int maxW, int maxH, QLDocumentStatus *)` | the largest that fits in `maxW × maxH`, for thumbnails |
| `QLDocumentStatus WMInsertDocumentRImage(QLDocument *, int at, RImage *)` | a page made of an `RImage`, encoded as PNG and put in as any picture |
| `void WMReadDocumentThumbnails(void)` | the thumbnails of files (the file panel, wmfiles) drawn by Quill too: a document's first page, a book's cover, made in the background without a program run; call it once |

To show a page at 100% on a screen, draw it at `96.0 / 72.0` pixels a
point, times the zoom, times the screen's scale
(`WMPainterDeviceScale`).

## 13.2 Documents: `WDocumentView.h`

`WMDocumentView` shows a Quill document in a window: its pages one
under the other, scrolled as one, at a zoom or fitted to the width,
each drawn as it comes into sight and kept drawn for a while. Text is
selected by dragging (a word by a double click) and offered as the
primary selection; Ctrl+C copies it. A click on a link to a page of the
document goes there; one to an address calls the link action. A search
highlights the match and brings it into sight. The view owns the
document: when its file changes on disk (an event of the file's folder,
no polling) it opens it again in place, the page and zoom kept, unless
the document has changes of its own; then it tells the program
(`WMDocumentViewFileChanged`) and leaves it.

```c
WMDocumentView *view = WMCreateDocumentView(box);

WMSetDocumentViewAction(view, viewChanged, NULL);     /* page, zoom, selection, reloaded, file changed */
WMSetDocumentViewLinkAction(view, openLink, NULL);    /* WMOpenURI(scr, win, uri) opens it as the desktop does */
WMSetDocumentViewDocument(view, QLOpenDocument(path, WMSextantPlatform(), NULL));
WMFindInDocumentView(view, "chapter", SXFindIgnoreCase);
```

| Declaration | Does |
|---|---|
| `WMSetDocumentViewDocument` / `WMGetDocumentViewDocument` | the document shown, owned by the view |
| `WMDocumentViewDocumentChanged` | after the program edited or saved it: pages read again, the place kept |
| `WMGetDocumentViewPage`, `WMShowDocumentViewPage`, `WMShowDocumentViewPoint`, `WMScrollDocumentViewScreens` | where the view is |
| `WMSetDocumentViewZoom`, `WMSetDocumentViewFit` | the zoom (1: printed size at 96 pixels an inch), or one that fits the width (`WMDocumentViewFitWidth`) or a whole page (`WMDocumentViewFitPage`) as the view changes size |
| `WMFindInDocumentView`, `WMClearDocumentViewFind` | search across the pages, round to the first |
| `WMGetDocumentViewSelection`, `WMClearDocumentViewSelection` | the text selected |
| `WMDocumentViewPagePoint` | the page and point under a point of the view |

`examples/docview.c` is a whole viewer and editor built on it.

## 13.3 Web pages: `WWebView.h`

`WMWebView` shows a page laid out by Sextant: the page of a URL the
platform reads (`file:`), or HTML given as text, laid out at the view's
width, one CSS pixel a logical pixel, its medium a screen that wide. A
new width lays it out again; a new height only shows more of it. What
comes into sight is drawn by the raster device at the screen's
resolution. A click on a link tells the program; with no link action
set, the view follows it itself. A link to a fragment of the page shown
scrolls to the element it names.

```c
WMWebView *web = WMCreateWebView(box);

WMSetWebViewAction(web, loaded, NULL);         /* WMWebViewLoaded: a new URL and title */
WMSetWebViewLinkAction(web, followed, NULL);   /* NULL: the view follows links itself */
if (!WMLoadWebViewURL(web, "file:///home/me/index.html"))
	...                                       /* cannot be read: the page shown is kept */
WMSetWebViewHTML(web, "<p>Hello</p>", NULL);
```

| Declaration | Does |
|---|---|
| `Bool WMLoadWebViewURL(WMWebView *, const char *url)` | the page of a URL; False when it cannot be read; a fragment of the page shown only scrolls |
| `void WMSetWebViewHTML(WMWebView *, const char *html, const char *baseURL)` | a page from its text |
| `const char *WMGetWebViewURL(WMWebView *)` | the page's address |
| `char *WMGetWebViewTitle(WMWebView *)` | its `title`, white space collapsed (`wfree`); NULL none |
| `const char *WMGetWebViewLinkAt(WMWebView *, int x, int y)` | the link at a point of the content |
| `WMSetWebViewAction`, `WMSetWebViewLinkAction` | what the program is told |

Keys: Page Up, Page Down, Space, Up, Down, Home, End.
`examples/wmbrowser.c` is a viewer of pages built on it: an address
field (a URL or a file's path), back and forward (Alt+Left, Alt+Right),
and `-snapshot` without a display.

## 13.4 Inside `src/engines/`

| File | Holds |
|---|---|
| `webportwings.c` | the platform, `WMSextantPlatform()` |
| `docraster.c`, `rasterdeviceP.h` | the raster device: Sextant's graphics context drawn into an `RImage` |
| `docfont.c`, `docfontP.h` | a font file as an `SXFont` |
| `docpictures.c` | `WMRenderDocumentPage[ToFit]`, `WMInsertDocumentRImage`, the platform's `drawPicture` |
| `wdocumentview.c` | `WMDocumentView` |
| `wwebview.c` | `WMWebView` |
| `docthumbnails.c` | the thumbnails of documents |

The **raster device** (`W_RasterDevice`) takes the context's own
vocabulary (`SXGraphics.h`) and turns it into libwings' (`WPath.h`) as
it draws: the same path remade verb by verb, gradients and strokes
copied. It composites as ISO 32000-2, 11.3.6 says, in floats. Images
placed upright are scaled by area averaging; others are sampled
bilinearly; an image's decoding is kept in the `SXImage`, an SVG
rendered at the size it is drawn at. Clips are masks and groups layers
the target's size. `W_FinishRasterDevice` closes what the page left
open and reports whether memory ran out (`WMRenderDocumentPage` returns
`QLDocumentErrorNoMemory` then).

A **`W_DocFont`** (`docfontP.h`) is a font file as an `SXFont`
(`W_DocFontHandle`): an installed one, kept for the life of the program
as the font database keeps the files, or one from memory,
`W_DocOpenFont(data, size, faceIndex)`: TrueType, OpenType, bare CFF or
Type 1. `W_DocFontGlyph` gives a glyph's outline in ems, y up, and its
advance. Codes become glyphs through the font file (`WFontFile.h`).

The interfaces of libwings these files build on are public (chapter 8,
"Interfaces for the engines"): `WPath.h`, `WFontFile.h`,
`WSystemFonts.h`, `WBidi.h`, `WCompress.h`, `WXML.h`, `WCrypto.h`.

## 13.5 The layers, checked

- `make check-layers` (libwings) fails if a file outside `src/engines/`
  includes the engines' headers (`Sextant/`, `Quill/`, `WEngines.h`,
  `WDocumentView.h`, `WWebView.h`), if a file of `src/engines/` includes
  a private header of an engine, or if a test or an example does.
- `make check-exports` (libwings) fails if `libwings.so` exports a name
  its public headers do not declare, or hides one they do (a file that
  defines a public function without including its header). libwings is
  built with `-fvisibility=hidden`; the public headers export what they
  declare.
- The engines check their own layers in their trees: neither includes
  anything of libwings, and each exports only its prefix (`SX`, `QL`).
- The pixels and the widgets are tested here (`tests/test_device.c`,
  `test_docfont.c`, `test_doctext.c`, `test_csslayout.c`,
  `test_documentview.c`, `test_webview.c`), on the headless backend.
