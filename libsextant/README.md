# Sextant — the web engine of Waymaker

Sextant reads HTML and XML into a tree, applies CSS to it, lays it out
and paints the layout through a graphics context: a table of drawing
operations the program fills in. C99, on the C library alone; what
depends on the system (fonts, the bytes behind a URL, image sizes,
system colors, bidi classes) it asks of a platform (`SXPlatform`) it is
given.

```
make              # libsextant.a, libsextant.so
make check        # the tests, check-layers, check-exports, check-version
make install PREFIX=/usr/local      # the libraries, include/Sextant/, libsextant.pc
```

```c
#include <Sextant/Sextant.h>     /* SXDOM.h, SXUnicode.h, SXStyle.h, SXLayout.h,
                                    SXGraphics.h, SXText.h, SXPlatform.h */
```

| Folder | Holds |
|---|---|
| `include/Sextant/` | the public API |
| `api/` | its thin functions over the core |
| `base/` | allocation, strings, string tables of its own |
| `core/` | encodings, URLs, HTML, XML, the DOM, CSS, line breaking, layout, painting |
| `graphics/` | the graphics context's vocabulary; the text and link devices |
| `tools/` | the generators of the tables |
| `examples/` | wmbrowser, a web browser on the engine and libwings, with its own `Makefile` and tests (`make examples`, `make check-examples`) |
| `tests/` | the tests, their suites (html5lib, WPT, xmlconf, CSS parsing tests, Unicode; each with its license) and the test platform (`tests/testplatform.h`) |

It knows nothing of libwings: a program links it beside libwings and
gives it a platform (`examples/wmbrowser/`). Quill draws
through its graphics context; its raster device (`SXRaster.h`) makes
pixels.

- Guide: [`docs/libsextant/en`](../docs/libsextant/en/01-sextant.md),
  [`docs/libsextant/pt-BR`](../docs/libsextant/pt-BR/01-sextant.md)
- Plan: [`docs/07-web-engine.md`](../docs/07-web-engine.md)

SPDX-License-Identifier: GPL-3.0-or-later
