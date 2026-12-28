/*
 * shape.c -- a line of text as the glyphs drawn
 *
 * The text is cut into runs that one font file can shape: the same
 * bidirectional level (bidi.c), the same script (Unicode's Script, the
 * common and inherited characters taking the script around them) and the
 * same font (the font's own file, or the installed one it falls back to
 * for a character it lacks, chosen per grapheme cluster so that a mark
 * stays with its letter). A run of a font file goes through its GSUB
 * (otlayout.c), the letters of a joining script (Arabic, Syriac, N'Ko...)
 * first given their forms by Unicode's joining rules; a run of a built-in
 * face is drawn character by character. The runs are then put in the
 * order drawn (UAX #9's L2), those from right to left reversed.
 *
 * Each glyph keeps the bytes it stands for, a ligature those of all its
 * characters: the caret stops at the grapheme clusters inside it, its
 * width shared among them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "shape.h"
#include "bidi.h"
#include <WINGs/WFontFile.h>

#include <string.h>

typedef struct {
	unsigned cp;	/* tabs as spaces, mirrored from right to left */
	int off, len;
	unsigned char level;
	Bool removed;	/* a control of direction: no glyph */
	int script;	/* resolved: index in W_Scripts */
	W_FontFile *file;	/* the font file that draws it; NULL: a built-in face (W_FontGlyph) */
	unsigned glyph;	/* its glyph in file (0: none, an ignorable left out) */
} Char;

typedef struct {
	int first, last;	/* chars */
	unsigned char level;
	W_ShapedGlyph *glyphs;	/* in the order of the text */
	int *attachTo;	/* a mark: the glyph of the run it is on (GPOS), -1 none */
	int *dx, *dy;	/* from that glyph's origin, in pixels */
	int count, cap;
} Run;

#define DIRECT_CODE_POINTS 0x800	/* the scripts of most text: looked up once, then read */

static const W_ShapingRange *searchRange(unsigned cp)
{
	int lo = 0, hi = W_ShapingRangeCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (cp < W_ShapingRanges[mid].lo)
			hi = mid - 1;
		else if (cp > W_ShapingRanges[mid].hi)
			lo = mid + 1;
		else
			return &W_ShapingRanges[mid];
	}
	return NULL;
}

static const W_ShapingRange *rangeOf(unsigned cp)
{
	static const W_ShapingRange *direct[DIRECT_CODE_POINTS];
	static Bool filled;

	if (cp >= DIRECT_CODE_POINTS)
		return searchRange(cp);
	if (!filled) {
		for (unsigned c = 0; c < DIRECT_CODE_POINTS; c++)
			direct[c] = searchRange(c);
		filled = True;
	}
	return direct[cp];
}

static int scriptNamed(const char *code)
{
	int i;

	for (i = 0; i < W_ScriptCount; i++)
		if (strcmp(W_Scripts[i].code, code) == 0)
			return i;
	return 0;
}

/* Common (Zyyy), Inherited (Zinh) and Unknown (Zzzz, 0): no script of their own */
static Bool hasOwnScript(int script)
{
	static int common = -1, inherited = -1;

	if (common < 0) {
		common = scriptNamed("Zyyy");
		inherited = scriptNamed("Zinh");
	}
	return script != 0 && script != common && script != inherited;
}

/* OpenType's tag of a script: its ISO 15924 code in lower case, but for these */
static unsigned scriptTag(int script)
{
	static const struct {
		const char *code, *tag;
	} special[] = {
		{ "Hira", "kana" }, { "Laoo", "lao " }, { "Yiii", "yi  " }, { "Nkoo", "nko " }, { "Vaii", "vai " },
	};
	const char *code = W_Scripts[script].code;
	char tag[5];
	size_t i;

	if (!hasOwnScript(script))
		return (unsigned)'D' << 24 | (unsigned)'F' << 16 | (unsigned)'L' << 8 | 'T';
	for (i = 0; i < sizeof(special) / sizeof(special[0]); i++)
		if (strcmp(code, special[i].code) == 0)
			return (unsigned)special[i].tag[0] << 24 | (unsigned)special[i].tag[1] << 16 |
				(unsigned)special[i].tag[2] << 8 | (unsigned char)special[i].tag[3];
	for (i = 0; i < 4; i++)
		tag[i] = (char)(code[i] >= 'A' && code[i] <= 'Z' ? code[i] - 'A' + 'a' : code[i]);
	return (unsigned)tag[0] << 24 | (unsigned)tag[1] << 16 | (unsigned)tag[2] << 8 | (unsigned char)tag[3];
}

static Bool isIgnorable(unsigned cp)
{
	const W_ShapingRange *r = rangeOf(cp);

	return r && r->ignorable;
}

/* the characters of the text, their levels and their mirrored forms from W_BidiLayout */
static int decodeChars(const char *text, int length, Char *ch, W_ShapedLine *line)
{
	W_BidiLine bl;
	int *at = NULL, n = 0, i = 0;
	Bool bidi = W_BidiNeeded(text, length);

	if (bidi) {
		W_BidiLayout(text, length, -1, &bl);
		line->baseLevel = bl.baseLevel;
		at = wmalloc(sizeof(int) * (size_t)length);
		for (i = 0; i < length; i++)
			at[i] = -1;
		for (i = 0; i < bl.count; i++)
			if (bl.offset[i] >= 0 && bl.offset[i] < length)
				at[bl.offset[i]] = i;
		i = 0;
	}
	while (i < length) {
		unsigned cp;
		int len = wutf8_decode(text + i, (size_t)(length - i), &cp);

		if (len <= 0)
			break;
		memset(&ch[n], 0, sizeof(Char));
		ch[n].off = i;
		ch[n].len = len;
		if (bidi) {
			int k = at[i];

			ch[n].removed = k < 0;
			if (k >= 0) {
				cp = bl.cp[k];
				ch[n].level = bl.level[k];
			}
		} else {
			ch[n].removed = W_IsBidiControl(cp);
		}
		ch[n].cp = cp == '\t' ? ' ' : cp;
		n++;
		i += len;
	}
	if (bidi) {
		wfree(at);
		W_BidiFree(&bl);
	}
	return n;
}

/* the script of each character: the common and inherited ones that of the characters before them, or after */
static void resolveScripts(Char *ch, int n)
{
	int i, current = -1;

	for (i = 0; i < n; i++) {
		const W_ShapingRange *r = rangeOf(ch[i].cp);
		int s = r ? r->script : 0;

		if (hasOwnScript(s))
			current = s;
		ch[i].script = hasOwnScript(s) ? s : current;
	}
	for (i = n - 1, current = 0; i >= 0; i--) {
		if (ch[i].script >= 0)
			current = ch[i].script;
		else
			ch[i].script = current;
	}
}

/* the font file of each grapheme cluster, the one of its first character for the rest when it has them */
static void chooseSources(WMFont *font, const char *text, int length, Char *ch, int n)
{
	int i = 0;

	while (i < n) {
		int end = ch[i].off + wutf8_next_grapheme(text + ch[i].off, (size_t)(length - ch[i].off));
		W_FontFile *file = NULL;

		/* followed by U+FE0F it is asked for as an emoji, also where the font has it as text */
		if (i + 1 < n && ch[i + 1].cp == 0xFE0F && ch[i + 1].off < end)
			file = W_EmojiFont(ch[i].cp, &ch[i].glyph);
		if (file == NULL)
			file = W_FontSourceFor(font, ch[i].cp, &ch[i].glyph);
		ch[i].file = file;
		for (i++; i < n && ch[i].off < end; i++) {
			unsigned g = file ? W_FontFileGlyphIndex(file, ch[i].cp) : 0;

			if (g) {
				ch[i].file = file;
				ch[i].glyph = g;
			} else if (file && isIgnorable(ch[i].cp)) {
				ch[i].file = file;	/* left out of the run */
				ch[i].glyph = 0;
			} else {
				ch[i].file = W_FontSourceFor(font, ch[i].cp, &ch[i].glyph);
			}
		}
	}
}

/* Unicode's joining rules (the Arabic shaping of chapter 9): which form each letter takes */
static void joiningForms(const Char *ch, int first, int last, W_LayoutBuffer *buf, const int *glyphOf)
{
	int i, prev = -1, prevType = W_JT_U;

	for (i = first; i <= last; i++) {
		const W_ShapingRange *r = rangeOf(ch[i].cp);
		int type = r ? r->joining : W_JT_U;

		if (type == W_JT_T || ch[i].removed)
			continue;
		if (glyphOf[i] >= 0 && (type == W_JT_D || type == W_JT_R || type == W_JT_L))
			buf->glyphs[glyphOf[i]].mask |= W_FEATURE_ISOL;
		if (prev >= 0 && (prevType == W_JT_D || prevType == W_JT_L || prevType == W_JT_C) &&
		    (type == W_JT_D || type == W_JT_R || type == W_JT_C)) {
			/* the one before joins this one: initial or medial; this one final */
			if (glyphOf[prev] >= 0 && prevType != W_JT_C) {
				unsigned *m = &buf->glyphs[glyphOf[prev]].mask;

				if (*m & W_FEATURE_ISOL)
					*m = (*m & ~W_FEATURE_ISOL) | W_FEATURE_INIT;
				else if (*m & W_FEATURE_FINA)
					*m = (*m & ~W_FEATURE_FINA) | W_FEATURE_MEDI;
			}
			if (glyphOf[i] >= 0 && type != W_JT_C)
				buf->glyphs[glyphOf[i]].mask = (buf->glyphs[glyphOf[i]].mask & ~W_FEATURE_ISOL) |
					W_FEATURE_FINA;
		}
		prev = i;
		prevType = type;
	}
}

static void addGlyph(Run *run, const W_Glyph *g, int off, int len)
{
	if (run->count == run->cap) {
		run->cap = run->cap ? run->cap * 2 : 16;
		run->glyphs = wrealloc(run->glyphs, sizeof(W_ShapedGlyph) * (size_t)run->cap);
		run->attachTo = wrealloc(run->attachTo, sizeof(int) * (size_t)run->cap);
		run->dx = wrealloc(run->dx, sizeof(int) * (size_t)run->cap);
		run->dy = wrealloc(run->dy, sizeof(int) * (size_t)run->cap);
	}
	memset(&run->glyphs[run->count], 0, sizeof(W_ShapedGlyph));
	run->glyphs[run->count].glyph = g;
	run->glyphs[run->count].offset = off;
	run->glyphs[run->count].length = len;
	run->glyphs[run->count].advance = g ? g->advance : 0;
	run->glyphs[run->count].level = run->level;
	run->attachTo[run->count] = -1;
	run->dx[run->count] = run->dy[run->count] = 0;
	run->count++;
}

static int toPixels(int units, double scale)
{
	double v = units * scale;

	return (int)(v < 0 ? v - 0.5 : v + 0.5);
}

static void shapeRun(WMFont *font, const Char *ch, Run *run)
{
	W_FontFile *file = ch[run->first].file;
	int i;

	if (file == NULL) {
		/* a built-in face: character by character */
		for (i = run->first; i <= run->last; i++)
			if (!ch[i].removed)
				addGlyph(run, isIgnorable(ch[i].cp) ? NULL : W_FontGlyph(font, ch[i].cp), ch[i].off, ch[i].len);
		return;
	}
	{
		W_LayoutBuffer buf;
		int *glyphOf = wmalloc(sizeof(int) * (size_t)(run->last + 1));
		int script = ch[run->first].script;

		buf.count = 0;
		buf.cap = run->last - run->first + 1;
		buf.glyphs = wmalloc(sizeof(W_LayoutGlyph) * (size_t)buf.cap);
		for (i = run->first; i <= run->last; i++) {
			glyphOf[i] = -1;
			if (ch[i].removed || ch[i].glyph == 0)
				continue;
			glyphOf[i] = buf.count;
			buf.glyphs[buf.count].glyph = ch[i].glyph;
			buf.glyphs[buf.count].cp = ch[i].cp;
			buf.glyphs[buf.count].start = ch[i].off;
			buf.glyphs[buf.count].end = ch[i].off + ch[i].len;
			buf.glyphs[buf.count].mask = W_FEATURE_GLOBAL;
			buf.glyphs[buf.count].glyphClass = 0;
			buf.glyphs[buf.count].ligComponent = 0;
			buf.glyphs[buf.count].attachTo = -1;
			buf.glyphs[buf.count].dx = buf.glyphs[buf.count].dy = 0;
			buf.count++;
		}
		if (W_Scripts[script].joining)
			joiningForms(ch, run->first, run->last, &buf, glyphOf);
		W_ApplyGSUB(file, scriptTag(script), W_Scripts[script].joining, &buf);
		W_ApplyGPOS(file, scriptTag(script), &buf);
		{
			double scale = (double)font->pixelSize / W_FontFileUnitsPerEm(file);

			for (i = 0; i < buf.count; i++) {
				W_LayoutGlyph *lg = &buf.glyphs[i];

				addGlyph(run, W_FontFileGlyph(font, file, lg->glyph, lg->cp), lg->start, lg->end - lg->start);
				if (lg->attachTo >= 0 && lg->attachTo < i) {
					/* a mark on its base: drawn there, taking no room of its own */
					run->attachTo[run->count - 1] = lg->attachTo;
					run->dx[run->count - 1] = toPixels(lg->dx, scale);
					run->dy[run->count - 1] = toPixels(lg->dy, scale);
					run->glyphs[run->count - 1].advance = 0;
				}
			}
		}
		wfree(buf.glyphs);
		wfree(glyphOf);
	}
}

static void shapeLine(WMFont *font, const char *text, int length, W_ShapedLine *line)
{
	Char *ch;
	Run *runs;
	int n, nruns = 0, i, k, maxLevel = 0, minOdd = 255, total = 0, x = 0;

	memset(line, 0, sizeof(*line));
	ch = wmalloc(sizeof(Char) * (size_t)length);
	n = decodeChars(text, length, ch, line);
	resolveScripts(ch, n);
	chooseSources(font, text, length, ch, n);

	/* runs of one level, one script, one font (the controls of direction belong to none) */
	runs = wmalloc(sizeof(Run) * (size_t)(n + 1));
	for (i = 0; i < n;) {
		Run *r;

		if (ch[i].removed) {
			i++;
			continue;
		}
		r = &runs[nruns++];
		memset(r, 0, sizeof(*r));
		r->first = i;
		r->level = ch[i].level;
		for (k = i + 1; k < n; k++) {
			if (ch[k].removed)
				continue;
			if (ch[k].level != r->level || ch[k].file != ch[i].file ||
			    (ch[i].file && ch[k].script != ch[i].script))
				break;
		}
		r->last = k - 1;
		i = k;
		if (r->level > maxLevel)
			maxLevel = r->level;
		if ((r->level & 1) && r->level < minOdd)
			minOdd = r->level;
	}
	for (i = 0; i < nruns; i++) {
		shapeRun(font, ch, &runs[i]);
		total += runs[i].count;
	}

	/* L2: the runs in the order drawn */
	for (k = maxLevel; k >= minOdd && k > 0; k--)
		for (i = 0; i < nruns;) {
			int j = i;

			if (runs[i].level < k) {
				i++;
				continue;
			}
			while (j < nruns && runs[j].level >= k)
				j++;
			for (int a = i, b = j - 1; a < b; a++, b--) {
				Run tmp = runs[a];

				runs[a] = runs[b];
				runs[b] = tmp;
			}
			i = j;
		}
	line->glyphs = wmalloc(sizeof(W_ShapedGlyph) * (size_t)(total + 1));
	for (i = 0; i < nruns; i++) {
		Run *r = &runs[i];
		int start = line->count;
		Bool rtl = r->level & 1;

		for (k = 0; k < r->count; k++) {
			W_ShapedGlyph *g = &line->glyphs[line->count++];

			*g = r->glyphs[rtl ? r->count - 1 - k : k];
			g->x = x;
			x += g->advance;
		}
		/* the marks where GPOS put them: from their bases' origins (bases come first in the text) */
		for (k = 0; k < r->count; k++) {
			int j = r->attachTo[k];

			if (j >= 0) {
				W_ShapedGlyph *g = &line->glyphs[start + (rtl ? r->count - 1 - k : k)];
				const W_ShapedGlyph *b = &line->glyphs[start + (rtl ? r->count - 1 - j : j)];

				g->xOffset = b->x + b->xOffset + r->dx[k] - g->x;
				g->yOffset = b->yOffset + r->dy[k];
			}
		}
		wfree(r->glyphs);
		wfree(r->attachTo);
		wfree(r->dx);
		wfree(r->dy);
	}
	line->width = x;
	wfree(runs);
	wfree(ch);
}

/*
 * The lines a font shaped last, by their text: layout measures the same
 * labels and words again and again. Short texts only; a font's glyphs stay
 * as long as it does (wfont.c), and so do these.
 */
#define CACHE_SLOTS 256
#define CACHE_MAX_BYTES 256

typedef struct {
	char *text;	/* NULL: empty */
	int length;
	W_ShapedLine line;
} CacheEntry;

struct W_ShapeCache {
	CacheEntry entries[CACHE_SLOTS];
};

static CacheEntry *cacheEntry(WMFont *font, const char *text, int length, Bool *hit)
{
	unsigned h = 2166136261u;	/* FNV-1a */
	CacheEntry *e;
	int i;

	for (i = 0; i < length; i++)
		h = (h ^ (unsigned char)text[i]) * 16777619u;
	if (font->shapeCache == NULL)
		font->shapeCache = wmalloc(sizeof(struct W_ShapeCache));
	e = &font->shapeCache->entries[h % CACHE_SLOTS];
	*hit = e->text && e->length == length && memcmp(e->text, text, (size_t)length) == 0;
	return e;
}

/* the line of a text, from the cache or shaped into it; NULL when it is not kept there */
static const W_ShapedLine *cachedLine(WMFont *font, const char *text, int length)
{
	CacheEntry *e;
	Bool hit;

	if (length > CACHE_MAX_BYTES)
		return NULL;
	e = cacheEntry(font, text, length, &hit);
	if (!hit) {
		wfree(e->text);
		W_FreeShapedLine(&e->line);
		e->text = wmalloc((size_t)length + 1);
		memcpy(e->text, text, (size_t)length);
		e->length = length;
		shapeLine(font, text, length, &e->line);
	}
	return &e->line;
}

void W_FreeShapeCache(struct W_ShapeCache *cache)
{
	int i;

	if (cache == NULL)
		return;
	for (i = 0; i < CACHE_SLOTS; i++) {
		wfree(cache->entries[i].text);
		W_FreeShapedLine(&cache->entries[i].line);
	}
	wfree(cache);
}

void W_ShapeLine(WMFont *font, const char *text, int length, W_ShapedLine *line)
{
	const W_ShapedLine *kept;

	memset(line, 0, sizeof(*line));
	if (text == NULL || font == NULL)
		return;
	if (length < 0)
		length = (int)strlen(text);
	if (length == 0)
		return;
	if ((kept = cachedLine(font, text, length)) == NULL) {
		shapeLine(font, text, length, line);
		return;
	}
	*line = *kept;
	line->glyphs = wmalloc(sizeof(W_ShapedGlyph) * (size_t)(kept->count + 1));
	memcpy(line->glyphs, kept->glyphs, sizeof(W_ShapedGlyph) * (size_t)kept->count);
}

int W_ShapedWidth(WMFont *font, const char *text, int length)
{
	const W_ShapedLine *kept;
	W_ShapedLine line;
	int width;

	if (text == NULL || font == NULL)
		return 0;
	if (length < 0)
		length = (int)strlen(text);
	if (length == 0)
		return 0;
	if ((kept = cachedLine(font, text, length)) != NULL)
		return kept->width;
	shapeLine(font, text, length, &line);
	width = line.width;
	W_FreeShapedLine(&line);
	return width;
}

void W_FreeShapedLine(W_ShapedLine *line)
{
	wfree(line->glyphs);
	memset(line, 0, sizeof(*line));
}

/* --- carets ---------------------------------------------------------------- */

/* a cluster as drawn: the glyphs next to each other that stand for the same bytes */
typedef struct {
	int start, end, x0, x1;
	Bool rtl;
} Span;

static int spansOf(const W_ShapedLine *line, Span *spans)
{
	int n = 0, k;

	for (k = 0; k < line->count; k++) {
		const W_ShapedGlyph *g = &line->glyphs[k];

		if (n > 0 && spans[n - 1].start == g->offset && spans[n - 1].end == g->offset + g->length) {
			spans[n - 1].x1 = g->x + g->advance;
			continue;
		}
		spans[n].start = g->offset;
		spans[n].end = g->offset + g->length;
		spans[n].x0 = g->x;
		spans[n].x1 = g->x + g->advance;
		spans[n].rtl = g->level & 1;
		n++;
	}
	return n;
}

/* the grapheme clusters of a span: how many, and which one starts at pos (-1: none) */
static int partsOf(const char *text, int length, const Span *s, int pos, int *index)
{
	int at = s->start, parts = 0;

	*index = -1;
	while (at < s->end && at < length) {
		if (at == pos)
			*index = parts;
		at += wutf8_next_grapheme(text + at, (size_t)(s->end - at));
		parts++;
	}
	if (at == pos)
		*index = parts;
	return parts > 0 ? parts : 1;
}

/* the x of the boundary between the parts of a span before part j */
static int partX(const Span *s, int j, int parts)
{
	int w = s->x1 - s->x0, d = w * j / parts;

	return s->rtl ? s->x1 - d : s->x0 + d;
}

int W_ShapedCaretX(const W_ShapedLine *line, const char *text, int length, int pos)
{
	Span *spans;
	int n, k, found = -1, after = -1;

	if (line->count == 0)
		return 0;
	spans = wmalloc(sizeof(Span) * (size_t)line->count);
	n = spansOf(line, spans);
	for (k = 0; k < n && found < 0; k++) {
		Span *s = &spans[k];
		int parts, j;

		/* the caret follows the letter before it: at its end in its direction */
		if (s->end == pos)
			found = s->rtl ? s->x0 : s->x1;
		else if (s->start == pos && after < 0)
			after = s->rtl ? s->x1 : s->x0;
		else if (s->start < pos && pos < s->end && (parts = partsOf(text, length, s, pos, &j)) > 1 && j > 0)
			found = partX(s, j, parts);
	}
	if (found < 0)
		found = after >= 0 ? after : (line->baseLevel ? 0 : line->width);
	wfree(spans);
	return found;
}

int W_ShapedOffsetAtX(const W_ShapedLine *line, const char *text, int length, int x)
{
	Span *spans;
	int n, k, best = -1;

	if (line->count == 0)
		return 0;
	spans = wmalloc(sizeof(Span) * (size_t)line->count);
	n = spansOf(line, spans);
	for (k = 0; k < n && best < 0; k++) {
		Span *s = &spans[k];
		int parts, j, part, unused;

		if (x >= s->x1 && k < n - 1)
			continue;
		parts = partsOf(text, length, s, -1, &unused);
		/* the boundary between its parts nearest to x */
		part = 0;
		for (j = 1; j <= parts; j++) {
			int dj = partX(s, j, parts) - x, dp = partX(s, part, parts) - x;

			if ((dj < 0 ? -dj : dj) < (dp < 0 ? -dp : dp))
				part = j;
		}
		if (x < s->x0 && k == 0)
			part = s->rtl ? parts : 0;
		else if (x >= s->x1)
			part = s->rtl ? 0 : parts;
		/* the byte where that boundary is */
		{
			int at = s->start;

			for (j = 0; j < part && at < s->end; j++)
				at += wutf8_next_grapheme(text + at, (size_t)(s->end - at));
			best = at;
		}
	}
	wfree(spans);
	return best < 0 ? length : best;
}

/* --- the carets of a text in a font (bidi.h) ----------------------------- */

int W_BidiCaretX(WMFont *font, const char *text, int length, int pos)
{
	W_ShapedLine line;
	int x;

	if (text == NULL || font == NULL)
		return 0;
	if (length < 0)
		length = (int)strlen(text);
	W_ShapeLine(font, text, length, &line);
	x = W_ShapedCaretX(&line, text, length, pos);
	W_FreeShapedLine(&line);
	return x;
}

int W_BidiOffsetAtX(WMFont *font, const char *text, int length, int x)
{
	W_ShapedLine line;
	int pos;

	if (text == NULL || font == NULL)
		return 0;
	if (length < 0)
		length = (int)strlen(text);
	W_ShapeLine(font, text, length, &line);
	pos = W_ShapedOffsetAtX(&line, text, length, x);
	W_FreeShapedLine(&line);
	return pos;
}
