# 13. Programs with the engines

Waymaker has two engines of its own, each a library apart:

- **Sextant**, the web engine (`libsextant/`): HTML and XML, the DOM,
  CSS, layout, a graphics context to paint with and a raster device that
  makes pixels (`Sextant/SXRaster.h`). Its guide:
  [`docs/libsextant/en`](../../libsextant/en/01-sextant.md).
- **Quill**, the document engine (`libquill/`): documents and books,
  archives (ZIP, tar, 7z) and LZMA, on Sextant; pages drawn into pixels
  (`QLRenderDocumentPage`) and the thumbnails of files
  (`Quill/QLThumbnail.h`). Its guide:
  [`docs/libquill/en`](../../libquill/en/01-quill.md).

libwings is the toolkit alone: it does not link them, includes none of
their headers, and they include none of its. Each library has its own
API and one responsibility. A **program** that shows documents or web
pages links them beside libwings and composes the three:

```
program ──► libwings.so    (widgets, fonts, wraster, WCompress.h, WBidi.h...)
        ├─► libquill.so  ──► libsextant.so ──► libc
        └─► libsextant.so
```

```sh
cc -std=c99 program.c -lwings -lquill -lsextant
```

## 13.1 The platform

What the engines need of the system they ask of an `SXPlatform`, a table
of operations the program gives them (`Sextant/SXPlatform.h`): fonts,
files, system colors, bidi classes, compression, the formats, sizes and
pixels of pictures (`decodeImage`, `encodeImage`, `turnImage`). A program
of libwings fills it with libwings' public API:

| operation | libwings |
|---|---|
| fonts | `W_FindSystemFont`, `W_FallbackFont`, `W_SystemFamilyForGeneric` (`WINGs/WSystemFonts.h`), font files (`WINGs/WFontFile.h`) |
| system colors | `WMTextColor`, `WMBaseColor`, `WMSelectedColor`, `WMAccentColor`... of the screen |
| bidi classes | `WINGs/WBidi.h` |
| inflate, deflate, CRC-32, Brotli | `WINGs/WCompress.h` |
| pictures | wraster: `RGetImageDataFormat`, `RDecodeImageData`, `RRenderSVG`, `RSavePNGToMemory`, `RRotateImage` |

`libquill/examples/docview/platform.c` is a whole one;
`libsextant/examples/wmbrowser/platform.c` the part the web needs.

## 13.2 Pixels

Sextant's raster device draws into RGBA pixels (8 bits a channel, not
premultiplied, white paper first):

```c
unsigned char *rgba = malloc((size_t)width * height * 4);
SXDevice *device = SXNewRasterDevice(rgba, width, height, pixelsPerPoint, platform);

SXPaintLayout(layout, device, SXIdentityMatrix);   /* or QLDrawDocumentPage(doc, page, device) */
SXFinishRasterDevice(device);
```

A page of a document comes drawn whole with
`QLRenderDocumentPage(doc, page, pixelsPerPoint, &width, &height, &status)`
or `QLRenderDocumentPageToFit`. On the screen the pixels go through
`WMPaintDeviceARGB` in a paint procedure, or into an `RImage`.

## 13.3 Widgets of the program's own

A view of a document or of a web page is a widget of the program, made
with libwings' public API for custom widgets ([chapter 6](06-drawing.md)):
a structure that starts with `int widgetClass; WMView *view;`, a class
from `W_RegisterUserWidget()`, its view from `WMCreateView`, a paint
procedure (`WMSetViewPaintProc`), events (`WMCreateEventHandler`), the
size followed through `WMViewSizeDidChangeNotification`, the focus with
`WMSetViewAcceptsFocus` and `WMSetFocusToWidget`. A file watched for
changes uses `WMWatchFolder` (`WINGs/WDesktop.h`).

## 13.4 Thumbnails of documents

The file panel and wmfiles show thumbnails through readers a program
adds (`WMAddThumbnailReader`, `WINGs/WINGs.h`), then the installed
`.thumbnailer` files. Quill makes thumbnails of every format it reads
(`QLReadsDocumentFile`, `QLDocumentThumbnail` of `Quill/QLThumbnail.h`);
wmfiles joins the two (`apps/wmfiles/documents.c`):

```c
static Bool reads(const char *path, const char *type) { return QLReadsDocumentFile(path, type); }
static RImage *draw(const char *path, int pixels)
{
	int w, h;
	unsigned char *rgba = QLDocumentThumbnail(path, pixels, &platform, &w, &h);
	/* ... the pixels into an RImage of RRGBAFormat ... */
}
static const WMThumbnailReader documents = { reads, draw };

WMAddThumbnailReader(&documents);
```

## 13.5 The examples

- `libquill/examples/docview/`: a viewer and editor of every format
  Quill reads. `documentview.c` is its widget (pages scrolled as one,
  zoom, selection, search, links, the file opened again when it changes
  on disk), `platform.c` and `pictures.c` its platform and its pages as
  `RImage`s, `docfont.c` the fonts it gives the engines.
- `libsextant/examples/wmbrowser/`: a viewer of web pages on Sextant.
  `webview.c` is its widget (links, fragments, back and forward,
  reload kept where it was scrolled to, and zoom: the page laid out at
  the width the zoom leaves in CSS pixels and painted scaled, as a
  browser's zoom changes the viewport),
  `platform.c` its platform, `fetch.c` what it reads: files and HTTP/1.1
  (redirections, chunks, gzip, deflate and br) on the sockets of the C
  library, and HTTPS through OpenSSL (the certificates the system trusts;
  wmbrowser alone links it, `-lssl -lcrypto`). The network is never
  waited for on the window's thread: `loader.c` fetches on threads and
  hands what comes to the event loop (a pipe, `WMAddInputHandler`); the
  view's own copy of the platform answers the engine from what has come
  and lays the page out again as the rest comes. Pictures are decoded on
  those threads too (wraster's readers keep no state; `RErrorCode` is per
  thread), at most the processors but one at once, and kept with what was
  fetched: a new layout or a paint does not decode them again. The
  cascade is kept from layout to layout until the width or a style sheet
  changes, and the page is laid out again no more often than the last
  layout took. The platform says which picture types it decodes by
  wraster's `RSupportedDataFormats`, so a `<picture>` falls back to a
  `<source>` it can show. Connections are kept open between requests to
  the same server (HTTP/1.1 persistent connections, an idle one
  checked before it is used and replaced once if the server closed
  it), at most six fetches at once from a server; what could not be
  read is asked for again a little later, twice. The page's fonts
  (`@font-face`) are opened once and kept until the page goes; the
  platform tells the engine what is still coming (`loading`), so a
  font list waits for its file instead of fetching the next format.

Each lives in the tree of the engine it shows off (wmbrowser in
`libsextant/examples/`, docview in `libquill/examples/`) and has its
own `Makefile`, which declares the libraries it links (docview:
libwings, libquill, libsextant; wmbrowser: libwings, libsextant,
OpenSSL, threads) and builds its tests (`tests/`): `make` and `make
check` in its folder, or `make examples` and `make check-examples` in
the engine's tree. The tests run on the headless backend.

## 13.6 What keeps it so

- `make check-layers` (libwings) fails if a file of libwings, of its
  tests or of its examples of widgets includes an engine's header
  (`Sextant/`, `Quill/`); wmbrowser and docview, programs in the
  engines' trees, do. The engines' check-layers read no file of
  their `examples/`.
- `make check-exports` (libwings) fails if `libwings.so` exports a name
  its public headers do not declare, or hides one they do.
- The engines check their own layers in their trees: neither includes
  anything of libwings, and each exports only its prefix (`SX`, `QL`).
