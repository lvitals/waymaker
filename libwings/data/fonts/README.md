# The fonts of Waymaker

**Waymaker Sans** (the interface) and **Waymaker Mono** (terminals) are the
system fonts every libwings program (Waymaker, WPrefs, wterm, the
dockapps) uses by default, kept with the sources so that the desktop looks
the same wherever it is built. `make install` puts them in
`$(PREFIX)/share/fonts/waymaker`, where libwings (and fontconfig, so GTK
and Qt programs too) find them. WPrefs' Fonts page chooses others
(`SystemFont`, `MonospaceFont` in `WMGLOBAL`); its Default buttons come
back to these.

| Family | Files | Made from | Copyright |
|---|---|---|---|
| Waymaker Sans | `WaymakerSans-*.ttf` | Noto Sans 2.015 (the font of KDE Plasma) | Copyright 2022 The Noto Project Authors (https://github.com/notofonts/latin-greek-cyrillic) |
| Waymaker Mono | `WaymakerMono-*.ttf` | Adwaita Mono 34.8.0 (GNOME's, built from Iosevka) | Copyright 2015-2026, Renzhi Li (aka. Belleve Invis, belleve@typeof.net); Copyright 2025, Jamie Gravendeel; Copyright 2025, Florian Müllner |
| Waymaker Sans CJK | `WaymakerSansCJK-*.otf` | Noto Sans CJK JP 2.004, its Japanese subset (`Sans/SubsetOTF/JP` of github.com/notofonts/noto-cjk) | Copyright 2014-2021 Adobe (http://www.adobe.com/), with Reserved Font Name 'Source' |
| Waymaker Sans Hebrew | `WaymakerSansHebrew-*.ttf` | Noto Sans Hebrew 3.001 (github.com/notofonts/hebrew) | Copyright 2024 The Noto Project Authors (https://github.com/notofonts/hebrew) |

**Waymaker Sans CJK** carries the kana, the kanji and the CJK punctuation
that Waymaker Sans and Mono lack: libwings takes it first for any
character the font in use does not have (`W_FallbackFont`, fontdb.c), so
the Japanese texts of the session (Language `ja`) read in Waymaker's own
fonts wherever it is installed; Chinese and Korean characters outside the
subset come from the system's fonts. Regular and bold; its outlines are
CFF, which libwings reads.

**Waymaker Sans Hebrew** carries the Hebrew letters, points and
cantillation marks, drawn to go with Waymaker Sans (both are Noto): the
Hebrew texts of the session (Language `he`) read in it the same way, from
right to left (bidi.c). Regular and bold.

Waymaker Sans and Mono: regular, bold, italic and bold italic each. They are the original fonts
under another family name: `tools/mkfonts` (C99) renames the family in
the name table, leaves out the trademark notice of the old name and the
digital signature, and computes the checksums again; the outlines are
unchanged. `make fonts NOTODIR=... ADWAITADIR=... CJKDIR=...` makes them again
from Noto Sans, Adwaita Mono, Noto Sans JP and Noto Sans Hebrew, byte for byte.

**Waymaker Mono** also carries the icons of Waymaker's terminal programs
(wmed's Explorer: New File, New Folder, Refresh, Collapse Folders), added
by `tools/mkfonts -icons` in the Supplementary Private Use Area-B (plane
16, which other fonts leave empty, so that a terminal in another font
takes them from Waymaker Mono): each two cells wide, its left half at an
even code point from U+100000 and its right half at the next. They are drawn in `mkfonts.c` as strokes on a grid of 16, as the
symbolic icons of the Waymaker icon theme; the other glyphs are not
touched.

Both are licensed under the SIL Open Font License, Version 1.1
([OFL.txt](OFL.txt)), which reserves neither original name: they may be
used, studied, modified and redistributed with any software, as long as
they keep this license and are not sold by themselves.

The quote marks `"` and `'` are drawn readable by libwings itself, in any
font (`WMSetStrongQuotes`, wterm's `strongQuotes`), not changed here.
