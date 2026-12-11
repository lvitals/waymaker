# Quill — the document engine of Waymaker

Quill reads, edits and creates documents and books through one
interface (comic books CBZ, CBT and CB7 so far; the formats to come in
[`docs/06-documents.md`](../docs/06-documents.md)), and reads and writes
archives (ZIP with ZIP64, tar, 7z) with LZMA and LZMA2 of its own. C99,
on the C library and Sextant (`../libsextant`), whose graphics context
the pages are drawn through and whose XML the metadata goes through.
What depends on the system (compression, CRC-32, the pictures of the
books) it asks of the `SXPlatform` each document and archive is given.

```
make              # libquill.a, libquill.so (building libsextant first)
make check        # the tests, check-layers, check-exports
make install PREFIX=/usr/local      # the libraries, include/Quill/, libquill.pc
```

```c
#include <Quill/Quill.h>        /* documents: QLOpenDocument, QLDrawDocumentPage... */
#include <Quill/QLArchive.h>    /* archives: QLOpenArchive, QLCreateArchiveWriter... */
```

| Folder | Holds |
|---|---|
| `include/Quill/` | the public API |
| `base/` | allocation and strings of its own |
| `src/` | the document model |
| `src/formats/` | the handlers of the formats |
| `src/archive/` | the archives and LZMA |
| `tests/` | the tests, on a test platform of their own (`tests/testplatform.h`) |
| `examples/` | docview, a viewer and editor of documents on the engines and libwings, with its own `Makefile` and tests (`make examples`, `make check-examples`) |

It knows nothing of libwings: a program links it beside libwings and
gives it a platform. Pages come to pixels (`QLRenderDocumentPage`), files
to thumbnails (`QLThumbnail.h`, which wmfiles uses);
`examples/docview/` is a whole viewer and editor.

- Guide: [`docs/libquill/en`](../docs/libquill/en/01-quill.md),
  [`docs/libquill/pt-BR`](../docs/libquill/pt-BR/01-quill.md)

SPDX-License-Identifier: GPL-3.0-or-later
