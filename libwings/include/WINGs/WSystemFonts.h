/*
 * WSystemFonts.h -- the fonts installed on the system (fontdb.c, wfont.c)
 *
 * A family by name and style, the system's own families, a fallback for
 * a character none of them has. What the faces are made of is in
 * WFontFile.h.
 *
 * Where a program runs decides what these give, so the core of the web
 * engine (Sextant) never includes this header: it asks its platform,
 * whose port on libwings is built on these (webportwings.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WSYSTEMFONTS_H_
#define _WSYSTEMFONTS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WFontFile.h>
#include <WINGs/WUtil.h>

/*
 * The installed face of family (no case) nearest to style (W_FONT_*
 * flags), NULL when the family is not installed. The file stays open
 * and owned by the font database: never closed by the caller.
 * *realFamily (may be NULL) gets the family as installed, the database's
 * string; *mono (may be NULL) whether the face is fixed pitch.
 */
W_FontFile *W_FindSystemFont(const char *family, int style, char **realFamily, Bool *mono);
/* the first of the NULL-ended families that is installed, NULL when none */
const char *W_PreferredSystemFamily(const char *const *families);
/*
 * An installed face with a glyph for codepoint (a monospace one first
 * when mono), its glyph in *glyph; NULL when no installed face has it.
 * Owned by the font database, as W_FindSystemFont's.
 */
W_FontFile *W_FallbackFont(unsigned codepoint, Bool mono, unsigned *glyph);
/* the installed family of the system's monospace font (mono) or interface font; NULL: none installed */
const char *W_SystemFamilyForGeneric(Bool mono);
/* the installed families, each once: a new array of the database's strings, freed by the caller */
WMArray *W_SystemFontFamilies(void);
/* family has a face of exactly that style */
Bool W_SystemFamilyHasStyle(const char *family, int style);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
