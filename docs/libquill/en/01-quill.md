# Quill, the document engine

Quill reads, edits and creates documents and books through one
interface, `<Quill/Quill.h>`. Under it are archives
(`<Quill/QLArchive.h>`), which can also be used on their own. It is all
the project's own code, in C99, with nothing linked but the C library
and Sextant, the web engine (`libsextant`), whose graphics context the
pages are drawn through and whose XML reader and writer the metadata
goes through. What depends on the system (compression, CRC-32, the
pictures of the books) Quill asks of a **platform**, Sextant's
`SXPlatform`, given to each document and archive.

Quill is a library of its own, `libquill` (`libquill.a`, `libquill.so`,
`pkg-config libquill`), in the tree `libquill/`, and knows nothing of a
toolkit, nor libwings it. A program of libwings links Quill beside
libwings (`-lwings -lquill -lsextant`) and gives it a platform made of
libwings' API: the libwings guide,
[chapter 13](../../libwings/en/13-engines.md).

The plan, with every format and the phase that brings it, is in
[`docs/06-documents.md`](../../06-documents.md).

| Format | Read | Edit | Create | Since |
|---|---|---|---|---|
| CBZ (comic book in ZIP) | ✓ | ✓ | ✓ | phase 1 |
| CBT (comic book in tar) | ✓ | ✓ | ✓ | phase 1 |
| CB7 (comic book in 7z) | ✓ | ✓ | ✓ | phase 1 |
| CBR, HTML5, EPUB, FB2, MOBI, Markdown, ODT, PDF, XPS, PS, DVI, DjVu, fax, CHM, Plucker | — | — | — | see the plan, section 3 |

A program written against `Quill.h` reads each new format without a
change: `QLDocumentFormatCount` and `QLDocumentFormatAt` list what the
library can do at the moment.

## 1 First steps

```c
#include <Quill/Quill.h>

QLDocumentStatus status;
QLDocument *doc = QLOpenDocument("book.cbz", platform, &status);

if (doc == NULL) {
	fprintf(stderr, "%s\n", QLDocumentStatusString(status));
	return 1;
}
printf("%s, %d pages\n", QLDocumentFormatName(QLGetDocumentFormat(doc)), QLDocumentPageCount(doc));

/* the first page drawn through a device: pixels, text, links, a recording... */
QLDrawDocumentPage(doc, 0, device);

QLSetDocumentMetadata(doc, QLDocumentTitle, "A title");
QLSaveDocument(doc, "book.cbz", NULL);             /* in its own format */
QLCloseDocument(doc);
```

`platform` is the program's `SXPlatform`. A page comes to RGBA pixels
with `QLRenderDocumentPage(doc, page, pixelsPerPoint, &width, &height,
&status)` or `QLRenderDocumentPageToFit`, through Sextant's raster
device; the thumbnail of a file with `QLDocumentThumbnail` of
`Quill/QLThumbnail.h`. Build with
`cc -std=c99 program.c $(pkg-config --cflags --libs libquill)`.

The complete example is `libquill/examples/docview/` (`make examples`): a
viewer and editor of every registered format, with continuous scrolling,
zoom, properties, pages inserted, removed and reordered, Save As in any
writable format, and modes without a display (`-info`, `-convert`,
`-snapshot`).

## 2 Concepts

**Document.** A `QLDocument` is an opened file (`QLOpenDocument`) or a new
document (`QLCreateDocument`). It knows its format, its path
(`QLGetDocumentPath`, NULL if it was never saved) and whether it changed
(`QLIsDocumentModified`).

**Platform.** A document and an archive get, when opened or created, the
`SXPlatform` they will ask for what depends on the system: CRC-32,
inflate and deflate. A program of libwings passes one made of
`WCompress.h`; a test passes its own (`libquill/tests/testplatform.h`). NULL (or a platform
without an operation) gives what needs none: tar opens and is written;
ZIP and 7z give `QLArchiveErrorUnsupported`, as does a deflated entry
without inflate; a ZIP written without deflate keeps its entries
stored. The levels of compression are the platform's `SXCompressLevel`
(`SXCompressFastest`, `SXCompressDefault`, `SXCompressSmallest`), in
`QLDocumentSaveOptions` and `QLSetArchiveWriterLevel`.

**Format.** A `QLDocumentFormat` describes a format: name (`"CBZ"`), a
description (in English), MIME type, extensions and **capabilities**. It
belongs to the library and is never freed.

| Capability | Means |
|---|---|
| `QLDocumentCanRead` | opens files of the format |
| `QLDocumentCanWrite` | writes: new documents and conversions |
| `QLDocumentCanEditPages` | inserts, removes and moves pages |
| `QLDocumentCanEditMetadata` | changes the metadata |
| `QLDocumentReflowable` | the text follows the width it is given (books, web pages) |

An operation the format lacks returns `QLDocumentErrorNotAllowed`. Check
the capabilities to enable the interface, as docview does.

**Content-based detection.** `QLOpenDocument` tells the format by the
bytes, not the name. A `.cbz` that is really a tar opens as CBT. The
extension only breaks ties between formats that are equally likely.

**Geometry.** Pages are measured in **points** (1/72 inch), from the top
left corner, y going down. A page that is a picture without a resolution
of its own takes one CSS pixel (1/96 inch) per pixel. The constants are
`QLDocumentPointsPerInch` and `QLDocumentCSSPixelsPerInch`. To show a page
at 100% on a screen, draw it at `96.0 / 72.0` device pixels a point,
times the zoom, times the screen's scale.

**Pages** are numbered from 0. A number out of range returns
`QLDocumentErrorInvalid`.

**Status.** Every operation that can fail returns a `QLDocumentStatus`, or
puts one in `*status`. The `status` pointer may be NULL.
`QLDocumentStatusString` gives the message in English; a program shows
its translation, as for every text of the engine (they are marked
`N_()`; libwings' `make pot` reads them into its catalog).

| Status | When |
|---|---|
| `QLDocumentOK` | it worked |
| `QLDocumentErrorOpen` | the file cannot be opened or read |
| `QLDocumentErrorFormat` | no format of the library recognizes it |
| `QLDocumentErrorCorrupt` | a file of the format, damaged |
| `QLDocumentErrorUnsupported` | it uses something the library does not read yet (a WebP page, say) |
| `QLDocumentErrorNotAllowed` | the format cannot do that |
| `QLDocumentErrorInvalid` | an argument out of range |
| `QLDocumentErrorNoMemory` | out of memory |
| `QLDocumentErrorWrite` | the file cannot be written |

**Memory ownership.** Metadata strings and descriptions belong to the document or the library
and stay valid until the next change. Buffers from `QLArchive.h` belong to the caller (`free`).

## 3 Reference: `Quill.h`

### Formats

| Declaration | Does |
|---|---|
| `int QLDocumentFormatCount(void)` | how many formats the library knows |
| `const QLDocumentFormat *QLDocumentFormatAt(int index)` | the format at `index`, NULL out of range |
| `const QLDocumentFormat *QLFindDocumentFormat(const char *name)` | by name, case ignored |
| `const QLDocumentFormat *QLDocumentFormatForFileName(const char *fileName)` | by the name's extension |
| `const QLDocumentFormat *QLDocumentFormatForMimeType(const char *mimeType)` | by MIME type |
| `const char *QLDocumentFormatName(const QLDocumentFormat *)` | `"CBZ"` |
| `const char *QLDocumentFormatDescription(const QLDocumentFormat *)` | `"Comic book (ZIP)"`, in English (show `_()` of it) |
| `const char *QLDocumentFormatMimeType(const QLDocumentFormat *)` | `"application/vnd.comicbook+zip"` |
| `const char *const *QLDocumentFormatExtensions(const QLDocumentFormat *)` | without the dot, NULL ended; the first is for new files |
| `unsigned QLDocumentFormatCapabilities(const QLDocumentFormat *)` | `QLDocumentCan…` ored together |
| `int QLDocumentFormatHasField(const QLDocumentFormat *, QLDocumentField)` | the format keeps that metadata |

### Documents

| Declaration | Does |
|---|---|
| `QLDocument *QLOpenDocument(const char *path, const SXPlatform *, QLDocumentStatus *status)` | opens it, the format told by the content |
| `QLDocument *QLCreateDocument(const QLDocumentFormat *, const SXPlatform *, QLDocumentStatus *)` | a new, empty document of a writable format |
| `void QLCloseDocument(QLDocument *)` | closes and frees it, saved or not |
| `const QLDocumentFormat *QLGetDocumentFormat(QLDocument *)` | its format |
| `const char *QLGetDocumentPath(QLDocument *)` | its file; NULL if never saved |
| `int QLIsDocumentModified(QLDocument *)` | changed since it was opened or saved |

### Pages

| Declaration | Does |
|---|---|
| `int QLDocumentPageCount(QLDocument *)` | the number of pages |
| `QLDocumentStatus QLGetDocumentPageSize(QLDocument *, int page, QLDocumentSize *)` | the size in points |
| `QLDocumentStatus QLDrawDocumentPage(QLDocument *, int page, SXDevice *device)` | the page drawn through a device of Sextant's graphics context (`SXGraphics.h`), in points, y down; the device decides what comes of it |

The device is the program's: pixels (Sextant's raster device,
`SXRaster.h`, behind `QLRenderDocumentPage`), the text and the links of the page (Sextant's
text and link devices, `SXText.h`, which `QLGetDocumentPageText` and
`QLGetDocumentPageLinks` use), a list of what was drawn in a test.

### Text and links

A page's text comes in reading order, with the box of each character
(a `SXBox`, points, y down), for search, selection and copy.
Characters are counted in code points. Glyphs on one baseline make a
line, a space put where a gap is as wide as one; lines close together
make a block. Each line ends with `"\n"`, each block but the last with
one more. The distances are in ems of the glyphs, so they hold at any
size and for turned text. A page of pictures has no text.

| Declaration | Does |
|---|---|
| `SXText *QLGetDocumentPageText(QLDocument *, int page, QLDocumentStatus *)` | the page's text; `SXFreeText` |
| `const char *SXTextString(SXText *)` | as UTF-8 |
| `int SXTextLength(SXText *)` | its characters |
| `SXBox SXTextCharBox(SXText *, int index)` | a character's box (a space put in covers its gap) |
| `size_t SXTextCharOffset(SXText *, int index)` | where it begins in the string, in bytes |
| `int SXFindText(SXText *, const char *needle, int from, unsigned options, int *length)` | the next match (`SXFindIgnoreCase`, `…Backwards`, `…WholeWords`); white space matches line ends |
| `int SXTextCharAt(SXText *, double x, double y)` | the character at a point, or the nearest |
| `void SXTextSelect(SXText *, x0, y0, x1, y1, int *first, int *count)` | what a drag selects |
| `int SXTextRangeBoxes(SXText *, int first, int count, SXBox *boxes, int max)` | one rectangle a line, to highlight |
| `char *SXCopyText(SXText *, int first, int count)` | the characters as a new string |
| `SXLinks *QLGetDocumentPageLinks(QLDocument *, int page, QLDocumentStatus *)` | the page's links; `SXFreeLinks` |
| `const SXLink *SXLinkAtPoint(SXLinks *, double x, double y)` | the link under a point: its box (`x0`, `y0`, `x1`, `y1`), and a `uri`, or with `uri` NULL a `page` of the document and its point |

```c
SXText *text = QLGetDocumentPageText(doc, 0, NULL);
int length, at = SXFindText(text, "chapter", 0, SXFindIgnoreCase, &length);

if (at >= 0) {
	SXBox boxes[8];
	int n = SXTextRangeBoxes(text, at, length, boxes, 8);
	/* draw the n boxes over the page */
}
SXFreeText(text);
```

### Outline

The document's table of contents, when its format keeps one (in a comic
book, the pages ComicInfo gives a `Bookmark`):

```c
QLDocumentOutlineItem item;

for (int i = 0; QLGetDocumentOutlineItem(doc, i, &item); i++)
	printf("%*s%s: page %d\n", 2 * item.level, "", item.title, item.page + 1);
```

`QLDocumentOutlineCount` gives how many entries there are; an entry's
`x` and `y` are the point of its page in points, negative for the top.

### Showing a document

docview's widget (`libquill/examples/docview/documentview.c`, made with
libwings' public API for widgets) shows a document in a window: its
pages scrolled as one, zoom, selection, search, links, the file opened
again when it changes on disk. See the libwings guide,
[chapter 13](../../libwings/en/13-engines.md).

### Editing

| Declaration | Does |
|---|---|
| `QLDocumentStatus QLInsertDocumentImage(QLDocument *, int at, const void *data, size_t size)` | a page made of an image's bytes, kept as they are |
| `QLDocumentStatus QLInsertDocumentImageFile(QLDocument *, int at, const char *path)` | the same, from a file |
| `QLDocumentStatus QLRemoveDocumentPage(QLDocument *, int page)` | removes it |
| `QLDocumentStatus QLMoveDocumentPage(QLDocument *, int from, int to)` | page `from` becomes page `to` |
| `QLDocumentStatus QLRotateDocument(QLDocument *, int quarterTurns)` | every page turned clockwise (negative: anticlockwise), one edit: the pages keep reading one after the other |
| `QLDocumentStatus QLRotateDocumentPage(QLDocument *, int page, int quarterTurns)` | one page turned |
| `QLUndoDocument`, `QLRedoDocument`, `QLCanUndoDocument`, `QLCanRedoDocument` | each edit taken back and made again, the last first |
| `const char *QLDocumentUndoName(QLDocument *)`, `QLDocumentRedoName` | what they would do, in English ("Remove Page"; show `_()` of it), for a menu |
| `const char *QLGetDocumentMetadata(QLDocument *, QLDocumentField)` | the value, or NULL |
| `QLDocumentStatus QLSetDocumentMetadata(QLDocument *, QLDocumentField, const char *value)` | sets it; NULL or `""` removes it |

`at` goes from 0 to `QLDocumentPageCount`: the latter inserts at the end.

Every edit (pages inserted, removed, moved, turned; metadata) is kept,
up to the last 100: a page removed is kept whole, its metadata too, to
come back as it was. An edit made after an undo drops what could be
redone. `QLIsDocumentModified` tells whether the document differs from
what was last saved or opened, so undoing back to that point leaves it
unmodified. A turned page is saved turned: a JPEG encoded again as a
JPEG, any other picture as a PNG.

The metadata fields (`QLDocumentField`) are `QLDocumentTitle`,
`QLDocumentAuthor`, `QLDocumentSubject`, `QLDocumentKeywords` (separated by
commas), `QLDocumentPublisher`, `QLDocumentLanguage` (BCP 47: `"pt-BR"`),
`QLDocumentDate` (ISO 8601: `"2026"`, `"2026-12"`, `"2026-12-07"`) and
`QLDocumentCreator`. `QLDocumentFieldLabel` gives the label in English (show `_()` of it) for
forms.

### Saving and converting

| Declaration | Does |
|---|---|
| `void QLDefaultDocumentSaveOptions(QLDocumentSaveOptions *)` | default compression, 300 dpi for pages turned into pictures |
| `QLDocumentStatus QLSaveDocument(QLDocument *, const char *path, const QLDocumentFormat *)` | writes `path` in the format given (NULL: its own) |
| `QLDocumentStatus QLSaveDocumentWithOptions(…, const QLDocumentSaveOptions *)` | the same, with options |

Any readable format can be saved in any writable one. What the destination
cannot hold is converted (for comic books, pages become pictures at
`rasterPixelsPerInch`, drawn by Sextant's raster device and encoded by
the platform's `encodeImage`) or left out. Saving is atomic: the old file is
replaced only once the new one is complete, so saving over the open file
is safe.

Saved in its own format, the document then belongs to `path` and is no
longer modified. Saved in another format, it stays as it was, its changes
still pending: it is an "Export". docview reopens the new file when the
format changes.

```c
/* CBZ to CBT */
QLDocument *doc = QLOpenDocument("book.cbz", platform, NULL);
QLSaveDocument(doc, "book.cbt", QLDocumentFormatForFileName("book.cbt"));
QLCloseDocument(doc);
```

### A new book

```c
QLDocument *doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), platform, NULL);

QLInsertDocumentImageFile(doc, 0, "cover.jpg");    /* the JPEG goes in without recompression */
QLInsertDocumentImageFile(doc, 1, "page1.png");
QLSetDocumentMetadata(doc, QLDocumentTitle, "My Comic");
QLSetDocumentMetadata(doc, QLDocumentDate, "2026-12-07");
QLSaveDocument(doc, "comic.cbz", NULL);
QLCloseDocument(doc);
```

## 4 Comic books: CBZ, CBT and CB7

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
- Pictures are the platform's: their format (`imageFormat`) and size
  (`imageSize`) told from their bytes, a page turned by `turnImage`.
  Without those operations no archive opens as a book.

## 5 Archives: `QLArchive.h`

**ZIP** read and written (stored and deflate, ZIP64, UTF-8 and CP437
names, extended timestamps, archives with data before them) and **tar**
(ustar, pax, GNU long names, base-256 sizes) and **7z** (below). RAR
comes next (phase 1 of the plan).

```c
QLArchiveStatus status;
QLArchive *a = QLOpenArchive("package.zip", platform, &status);   /* mapped with mmap */

for (int i = 0; a && i < QLArchiveEntryCount(a); i++) {
	const QLArchiveEntry *e = QLGetArchiveEntry(a, i);
	size_t size;
	unsigned char *bytes;

	if (e->kind != QLArchiveEntryFile)
		continue;
	bytes = QLReadArchiveEntry(a, i, &size, &status);   /* checked against its CRC-32 */
	...
	free(bytes);
}
QLCloseArchive(a);
```

| Declaration | Does |
|---|---|
| `QLArchive *QLOpenArchive(const char *path, const SXPlatform *, QLArchiveStatus *)` | opens and lists it |
| `QLArchive *QLOpenArchiveData(const void *data, size_t size, const SXPlatform *, QLArchiveStatus *)` | the same, from memory (the data stays the caller's) |
| `int QLDetectArchiveData(const void *, size_t, QLArchiveFormat *)` | whether it is an archive, and of which format |
| `int QLArchiveEntryCount(QLArchive *)`, `const QLArchiveEntry *QLGetArchiveEntry(QLArchive *, int)` | the entries: name, kind, sizes, date, permissions, whether encrypted |
| `int QLFindArchiveEntry(QLArchive *, const char *name)` | the index of an exact name, or -1 |
| `unsigned char *QLReadArchiveEntry(QLArchive *, int, size_t *, QLArchiveStatus *)` | the bytes, uncompressed and checked |
| `unsigned char *QLReadArchiveEntryPrefix(QLArchive *, int, size_t count, …)` | only the first `count` bytes, to tell the type |
| `QLArchiveWriter *QLCreateArchiveWriter(const char *path, QLArchiveFormat, const SXPlatform *, QLArchiveStatus *)` | a new archive, written beside the destination |
| `QLArchiveStatus QLAddArchiveFile(w, name, data, size, method, modified)` | an entry; `QLArchiveStore` or `QLArchiveCompress` |
| `QLArchiveStatus QLAddArchiveDirectory(w, name, modified)` | a folder |
| `void QLSetArchiveWriterLevel(w, SXCompressLevel)` | how hard to compress |
| `QLArchiveStatus QLFinishArchiveWriter(w)` | completes it and puts it in place of the destination |
| `void QLCancelArchiveWriter(w)` | gives up: the destination is untouched |

**7z.** Read: the copy, LZMA, LZMA2 and deflate coders, the delta and
x86 BCJ filters in any chain of them, solid folders (many files packed as
one stream), packed headers, empty files and folders, UTF-16 names,
times and POSIX modes. The last folder decoded is kept, so reading every
file of a solid folder decodes it once. Entries of an encrypted folder
(AES) are listed with `encrypted` set. BCJ2 and PPMd give
`QLArchiveErrorUnsupported` for the entries that use them; the other
entries of the archive still read. Written: one folder per file, LZMA
when it makes the file smaller (`QLArchiveCompress`), copy otherwise,
each checked by its CRC; 7-Zip, `bsdtar` and every reader of the format
open the result.

**Safety.** Names come from the file and may hold `..` or start with `/`:
whoever extracts to the disk checks them. Each entry's declared size
bounds its decompression: an entry cannot yield more than it declares, so
a compression bomb fails instead of filling the memory.

`QLArchiveCompress` deflates only when that makes the entry smaller. EPUB
and ODT require the `mimetype` entry uncompressed: use `QLArchiveStore`.

## 6 Compression and LZMA

Deflate and CRC-32 are the platform's (`SXPlatform.h`: `inflate`,
`inflatePrefix`, `deflate`, `crc32`; libwings' platform gives those of
its `WCompress.h`). ZIP and 7z need the CRC-32 (without it:
`QLArchiveErrorUnsupported`); a deflated entry needs `inflate`; a ZIP
written without `deflate` keeps its entries stored; tar needs nothing.
The levels are `SXCompressFastest`, `SXCompressDefault` and
`SXCompressSmallest`.

LZMA is Quill's own (`src/archive/lzma.c`):

| Declaration | Does |
|---|---|
| `unsigned char *QLLzmaDecode(properties, data, size, outSize)` | an LZMA stream decoded to exactly `outSize` bytes (7z keeps the size beside it) |
| `unsigned char *QLLzma2Decode(dictionaryProperty, data, size, outSize)` | an LZMA2 stream (LZMA and stored chunks) |
| `unsigned char *QLLzmaEncode(data, size, SXCompressLevel, properties, size_t *outSize)` | LZMA without an end marker; `properties` gets the `QLLzmaPropertiesSize` bytes the decoder needs |

The LZMA decoders check every distance against the bytes already
written and never write past `outSize`: a damaged or hostile stream
gives NULL.

## 7 Inside: the architecture

```
Quill.h (public)               src/document.c: checks arguments and capabilities, tells the format
        │                                   │
        ▼                                   ▼
struct QLDocumentFormat  ←── one handler per format (src/formats/comic.c: CBZ, CBT, CB7; others by the plan)
        │ draws through                     │ reads and writes through
        ▼                                    ▼
SXDevice (the program's)        QLArchive.h (src/archive/: archive.c, zip.c, tar.c, 7z.c)
                                             │
                                             ▼
                                SXPlatform (deflate, CRC-32, pictures) · lzma.c
```

The tree: `include/Quill/` (the public headers), `base/` (Quill's own
allocation and strings, `quillbaseP.h`), `src/` (the model), 
`src/formats/` (the handlers), `src/archive/` (the archives and LZMA),
`tests/` (on a test platform of its own, without libwings).

`document.c` checks everything before it calls a handler: the document,
the page number, the field and the format's capability. A handler only
gets valid requests and does not repeat those checks.

### The handler (`libquill/src/documentP.h`)

A format is a `struct QLDocumentFormat`: the public description plus the
table of operations.

| Field | Contract |
|---|---|
| `name`, `description`, `mimeType`, `extensions` | the description; `description` marked `N_()` |
| `capabilities`, `fields` | what it does; `QL_DOC_FIELD_BIT(field)` of each metadata it keeps |
| `probe(QL_DocProbe *)` | how sure it is the file is its own: `QL_DocNoMatch`, `QL_DocMatchName`, `QL_DocMatchContainer`, `QL_DocMatchSignature` |
| `open(QL_DocProbe *, void **state)` | the document's state made from the file |
| `create(const SXPlatform *, void **state)` | a new document (when `QLDocumentCanWrite`) |
| `close(void *state)` | frees everything |
| `pageCount`, `pageSize`, `renderPage` | the pages; `renderPage` draws through the `SXDevice` it gets |
| `pageImage` | optional: the bytes of the picture a page is, for writers that do not re-encode |
| `insertImage`, `removePage`, `movePage` | editing (when `QLDocumentCanEditPages`) |
| `metadata`, `setMetadata` | metadata; `value` NULL removes it |
| `write(QLDocument *source, path, options)` | writes any document in this format, reading the source through the public API |

The `QL_DocProbe` carries the path, the first `QL_DOC_PROBE_HEAD` bytes and
the file opened as an archive (`QL_DocProbeArchive`, opened once for all
probes). An `open` that keeps the archive takes it with
`QL_DocProbeTakeArchive`.

### The device (`SXDevice`)

A handler does not know where it draws. It calls the operations of the
device, those of the PDF imaging model, through `SXFillPath`,
`SXDrawImage`, `SXFillGlyph`, `SXAddLink` and the others of Sextant's
`SXGraphics.h`, in page points, y down. The operations, the paints and
the fonts are described in the Sextant guide,
[section 5](../../libsextant/en/01-sextant.md#5-the-graphics-context).
A picture the platform must draw (a page of another format written into
a book) is drawn by Sextant's raster device and encoded by
`platform->encodeImage`.

### A new format, step by step

1. Create `src/formats/<format>.c`. Write the state (`typedef struct { … }
   MyDoc;`) and the handler's functions. Use `comic.c` as a model.
2. Constants of the specification get a name and a citation:
   `#define PDF_HEADER "%PDF-" /* ISO 32000-2, 7.5.2 */`. No bare numbers.
3. Define the handler:

   ```c
   static const char *const extensions[] = { "pdf", NULL };

   const QLDocumentFormat QL_PDFFormat = {
   	"PDF", N_("PDF document"), "application/pdf", extensions,
   	QLDocumentCanRead | QLDocumentCanWrite | …, fields,
   	pdfProbe, pdfOpen, pdfCreate, pdfClose,
   	pdfPageCount, pdfPageSize, pdfRenderPage, NULL,
   	…, pdfWrite
   };
   ```

4. Declare it in `src/documentP.h` (`extern const QLDocumentFormat QL_PDFFormat;`)
   and add it to the `formats[]` table of `src/document.c`.
5. Add the `.o` to `DOCUMENT_OBJS` in `libquill/Makefile`.
6. Write the tests in `tests/test_quill.c` (or a `tests/test_<format>.c`):
   open files made by other programs, edit, save, reopen, and convert to
   and from another format.
7. Run `make check` and the sanitizer build. Update the table at the
   top of this guide.

### A new archive format (RAR)

Create `src/archive/<format>.c` with a `QL_ArchiveBackend` (`detect`,
`list`, `read`, `add`, `finish`, `freeState`, and `closeArchive` when
it keeps state per open archive, as 7z keeps its folders). Add its value to
`QLArchiveFormat`, the backend to the `backends[]` table of
`src/archive/archive.c` and the `.o` to `ARCHIVE_OBJS`. `list` calls
`QL_ArchiveAppend` for each entry. `read` checks the bounds with
`QL_ArchiveHasRange` before it touches the bytes.

## 8 Conventions of the engine

- **No magic numbers.** Values of a specification are named and cited.
  Tuning parameters live in a table with named fields and the reason in a
  comment.
- **No special cases by name.** No `if (strcmp(format, "CBZ"))` outside the
  CBZ handler. What differs between formats is a field of the handler.
- **Content before names.** Formats and pictures are recognized by their
  bytes.
- **Everything checked.** Every size and offset read from a file is
  checked against the buffer before use. Decompression has an output
  bound.
- **Atomic writes** (`QLCreateArchiveWriter` and the formats' writers): a
  temporary file beside the destination, `fsync`, `rename`. The replaced
  file's permissions are kept.
- **Keep what is not understood.** Rewriting a file of the same format
  keeps unknown elements and entries as they were.
- **Quill builds on the C library and Sextant alone.** Its files
  allocate with `QL_Alloc`, `QL_Free`, `QL_Strdup`, `QL_Strdupf`... of
  `base/quillbaseP.h`; UTF-8 through `SXUtf8Decode` and `SXUtf8Encode`;
  ComicInfo.xml read with `SXParseXML` and written with
  `SXSerializeXML`. Its texts for people (statuses, field labels, format
  descriptions, undo names) are English, marked `N_()`: the program
  that shows them translates them. `make check-layers` fails if a file
  includes anything of libwings or does not compile with Quill's and
  Sextant's include paths alone; `make check-exports` that
  `libquill.so` exports anything but `QL` names (it is built with
  `-fvisibility=hidden`, the public headers export what they declare).
- **Everything of the system through the platform** the document or
  archive was given: compression (`inflate`, `inflatePrefix`,
  `deflate`, `crc32`), the pictures (`imageFormat`, `imageSize`,
  `turnImage`, `decodeImage`) and a page encoded as a picture
(`encodeImage`). Without
  them, what needs them gives `QLDocumentErrorUnsupported`.
- **Tests** with files made by other programs (zip, tar, bsdtar, 7-Zip and
  Python during development), fixtures of them in the tests, clean
  sanitizer runs, and damaged files: the 7z reader ran through thousands
  of archives with random bytes changed, under the sanitizers.
