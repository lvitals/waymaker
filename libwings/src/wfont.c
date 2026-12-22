/*
 * wfont.c -- fonts from the built-in glyph outlines, rasterized on demand
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "bidi.h"
#include "shape.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <strings.h>

#define DEFAULT_FONT "Sans:pixelsize=12"
#define DEFAULT_BOLD_FONT "Sans:bold:pixelsize=12"

typedef struct {
	const char *family;	/* built-in face: "sans" or "mono" */
	char name[128];	/* the family as written */
	int style;	/* W_FONT_BOLD | W_FONT_ITALIC */
	int pixelSize;
} FontRequest;

static Bool isMonoFamily(const char *name)
{
	return strcasecmp(name, "mono") == 0 || strcasecmp(name, "monospace") == 0 ||
		strcasecmp(name, "fixed") == 0 || strcasecmp(name, "courier") == 0 ||
		strncasecmp(name, "freemono", 8) == 0 || strncasecmp(name, "dejavu sans mono", 16) == 0 ||
		strncasecmp(name, "liberation mono", 15) == 0 || strncasecmp(name, "terminus", 8) == 0;
}

/*
 * Parses fontconfig style names: "Family[-size][:prop[=value]]...".
 * Unknown families fall back to sans, which is what the WINGs defaults
 * ("sans serif", "Helvetica", "Trebuchet MS"...) expect.
 */
static void parseFontName(const char *fontName, FontRequest *req)
{
	char *copy = wstrdup(fontName ? fontName : DEFAULT_FONT), *p, *colon, *dash;
	double points = 0;

	req->family = "sans";
	req->style = 0;
	req->pixelSize = 12;

	colon = strchr(copy, ':');
	if (colon)
		*colon = 0;
	/* "Family-12" means 12 points */
	dash = strrchr(copy, '-');
	if (dash && dash[1] && strspn(dash + 1, "0123456789.") == strlen(dash + 1)) {
		points = strtod(dash + 1, NULL);
		*dash = 0;
	}
	if (isMonoFamily(copy))
		req->family = "mono";
	{
		char *s = copy, *e;

		while (*s == ' ')
			s++;
		e = s + strlen(s);
		while (e > s && e[-1] == ' ')
			*--e = 0;
		wstrlcpy(req->name, s, sizeof(req->name));
	}

	p = colon ? colon + 1 : NULL;
	while (p && *p) {
		char *next = strchr(p, ':');

		if (next)
			*next = 0;
		if (strncasecmp(p, "pixelsize=", 10) == 0) {
			req->pixelSize = (int)strtod(p + 10, NULL);
			points = 0;
		} else if (strncasecmp(p, "size=", 5) == 0) {
			points = strtod(p + 5, NULL);
		} else if (strcasecmp(p, "bold") == 0 || strncasecmp(p, "weight=bold", 11) == 0 ||
			   strcasecmp(p, "weight=200") == 0) {
			req->style |= W_FONT_BOLD;
		} else if (strcasecmp(p, "italic") == 0 || strcasecmp(p, "oblique") == 0 ||
			   strncasecmp(p, "slant=", 6) == 0) {
			req->style |= W_FONT_ITALIC;
		} else if (strncasecmp(p, "style=", 6) == 0) {
			if (strstr(p + 6, "Bold") || strstr(p + 6, "bold"))
				req->style |= W_FONT_BOLD;
			if (strstr(p + 6, "Italic") || strstr(p + 6, "Oblique"))
				req->style |= W_FONT_ITALIC;
		} else if (strncasecmp(p, "family=", 7) == 0) {
			wstrlcpy(req->name, p + 7, sizeof(req->name));
			if (isMonoFamily(p + 7))
				req->family = "mono";
		} else if (strcasecmp(p, "mono") == 0 || strcasecmp(p, "spacing=100") == 0 ||
			   strcasecmp(p, "spacing=mono") == 0) {
			req->family = "mono";
		}
		p = next ? next + 1 : NULL;
	}
	if (points > 0)
		req->pixelSize = (int)(points * 96.0 / 72.0 + 0.5);	/* 96 dpi */
	if (req->pixelSize < 1)
		req->pixelSize = 12;
	if (req->pixelSize > 512)
		req->pixelSize = 512;
	wfree(copy);
}

/* The built-in face of a family and style; any size is rasterized. */
static const W_FaceData *findFace(const char *family, int style)
{
	const W_FaceData *best = NULL;
	int bestScore = 0x7fffffff, i;

	for (i = 0; i < W_BuiltinFaceCount; i++) {
		const W_FaceData *f = &W_BuiltinFaces[i];
		int score = 0;

		if (strcmp(f->family, family) != 0)
			score += 100;
		if ((f->style & W_FONT_BOLD) != (style & W_FONT_BOLD))
			score += 10;
		if ((f->style & W_FONT_ITALIC) != (style & W_FONT_ITALIC))
			score += 1;
		if (score < bestScore) {
			bestScore = score;
			best = f;
		}
	}
	return best;
}

static WMFont *makeFont(WMScreen *scr, const W_FaceData *face, W_FontFile *file, const char *family,
			Bool mono, int pixelSize, const char *name, int style)
{
	WMFont *font = wmalloc(sizeof(WMFont));
	int ascender = face->ascender, descender = face->descender, upem = face->unitsPerEm;
	double scale;

	if (file) {
		W_FontFileMetrics(file, &ascender, &descender);
		upem = W_FontFileUnitsPerEm(file);
	}
	scale = (double)pixelSize / upem;
	font->screen = scr;
	font->refCount = 1;
	font->face = face;
	font->file = file;
	font->family = wstrdup(family);
	font->mono = mono;
	font->pixelSize = pixelSize;
	font->ascent = (int)ceil(ascender * scale);
	font->descent = (int)ceil(-descender * scale);
	font->name = wstrdup(name);
	font->style = (WMFontStyle)style;
	return font;
}

/* the names that mean the built-in FreeFont faces */
static Bool isBuiltinName(const char *name)
{
	static const char *const names[] = {
		"", "sans", "mono", "sans serif", "sans-serif", "fixed", "freesans", "freemono", "helvetica",
		"arial", "courier", "trebuchet ms", NULL
	};
	int i;

	for (i = 0; names[i]; i++)
		if (strcasecmp(name, names[i]) == 0)
			return True;
	return False;
}

/* WINGS_FONTS=builtin: only the built-in FreeFont faces (tests, pictures that must not
 * depend on the fonts installed) */
static Bool builtinOnly(void)
{
	const char *v = getenv("WINGS_FONTS");

	return v && strcasecmp(v, "builtin") == 0;
}

static Bool isGenericName(const char *name);

/*
 * The family the user chose for key in WMGLOBAL (WPrefs' Fonts page):
 * SystemFont for "Sans", MonospaceFont for "Mono" and "monospace"; only
 * its family (before ':'), when it is installed. NULL: none chosen.
 */
static const char *chosenFamily(const char *key, char *buf, size_t size)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	const char *v = ud ? WMGetUDStringForKey(ud, key) : NULL, *list[2];
	size_t n;

	if (v == NULL || *v == 0)
		return NULL;
	n = strcspn(v, ":");
	if (n == 0 || n >= size)
		return NULL;
	memcpy(buf, v, n);
	buf[n] = 0;
	if (isGenericName(buf) || strcasecmp(buf, "monospace") == 0)
		return NULL;
	list[0] = buf;
	list[1] = NULL;
	return W_PreferredSystemFamily(list);
}

/* the system's monospace family: the one chosen (MonospaceFont), else the first of these
 * that is installed (Waymaker Mono, which Waymaker installs, first) */
static const char *defaultMonospace(void)
{
	static const char *const families[] = {
		"Waymaker Mono", "Adwaita Mono", "DejaVu Sans Mono", "Noto Sans Mono", "Liberation Mono",
		"Ubuntu Mono", "Source Code Pro", "Cascadia Mono", "Fira Mono", "Hack", NULL
	};
	static char chosen[128];
	const char *c;

	if (builtinOnly())
		return NULL;
	c = chosenFamily("MonospaceFont", chosen, sizeof(chosen));
	return c ? c : W_PreferredSystemFamily(families);
}

/* the system's interface family: the one chosen (SystemFont), else Waymaker Sans, which
 * Waymaker installs (libwings/data/fonts) */
static const char *defaultSans(void)
{
	static const char *const families[] = {
		"Waymaker Sans", "Noto Sans", "DejaVu Sans", "Liberation Sans", "Cantarell", NULL
	};
	static char chosen[128];
	const char *c;

	if (builtinOnly())
		return NULL;
	c = chosenFamily("SystemFont", chosen, sizeof(chosen));
	return c ? c : W_PreferredSystemFamily(families);
}

/* the installed family a generic one stands for: the system's monospace family, or its interface family */
const char *W_SystemFamilyForGeneric(Bool mono)
{
	return mono ? defaultMonospace() : defaultSans();
}

/* the generic names: the system's families when installed, the built-in faces otherwise
 * ("FreeSans", "FreeMono" always the built-in ones) */
static Bool isGenericName(const char *name)
{
	static const char *const names[] = {
		"", "sans", "mono", "sans serif", "sans-serif", "fixed", "helvetica", "arial", "courier", NULL
	};
	int i;

	for (i = 0; names[i]; i++)
		if (strcasecmp(name, names[i]) == 0)
			return True;
	return False;
}

/* the font a name means now (the families chosen in WMGLOBAL), not cached */
static WMFont *resolveFont(WMScreen *scr, const char *fontName)
{
	FontRequest req;
	WMFont *font = NULL;

	parseFontName(fontName, &req);
	if (!isBuiltinName(req.name) || isGenericName(req.name)) {
		/* an installed font; "monospace", "Mono", "Sans"... the system's families */
		const char *family = strcasecmp(req.name, "monospace") == 0 ? defaultMonospace() :
				     !isGenericName(req.name) ? req.name :
				     strcmp(req.family, "mono") == 0 ? defaultMonospace() : defaultSans();
		char *real = NULL;
		Bool mono = False;
		W_FontFile *file = family ? W_FindSystemFont(family, req.style, &real, &mono) : NULL;

		if (file)
			font = makeFont(scr, findFace(mono ? "mono" : "sans", req.style), file, real, mono,
					req.pixelSize, fontName, req.style);
	}
	if (font == NULL) {
		const W_FaceData *face = findFace(req.family, req.style);

		if (face == NULL)
			return NULL;
		font = makeFont(scr, face, NULL, strcmp(face->family, "mono") == 0 ? "Mono" : "Sans",
				strcmp(face->family, "mono") == 0, req.pixelSize, fontName, req.style);
	}
	return font;
}

WMFont *WMCreateFont(WMScreen *scr, const char *fontName)
{
	WMFont *font;

	if (fontName == NULL)
		fontName = DEFAULT_FONT;
	font = WMHashGet(scr->fontCache, fontName);
	if (font)
		return WMRetainFont(font);
	font = resolveFont(scr, fontName);
	if (font == NULL)
		return NULL;
	WMHashInsert(scr->fontCache, font->name, font);
	return WMRetainFont(font);	/* one reference for the cache */
}

static WMFont *fontLike(WMScreen *scr, WMFont *font, int pixelSize, int style)
{
	char *name = wstrprintf("%s:pixelsize=%d%s%s", font->family, pixelSize,
				(style & WFBold) ? ":bold" : "", (style & WFItalic) ? ":italic" : "");
	WMFont *copy = WMCreateFont(scr, name);

	wfree(name);
	return copy;
}

WMFont *WMCopyFontWithStyle(WMScreen *scr, WMFont *font, WMFontStyle style)
{
	return fontLike(scr, font, font->pixelSize, (int)style);
}

WMFont *WMCopyFontWithSize(WMScreen *scr, WMFont *font, int pixelSize)
{
	return fontLike(scr, font, pixelSize, (int)font->style);
}

const char *WMGetFontFamily(WMFont *font)
{
	return font->family;
}

struct W_FileGlyph {
	unsigned serial, index;	/* the font file's serial (0: empty), the glyph's index in it */
	int flags;
	W_Glyph *glyph;
};

static void freeFileGlyphs(WMFont *font)
{
	unsigned i;

	for (i = 0; i < font->fileGlyphCap; i++)
		W_FreeGlyph(font->fileGlyphs[i].glyph);
	wfree(font->fileGlyphs);
	font->fileGlyphs = NULL;
	font->fileGlyphCap = font->fileGlyphCount = 0;
}

WMFont *WMRetainFont(WMFont *font)
{
	if (font)
		font->refCount++;
	return font;
}

void WMReleaseFont(WMFont *font)
{
	unsigned i;

	if (font == NULL || --font->refCount > 0)
		return;
	wfree(font->family);
	WMReleaseFont(font->scaled);
	for (i = 0; i < font->glyphCap; i++)
		W_FreeGlyph(font->glyphs[i]);
	wfree(font->glyphs);
	freeFileGlyphs(font);
	W_FreeShapeCache(font->shapeCache);
	wfree(font->name);
	wfree(font);
}

char *WMGetFontName(WMFont *font)
{
	return font->name;
}

unsigned int WMFontHeight(WMFont *font)
{
	return (unsigned)(font->ascent + font->descent);
}

int WMFontAscent(WMFont *font)
{
	return font->ascent;
}

int W_FontAscent(WMFont *font)
{
	return font->ascent;
}

int WMFontPixelSize(WMFont *font)
{
	return font->pixelSize;
}

WMFontStyle WMGetFontStyle(WMFont *font)
{
	return font->style;
}

Bool WMIsAntialiasingEnabled(WMScreen *scr)
{
	(void)scr;
	return True;
}

static const W_OutlineGlyph *findOutline(const W_FaceData *face, unsigned int cp)
{
	int lo = 0, hi = face->glyphCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;
		unsigned int c = face->glyphs[mid].codepoint;

		if (c == cp)
			return &face->glyphs[mid];
		if (c < cp)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

static unsigned hashSlot(WMFont *font, unsigned int cp)
{
	unsigned i = (cp * 2654435761u) & (font->glyphCap - 1);

	while (font->glyphs[i] && font->glyphs[i]->codepoint != cp)
		i = (i + 1) & (font->glyphCap - 1);
	return i;
}

/*
 * A color bitmap glyph (an emoji): the PNG of the strike scaled from its
 * size to pixelSize, kept as premultiplied pixels and as coverage.
 */
static W_Glyph *colorGlyph(const unsigned char *png, size_t length, const W_ColorGlyphMetrics *m,
			   int pixelSize)
{
	RImage *img = RCreateImageFromPNGData(png, length);
	double s = m->ppem > 0 ? (double)pixelSize / m->ppem : 1.0;
	W_Glyph *g;
	int w, h, i, bpp;

	if (img == NULL)
		return NULL;
	w = WMAX(1, (int)floor(img->width * s + 0.5));
	h = WMAX(1, (int)floor(img->height * s + 0.5));
	if (w != img->width || h != img->height) {
		RImage *scaled = RSmoothScaleImage(img, (unsigned)w, (unsigned)h);

		RReleaseImage(img);
		if ((img = scaled) == NULL)
			return NULL;
	}
	g = wmalloc(sizeof(W_Glyph));
	g->width = img->width;
	g->height = img->height;
	g->xOffset = (int)floor(m->bearingX * s + 0.5);
	g->yOffset = -(int)floor(m->bearingY * s + 0.5);
	g->advance = (int)floor(m->advance * s + 0.5);
	g->alpha = wmalloc((size_t)g->width * (size_t)g->height);
	g->argb = wmalloc(sizeof(uint32_t) * (size_t)g->width * (size_t)g->height);
	bpp = img->format == RRGBAFormat ? 4 : 3;
	for (i = 0; i < g->width * g->height; i++) {
		const unsigned char *px = img->data + (size_t)i * (size_t)bpp;
		unsigned a = bpp == 4 ? px[3] : 255;

		g->alpha[i] = (unsigned char)a;
		g->argb[i] = (uint32_t)a << 24 | (uint32_t)((px[0] * a + 127) / 255) << 16 |
			(uint32_t)((px[1] * a + 127) / 255) << 8 | (uint32_t)((px[2] * a + 127) / 255);
	}
	RReleaseImage(img);
	return g;
}

/*
 * The double quote (") drawn readable at text sizes (fontraster.c): in the
 * monospace fonts by default, in every font with WMStrongQuotesAll (wterm),
 * never with WMStrongQuotesOff. StrongQuotes in WMGLOBAL: YES (monospace),
 * All, NO.
 */
void WMSetStrongQuotes(WMScreen *scr, WMStrongQuotes which)
{
	scr->strongQuotes = (int)which;
}

static int markFlags(WMFont *font, unsigned cp)
{
	int which = font->screen ? font->screen->strongQuotes : WMStrongQuotesMonospace;

	if (cp != '"')	/* the double quote only: every other glyph as the font draws it */
		return 0;
	if (which == WMStrongQuotesAll || (which == WMStrongQuotesMonospace && font->mono))
		return W_RASTER_STRONG_MARK;
	return 0;
}

static W_Glyph *fileGlyph(W_FontFile *file, unsigned gid, int pixelSize, int flags)
{
	unsigned advance;
	const unsigned char *path = W_FontFileGlyphPath(file, gid, &advance);
	const unsigned char *png;
	W_ColorGlyphMetrics m;
	size_t length;

	if (path)
		return W_RasterizePath(path, W_FontFileUnitsPerEm(file), advance, pixelSize, flags);
	png = W_FontFileColorGlyph(file, gid, pixelSize, &length, &m);
	return png ? colorGlyph(png, length, &m, pixelSize) : NULL;
}

/*
 * The glyph for cp, in this order: the font itself; for the built-in
 * faces the other built-in family; any installed font that has it; the
 * replacement character.
 */
static W_Glyph *makeGlyph(WMFont *font, unsigned int cp)
{
	const W_OutlineGlyph *o;
	W_FontFile *other;
	unsigned gid;
	int flags = markFlags(font, cp);

	if (font->file) {
		gid = W_FontFileGlyphIndex(font->file, cp);
		if (gid)
			return fileGlyph(font->file, gid, font->pixelSize, flags);
	} else {
		const W_FaceData *face = font->face;

		if ((o = findOutline(face, cp)) == NULL) {
			face = findFace(strcmp(font->face->family, "mono") == 0 ? "sans" : "mono", font->face->style);
			o = face ? findOutline(face, cp) : NULL;
		}
		if (o)
			return W_RasterizeGlyph(face, o, font->pixelSize, flags);
	}
	if (cp >= 0x20 && (other = W_FallbackFont(cp, font->mono, &gid)) != NULL)
		return fileGlyph(other, gid, font->pixelSize, flags);
	if (font->file && (gid = W_FontFileGlyphIndex(font->file, 0xFFFD)) != 0)
		return fileGlyph(font->file, gid, font->pixelSize, 0);
	if ((o = findOutline(font->face, 0xFFFD)) != NULL || (o = findOutline(font->face, '?')) != NULL)
		return W_RasterizeGlyph(font->face, o, font->pixelSize, 0);
	return NULL;
}

W_FontFile *W_FontSourceFor(WMFont *font, unsigned int cp, unsigned *glyph)
{
	W_FontFile *other;

	*glyph = 0;
	if (font->file) {
		if ((*glyph = W_FontFileGlyphIndex(font->file, cp)) != 0)
			return font->file;
	} else if (findOutline(font->face, cp)) {
		return NULL;
	} else {
		const W_FaceData *face = findFace(strcmp(font->face->family, "mono") == 0 ? "sans" : "mono",
						  font->face->style);

		if (face && findOutline(face, cp))
			return NULL;
	}
	if (cp >= 0x20 && (other = W_FallbackFont(cp, font->mono, glyph)) != NULL)
		return other;
	*glyph = 0;
	return NULL;
}

static unsigned fileGlyphSlot(WMFont *font, unsigned serial, unsigned index, int flags)
{
	unsigned i = ((serial * 31u + index) * 2654435761u ^ (unsigned)flags) & (font->fileGlyphCap - 1);

	while (font->fileGlyphs[i].serial &&
	       (font->fileGlyphs[i].serial != serial || font->fileGlyphs[i].index != index ||
		font->fileGlyphs[i].flags != flags))
		i = (i + 1) & (font->fileGlyphCap - 1);
	return i;
}

const W_Glyph *W_FontFileGlyph(WMFont *font, W_FontFile *file, unsigned index, unsigned int cp)
{
	unsigned serial = W_FontFileSerial(file), i;
	int flags = cp ? markFlags(font, cp) : 0;
	W_Glyph *g;

	if (font->fileGlyphCap) {
		i = fileGlyphSlot(font, serial, index, flags);
		if (font->fileGlyphs[i].serial)
			return font->fileGlyphs[i].glyph;
	}
	g = fileGlyph(file, index, font->pixelSize, flags);
	if (g == NULL)
		return NULL;
	if ((font->fileGlyphCount + 1) * 4 > font->fileGlyphCap * 3) {
		struct W_FileGlyph *old = font->fileGlyphs;
		unsigned oldCap = font->fileGlyphCap, j;

		font->fileGlyphCap = oldCap ? oldCap * 2 : 256;
		font->fileGlyphs = wmalloc(sizeof(struct W_FileGlyph) * font->fileGlyphCap);
		for (j = 0; j < oldCap; j++)
			if (old[j].serial)
				font->fileGlyphs[fileGlyphSlot(font, old[j].serial, old[j].index, old[j].flags)] = old[j];
		wfree(old);
	}
	i = fileGlyphSlot(font, serial, index, flags);
	font->fileGlyphs[i].serial = serial;
	font->fileGlyphs[i].index = index;
	font->fileGlyphs[i].flags = flags;
	font->fileGlyphs[i].glyph = g;
	font->fileGlyphCount++;
	return g;
}

const W_Glyph *W_FontGlyph(WMFont *font, unsigned int cp)
{
	W_Glyph *g;
	unsigned i;

	if (font->glyphCap) {
		i = hashSlot(font, cp);
		if (font->glyphs[i])
			return font->glyphs[i];
	}
	g = makeGlyph(font, cp);
	if (g == NULL)
		return NULL;
	g->codepoint = cp;	/* cached under the code point asked for */
	if ((font->glyphCount + 1) * 4 > font->glyphCap * 3) {
		W_Glyph **old = font->glyphs;
		unsigned oldCap = font->glyphCap, j;

		font->glyphCap = oldCap ? oldCap * 2 : 256;
		font->glyphs = wmalloc(sizeof(W_Glyph *) * font->glyphCap);
		for (j = 0; j < oldCap; j++)
			if (old[j])
				font->glyphs[hashSlot(font, old[j]->codepoint)] = old[j];
		wfree(old);
	}
	font->glyphs[hashSlot(font, cp)] = g;
	font->glyphCount++;
	return g;
}

WMFont *W_ScaledFont(WMFont *font, double scale)
{
	int size;

	if (scale == 1.0 || scale <= 0)
		return font;
	if (font->scaled && font->scaledFor == scale)
		return font->scaled;
	size = (int)floor(font->pixelSize * scale + 0.5);
	WMReleaseFont(font->scaled);
	font->scaled = makeFont(font->screen, font->face, font->file, font->family, font->mono,
				size < 1 ? 1 : size, font->name, font->style);
	font->scaledFor = scale;
	return font->scaled;
}

Bool WMFontHasGlyph(WMFont *font, unsigned int codepoint)
{
	const W_FaceData *other;
	unsigned gid;

	if (font->file ? W_FontFileGlyphIndex(font->file, codepoint) != 0 : findOutline(font->face, codepoint) != NULL)
		return True;
	if (!font->file) {
		other = findFace(strcmp(font->face->family, "mono") == 0 ? "sans" : "mono", font->face->style);
		if (other && findOutline(other, codepoint))
			return True;
	}
	return codepoint >= 0x20 && W_FallbackFont(codepoint, font->mono, &gid) != NULL;
}

int WMWidthOfString(WMFont *font, const char *text, int length)
{
	if (text == NULL || font == NULL)
		return 0;
	return W_ShapedWidth(font, text, length);	/* as drawn: shaped, the controls of direction left out */
}

void WMGetScaleBaseFromSystemFont(WMScreen *scr, int *alphabetWidth, int *fontHeight)
{
	WMFont *font = WMDefaultSystemFont(scr);

	*alphabetWidth = WMWidthOfString(font, "abcdefghijklmnopqrstuvwxyz", 26);
	*fontHeight = (int)WMFontHeight(font);
	WMReleaseFont(font);
}

void WMSetWidgetDefaultFont(WMScreen *scr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(scr->normalFont);
	scr->normalFont = font;
	scr->ownNormalFont = True;
}

void WMSetWidgetDefaultBoldFont(WMScreen *scr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(scr->boldFont);
	scr->boldFont = font;
	scr->ownBoldFont = True;
}

WMFont *WMDefaultSystemFont(WMScreen *scr)
{
	return WMRetainFont(scr->normalFont);
}

WMFont *WMDefaultBoldSystemFont(WMScreen *scr)
{
	return WMRetainFont(scr->boldFont);
}

static WMFont *fontOfSize(WMScreen *scr, const char *family, const char *style, int size)
{
	char *name = wstrprintf("%s:pixelsize=%d%s", family, size, style);
	WMFont *font = WMCreateFont(scr, name);

	wfree(name);
	return font;
}

WMFont *WMSystemFontOfSize(WMScreen *scr, int size)
{
	return fontOfSize(scr, "Sans", "", size);
}

WMFont *WMBoldSystemFontOfSize(WMScreen *scr, int size)
{
	return fontOfSize(scr, "Sans", ":bold", size);
}

WMFont *WMMonospaceFontOfSize(WMScreen *scr, int size)
{
	return fontOfSize(scr, "Mono", "", size);
}

#define LARGE_EXTRA 5		/* pixels over the system font */

WMFont *WMDefaultLargeSystemFont(WMScreen *scr)
{
	return WMSystemFontOfSize(scr, scr->normalFont->pixelSize + LARGE_EXTRA);
}

static int compareNames(const void *a, const void *b)
{
	return strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

/* "Sans" and "Mono" (built in), then the installed families */
WMArray *WMGetAvailableFontFamilies(void)
{
	WMArray *list = WMCreateArray(64), *sys = W_SystemFontFamilies();
	int i;

	WMSortArray(sys, compareNames);
	WMAddToArray(list, "Sans");
	WMAddToArray(list, "Mono");
	for (i = 0; i < WMGetArrayItemCount(sys); i++)
		WMAddToArray(list, WMGetFromArray(sys, i));
	WMFreeArray(sys);
	return list;
}

WMArray *WMGetAvailableFontSizes(const char *family, WMFontStyle style)
{
	/* outlines: every size works; these are the usual choices */
	static const int sizes[] = { 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 36, 48, 64, 72 };
	WMArray *list = WMCreateArray(16);
	size_t i;

	/* an installed family lists sizes only for the styles it has */
	if (!isBuiltinName(family) && !W_SystemFamilyHasStyle(family, (int)style))
		return list;
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		WMAddToArray(list, (void *)(intptr_t)sizes[i]);
	return list;
}

static void releaseCachedFont(void *font)
{
	WMReleaseFont(font);
}

/*
 * The fonts of the widgets, as in WINGs: SystemFont, BoldSystemFont and
 * DefaultFontSize from WMGLOBAL (or the application domain), e.g.
 *   SystemFont = "Inter";  BoldSystemFont = "Inter:bold";  DefaultFontSize = 13;
 */
static int defaultFontSize(WMUserDefaults *ud)
{
	int size = ud && WMGetUDObjectForKey(ud, "DefaultFontSize") ? WMGetUDIntegerForKey(ud, "DefaultFontSize") : 12;

	return size < 6 || size > 96 ? 12 : size;
}

static char *configuredName(WMUserDefaults *ud, const char *key, const char *bold, int size)
{
	const char *family = ud ? WMGetUDStringForKey(ud, key) : NULL;

	if (family == NULL || *family == 0)
		family = "Sans";
	return strstr(family, "size=") ? wstrdup(family) :
		wstrprintf("%s%s:pixelsize=%d", family, bold && !strstr(family, "bold") ? bold : "", size);
}

static WMFont *configuredFont(WMScreen *scr, WMUserDefaults *ud, const char *key, const char *bold,
			      int size)
{
	char *name = configuredName(ud, key, bold, size);
	WMFont *font = WMCreateFont(scr, name);

	wfree(name);
	return font;
}

static WMStrongQuotes configuredQuotes(WMUserDefaults *ud)
{
	const char *q = ud ? WMGetUDStringForKey(ud, "StrongQuotes") : NULL;

	return q == NULL || *q == 0 ? WMStrongQuotesMonospace :
	       strcasecmp(q, "All") == 0 ? WMStrongQuotesAll :
	       (strcasecmp(q, "NO") == 0 || strcasecmp(q, "N") == 0) ? WMStrongQuotesOff :
	       WMStrongQuotesMonospace;
}

/* what the fonts of the screen are made from: when it changes they are made again */
static char *fontSettingsKey(WMUserDefaults *ud)
{
	static const char *const keys[] = { "SystemFont", "BoldSystemFont", "MonospaceFont", NULL };
	char *key = wstrprintf("%d %d %s", defaultFontSize(ud), (int)configuredQuotes(ud), WMGetLanguage());
	int i;

	for (i = 0; keys[i]; i++) {
		const char *v = ud ? WMGetUDStringForKey(ud, keys[i]) : NULL;
		char *more = wstrprintf("%s|%s", key, v ? v : "");

		wfree(key);
		key = more;
	}
	return key;
}

void W_InitFonts(WMScreen *scr)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	int size = defaultFontSize(ud);

	scr->fontCache = WMCreateHashTable(WMStringPointerHashCallbacks);
	scr->strongQuotes = (int)configuredQuotes(ud);
	wfree(scr->fontKey);
	scr->fontKey = fontSettingsKey(ud);
	scr->normalFont = configuredFont(scr, ud, "SystemFont", NULL, size);
	scr->boldFont = configuredFont(scr, ud, "BoldSystemFont", ":bold", size);
	if (scr->normalFont == NULL)
		scr->normalFont = WMCreateFont(scr, DEFAULT_FONT);
	if (scr->boldFont == NULL)
		scr->boldFont = WMCreateFont(scr, DEFAULT_BOLD_FONT);
}

/* what src resolved to, in place of what dst did: the widgets holding dst draw with it */
static void transplant(WMFont *dst, WMFont *src)
{
	unsigned i;

	for (i = 0; i < dst->glyphCap; i++)
		W_FreeGlyph(dst->glyphs[i]);
	wfree(dst->glyphs);
	freeFileGlyphs(dst);
	W_FreeShapeCache(dst->shapeCache);
	wfree(dst->family);
	wfree(dst->name);
	WMReleaseFont(dst->scaled);
	dst->face = src->face;
	dst->file = src->file;
	dst->family = src->family;
	dst->mono = src->mono;
	dst->pixelSize = src->pixelSize;
	dst->ascent = src->ascent;
	dst->descent = src->descent;
	dst->name = src->name;
	dst->style = src->style;
	dst->glyphs = src->glyphs;
	dst->glyphCap = src->glyphCap;
	dst->glyphCount = src->glyphCount;
	dst->fileGlyphs = src->fileGlyphs;
	dst->fileGlyphCap = src->fileGlyphCap;
	dst->fileGlyphCount = src->fileGlyphCount;
	dst->shapeCache = src->shapeCache;	/* its glyphs are the ones moved */
	dst->scaled = NULL;
	dst->scaledFor = 0;
	WMReleaseFont(src->scaled);
	wfree(src);
}

/*
 * WMGLOBAL changed (WPrefs saved it): when the fonts chosen there, their size or
 * the language (whose families the missing letters come from) are others, every
 * font of the screen is resolved again where it is, the objects the widgets hold
 * kept: SystemFont and BoldSystemFont take their new names. True when they were.
 */
Bool W_RefreshFonts(WMScreen *scr)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	char *key = fontSettingsKey(ud), *name;
	WMArray *all;
	WMHashEnumerator e;
	WMFont *font;
	int i, size = defaultFontSize(ud);

	if (scr->fontKey && strcmp(scr->fontKey, key) == 0) {
		wfree(key);
		return False;
	}
	wfree(scr->fontKey);
	scr->fontKey = key;
	W_ResetFallbackFonts();
	scr->strongQuotes = (int)configuredQuotes(ud);

	all = WMCreateArray(32);
	e = WMEnumerateHashTable(scr->fontCache);
	while ((font = WMNextHashEnumeratorItem(&e)) != NULL)
		WMAddToArray(all, font);
	if (WMCountInArray(all, scr->normalFont) == 0)
		WMAddToArray(all, scr->normalFont);
	if (WMCountInArray(all, scr->boldFont) == 0)
		WMAddToArray(all, scr->boldFont);
	WMFreeHashTable(scr->fontCache);
	scr->fontCache = WMCreateHashTable(WMStringPointerHashCallbacks);

	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		WMFont *fresh;

		font = WMGetFromArray(all, i);
		name = font == scr->normalFont && !scr->ownNormalFont ? configuredName(ud, "SystemFont", NULL, size) :
		       font == scr->boldFont && !scr->ownBoldFont ? configuredName(ud, "BoldSystemFont", ":bold", size) :
		       wstrdup(font->name);
		fresh = resolveFont(scr, name);
		wfree(name);
		if (fresh)
			transplant(font, fresh);
		else
			transplant(font, resolveFont(scr, DEFAULT_FONT));
	}
	/* cached again by their names; of two with one name now, the first */
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		font = WMGetFromArray(all, i);
		if (WMHashGet(scr->fontCache, font->name) == NULL)
			WMHashInsert(scr->fontCache, font->name, font);
		else if (font != scr->normalFont && font != scr->boldFont)
			WMReleaseFont(font);	/* the cache's reference: no longer cached */
	}
	WMFreeArray(all);
	return True;
}

void W_ReleaseFonts(WMScreen *scr)
{
	WMHashEnumerator e;
	WMFont *font;
	WMArray *all = WMCreateArrayWithDestructor(16, releaseCachedFont);

	WMReleaseFont(scr->normalFont);
	WMReleaseFont(scr->boldFont);
	scr->normalFont = scr->boldFont = NULL;
	e = WMEnumerateHashTable(scr->fontCache);
	while ((font = WMNextHashEnumeratorItem(&e)) != NULL)
		WMAddToArray(all, font);
	WMFreeHashTable(scr->fontCache);
	scr->fontCache = NULL;
	WMFreeArray(all);
	wfree(scr->fontKey);
	scr->fontKey = NULL;
}
