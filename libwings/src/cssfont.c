/*
 * cssfont.c -- the installed fonts a style sets its text in
 *
 * CSS Fonts 4, 5: the families of font-family in their order, each the
 * installed family of that name or, for a
 * generic family, the system's own: its monospace family for monospace
 * and ui-monospace, its interface family for the others; in each the
 * face nearest the weight and style asked. The first of them with a
 * glyph for a character sets it; when none has one, the system's
 * fallback fonts for that character (5.4, system font fallback). The
 * metrics a cascade asks of the first available font (Values 4, 6.1.1)
 * are read from it too. What is installed is the platform's to say
 * (webplatformP.h): this file only chooses among what it gives.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csslayoutP.h"

#include "webbaseP.h"

#include <string.h>
#include <strings.h>

/* the weight from which a bold face is the nearest (Fonts 4, 5.2: above 500, heavier first) */
#define BOLD_FROM 600
/* the characters whose advances ch and ic are (Values 4, 6.1.1) */
#define ZERO 0x30
#define WATER 0x6C34
#define SPACE 0x20
#define FAMILY_MAX 128

/* the generic families (Fonts 4, 4.2): mono those set in the monospace family */
static const struct {
	char name[16];
	int mono;
} generics[] = {
	{ "serif", 0 }, { "sans-serif", 0 }, { "monospace", 1 }, { "cursive", 0 }, { "fantasy", 0 },
	{ "system-ui", 0 }, { "ui-serif", 0 }, { "ui-sans-serif", 0 }, { "ui-monospace", 1 }, { "ui-rounded", 0 },
	{ "math", 0 }, { "emoji", 0 }, { "fangsong", 0 },
};

typedef struct {
	char *key;			/* the family as asked, lowercase, and the style flags */
	W_FontFile *file;		/* NULL: not installed */
	int mono;
} FamilyEntry;

typedef struct {
	W_FontFile *file;
	W_DocFont *font;
} FontEntry;

struct W_CSSFonts {
	const W_WebPlatform *platform;	/* where the installed fonts come from; NULL: none */
	FamilyEntry *families;
	int familyCount, familyCapacity;
	FontEntry *fonts;
	int fontCount, fontCapacity;
	/* the families last asked for (a style sets many characters in a row): their value and style flags */
	W_CSSValueList lastValue;
	int lastFlags, haveLast;
	W_FontFile **lastFiles;
	int lastCount, lastMono;
};

W_CSSFonts *W_NewCSSFonts(const W_WebPlatform *platform)
{
	W_CSSFonts *f = SX_Alloc(sizeof(W_CSSFonts));

	memset(f, 0, sizeof(*f));
	f->platform = platform;
	return f;
}

void W_FreeCSSFonts(W_CSSFonts *f)
{
	if (f == NULL)
		return;
	for (int i = 0; i < f->familyCount; i++)
		SX_Free(f->families[i].key);
	SX_Free(f->families);
	for (int i = 0; i < f->fontCount; i++)
		W_DocCloseFont(f->fonts[i].font);
	SX_Free(f->fonts);
	SX_Free(f->lastFiles);
	W_FreeCSSValues(&f->lastValue);
	SX_Free(f);
}

static W_DocFont *docFont(W_CSSFonts *f, W_FontFile *file)
{
	for (int i = 0; i < f->fontCount; i++)
		if (f->fonts[i].file == file)
			return f->fonts[i].font;
	if (f->fontCount == f->fontCapacity) {
		f->fontCapacity = f->fontCapacity ? f->fontCapacity * 2 : 8;
		f->fonts = SX_Realloc(f->fonts, sizeof(FontEntry) * f->fontCapacity);
	}
	f->fonts[f->fontCount].file = file;
	f->fonts[f->fontCount].font = W_DocUseFontFile(file);
	return f->fonts[f->fontCount++].font;
}

/* an installed family's face for the style flags, remembered */
static W_FontFile *familyFile(W_CSSFonts *f, const char *family, int style, int *mono)
{
	char key[FAMILY_MAX + 4];
	int isMono = 0;
	W_FontFile *file;
	size_t n = strlen(family);

	if (n >= FAMILY_MAX)
		return NULL;
	for (size_t i = 0; i < n; i++)
		key[i] = (char)((family[i] >= 'A' && family[i] <= 'Z') ? family[i] - 'A' + 'a' : family[i]);
	key[n] = '\n';
	key[n + 1] = (char)('0' + style);
	key[n + 2] = 0;
	for (int i = 0; i < f->familyCount; i++)
		if (strcmp(f->families[i].key, key) == 0) {
			*mono = f->families[i].mono;
			return f->families[i].file;
		}
	file = f->platform && f->platform->findFont ? f->platform->findFont(f->platform->data, family, style, &isMono) : NULL;
	if (f->familyCount == f->familyCapacity) {
		f->familyCapacity = f->familyCapacity ? f->familyCapacity * 2 : 8;
		f->families = SX_Realloc(f->families, sizeof(FamilyEntry) * f->familyCapacity);
	}
	f->families[f->familyCount].key = SX_Strdup(key);
	f->families[f->familyCount].file = file;
	f->families[f->familyCount].mono = isMono;
	f->familyCount++;
	*mono = isMono;
	return file;
}

/* the installed family a generic family stands for (the monospace one or the interface one), NULL: none */
static const char *genericFamily(W_CSSFonts *f, int mono)
{
	return f->platform && f->platform->genericFamily ? f->platform->genericFamily(f->platform->data, mono) : NULL;
}

/* the style flags of the font properties: bold from a weight of 600, italic or oblique */
static int styleFlags(const W_CSSStyle *style)
{
	const W_CSSValueList *weight = W_CSSLayoutValue(style, W_CSSP_FontWeight);
	const char *slant = W_CSSLayoutIdent(style, W_CSSP_FontStyle);
	int flags = 0;

	for (int i = 0; i < weight->count; i++)
		if (weight->items[i].type == W_CSSNumber && weight->items[i].number >= BOLD_FROM)
			flags |= W_FONT_BOLD;
	if (slant == NULL || strcasecmp(slant, "normal") != 0) {
		const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_FontStyle);

		for (int i = 0; i < v->count; i++)
			if (v->items[i].type == W_CSSIdent
			    && (strcasecmp(v->items[i].text, "italic") == 0 || strcasecmp(v->items[i].text, "oblique") == 0))
				flags |= W_FONT_ITALIC;
	}
	return flags;
}

static void addFile(W_CSSFonts *f, W_FontFile *file, int mono, int first)
{
	if (file == NULL)
		return;
	for (int i = 0; i < f->lastCount; i++)
		if (f->lastFiles[i] == file)
			return;
	f->lastFiles = SX_Realloc(f->lastFiles, sizeof(W_FontFile *) * (f->lastCount + 1));
	f->lastFiles[f->lastCount++] = file;
	if (first)
		f->lastMono = mono;
}

/* the same font-family value: its idents and strings, in the same places */
static int sameValue(const W_CSSValueList *a, const W_CSSValueList *b)
{
	if (a->count != b->count)
		return 0;
	for (int i = 0; i < a->count; i++) {
		const W_CSSValue *x = &a->items[i], *y = &b->items[i];

		if (x->type != y->type || (x->text == NULL) != (y->text == NULL) || (x->text && strcmp(x->text, y->text) != 0))
			return 0;
	}
	return 1;
}

/* the faces of a style's families, in order (the last style's kept) */
static void resolveFamilies(W_CSSFonts *f, const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_FontFamily);
	int flags = styleFlags(style), any = 0;
	char family[FAMILY_MAX];
	size_t length = 0;
	int generic = -1, parts = 0;

	if (f->haveLast && f->lastFlags == flags && sameValue(&f->lastValue, v))
		return;
	W_FreeCSSValues(&f->lastValue);
	for (int i = 0; i < v->count; i++) {
		if (f->lastValue.count == f->lastValue.capacity) {
			f->lastValue.capacity = f->lastValue.capacity ? f->lastValue.capacity * 2 : 8;
			f->lastValue.items = SX_Realloc(f->lastValue.items, sizeof(W_CSSValue) * f->lastValue.capacity);
		}
		W_CopyCSSValue(&f->lastValue.items[f->lastValue.count++], &v->items[i]);
	}
	f->lastFlags = flags;
	f->haveLast = 1;
	f->lastCount = 0;
	f->lastMono = 0;
	family[0] = 0;
	for (int i = 0; i <= v->count; i++) {
		const W_CSSValue *one = i < v->count ? &v->items[i] : NULL;

		if (one == NULL || one->type == W_CSSComma) {
			/* a family ends: generic when it is one unquoted keyword */
			const char *name = family;
			int mono = 0;

			while (length > 0 && family[length - 1] == ' ')
				family[--length] = 0;
			if (parts != 1)
				generic = -1;
			if (generic >= 0) {
				mono = generics[generic].mono;
				name = genericFamily(f, mono);
			}
			if (name && name[0]) {
				int isMono;
				W_FontFile *file = familyFile(f, name, flags, &isMono);

				addFile(f, file, generic >= 0 ? mono : isMono, !any);
				any |= file != NULL;
			}
			length = 0;
			family[0] = 0;
			generic = -1;
			parts = 0;
			continue;
		}
		if (one->type == W_CSSWhitespace) {
			if (length > 0 && length + 1 < sizeof(family))
				family[length++] = ' ', family[length] = 0;
			continue;
		}
		if (one->type == W_CSSIdent || one->type == W_CSSString) {
			size_t n = strlen(one->text);

			/* a family of one ident may be a generic one; quoted, it never is */
			if (parts++ == 0 && one->type == W_CSSIdent)
				for (size_t g = 0; g < sizeof(generics) / sizeof(generics[0]); g++)
					if (strcasecmp(one->text, generics[g].name) == 0)
						generic = (int)g;
			if (length + n < sizeof(family)) {
				memcpy(family + length, one->text, n + 1);
				length += n;
			}
		}
	}
	if (f->lastCount == 0) {
		/* none installed: the system's interface family */
		const char *name = genericFamily(f, 0);
		int mono;

		if (name)
			addFile(f, familyFile(f, name, flags, &mono), mono, 1);
	}
}

W_DocFont *W_CSSFontFor(void *data, const W_CSSStyle *style, unsigned cp, unsigned *glyph)
{
	W_CSSFonts *f = data;
	W_FontFile *file;

	resolveFamilies(f, style);
	for (int i = 0; i < f->lastCount; i++) {
		unsigned g = W_FontFileGlyphIndex(f->lastFiles[i], cp);

		if (g) {
			*glyph = g;
			return docFont(f, f->lastFiles[i]);
		}
	}
	file = f->platform && f->platform->fallbackFont
	       ? f->platform->fallbackFont(f->platform->data, cp, f->lastMono, glyph) : NULL;
	if (file)
		return docFont(f, file);
	/* none has it: the first family's missing glyph */
	if (f->lastCount > 0) {
		*glyph = 0;
		return docFont(f, f->lastFiles[0]);
	}
	return NULL;
}

int W_CSSFontMetrics(void *data, const W_CSSStyle *style, double metrics[5])
{
	W_CSSFonts *f = data;
	unsigned glyph;
	W_DocFont *font = W_CSSFontFor(f, style, SPACE, &glyph);
	W_FontFile *file;
	W_FontTypography t;
	double em, ascent, descent, advance;

	if (font == NULL)
		return 0;
	file = W_DocFontFile(font);
	em = W_FontFileUnitsPerEm(file);
	if (em <= 0)
		return 0;
	W_FontFileTypography(file, &t);
	W_DocFontMetrics(font, &ascent, &descent);
	metrics[0] = t.xHeight / em;
	metrics[1] = t.capHeight / em;
	metrics[2] = (glyph = W_FontFileGlyphIndex(file, ZERO)) && W_DocFontGlyph(font, glyph, &advance) ? advance : 0;
	metrics[3] = (glyph = W_FontFileGlyphIndex(file, WATER)) && W_DocFontGlyph(font, glyph, &advance) ? advance : 0;
	metrics[4] = ascent - descent + t.lineGap / em;
	return 1;
}
