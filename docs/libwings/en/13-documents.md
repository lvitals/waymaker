# 13. The document engine

libwings reads, edits and creates documents and books through one
interface, `<WINGs/WDocument.h>`. Under it are archives
(`<WINGs/WArchive.h>`), which can also be used on their own. It is all
the library's own code, in C99, with nothing linked and no external
programs. What depends on the system (deflate and CRC-32, for now) the
engine asks of a **platform**, Sextant's `SXPlatform`: libwings gives
its own, `WMSextantPlatform()` of `<WINGs/WEngines.h>`, on the deflate
of `<WINGs/WCompress.h>`.

The engine is a library of its own, **libwdoc**, on libwings: a program
that reads documents links `-lwdoc -lwings` (`pkg-config libwdoc`); the
others load only libwings. `WArchive.h` (with LZMA), `WDocument.h`,
`WDocumentView.h` and `WEngines.h` are libwdoc's; `WCompress.h` (deflate)
is libwings'.

The plan, with every format and the phase that brings it, is in
[`docs/06-documents.md`](../../06-documents.md).

| Format | Read | Edit | Create | Since |
|---|---|---|---|---|
| CBZ (comic book in ZIP) | ✓ | ✓ | ✓ | phase 1 |
| CBT (comic book in tar) | ✓ | ✓ | ✓ | phase 1 |
| CB7 (comic book in 7z) | ✓ | ✓ | ✓ | phase 1 |
| CBR, HTML5, EPUB, FB2, MOBI, Markdown, ODT, PDF, XPS, PS, DVI, DjVu, fax, CHM, Plucker | — | — | — | see the plan, section 3 |

A program written against `WDocument.h` reads each new format without a
change: `WMDocumentFormatCount` and `WMDocumentFormatAt` list what the
library can do at the moment.

## 13.1 First steps

```c
#include <WINGs/WDocument.h>
#include <WINGs/WEngines.h>

WMDocumentStatus status;
WMDocument *doc = WMOpenDocument("book.cbz", WMSextantPlatform(), &status);

if (doc == NULL) {
	fprintf(stderr, "%s\n", _(WMDocumentStatusString(status)));
	return 1;
}
printf("%s, %d pages\n", WMDocumentFormatName(WMGetDocumentFormat(doc)), WMDocumentPageCount(doc));

/* the first page at 2 pixels a point (144 dpi) */
RImage *page = WMRenderDocumentPage(doc, 0, 2.0, &status);
RSaveImage(page, "page1.png", "PNG");
RReleaseImage(page);

WMSetDocumentMetadata(doc, WMDocumentTitle, "A title");
WMSaveDocument(doc, "book.cbz", NULL);             /* in its own format */
WMCloseDocument(doc);
```

Build with `cc -std=c99 program.c -Ilibwings/include libwings/libwings.a -lm`.

The complete example is `libwings/examples/docview.c` (`make examples`): a
viewer and editor of every registered format, with continuous scrolling,
zoom, properties, pages inserted, removed and reordered, Save As in any
writable format, and modes without a display (`-info`, `-convert`,
`-snapshot`).

## 13.2 Concepts

**Document.** A `WMDocument` is an opened file (`WMOpenDocument`) or a new
document (`WMCreateDocument`). It knows its format, its path
(`WMGetDocumentPath`, NULL if it was never saved) and whether it changed
(`WMIsDocumentModified`).

**Platform.** A document and an archive get, when opened or created, the
`SXPlatform` they will ask for what depends on the system: CRC-32,
inflate and deflate. A program of libwings passes
`WMSextantPlatform()`; a test may pass its own. NULL (or a platform
without an operation) gives what needs none: tar opens and is written;
ZIP and 7z give `WMArchiveErrorUnsupported`, as does a deflated entry
without inflate; a ZIP written without deflate keeps its entries
stored. The levels of compression are the platform's `SXCompressLevel`
(`SXCompressFastest`, `SXCompressDefault`, `SXCompressSmallest`), in
`WMDocumentSaveOptions` and `WMSetArchiveWriterLevel`.

**Format.** A `WMDocumentFormat` describes a format: name (`"CBZ"`), a
description (in English), MIME type, extensions and **capabilities**. It
belongs to the library and is never freed.

| Capability | Means |
|---|---|
| `WMDocumentCanRead` | opens files of the format |
| `WMDocumentCanWrite` | writes: new documents and conversions |
| `WMDocumentCanEditPages` | inserts, removes and moves pages |
| `WMDocumentCanEditMetadata` | changes the metadata |
| `WMDocumentReflowable` | the text follows the width it is given (books, web pages) |

An operation the format lacks returns `WMDocumentErrorNotAllowed`. Check
the capabilities to enable the interface, as docview does.

**Content-based detection.** `WMOpenDocument` tells the format by the
bytes, not the name. A `.cbz` that is really a tar opens as CBT. The
extension only breaks ties between formats that are equally likely.

**Geometry.** Pages are measured in **points** (1/72 inch), from the top
left corner, y going down. A page that is a picture without a resolution
of its own takes one CSS pixel (1/96 inch) per pixel. The constants are
`WMDocumentPointsPerInch` and `WMDocumentCSSPixelsPerInch`. To show a page
at 100% on a screen, use `pixelsPerPoint = 96.0 / 72.0` times the zoom
times the screen's scale (`WMPainterDeviceScale`).

**Pages** are numbered from 0. A number out of range returns
`WMDocumentErrorInvalid`.

**Status.** Every operation that can fail returns a `WMDocumentStatus`, or
puts one in `*status`. The `status` pointer may be NULL.
`WMDocumentStatusString` gives the message in English; show `_()` of it, as for every text of the engine (its translations are in libwings' catalog).

| Status | When |
|---|---|
| `WMDocumentOK` | it worked |
| `WMDocumentErrorOpen` | the file cannot be opened or read |
| `WMDocumentErrorFormat` | no format of the library recognizes it |
| `WMDocumentErrorCorrupt` | a file of the format, damaged |
| `WMDocumentErrorUnsupported` | it uses something the library does not read yet (a WebP page, say) |
| `WMDocumentErrorNotAllowed` | the format cannot do that |
| `WMDocumentErrorInvalid` | an argument out of range |
| `WMDocumentErrorNoMemory` | out of memory |
| `WMDocumentErrorWrite` | the file cannot be written |

**Memory ownership.** Returned `RImage`s are new (`RReleaseImage`).
Metadata strings and descriptions belong to the document or the library
and stay valid until the next change. Buffers from `WArchive.h` and
`WCompress.h` belong to the caller (`free`).

## 13.3 Reference: `WDocument.h`

### Formats

| Declaration | Does |
|---|---|
| `int WMDocumentFormatCount(void)` | how many formats the library knows |
| `const WMDocumentFormat *WMDocumentFormatAt(int index)` | the format at `index`, NULL out of range |
| `const WMDocumentFormat *WMFindDocumentFormat(const char *name)` | by name, case ignored |
| `const WMDocumentFormat *WMDocumentFormatForFileName(const char *fileName)` | by the name's extension |
| `const WMDocumentFormat *WMDocumentFormatForMimeType(const char *mimeType)` | by MIME type |
| `const char *WMDocumentFormatName(const WMDocumentFormat *)` | `"CBZ"` |
| `const char *WMDocumentFormatDescription(const WMDocumentFormat *)` | `"Comic book (ZIP)"`, in English (show `_()` of it) |
| `const char *WMDocumentFormatMimeType(const WMDocumentFormat *)` | `"application/vnd.comicbook+zip"` |
| `const char *const *WMDocumentFormatExtensions(const WMDocumentFormat *)` | without the dot, NULL ended; the first is for new files |
| `unsigned WMDocumentFormatCapabilities(const WMDocumentFormat *)` | `WMDocumentCan…` ored together |
| `int WMDocumentFormatHasField(const WMDocumentFormat *, WMDocumentField)` | the format keeps that metadata |

### Documents

| Declaration | Does |
|---|---|
| `WMDocument *WMOpenDocument(const char *path, const SXPlatform *, WMDocumentStatus *status)` | opens it, the format told by the content |
| `WMDocument *WMCreateDocument(const WMDocumentFormat *, const SXPlatform *, WMDocumentStatus *)` | a new, empty document of a writable format |
| `void WMCloseDocument(WMDocument *)` | closes and frees it, saved or not |
| `const WMDocumentFormat *WMGetDocumentFormat(WMDocument *)` | its format |
| `const char *WMGetDocumentPath(WMDocument *)` | its file; NULL if never saved |
| `int WMIsDocumentModified(WMDocument *)` | changed since it was opened or saved |

### Pages

| Declaration | Does |
|---|---|
| `int WMDocumentPageCount(WMDocument *)` | the number of pages |
| `WMDocumentStatus WMGetDocumentPageSize(WMDocument *, int page, WMDocumentSize *)` | the size in points |
| `RImage *WMRenderDocumentPage(WMDocument *, int page, double pixelsPerPoint, WMDocumentStatus *)` | the page drawn on white paper |
| `RImage *WMRenderDocumentPageToFit(WMDocument *, int page, int maxW, int maxH, WMDocumentStatus *)` | the largest that fits in `maxW × maxH`, for thumbnails |

The thumbnails of files (`thumbnails.c` in libwings, the Thumbnail
Managing Standard of freedesktop.org, used by the file panel and
wmfiles) draw a document the engine reads with it, in a program that
calls `WMReadDocumentThumbnails()` once: its first page, a book's cover,
made in the background without a program run. In the others, and for
what the engine does not read yet, the installed `.thumbnailer`
programs make them.

### Text and links

A page's text comes in reading order, with the box of each character
(a `WMDocumentRect`, points, y down), for search, selection and copy.
Characters are counted in code points. Glyphs on one baseline make a
line, a space put where a gap is as wide as one; lines close together
make a block. Each line ends with `"\n"`, each block but the last with
one more. The distances are in ems of the glyphs, so they hold at any
size and for turned text. A page of pictures has no text.

| Declaration | Does |
|---|---|
| `WMDocumentText *WMGetDocumentPageText(WMDocument *, int page, WMDocumentStatus *)` | the page's text; `WMFreeDocumentText` |
| `const char *WMDocumentTextString(WMDocumentText *)` | as UTF-8 |
| `int WMDocumentTextLength(WMDocumentText *)` | its characters |
| `WMDocumentRect WMDocumentTextCharBox(WMDocumentText *, int index)` | a character's box (a space put in covers its gap) |
| `size_t WMDocumentTextCharOffset(WMDocumentText *, int index)` | where it begins in the string, in bytes |
| `int WMFindDocumentText(WMDocumentText *, const char *needle, int from, unsigned options, int *length)` | the next match (`WMDocumentFindIgnoreCase`, `…Backwards`, `…WholeWords`); white space matches line ends |
| `int WMDocumentTextCharAt(WMDocumentText *, double x, double y)` | the character at a point, or the nearest |
| `void WMDocumentTextSelect(WMDocumentText *, x0, y0, x1, y1, int *first, int *count)` | what a drag selects |
| `int WMDocumentTextRangeBoxes(WMDocumentText *, int first, int count, WMDocumentRect *boxes, int max)` | one rectangle a line, to highlight |
| `char *WMCopyDocumentText(WMDocumentText *, int first, int count)` | the characters as a new string |
| `WMDocumentLinks *WMGetDocumentPageLinks(WMDocument *, int page, WMDocumentStatus *)` | the page's links; `WMFreeDocumentLinks` |
| `const WMDocumentLink *WMDocumentLinkAtPoint(WMDocumentLinks *, double x, double y)` | the link under a point: its `area`, and a `uri` or a `page` and point |

```c
WMDocumentText *text = WMGetDocumentPageText(doc, 0, NULL);
int length, at = WMFindDocumentText(text, "chapter", 0, WMDocumentFindIgnoreCase, &length);

if (at >= 0) {
	WMDocumentRect boxes[8];
	int n = WMDocumentTextRangeBoxes(text, at, length, boxes, 8);
	/* draw the n boxes over the page */
}
WMFreeDocumentText(text);
```

### Outline

The document's table of contents, when its format keeps one (in a comic
book, the pages ComicInfo gives a `Bookmark`):

```c
WMDocumentOutlineItem item;

for (int i = 0; WMGetDocumentOutlineItem(doc, i, &item); i++)
	printf("%*s%s: page %d\n", 2 * item.level, "", item.title, item.page + 1);
```

`WMDocumentOutlineCount` gives how many entries there are; an entry's
`x` and `y` are the point of its page in points, negative for the top.

### The widget: `WDocumentView.h`

`WMDocumentView` shows a document in a window: its pages one under the
other, scrolled as one, at a zoom or fitted to the width, each drawn as
it comes into sight and kept drawn for a while. Text is selected by
dragging (a word by a double click) and offered as the primary
selection; Ctrl+C copies it. A click on a link to a page of the document
goes there; one to an address calls the link action. A search
highlights the match and brings it into sight. The view owns the
document: when its file changes on disk (an event of the file's folder,
no polling) it opens it again in place, the page and zoom kept, unless
the document has changes of its own; then it tells the program
(`WMDocumentViewFileChanged`) and leaves it.

```c
WMDocumentView *view = WMCreateDocumentView(box);

WMSetDocumentViewAction(view, viewChanged, NULL);     /* page, zoom, selection, reloaded, file changed */
WMSetDocumentViewLinkAction(view, openLink, NULL);    /* WMOpenURI(scr, win, uri) opens it as the desktop does */
WMSetDocumentViewDocument(view, WMOpenDocument(path, WMSextantPlatform(), NULL));
WMFindInDocumentView(view, "chapter", WMDocumentFindIgnoreCase);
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

### Editing

| Declaration | Does |
|---|---|
| `WMDocumentStatus WMInsertDocumentImage(WMDocument *, int at, const void *data, size_t size)` | a page made of an image's bytes, kept as they are |
| `WMDocumentStatus WMInsertDocumentImageFile(WMDocument *, int at, const char *path)` | the same, from a file |
| `WMDocumentStatus WMInsertDocumentRImage(WMDocument *, int at, RImage *)` | from an `RImage`, stored as PNG |
| `WMDocumentStatus WMRemoveDocumentPage(WMDocument *, int page)` | removes it |
| `WMDocumentStatus WMMoveDocumentPage(WMDocument *, int from, int to)` | page `from` becomes page `to` |
| `WMDocumentStatus WMRotateDocument(WMDocument *, int quarterTurns)` | every page turned clockwise (negative: anticlockwise), one edit: the pages keep reading one after the other |
| `WMDocumentStatus WMRotateDocumentPage(WMDocument *, int page, int quarterTurns)` | one page turned |
| `WMUndoDocument`, `WMRedoDocument`, `WMCanUndoDocument`, `WMCanRedoDocument` | each edit taken back and made again, the last first |
| `const char *WMDocumentUndoName(WMDocument *)`, `WMDocumentRedoName` | what they would do, in English ("Remove Page"; show `_()` of it), for a menu |
| `const char *WMGetDocumentMetadata(WMDocument *, WMDocumentField)` | the value, or NULL |
| `WMDocumentStatus WMSetDocumentMetadata(WMDocument *, WMDocumentField, const char *value)` | sets it; NULL or `""` removes it |

`at` goes from 0 to `WMDocumentPageCount`: the latter inserts at the end.

Every edit (pages inserted, removed, moved, turned; metadata) is kept,
up to the last 100: a page removed is kept whole, its metadata too, to
come back as it was. An edit made after an undo drops what could be
redone. `WMIsDocumentModified` tells whether the document differs from
what was last saved or opened, so undoing back to that point leaves it
unmodified. A turned page is saved turned: a JPEG encoded again as a
JPEG, any other picture as a PNG.

The metadata fields (`WMDocumentField`) are `WMDocumentTitle`,
`WMDocumentAuthor`, `WMDocumentSubject`, `WMDocumentKeywords` (separated by
commas), `WMDocumentPublisher`, `WMDocumentLanguage` (BCP 47: `"pt-BR"`),
`WMDocumentDate` (ISO 8601: `"2026"`, `"2026-12"`, `"2026-12-07"`) and
`WMDocumentCreator`. `WMDocumentFieldLabel` gives the label in English (show `_()` of it) for
forms.

### Saving and converting

| Declaration | Does |
|---|---|
| `void WMDefaultDocumentSaveOptions(WMDocumentSaveOptions *)` | default compression, 300 dpi for pages turned into pictures |
| `WMDocumentStatus WMSaveDocument(WMDocument *, const char *path, const WMDocumentFormat *)` | writes `path` in the format given (NULL: its own) |
| `WMDocumentStatus WMSaveDocumentWithOptions(…, const WMDocumentSaveOptions *)` | the same, with options |

Any readable format can be saved in any writable one. What the destination
cannot hold is converted (for comic books, pages become pictures at
`rasterPixelsPerInch`) or left out. Saving is atomic: the old file is
replaced only once the new one is complete, so saving over the open file
is safe.

Saved in its own format, the document then belongs to `path` and is no
longer modified. Saved in another format, it stays as it was, its changes
still pending: it is an "Export". docview reopens the new file when the
format changes.

```c
/* CBZ to CBT */
WMDocument *doc = WMOpenDocument("book.cbz", WMSextantPlatform(), NULL);
WMSaveDocument(doc, "book.cbt", WMDocumentFormatForFileName("book.cbt"));
WMCloseDocument(doc);
```

### A new book

```c
WMDocument *doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), WMSextantPlatform(), NULL);

WMInsertDocumentImageFile(doc, 0, "cover.jpg");    /* the JPEG goes in without recompression */
WMInsertDocumentImageFile(doc, 1, "page1.png");
WMSetDocumentMetadata(doc, WMDocumentTitle, "My Comic");
WMSetDocumentMetadata(doc, WMDocumentDate, "2026-12-07");
WMSaveDocument(doc, "comic.cbz", NULL);
WMCloseDocument(doc);
```

## 13.4 Comic books: CBZ, CBT and CB7

- **Pages** are the entries that are pictures, recognized by content and
  not by name, in the **natural order** of their names (`p2` before
  `p10`), as comic readers sort them. Folders inside the archive count.
- **`ComicInfo.xml`** (the ComicInfo 2.0 schema) holds the metadata:
  Title, Writer, Summary, Tags, Publisher, LanguageISO and Year/Month/Day.
  New elements go where the schema's sequence puts them. Elements the
  engine does not know are left untouched.
- **`<Pages>`** describes pages by position (`Image="3"`). When pages are
  moved or removed, each `<Page>` follows its page and is renumbered.
  `PageCount` is updated.
- **Names when saving**: if the old names, in natural order, still give
  the page order, they stay. Otherwise the pages are renamed `01.jpg`,
  `02.png`… with as many digits as the page count needs.
- **Other entries** (a `readme.txt`) are kept.
- Pictures that are compressed already (JPEG, PNG, JPEG XL, WebP…) are
  **stored**, with no time spent recompressing them. The others are
  deflated.
- Pictures read from memory today: PNG, JPEG and SVG. A page in another
  format opens, but drawing it gives `WMDocumentErrorUnsupported`
  (phase 1 of the plan).

## 13.5 Archives: `WArchive.h`

**ZIP** read and written (stored and deflate, ZIP64, UTF-8 and CP437
names, extended timestamps, archives with data before them) and **tar**
(ustar, pax, GNU long names, base-256 sizes) and **7z** (below). RAR
comes next (phase 1 of the plan).

```c
WMArchiveStatus status;
WMArchive *a = WMOpenArchive("package.zip", WMSextantPlatform(), &status);   /* mapped with mmap */

for (int i = 0; a && i < WMArchiveEntryCount(a); i++) {
	const WMArchiveEntry *e = WMGetArchiveEntry(a, i);
	size_t size;
	unsigned char *bytes;

	if (e->kind != WMArchiveEntryFile)
		continue;
	bytes = WMReadArchiveEntry(a, i, &size, &status);   /* checked against its CRC-32 */
	...
	free(bytes);
}
WMCloseArchive(a);
```

| Declaration | Does |
|---|---|
| `WMArchive *WMOpenArchive(const char *path, const SXPlatform *, WMArchiveStatus *)` | opens and lists it |
| `WMArchive *WMOpenArchiveData(const void *data, size_t size, const SXPlatform *, WMArchiveStatus *)` | the same, from memory (the data stays the caller's) |
| `int WMDetectArchiveData(const void *, size_t, WMArchiveFormat *)` | whether it is an archive, and of which format |
| `int WMArchiveEntryCount(WMArchive *)`, `const WMArchiveEntry *WMGetArchiveEntry(WMArchive *, int)` | the entries: name, kind, sizes, date, permissions, whether encrypted |
| `int WMFindArchiveEntry(WMArchive *, const char *name)` | the index of an exact name, or -1 |
| `unsigned char *WMReadArchiveEntry(WMArchive *, int, size_t *, WMArchiveStatus *)` | the bytes, uncompressed and checked |
| `unsigned char *WMReadArchiveEntryPrefix(WMArchive *, int, size_t count, …)` | only the first `count` bytes, to tell the type |
| `WMArchiveWriter *WMCreateArchiveWriter(const char *path, WMArchiveFormat, const SXPlatform *, WMArchiveStatus *)` | a new archive, written beside the destination |
| `WMArchiveStatus WMAddArchiveFile(w, name, data, size, method, modified)` | an entry; `WMArchiveStore` or `WMArchiveCompress` |
| `WMArchiveStatus WMAddArchiveDirectory(w, name, modified)` | a folder |
| `void WMSetArchiveWriterLevel(w, SXCompressLevel)` | how hard to compress |
| `WMArchiveStatus WMFinishArchiveWriter(w)` | completes it and puts it in place of the destination |
| `void WMCancelArchiveWriter(w)` | gives up: the destination is untouched |

**7z.** Read: the copy, LZMA, LZMA2 and deflate coders, the delta and
x86 BCJ filters in any chain of them, solid folders (many files packed as
one stream), packed headers, empty files and folders, UTF-16 names,
times and POSIX modes. The last folder decoded is kept, so reading every
file of a solid folder decodes it once. Entries of an encrypted folder
(AES) are listed with `encrypted` set. BCJ2 and PPMd give
`WMArchiveErrorUnsupported` for the entries that use them; the other
entries of the archive still read. Written: one folder per file, LZMA
when it makes the file smaller (`WMArchiveCompress`), copy otherwise,
each checked by its CRC; 7-Zip, `bsdtar` and every reader of the format
open the result.

**Safety.** Names come from the file and may hold `..` or start with `/`:
whoever extracts to the disk checks them. Each entry's declared size
bounds its decompression: an entry cannot yield more than it declares, so
a compression bomb fails instead of filling the memory.

`WMArchiveCompress` deflates only when that makes the entry smaller. EPUB
and ODT require the `mimetype` entry uncompressed: use `WMArchiveStore`.

## 13.6 Compression: `WCompress.h` and LZMA

| Declaration | Does |
|---|---|
| `uint32_t WMCrc32(uint32_t crc, const void *, size_t)` | CRC-32 (ZIP, PNG, gzip); start from `WMCrc32Initial` |
| `uint32_t WMAdler32(uint32_t adler, const void *, size_t)` | Adler-32 (zlib); start from `WMAdler32Initial` |
| `unsigned char *WMDeflate(data, size, WMCompressLevel, size_t *outSize)` | raw deflate (RFC 1951) |
| `unsigned char *WMInflate(data, size, maxOut, size_t *outSize, size_t *consumed)` | raw inflate, with an output bound |
| `unsigned char *WMInflatePrefix(data, size, count, size_t *outSize)` | only the first `count` bytes |
| `unsigned char *WMZlibCompress(…)`, `WMZlibDecompress(…)` | zlib streams (RFC 1950), the Adler-32 checked |
| `unsigned char *WMLzmaDecode(properties, data, size, outSize)` | an LZMA stream decoded to exactly `outSize` bytes (7z keeps the size beside it) |
| `unsigned char *WMLzma2Decode(dictionaryProperty, data, size, outSize)` | an LZMA2 stream (LZMA and stored chunks) |
| `unsigned char *WMLzmaEncode(data, size, SXCompressLevel, properties, size_t *outSize)` | LZMA without an end marker; `properties` gets the `WMLzmaPropertiesSize` bytes the decoder needs |

The levels are `WMCompressFastest`, `WMCompressDefault` (the size and
speed of zlib's level 6) and `WMCompressSmallest`. Each block is written
in the cheapest of the three kinds (stored, fixed or dynamic codes).
Incompressible data grows by 5 bytes per 64 KiB at most. wraster's PNG
writer uses this deflate and picks each row's filter.

The LZMA functions are libwdoc's, declared in `WArchive.h`. The LZMA decoders check every distance against the bytes already written and never write past `outSize`: a damaged or hostile stream gives NULL.

## 13.7 Inside: the architecture

```
WDocument.h (public)           document.c: checks arguments and capabilities, tells the format
        │                                   │
        ▼                                   ▼
struct WMDocumentFormat  ←── one handler per format (doccomic.c: CBZ, CBT, CB7; others by the plan)
        │ draws through                     │ reads and writes through
        ▼                                    ▼
SXDevice (docraster.c: pixels)      WArchive.h (archive.c, archivezip.c, archivetar.c, archive7z.c)
                                             │
                                             ▼
                                       SXPlatform (deflate, CRC-32: the WCompress.h of libwings) · lzma.c
```

`document.c` checks everything before it calls a handler: the document,
the page number, the field and the format's capability. A handler only
gets valid requests and does not repeat those checks.

### The handler (`src/documentP.h`)

A format is a `struct WMDocumentFormat`: the public description plus the
table of operations.

| Field | Contract |
|---|---|
| `name`, `description`, `mimeType`, `extensions` | the description; `description` marked `N_()` |
| `capabilities`, `fields` | what it does; `W_DOC_FIELD_BIT(field)` of each metadata it keeps |
| `probe(W_DocProbe *)` | how sure it is the file is its own: `W_DocNoMatch`, `W_DocMatchName`, `W_DocMatchContainer`, `W_DocMatchSignature` |
| `open(W_DocProbe *, void **state)` | the document's state made from the file |
| `create(void **state)` | a new document (when `WMDocumentCanWrite`) |
| `close(void *state)` | frees everything |
| `pageCount`, `pageSize`, `renderPage` | the pages; `renderPage` draws through the `SXDevice` it gets |
| `pageImage` | optional: the bytes of the picture a page is, for writers that do not re-encode |
| `insertImage`, `removePage`, `movePage` | editing (when `WMDocumentCanEditPages`) |
| `metadata`, `setMetadata` | metadata; `value` NULL removes it |
| `write(WMDocument *source, path, options)` | writes any document in this format, reading the source through the public API |

The `W_DocProbe` carries the path, the first `W_DOC_PROBE_HEAD` bytes and
the file opened as an archive (`W_DocProbeArchive`, opened once for all
probes). An `open` that keeps the archive takes it with
`W_DocProbeTakeArchive`.

### The device (`SXDevice`, `libsextant/include/Sextant/SXGraphics.h`)

A handler does not know where it draws. It calls the operations of the
device, those of the PDF imaging model, through `SXFillPath`,
`SXDrawImage`, `SXFillGlyph`, `SXAddLink` and the others, which
skip what a device leaves NULL: the raster device keeps no links, the
text device (`doctext.c`) only glyphs, the box device (`doclinks.c`)
only links. Coordinates are page points, y down; each operation takes
the matrix from its own space to the page (`ctm`, an `SXMatrix`). The
device lives in `libsextant/include/Sextant/SXGraphics.h`, which knows nothing of documents (the
CSS layout paints through it too) and speaks its own vocabulary, made
in `libsextant/graphics/graphics.c`: `SXMatrix`, `SXPath` (verbs and points as said,
never flattened there), `SXFillRule`, `SXStrokeStyle`, `SXColor`,
`SXGradient`, `SXImage`. The raster device
(`src/rasterdeviceP.h`, `docraster.c`) turns them into libwings'
(`WPath.h`) as it draws; the web engine's core never sees `WPath.h`
(`make check-layers`).

| Operation | Draws |
|---|---|
| `fillPath(device, path, ctm, rule, paint)` | an `SXPath` filled, nonzero or even-odd |
| `strokePath(device, path, ctm, style, paint)` | its stroke; the `SXStrokeStyle` lengths in user space, width 0 a one pixel hairline |
| `drawImage(device, image, placement, alpha, blend)` | a `SXImage` (the bytes of a picture, which the device decodes, or RGBA pixels) in the unit square `placement` maps onto the page, as PDF places images; the raster device keeps what it decoded in the image and renders an SVG at the size it is drawn at |
| `pushClip(device, path, ctm, rule)` / `popClip(device)` | what follows clipped to the path too, until the matching pop |
| `beginGroup(device, alpha, blend)` / `endGroup(device)` | what follows composited as one isolated group |
| `fillGlyph(device, font, glyph, glyphToPage, paint, text)` | a glyph of an `SXFont`; `text` is what it stands for, for the devices that keep text |
| `addLink(device, link)` | a `SXLink`: its area and a `uri`, or with `uri` NULL a `page` of the same document and its point |

A `SXPaint` is a solid colour, an `SXGradient` (linear or radial, pad,
reflect or repeat) or a pattern tile repeated over the plane, filling
the unit square of its space: a `SXImage`, or a gradient seen
through the tile (`gradientToTile`), which the device samples at each
pixel, so the engine never makes pixels of its own, placed by `paintToPage`, with a constant `alpha` and a
`SXBlendMode`: normal, the separable modes (multiply, screen, overlay,
darken, lighten, colour dodge and burn, hard and soft light, difference,
exclusion) and the non-separable ones (hue, saturation, color,
luminosity). `SXSolidPaint(r, g, b)` makes the common case.

The context asks a font only through `SXFont` (`SXGraphics.h`): a
glyph for a character, a glyph's outline and advance in ems, and its
`SXFontMetrics` (ascent, descent, line gap, x and cap heights,
underline, strikeout, sub- and superscript, in ems). Whoever makes a
font fills in its operations: the installed fonts come from the web
engine's platform, already as `SXFont`.

A `W_DocFont` (`docfont.c`, `src/docfontP.h`) is a font file as such a
font (`W_DocFontHandle`): one the document embeds,
`W_DocOpenFont(data, size, faceIndex)`: TrueType, OpenType, bare CFF or
Type 1 (PFA or PFB, `type1.c`), or an installed one standing in,
`W_DocOpenFontFile`. `W_DocFontGlyph`
gives a glyph's outline in ems, y up, the pen at the origin, and its
advance; `glyphToPage` puts the size and the flip to y down back.
Codes become glyphs through the font file (`W_DocFontFile`, `WFontFile.h`):
`W_FontFileCmapGlyph` for any (platform, encoding) subtable,
`W_FontFileGlyphByName`, `W_FontFileBuiltinEncoding` and
`W_FontFileGlyphForCID`. Text drawn stroked or as a clip goes through
`strokePath` and `pushClip` with the glyph's outline.

The raster device (`docraster.c`) composites as ISO 32000-2, 11.3.6
says, in floats. Images placed upright are scaled by area averaging;
others are sampled bilinearly. Clips are masks and groups layers the
target's size. `W_FinishRasterDevice` closes what the page left open
and reports whether memory ran out (`WMRenderDocumentPage` returns
`WMDocumentErrorNoMemory` then). The text, box, PDF and PostScript
devices implement the same table.

### A new format, step by step

1. Create `src/doc<format>.c`. Write the state (`typedef struct { … }
   MyDoc;`) and the handler's functions. Use `doccomic.c` as a model.
2. Constants of the specification get a name and a citation:
   `#define PDF_HEADER "%PDF-" /* ISO 32000-2, 7.5.2 */`. No bare numbers.
3. Define the handler:

   ```c
   static const char *const extensions[] = { "pdf", NULL };

   const WMDocumentFormat W_PDFFormat = {
   	"PDF", N_("PDF document"), "application/pdf", extensions,
   	WMDocumentCanRead | WMDocumentCanWrite | …, fields,
   	pdfProbe, pdfOpen, pdfCreate, pdfClose,
   	pdfPageCount, pdfPageSize, pdfRenderPage, NULL,
   	…, pdfWrite
   };
   ```

4. Declare it in `src/documentP.h` (`extern const WMDocumentFormat W_PDFFormat;`)
   and add it to the `formats[]` table of `src/document.c`.
5. Add the `.o` to `DOCUMENT_OBJS` in the `Makefile`.
6. Write the tests in `tests/test_document.c` (or a `tests/test_<format>.c`):
   open files made by other programs, edit, save, reopen, and convert to
   and from another format.
7. Run `make check` and the sanitizer build. Update the table of section
   13.1.

### A new archive format (RAR)

Create `src/archive<format>.c` with a `W_ArchiveBackend` (`detect`,
`list`, `read`, `add`, `finish`, `freeState`, and `closeArchive` when
it keeps state per open archive, as 7z keeps its folders). Add its value to
`WMArchiveFormat`, the backend to the `backends[]` table of
`src/archive.c` and the `.o` to `RASTER_OBJS`. `list` calls
`W_ArchiveAppend` for each entry. `read` checks the bounds with
`W_ArchiveHasRange` before it touches the bytes.

## 13.8 Conventions of the engine

- **No magic numbers.** Values of a specification are named and cited.
  Tuning parameters live in a table with named fields and the reason in a
  comment (see `searchOfLevel` in `flate.c`).
- **No special cases by name.** No `if (strcmp(format, "CBZ"))` outside the
  CBZ handler. What differs between formats is a field of the handler.
- **Content before names.** Formats and pictures are recognized by their
  bytes.
- **Everything checked.** Every size and offset read from a file is
  checked against the buffer before use. Decompression has an output
  bound.
- **Atomic writes** (`WMCreateArchiveWriter` and the formats' writers): a
  temporary file beside the destination, `fsync`, `rename`. The replaced
  file's permissions are kept.
- **Keep what is not understood.** Rewriting a file of the same format
  keeps unknown elements and entries as they were.
- **The web engine asks only its platform.** The cascade and the layout
  take a `SXPlatform` (`libsextant/include/Sextant/SXPlatform.h`) in their options and
  nothing loose: the bytes of style sheets and images (`load`, absolute
  URLs only; `data:` ones the engine reads), the installed fonts as
  `SXFont`, the natural sizes of images, the system colors (libwings'
  platform: those of its palette, `WidgetColors` or WINGs' own, with or
  without a screen). Tests give
  their own platform (a font for every family, sheets and images from
  memory).
- **The web engine keeps its own base.** Its core (encodings, URLs,
  HTML, XML, the DOM, CSS, layout) allocates with `SX_Alloc`,
  `SX_Realloc`, `SX_Free`, `SX_Strdup`, `SX_Strndup`, decodes UTF-8 with
  `SX_Utf8Decode` and keys tables by strings with `SX_StringTable`
  (`libsextant/base/webbaseP.h`), never with WUtil, so it can leave libwings. Memory
  is the C library's on both sides: what it hands out is freed with
  `free()` (or `wfree`), and the bytes a platform's `load` returns are
  `malloc`'ed. The engine lives in its own tree, `libsextant/` (its
  own Makefile, `libsextant.a` and `libsextant.so`, its tests and their
  data, the generators of its tables), and builds on the C library
  alone: its `make check-layers` fails if any of its files includes a
  header of libwings or does not compile with no include path but its
  own. libwings' `make check-layers` fails if `libwings.so` includes the
  engine: only the files that join the two (the platform, the raster
  device, the documents) do.
- **From outside, the web engine only through its public API.**
  `libsextant/include/Sextant/`: `Sextant.h` (the version; includes the
  others), `SXDOM.h` (HTML and XML read into a tree, the tree walked and
  built, selectors, written back as XML with `SXSerializeXML`), `SXUnicode.h` (UTF-8 read and written), `SXStyle.h` (the cascade, the medium, a property's
  computed value as text), `SXLayout.h` (layout, boxes, lines, markers,
  used colors, pagination, painting), `SXGraphics.h` (the graphics
  context), `SXPlatform.h` (the platform). The types are opaque
  (`SXNode`, `SXCascade`, `SXStyle`, `SXLayout`); the thin functions live
  in `libsextant/api/`. A public header includes only other public ones
  and the C library; libwings builds with `-I../libsextant/include` alone
  and its `make check-layers` refuses a private header of the engine;
  Sextant's `tests/test_api.c` uses the API alone, on the test platform
  (`tests/testplatform.h`: bidi classes and a synthetic font of fixed
  metrics for every family). `make check-version` checks that the
  version in `Sextant.h` is the Makefile's.
- **The document engine builds on the C library and Sextant.** Its
  files (`document.c`, `doccomic.c`, `doctext.c`, `doclinks.c`, the
  archives and LZMA, still in libwdoc until they move to `libquill/`)
  allocate with `QL_Alloc`, `QL_Free`, `QL_Strdup`, `QL_Strdupf`... of
  `src/quillbaseP.h`, never with WUtil; UTF-8 through `SXUtf8Decode`
  and `SXUtf8Encode`, ComicInfo.xml read with `SXParseXML` and written
  with `SXSerializeXML` (indented by the comic handler, one element to a
  line). Its texts for people (statuses, field labels, format
  descriptions, undo names) are English, marked `N_()` for the catalog:
  the program that shows them translates them (`_()`). libwings' `make
  check-layers` fails if one of these files includes WUtil, WINGs,
  WXML, WCompress or a private header of libwings. Compression comes
  from the platform the document or archive was given (`SXPlatform`:
  `inflate`, `inflatePrefix`, `deflate`, `crc32`), and so do the
  pictures of the books: their format (`imageFormat`, "PNG", "JPEG"...)
  and size (`imageSize`) told from their bytes, a page turned decoded,
  turned and encoded again (`turnImage`; libwings': a JPEG stays JPEG,
  any other becomes PNG). Without them no archive opens as a book, no
  picture is a page and a page cannot be turned
  (`WMDocumentErrorUnsupported`). `WMInsertDocumentRImage` is libwings'
  (`src/docpictures.c`): the `RImage` encoded as PNG, then put in as any
  image file. Still to go: drawing pages through the platform (the
  pages of another format written into a book are drawn by libwings'
  raster device and encoded by wraster, as `WMRenderDocumentPage`).
- **Tests** with files made by other programs (zip, tar, bsdtar, 7-Zip and
  Python during development), fixtures of them in the tests, clean
  sanitizer runs, and damaged files: the 7z reader ran through thousands
  of archives with random bytes changed, under the sanitizers.
