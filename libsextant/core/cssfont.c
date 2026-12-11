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
 * (SXPlatform.h): this file only chooses among what it gives.
 *
 * A family a @font-face of the cascade names (Fonts 4, 4) is the
 * document's own, ahead of an installed one of that name: of its faces
 * those of the nearest style and weight (5.2: italic before normal for
 * italic; for a weight, the side the algorithm says first), each loaded
 * the first time a character in its unicode-range needs it, from the
 * first entry of its src that gives a font: local() an installed face,
 * url() of a format the engine reads (TrueType, OpenType; WOFF unpacked
 * by woff.c; WOFF 2 by woff2.c when the platform decodes Brotli), opened
 * by the platform (openFont). A
 * face whose file has not come (a platform that loads in the background)
 * is skipped by this layout: the next one asks again.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "cssfontP.h"
#include "csslayoutP.h"

#include "webbaseP.h"
#include "urlP.h"
#include "woffP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the weight from which a bold face is the nearest (Fonts 4, 5.2: above 500, heavier first) */
#define BOLD_FROM 600
/* the characters whose advances ch and ic are (Values 4, 6.1.1) */
#define ZERO 0x30
#define WATER 0x6C34
#define SPACE 0x20
#define FAMILY_MAX 128
/* font-weight: normal and bold (Fonts 4, 2.2), a face's weight without the descriptor normal */
#define WEIGHT_NORMAL 400
#define WEIGHT_BOLD 700
/* a weight asked for between these looks heavier first, up to the second, when it is missing (5.2) */
#define WEIGHT_MIDDLE_LOW 400
#define WEIGHT_MIDDLE_HIGH 500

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
	SXFont *font;			/* the platform's; NULL: not installed */
	int mono;
} FamilyEntry;

/* a face of a @font-face rule: its family, the weights and style it is for, its characters, where it is */
typedef struct {
	char *family;			/* lowercase */
	double weightMin, weightMax;
	int italic;			/* italic or oblique */
	unsigned (*ranges)[2];		/* unicode-range: the code points it is for, inclusive; none: all */
	int rangeCount;
	const W_CSSValueList *src;
	SXFont *font;			/* loaded: the platform's, closed with these fonts unless local */
	int tried;			/* its src gone through: font, or none this layout */
	int local;			/* the font is an installed one (local()) */
	int weightAuto;		/* font-weight auto (or none given): the font's own weights */
	/* a variable font: its instances at the weights asked (closed with these fonts); fixed: it has no axes */
	struct Instance {
		double weight;
		SXFont *font;
	} *instances;
	int instanceCount, fixed;
} WebFace;

/* a font a style's text is set in: an installed one, or a face loaded when a character needs it */
typedef struct {
	SXFont *font;
	WebFace *face;
} Slot;

struct W_CSSFonts {
	const SXPlatform *platform;	/* where the installed fonts come from; NULL: none */
	W_CSSCascade *cascade;		/* whose @font-face rules give the document's faces; NULL: none */
	FamilyEntry *families;
	int familyCount, familyCapacity;
	WebFace *faces;
	int faceCount, facesRead;
	/* the families last asked for (a style sets many characters in a row): their value, flags and weight */
	W_CSSValueList lastValue;
	int lastFlags, haveLast;
	double lastWeight;
	Slot *lastFonts;
	int lastCount, lastMono;
};

W_CSSFonts *W_NewCSSFonts(const SXPlatform *platform, W_CSSCascade *cascade)
{
	W_CSSFonts *f = SX_Alloc(sizeof(W_CSSFonts));

	memset(f, 0, sizeof(*f));
	f->platform = platform;
	f->cascade = cascade;
	return f;
}

void W_FreeCSSFonts(W_CSSFonts *f)
{
	if (f == NULL)
		return;
	for (int i = 0; i < f->familyCount; i++)
		SX_Free(f->families[i].key);
	for (int i = 0; i < f->faceCount; i++) {
		WebFace *w = &f->faces[i];

		for (int k = 0; k < w->instanceCount && f->platform && f->platform->closeFont; k++)
			f->platform->closeFont(f->platform->data, w->instances[k].font);
		SX_Free(w->instances);
		if (w->font && !w->local && f->platform && f->platform->closeFont)
			f->platform->closeFont(f->platform->data, w->font);
		SX_Free(w->family);
		SX_Free(w->ranges);
	}
	SX_Free(f->faces);
	SX_Free(f->families);
	SX_Free(f->lastFonts);
	W_FreeCSSValues(&f->lastValue);
	SX_Free(f);
}

/* an installed family's face for the style flags, remembered */
static SXFont *familyFont(W_CSSFonts *f, const char *family, int style, int *mono)
{
	char key[FAMILY_MAX + 4];
	int isMono = 0;
	SXFont *font;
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
			return f->families[i].font;
		}
	font = f->platform && f->platform->findFont ? f->platform->findFont(f->platform->data, family, style, &isMono) : NULL;
	if (f->familyCount == f->familyCapacity) {
		f->familyCapacity = f->familyCapacity ? f->familyCapacity * 2 : 8;
		f->families = SX_Realloc(f->families, sizeof(FamilyEntry) * f->familyCapacity);
	}
	f->families[f->familyCount].key = SX_Strdup(key);
	f->families[f->familyCount].font = font;
	f->families[f->familyCount].mono = isMono;
	f->familyCount++;
	*mono = isMono;
	return font;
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
			flags |= SXFontBold;
	if (slant == NULL || strcasecmp(slant, "normal") != 0) {
		const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_FontStyle);

		for (int i = 0; i < v->count; i++)
			if (v->items[i].type == W_CSSIdent
			    && (strcasecmp(v->items[i].text, "italic") == 0 || strcasecmp(v->items[i].text, "oblique") == 0))
				flags |= SXFontItalic;
	}
	return flags;
}

/* ------------------------------------------------------------------ */
/* The document's faces (@font-face)                                  */
/* ------------------------------------------------------------------ */

static const W_CSSValueList *descriptor(const W_CSSAtRuleBlock *b, const char *name)
{
	for (int i = 0; i < b->count; i++)
		if (strcasecmp(b->descriptors[i].name, name) == 0)
			return &b->descriptors[i].value;
	return NULL;
}

/* a family name: a string, or idents joined by single spaces; lowercase into out (empty when it is too long) */
static void familyName(const W_CSSValueList *v, char *out, size_t size)
{
	size_t n = 0;

	out[0] = 0;
	for (int i = 0; i < v->count; i++) {
		const W_CSSValue *x = &v->items[i];
		size_t length;

		if (x->type != W_CSSIdent && x->type != W_CSSString)
			continue;
		length = strlen(x->text);
		if (n + length + 2 > size) {
			out[0] = 0;
			return;
		}
		if (n > 0)
			out[n++] = ' ';
		for (size_t k = 0; k < length; k++)
			out[n++] = (char)((x->text[k] >= 'A' && x->text[k] <= 'Z') ? x->text[k] - 'A' + 'a' : x->text[k]);
		out[n] = 0;
	}
}

/* a face's font-weight descriptor: normal, bold, a weight, or two (a variable face's range) */
static void faceWeights(const W_CSSValueList *v, double *min, double *max, int *any)
{
	int numbers = 0;

	*min = *max = WEIGHT_NORMAL;
	*any = v == NULL || v->count == 0;
	for (int i = 0; v && i < v->count; i++) {
		const W_CSSValue *x = &v->items[i];
		if (x->type == W_CSSIdent && strcasecmp(x->text, "auto") == 0)
			*any = 1;
		double w = x->type == W_CSSNumber ? x->number
			   : x->type == W_CSSIdent && strcasecmp(x->text, "bold") == 0 ? WEIGHT_BOLD
			   : x->type == W_CSSIdent && strcasecmp(x->text, "normal") == 0 ? WEIGHT_NORMAL : -1;

		if (w < 0)
			continue;
		if (numbers++ == 0)
			*min = *max = w;
		else if (w < *min)
			*min = w;
		else
			*max = w;
	}
}

/* the faces the cascade's @font-face rules give, read once */
static void readFaces(W_CSSFonts *f)
{
	const W_CSSAtRuleBlock **blocks = NULL;
	int count;

	f->facesRead = 1;
	if (f->cascade == NULL)
		return;
	count = W_CSSCascadeAtRules(f->cascade, "font-face", &blocks);
	f->faces = SX_Alloc(sizeof(WebFace) * (size_t)(count > 0 ? count : 1));
	for (int i = 0; i < count; i++) {
		const W_CSSValueList *family = descriptor(blocks[i], "font-family"), *src = descriptor(blocks[i], "src");
		const W_CSSValueList *style = descriptor(blocks[i], "font-style");
		const W_CSSValueList *range = descriptor(blocks[i], "unicode-range");
		char name[FAMILY_MAX];
		WebFace *w;

		if (family == NULL || src == NULL)
			continue;
		familyName(family, name, sizeof(name));
		if (name[0] == 0)
			continue;
		w = &f->faces[f->faceCount++];
		memset(w, 0, sizeof(*w));
		w->family = SX_Strdup(name);
		w->src = src;
		faceWeights(descriptor(blocks[i], "font-weight"), &w->weightMin, &w->weightMax, &w->weightAuto);
		for (int k = 0; style && k < style->count; k++)
			if (style->items[k].type == W_CSSIdent && (strcasecmp(style->items[k].text, "italic") == 0
								   || strcasecmp(style->items[k].text, "oblique") == 0))
				w->italic = 1;
		for (int k = 0; range && k < range->count; k++) {
			if (range->items[k].type != W_CSSUnicodeRange)
				continue;
			w->ranges = SX_Realloc(w->ranges, sizeof(*w->ranges) * (size_t)(w->rangeCount + 1));
			w->ranges[w->rangeCount][0] = range->items[k].rangeStart;
			w->ranges[w->rangeCount][1] = range->items[k].rangeEnd;
			w->rangeCount++;
		}
	}
	SX_Free(blocks);
}

/*
 * How far a face is from the weight asked (Fonts 4, 5.2): 0 inside its
 * range; else by the order the algorithm looks: between 400 and 500 the
 * heavier ones up to 500, then the lighter, then the heavier past 500;
 * below 400 the lighter first; above 500 the heavier first.
 */
static double weightDistance(const WebFace *w, double weight)
{
	double up = w->weightMin - weight, down = weight - w->weightMax;

	if (weight >= w->weightMin && weight <= w->weightMax)
		return 0;
	if (weight >= WEIGHT_MIDDLE_LOW && weight <= WEIGHT_MIDDLE_HIGH) {
		if (up > 0 && w->weightMin <= WEIGHT_MIDDLE_HIGH)
			return up;
		return down > 0 ? WEIGHT_BOLD * 2 + down : WEIGHT_BOLD * 4 + up;
	}
	if (weight < WEIGHT_MIDDLE_LOW)
		return down > 0 ? down : WEIGHT_BOLD * 2 + up;
	return up > 0 ? up : WEIGHT_BOLD * 2 + down;
}

static void addSlot(W_CSSFonts *f, SXFont *font, WebFace *face, int mono, int first)
{
	if (font == NULL && face == NULL)
		return;
	for (int i = 0; i < f->lastCount; i++)
		if (f->lastFonts[i].font == font && f->lastFonts[i].face == face)
			return;
	f->lastFonts = SX_Realloc(f->lastFonts, sizeof(Slot) * (size_t)(f->lastCount + 1));
	f->lastFonts[f->lastCount].font = font;
	f->lastFonts[f->lastCount].face = face;
	f->lastCount++;
	if (first)
		f->lastMono = mono;
}

static void addFont(W_CSSFonts *f, SXFont *font, int mono, int first)
{
	addSlot(f, font, NULL, mono, first);
}

/* the faces of a family (lowercase) nearest the style and weight asked: all of those (their unicode-ranges split
 * the characters); 0 when the document has no face of that family */
static int addFaces(W_CSSFonts *f, const char *family, int italic, double weight, int first)
{
	const WebFace *best = NULL;
	double bestKey = 0;
	int added = 0;

	if (!f->facesRead)
		readFaces(f);
	for (int i = 0; i < f->faceCount; i++) {
		const WebFace *w = &f->faces[i];
		/* the style first (italic asked: italic, then normal; normal asked: normal, then italic), then the weight */
		double key = (w->italic != italic) * WEIGHT_BOLD * 8 + weightDistance(w, weight);

		if (strcmp(w->family, family) != 0)
			continue;
		if (best == NULL || key < bestKey)
			best = w, bestKey = key;
	}
	if (best == NULL)
		return 0;
	for (int i = 0; i < f->faceCount; i++) {
		WebFace *w = &f->faces[i];

		if (strcmp(w->family, family) == 0 && w->italic == best->italic && w->weightMin == best->weightMin
		    && w->weightMax == best->weightMax) {
			addSlot(f, NULL, w, 0, first && added == 0);
			added++;
		}
	}
	return added;
}

/* whether a face is for a character (its unicode-range) */
static int faceHas(const WebFace *w, unsigned cp)
{
	if (w->rangeCount == 0)
		return 1;
	for (int i = 0; i < w->rangeCount; i++)
		if (cp >= w->ranges[i][0] && cp <= w->ranges[i][1])
			return 1;
	return 0;
}

/* a format() the engine reads: TrueType, OpenType, WOFF, and WOFF 2 when the platform decodes Brotli (Fonts 4, 4.3.1);
 * none named: try the file */
static int readableFormat(const SXPlatform *platform, const W_CSSValue *format)
{
	static const char *const readable[] = { "truetype", "opentype", "woff", "truetype-variations",
		"opentype-variations", "woff-variations" };
	static const char *const brotli[] = { "woff2", "woff2-variations" };

	for (int i = 0; i < format->values.count; i++) {
		const W_CSSValue *x = &format->values.items[i];

		if (x->type != W_CSSString && x->type != W_CSSIdent)
			continue;
		for (size_t k = 0; k < sizeof(readable) / sizeof(readable[0]); k++)
			if (strcasecmp(x->text, readable[k]) == 0)
				return 1;
		for (size_t k = 0; platform->brotliDecode && k < sizeof(brotli) / sizeof(brotli[0]); k++)
			if (strcasecmp(x->text, brotli[k]) == 0)
				return 1;
	}
	return 0;
}

/* the font of a font file's bytes (freed, or given back to the platform when its load gave them: loaded): sfnt as it
 * is, WOFF and WOFF 2 unpacked; NULL when not one */
static SXFont *openFontBytes(W_CSSFonts *f, unsigned char *bytes, size_t size, int loaded)
{
	SXFont *font = NULL;

	switch (W_FontKindOf(bytes, size)) {
	case W_FontSFNT:
		font = f->platform->openFont(f->platform->data, bytes, size);
		break;
	case W_FontWOFF: {
		size_t length = 0;
		unsigned char *sfnt = W_UnpackWOFF(f->platform, bytes, size, &length);

		if (sfnt)
			font = f->platform->openFont(f->platform->data, sfnt, length);
		SX_Free(sfnt);
		break;
	}
	case W_FontWOFF2: {
		size_t length = 0;
		unsigned char *sfnt = W_UnpackWOFF2(f->platform, bytes, size, &length);

		if (sfnt)
			font = f->platform->openFont(f->platform->data, sfnt, length);
		SX_Free(sfnt);
		break;
	}
	default:
		break;
	}
	W_ReleaseLoaded(f->platform, bytes, loaded);
	return font;
}

/* a face's font from the first entry of its src that gives one (Fonts 4, 4.3); NULL when none does now */
static SXFont *loadFace(W_CSSFonts *f, WebFace *w)
{
	const W_CSSValueList *src = w->src;

	if (w->tried)
		return w->font;
	w->tried = 1;
	if (f->platform == NULL)
		return NULL;
	for (int i = 0; i < src->count && w->font == NULL; i++) {
		const W_CSSValue *where = NULL, *format = NULL;
		int tech = 0, local = 0;
		const char *url = NULL;

		/* one entry: to its comma */
		for (; i < src->count && src->items[i].type != W_CSSComma; i++) {
			const W_CSSValue *x = &src->items[i];

			if (x->type == W_CSSURL)
				where = x, url = x->text;
			else if (x->type == W_CSSFunction && strcasecmp(x->text, "url") == 0)
				where = x;
			else if (x->type == W_CSSFunction && strcasecmp(x->text, "local") == 0)
				where = x, local = 1;
			else if (x->type == W_CSSFunction && strcasecmp(x->text, "format") == 0)
				format = x;
			else if (x->type == W_CSSFunction && strcasecmp(x->text, "tech") == 0)
				tech = 1;
		}
		if (where == NULL || tech)
			continue;
		if (local) {
			/* an installed face of that full name (or family) */
			char name[FAMILY_MAX];
			int mono;

			familyName(&where->values, name, sizeof(name));
			if (name[0] && f->platform->findFont
			    && (w->font = f->platform->findFont(f->platform->data, name, 0, &mono)) != NULL)
				w->local = 1;
			continue;
		}
		if ((format && !readableFormat(f->platform, format)) || f->platform->openFont == NULL)
			continue;
		for (int k = 0; url == NULL && k < where->values.count; k++)
			if (where->values.items[k].type == W_CSSString)
				url = where->values.items[k].text;
		if (url && *url) {
			size_t size = 0;
			unsigned char *bytes = W_ReadDataURL(url, &size, NULL);
			int loaded = 0;

			if (bytes == NULL && f->platform->load && strncasecmp(url, "data:", 5) != 0)
				loaded = (bytes = f->platform->load(f->platform->data, url, &size)) != NULL;
			if (bytes)
				w->font = openFontBytes(f, bytes, size, loaded);
			else if (f->platform->loading && f->platform->loading(f->platform->data, url))
				break;	/* coming: the next layout has it, the entries after it not asked for */
		}
	}
	return w->font;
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
/* the weight asked (font-weight computes to a number) */
static double weightOf(const W_CSSStyle *style)
{
	const W_CSSValueList *weight = W_CSSLayoutValue(style, W_CSSP_FontWeight);

	for (int i = 0; i < weight->count; i++)
		if (weight->items[i].type == W_CSSNumber)
			return weight->items[i].number;
	return WEIGHT_NORMAL;
}

static void resolveFamilies(W_CSSFonts *f, const W_CSSStyle *style)
{
	const W_CSSValueList *v = W_CSSLayoutValue(style, W_CSSP_FontFamily);
	int flags = styleFlags(style), any = 0, installed = 0;
	double weight = weightOf(style);
	char family[FAMILY_MAX];
	size_t length = 0;
	int generic = -1, parts = 0;

	if (f->haveLast && f->lastFlags == flags && f->lastWeight == weight && sameValue(&f->lastValue, v))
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
	f->lastWeight = weight;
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
			if (generic < 0 && name[0]) {
				/* the document's own faces of that family first (Fonts 4, 5.1) */
				char lower[FAMILY_MAX];
				size_t k;

				for (k = 0; name[k]; k++)
					lower[k] = (char)((name[k] >= 'A' && name[k] <= 'Z') ? name[k] - 'A' + 'a' : name[k]);
				lower[k] = 0;
				if (addFaces(f, lower, (flags & SXFontItalic) != 0, weight, !any)) {
					any = 1;
					name = NULL;
				}
			}
			if (name && name[0]) {
				int isMono;
				SXFont *font = familyFont(f, name, flags, &isMono);

				addFont(f, font, generic >= 0 ? mono : isMono, !any);
				any |= font != NULL;
				installed |= font != NULL;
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
	if (!installed) {
		/* none installed (the document's faces may not load): the system's interface family after them */
		const char *name = genericFamily(f, 0);
		int mono;

		if (name)
			addFont(f, familyFont(f, name, flags, &mono), mono, f->lastCount == 0);
	}
}

/*
 * A face's font at the weight asked: a variable font at that weight, held
 * within the face's font-weight range (Fonts 4, 4.4 and 5.1), as its
 * instance (made the first time, kept); the font itself when it does not
 * vary
 */
static SXFont *faceFont(W_CSSFonts *f, WebFace *w, double weight)
{
	SXFont *font = loadFace(f, w), *instance;
	SXFontVariation wght = { { 'w', 'g', 'h', 't' }, 0 };

	if (font == NULL || w->fixed || font->ops->instance == NULL)
		return font;
	wght.value = w->weightAuto ? weight : fmin(fmax(weight, w->weightMin), w->weightMax);
	for (int i = 0; i < w->instanceCount; i++)
		if (w->instances[i].weight == wght.value)
			return w->instances[i].font;
	if ((instance = font->ops->instance(font, &wght, 1)) == NULL) {
		w->fixed = 1;
		return font;
	}
	w->instances = SX_Realloc(w->instances, sizeof(*w->instances) * (size_t)(w->instanceCount + 1));
	w->instances[w->instanceCount].weight = wght.value;
	w->instances[w->instanceCount++].font = instance;
	return instance;
}

/* the font of a slot for a character: an installed one, or a face for it loaded now; NULL none */
static SXFont *slotFont(W_CSSFonts *f, Slot *slot, unsigned cp)
{
	if (slot->face == NULL)
		return slot->font;
	return faceHas(slot->face, cp) ? faceFont(f, slot->face, f->lastWeight) : NULL;
}

SXFont *W_CSSFontFor(W_CSSFonts *f, const W_CSSStyle *style, unsigned cp, unsigned *glyph)
{
	SXFont *font;

	resolveFamilies(f, style);
	for (int i = 0; i < f->lastCount; i++) {
		unsigned g;

		font = slotFont(f, &f->lastFonts[i], cp);
		if (font && (g = SXFontGlyphIndex(font, cp)) != 0) {
			*glyph = g;
			return font;
		}
	}
	font = f->platform && f->platform->fallbackFont
	       ? f->platform->fallbackFont(f->platform->data, cp, f->lastMono, glyph) : NULL;
	if (font)
		return font;
	/* none has it: the first family's missing glyph */
	*glyph = 0;
	for (int i = 0; i < f->lastCount; i++)
		if ((font = f->lastFonts[i].face ? f->lastFonts[i].face->font : f->lastFonts[i].font) != NULL)
			return font;
	return NULL;
}

int W_CSSFontMetrics(W_CSSFonts *f, const W_CSSStyle *style, double metrics[5])
{
	unsigned glyph;
	SXFont *font = W_CSSFontFor(f, style, SPACE, &glyph);
	SXFontMetrics t;
	double advance;

	if (font == NULL)
		return 0;
	SXGetFontMetrics(font, &t);
	metrics[0] = t.xHeight;
	metrics[1] = t.capHeight;
	metrics[2] = (glyph = SXFontGlyphIndex(font, ZERO)) && SXFontGlyph(font, glyph, &advance) ? advance : 0;
	metrics[3] = (glyph = SXFontGlyphIndex(font, WATER)) && SXFontGlyph(font, glyph, &advance) ? advance : 0;
	metrics[4] = t.ascent - t.descent + t.lineGap;
	return 1;
}
