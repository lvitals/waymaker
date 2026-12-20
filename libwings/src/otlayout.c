/*
 * otlayout.c -- OpenType glyph substitution (GSUB), mark positioning (GPOS)
 * and glyph classes (GDEF)
 *
 * The substitutions a font makes of its glyphs for a text: the forms of
 * Arabic letters by where they stand in a word, ligatures, compositions
 * and contextual forms. A plan of the lookups for a script (the features
 * shapers turn on by default, the font's default language) is made once
 * per font and script; its lookups then run over the glyphs of a run in
 * the order of the lookup list, stage by stage.
 *
 * All the lookup types: single (1), multiple (2), alternate (3, the first
 * alternate), ligature (4), contextual (5) and chained contextual (6) in
 * their three formats, extension (7) and reverse chained single (8); the
 * lookup flags (ignore base glyphs, ligatures, marks, a mark attachment
 * class, a mark filtering set) with GDEF's classes. Of GPOS, what puts
 * marks in place (the points and vowels of Arabic and Hebrew, accents
 * made of glyphs of their own by ccmp): mark to base (4), to ligature (5),
 * to mark (6), through contextual (7, 8) and extension (9) lookups; the
 * adjustments of advances (kerning, 1 and 2) and cursive joining (3) are
 * not done. Every read is bounds checked: a broken table substitutes or
 * moves nothing, never crashes.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "shape.h"
#include <WINGs/WFontFile.h>

#include <string.h>

#define MAX_STAGES 8
#define MAX_NESTING 8		/* contextual lookups calling others */
#define MAX_GLYPHS_PER_RUN 0x10000	/* what multiple substitutions may make of a run */

#define LOOKUP_IGNORE_BASE 0x0002u
#define LOOKUP_IGNORE_LIGATURES 0x0004u
#define LOOKUP_IGNORE_MARKS 0x0008u
#define LOOKUP_MARK_FILTERING_SET 0x0010u
#define LOOKUP_MARK_ATTACHMENT 0xFF00u

#define CLASS_BASE 1
#define CLASS_LIGATURE 2
#define CLASS_MARK 3

/* the lookup types as handled: GSUB's numbers, and GPOS's below (its contextual and extension
 * lookups as GSUB's, the formats being the same) */
#define TYPE_EXTENSION 7
#define TYPE_MARK_TO_BASE 20
#define TYPE_MARK_TO_LIGATURE 21
#define TYPE_MARK_TO_MARK 22

#define TAG(a, b, c, d) ((unsigned)(a) << 24 | (unsigned)(b) << 16 | (unsigned)(c) << 8 | (unsigned)(d))

typedef struct {
	const unsigned char *data;
	size_t size;
} Table;

static unsigned u16(const Table *t, size_t off)
{
	return off + 1 < t->size ? (unsigned)t->data[off] << 8 | t->data[off + 1] : 0;
}

static unsigned long u32(const Table *t, size_t off)
{
	return off + 3 < t->size ? (unsigned long)u16(t, off) << 16 | u16(t, off + 2) : 0;
}

static int s16(const Table *t, size_t off)
{
	unsigned v = u16(t, off);

	return v >= 0x8000 ? (int)v - 0x10000 : (int)v;
}

/* a lookup type of the table as handled here; 0: one not handled (GPOS's adjustments) */
static unsigned typeOf(Bool gpos, unsigned type)
{
	static const unsigned positioning[] = { 0, 0, 0, 0, TYPE_MARK_TO_BASE, TYPE_MARK_TO_LIGATURE,
		TYPE_MARK_TO_MARK, 5, 6, TYPE_EXTENSION };

	if (!gpos)
		return type <= 8 ? type : 0;
	return type < sizeof(positioning) / sizeof(positioning[0]) ? positioning[type] : 0;
}

/* --- coverage and classes ------------------------------------------------- */

/* the index of the glyph in the coverage table at off; -1 when it is not covered */
static int coverageIndex(const Table *t, size_t off, unsigned glyph)
{
	unsigned format = u16(t, off), count = u16(t, off + 2);
	int lo = 0, hi = (int)count - 1;

	if (off == 0)
		return -1;
	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (format == 1) {
			unsigned g = u16(t, off + 4 + 2 * (size_t)mid);

			if (glyph < g)
				hi = mid - 1;
			else if (glyph > g)
				lo = mid + 1;
			else
				return mid;
		} else if (format == 2) {
			size_t r = off + 4 + 6 * (size_t)mid;
			unsigned first = u16(t, r), last = u16(t, r + 2);

			if (glyph < first)
				hi = mid - 1;
			else if (glyph > last)
				lo = mid + 1;
			else
				return (int)(u16(t, r + 4) + glyph - first);
		} else {
			return -1;
		}
	}
	return -1;
}

/* the class of the glyph in the class definition at off (0 for the glyphs it does not list) */
static unsigned classOf(const Table *t, size_t off, unsigned glyph)
{
	unsigned format = u16(t, off);

	if (off == 0)
		return 0;
	if (format == 1) {
		unsigned start = u16(t, off + 2), count = u16(t, off + 4);

		return glyph >= start && glyph - start < count ? u16(t, off + 6 + 2 * (size_t)(glyph - start)) : 0;
	}
	if (format == 2) {
		int lo = 0, hi = (int)u16(t, off + 2) - 1;

		while (lo <= hi) {
			int mid = (lo + hi) / 2;
			size_t r = off + 4 + 6 * (size_t)mid;

			if (glyph < u16(t, r))
				hi = mid - 1;
			else if (glyph > u16(t, r + 2))
				lo = mid + 1;
			else
				return u16(t, r + 4);
		}
	}
	return 0;
}

/* --- GDEF ------------------------------------------------------------------- */

typedef struct {
	Table t;
	size_t glyphClasses, markAttachClasses, markSets;	/* 0: none */
} Gdef;

static void readGdef(W_FontFile *file, Gdef *g)
{
	unsigned long version;

	memset(g, 0, sizeof(*g));
	g->t.data = W_FontFileTable(file, "GDEF", &g->t.size);
	if (g->t.data == NULL)
		return;
	version = u32(&g->t, 0);
	g->glyphClasses = u16(&g->t, 4);
	g->markAttachClasses = u16(&g->t, 10);
	if (version >= 0x00010002UL)
		g->markSets = u16(&g->t, 12);
}

unsigned W_GlyphClass(W_FontFile *file, unsigned glyph)
{
	Gdef g;

	readGdef(file, &g);
	return classOf(&g.t, g.glyphClasses, glyph);
}

/* --- the plan: the lookups of the features, by stage ------------------------ */

typedef struct {
	unsigned index, mask;
	unsigned char *glyphs;	/* a bit for each glyph its subtables may start at; NULL: any */
} LookupRef;

typedef struct {
	LookupRef *lookups;
	int count;
} Stage;

typedef struct Plan {
	unsigned numGlyphs;
	Bool gpos;
	unsigned script;
	Bool joining;
	Stage stages[MAX_STAGES];
	int stageCount;
	struct Plan *next;
} Plan;

typedef struct {
	Plan *plans;
} Cache;

typedef struct {
	unsigned tag, mask;
	int stage;
} FeatureSpec;

/* what shapers turn on by default, in the stages they apply in */
static const FeatureSpec joiningFeatures[] = {
	{ TAG('c', 'c', 'm', 'p'), W_FEATURE_GLOBAL, 0 }, { TAG('l', 'o', 'c', 'l'), W_FEATURE_GLOBAL, 0 },
	{ TAG('i', 's', 'o', 'l'), W_FEATURE_ISOL, 1 }, { TAG('f', 'i', 'n', 'a'), W_FEATURE_FINA, 2 },
	{ TAG('m', 'e', 'd', 'i'), W_FEATURE_MEDI, 3 }, { TAG('i', 'n', 'i', 't'), W_FEATURE_INIT, 4 },
	{ TAG('r', 'l', 'i', 'g'), W_FEATURE_GLOBAL, 5 },
	{ TAG('r', 'c', 'l', 't'), W_FEATURE_GLOBAL, 6 }, { TAG('c', 'a', 'l', 't'), W_FEATURE_GLOBAL, 6 },
	{ TAG('l', 'i', 'g', 'a'), W_FEATURE_GLOBAL, 6 }, { TAG('c', 'l', 'i', 'g'), W_FEATURE_GLOBAL, 6 },
};
/* GPOS: the marks on their bases, ligatures and marks (kerning and cursive joining are not done) */
static const FeatureSpec markFeatures[] = {
	{ TAG('a', 'b', 'v', 'm'), W_FEATURE_GLOBAL, 0 }, { TAG('b', 'l', 'w', 'm'), W_FEATURE_GLOBAL, 0 },
	{ TAG('m', 'a', 'r', 'k'), W_FEATURE_GLOBAL, 0 }, { TAG('m', 'k', 'm', 'k'), W_FEATURE_GLOBAL, 0 },
};
static const FeatureSpec plainFeatures[] = {
	{ TAG('c', 'c', 'm', 'p'), W_FEATURE_GLOBAL, 0 }, { TAG('l', 'o', 'c', 'l'), W_FEATURE_GLOBAL, 0 },
	{ TAG('r', 'l', 'i', 'g'), W_FEATURE_GLOBAL, 0 }, { TAG('r', 'c', 'l', 't'), W_FEATURE_GLOBAL, 0 },
	{ TAG('c', 'a', 'l', 't'), W_FEATURE_GLOBAL, 0 }, { TAG('l', 'i', 'g', 'a'), W_FEATURE_GLOBAL, 0 },
	{ TAG('c', 'l', 'i', 'g'), W_FEATURE_GLOBAL, 0 },
};

static size_t findScript(const Table *t, size_t scriptList, unsigned tag)
{
	unsigned n = u16(t, scriptList), i;

	for (i = 0; i < n; i++) {
		size_t rec = scriptList + 2 + 6 * (size_t)i;

		if (u32(t, rec) == tag)
			return scriptList + u16(t, rec + 4);
	}
	return 0;
}

static void addLookup(Stage *s, unsigned index, unsigned mask)
{
	int i;

	for (i = 0; i < s->count; i++)
		if (s->lookups[i].index == index) {
			s->lookups[i].mask |= mask;
			return;
		}
	s->lookups = wrealloc(s->lookups, sizeof(LookupRef) * (size_t)(s->count + 1));
	/* kept in the order of the lookup list */
	for (i = s->count; i > 0 && s->lookups[i - 1].index > index; i--)
		s->lookups[i] = s->lookups[i - 1];
	s->lookups[i].index = index;
	s->lookups[i].mask = mask;
	s->lookups[i].glyphs = NULL;
	s->count++;
}

/* the glyphs of a coverage table into a set; False when it is not one */
static Bool addCoverage(const Table *t, size_t off, unsigned char *set, unsigned numGlyphs)
{
	unsigned format = u16(t, off), count = u16(t, off + 2), k, g;

	if (off == 0 || (format != 1 && format != 2))
		return False;
	for (k = 0; k < count; k++) {
		if (format == 1) {
			g = u16(t, off + 4 + 2 * (size_t)k);
			if (g < numGlyphs)
				set[g >> 3] |= (unsigned char)(1u << (g & 7));
		} else {
			size_t r = off + 4 + 6 * (size_t)k;
			unsigned last = u16(t, r + 2);

			for (g = u16(t, r); g <= last && g < numGlyphs; g++)
				set[g >> 3] |= (unsigned char)(1u << (g & 7));
		}
	}
	return True;
}

/* where a subtable's first glyph must be covered: its coverage table; 0 when that is not known */
static size_t firstCoverage(const Table *t, Bool gpos, size_t st, unsigned type)
{
	unsigned format = u16(t, st);

	if (type == TYPE_EXTENSION && format == 1) {
		unsigned inner = typeOf(gpos, u16(t, st + 2));

		return inner == TYPE_EXTENSION ? 0 : firstCoverage(t, gpos, st + u32(t, st + 4), inner);
	}
	switch (type) {
	case 1: case 2: case 3: case 4: case 8:
	case TYPE_MARK_TO_BASE: case TYPE_MARK_TO_LIGATURE: case TYPE_MARK_TO_MARK:	/* the mark's coverage */
		return st + u16(t, st + 2);
	case 5:
		return format == 3 ? st + u16(t, st + 6) : st + u16(t, st + 2);
	case 6:
		if (format == 3) {
			size_t input = st + 4 + 2 * (size_t)u16(t, st + 2);

			return st + u16(t, input);
		}
		return st + u16(t, st + 2);
	default:
		return 0;
	}
}

/* the glyphs each lookup may apply to, to pass over the others at once */
static void collectGlyphs(const Table *t, Plan *plan)
{
	size_t lookupList = u16(t, 8);
	size_t bytes = ((size_t)plan->numGlyphs + 7) / 8;
	int s, k;

	if (plan->numGlyphs == 0)
		return;
	for (s = 0; s < plan->stageCount; s++)
		for (k = 0; k < plan->stages[s].count; k++) {
			LookupRef *ref = &plan->stages[s].lookups[k];
			size_t lookup;
			unsigned type, n, j;
			Bool known = True;

			if (ref->index >= u16(t, lookupList))
				continue;
			lookup = lookupList + u16(t, lookupList + 2 + 2 * (size_t)ref->index);
			type = typeOf(plan->gpos, u16(t, lookup));
			n = u16(t, lookup + 4);
			ref->glyphs = wmalloc(bytes);
			for (j = 0; j < n && known; j++) {
				size_t st = lookup + u16(t, lookup + 6 + 2 * (size_t)j);

				known = addCoverage(t, firstCoverage(t, plan->gpos, st, type), ref->glyphs, plan->numGlyphs);
			}
			if (!known) {
				wfree(ref->glyphs);
				ref->glyphs = NULL;
			}
		}
}

static void addFeature(const Table *t, size_t featureList, unsigned featureIndex, Stage *stage, unsigned mask)
{
	size_t feature = featureList + u16(t, featureList + 2 + 6 * (size_t)featureIndex + 4);
	unsigned n = u16(t, feature + 2), k;

	if (featureIndex >= u16(t, featureList))
		return;
	for (k = 0; k < n; k++)
		addLookup(stage, u16(t, feature + 4 + 2 * (size_t)k), mask);
}

static Plan *makePlan(const Table *t, Bool gpos, unsigned scriptTag, Bool joining)
{
	Plan *plan = wmalloc(sizeof(Plan));
	const FeatureSpec *specs = gpos ? markFeatures : joining ? joiningFeatures : plainFeatures;
	int nspecs = gpos ? (int)(sizeof(markFeatures) / sizeof(markFeatures[0])) :
		joining ? (int)(sizeof(joiningFeatures) / sizeof(joiningFeatures[0])) :
		(int)(sizeof(plainFeatures) / sizeof(plainFeatures[0]));
	size_t scriptList = u16(t, 4), featureList = u16(t, 6), script, langSys;
	unsigned n, k, required;
	int i;

	plan->gpos = gpos;
	plan->script = scriptTag;
	plan->joining = joining;
	plan->stageCount = joining && !gpos ? 7 : 1;
	if (!scriptList || !featureList)
		return plan;
	/* the run's script, else the font's default one, else Latin (as shapers do) */
	script = findScript(t, scriptList, scriptTag);
	if (!script)
		script = findScript(t, scriptList, TAG('D', 'F', 'L', 'T'));
	if (!script)
		script = findScript(t, scriptList, TAG('d', 'f', 'l', 't'));
	if (!script)
		script = findScript(t, scriptList, TAG('l', 'a', 't', 'n'));
	if (!script || !u16(t, script))
		return plan;
	langSys = script + u16(t, script);
	required = u16(t, langSys + 2);
	if (required != 0xFFFF)
		addFeature(t, featureList, required, &plan->stages[0], W_FEATURE_GLOBAL);
	n = u16(t, langSys + 4);
	for (k = 0; k < n; k++) {
		unsigned index = u16(t, langSys + 6 + 2 * (size_t)k);
		unsigned long tag = u32(t, featureList + 2 + 6 * (size_t)index);

		for (i = 0; i < nspecs; i++)
			if (specs[i].tag == tag)
				addFeature(t, featureList, index, &plan->stages[specs[i].stage], specs[i].mask);
	}
	return plan;
}

static Plan *planFor(W_FontFile *file, const Table *t, Bool gpos, unsigned scriptTag, Bool joining)
{
	void **slot = W_FontFileLayoutCache(file);
	Cache *cache = *slot;
	Plan *p;

	if (cache == NULL)
		*slot = cache = wmalloc(sizeof(Cache));
	for (p = cache->plans; p; p = p->next)
		if (p->gpos == gpos && p->script == scriptTag && p->joining == joining)
			return p;
	p = makePlan(t, gpos, scriptTag, joining);
	p->numGlyphs = W_FontFileGlyphCount(file);
	collectGlyphs(t, p);
	p->next = cache->plans;
	cache->plans = p;
	return p;
}

void W_FreeLayoutCache(void *data)
{
	Cache *cache = data;

	if (cache == NULL)
		return;
	while (cache->plans) {
		Plan *p = cache->plans;
		int i;

		cache->plans = p->next;
		for (i = 0; i < MAX_STAGES; i++) {
			for (int k = 0; k < p->stages[i].count; k++)
				wfree(p->stages[i].lookups[k].glyphs);
			wfree(p->stages[i].lookups);
		}
		wfree(p);
	}
	wfree(cache);
}

/* --- applying lookups ------------------------------------------------------- */

typedef struct {
	Table t;
	Bool gpos;	/* t is GPOS: its lookups position marks */
	Gdef gdef;
	W_FontFile *file;
	W_LayoutBuffer *buf;
	size_t lookupList;
	unsigned flag;	/* of the lookup running */
	size_t markSet;	/* its mark filtering set: a coverage in GDEF, 0 none */
	int depth;
} Ctx;

static unsigned classOfGlyph(Ctx *c, unsigned glyph)
{
	return classOf(&c->gdef.t, c->gdef.glyphClasses, glyph);
}

/* whether the lookup running passes over this glyph (its flags) */
static Bool ignored(Ctx *c, const W_LayoutGlyph *g)
{
	if (g->glyphClass == CLASS_BASE)
		return (c->flag & LOOKUP_IGNORE_BASE) != 0;
	if (g->glyphClass == CLASS_LIGATURE)
		return (c->flag & LOOKUP_IGNORE_LIGATURES) != 0;
	if (g->glyphClass != CLASS_MARK)
		return False;
	if (c->flag & LOOKUP_IGNORE_MARKS)
		return True;
	if (c->flag & LOOKUP_MARK_FILTERING_SET)
		return c->markSet == 0 || coverageIndex(&c->gdef.t, c->markSet, g->glyph) < 0;
	if (c->flag & LOOKUP_MARK_ATTACHMENT)
		return classOf(&c->gdef.t, c->gdef.markAttachClasses, g->glyph) != (c->flag >> 8);
	return False;
}

static int nextGlyph(Ctx *c, int i)
{
	for (i++; i < c->buf->count; i++)
		if (!ignored(c, &c->buf->glyphs[i]))
			return i;
	return -1;
}

static int prevGlyph(Ctx *c, int i)
{
	for (i--; i >= 0; i--)
		if (!ignored(c, &c->buf->glyphs[i]))
			return i;
	return -1;
}

static void setGlyph(Ctx *c, W_LayoutGlyph *g, unsigned glyph)
{
	g->glyph = glyph;
	g->cp = 0;
	g->glyphClass = (unsigned char)classOfGlyph(c, glyph);
}

/* room for n glyphs in place of the one at i */
static Bool replaceWithMany(Ctx *c, int i, int n)
{
	W_LayoutBuffer *b = c->buf;

	if (n < 0 || b->count - 1 + n > MAX_GLYPHS_PER_RUN)
		return False;
	if (b->count - 1 + n > b->cap) {
		b->cap = (b->count + n) * 2;
		b->glyphs = wrealloc(b->glyphs, sizeof(W_LayoutGlyph) * (size_t)b->cap);
	}
	memmove(b->glyphs + i + n, b->glyphs + i + 1, sizeof(W_LayoutGlyph) * (size_t)(b->count - i - 1));
	for (int k = 1; k < n; k++)
		b->glyphs[i + k] = b->glyphs[i];
	b->count += n - 1;
	return True;
}

static void removeGlyph(Ctx *c, int i)
{
	W_LayoutBuffer *b = c->buf;

	memmove(b->glyphs + i, b->glyphs + i + 1, sizeof(W_LayoutGlyph) * (size_t)(b->count - i - 1));
	b->count--;
}

/* the glyphs from a to b become one cluster */
static void mergeClusters(Ctx *c, int a, int b)
{
	int start = c->buf->glyphs[a].start, end = c->buf->glyphs[a].end, i;

	for (i = a; i <= b; i++) {
		if (c->buf->glyphs[i].start < start)
			start = c->buf->glyphs[i].start;
		if (c->buf->glyphs[i].end > end)
			end = c->buf->glyphs[i].end;
	}
	for (i = a; i <= b; i++) {
		c->buf->glyphs[i].start = start;
		c->buf->glyphs[i].end = end;
	}
}

static int applyAt(Ctx *c, unsigned lookupIndex, int i);

/* how a value of a rule is matched against a glyph: by itself, its class, a coverage */
typedef enum { MATCH_GLYPH, MATCH_CLASS, MATCH_COVERAGE } MatchKind;

typedef struct {
	MatchKind kind;
	size_t base;	/* the class definition, or where the coverages' offsets count from */
} Matcher;

static Bool matches(Ctx *c, const Matcher *m, unsigned value, unsigned glyph)
{
	switch (m->kind) {
	case MATCH_GLYPH:
		return value == glyph;
	case MATCH_CLASS:
		return classOf(&c->t, m->base, glyph) == value;
	default:
		return value != 0 && coverageIndex(&c->t, m->base + value, glyph) >= 0;
	}
}

/* count values at off after the glyph at i (the ignored passed over): their positions into pos[1...] */
static Bool matchInput(Ctx *c, const Matcher *m, int i, size_t off, unsigned count, int *pos)
{
	unsigned k;

	pos[0] = i;
	for (k = 0; k < count; k++) {
		i = nextGlyph(c, i);
		if (i < 0 || !matches(c, m, u16(&c->t, off + 2 * (size_t)k), c->buf->glyphs[i].glyph))
			return False;
		pos[k + 1] = i;
	}
	return True;
}

/* the backtrack before i (its values the nearest first) */
static Bool matchBacktrack(Ctx *c, const Matcher *m, int i, size_t off, unsigned count)
{
	unsigned k;

	for (k = 0; k < count; k++) {
		i = prevGlyph(c, i);
		if (i < 0 || !matches(c, m, u16(&c->t, off + 2 * (size_t)k), c->buf->glyphs[i].glyph))
			return False;
	}
	return True;
}

static Bool matchLookahead(Ctx *c, const Matcher *m, int last, size_t off, unsigned count)
{
	unsigned k;

	for (k = 0; k < count; k++) {
		last = nextGlyph(c, last);
		if (last < 0 || !matches(c, m, u16(&c->t, off + 2 * (size_t)k), c->buf->glyphs[last].glyph))
			return False;
	}
	return True;
}

/* the lookups of a matched rule, each at its glyph of the input; where to go on from */
static int applyRecords(Ctx *c, int *pos, int inputCount, size_t records, unsigned recordCount)
{
	int end = pos[inputCount - 1] + 1;
	unsigned r;

	if (c->depth >= MAX_NESTING)
		return end;
	for (r = 0; r < recordCount; r++) {
		unsigned seq = u16(&c->t, records + 4 * (size_t)r), lookup = u16(&c->t, records + 4 * (size_t)r + 2);
		unsigned savedFlag = c->flag;
		size_t savedSet = c->markSet;
		int before = c->buf->count, delta, k;

		if ((int)seq >= inputCount || pos[seq] >= c->buf->count)
			continue;
		c->depth++;
		applyAt(c, lookup, pos[seq]);
		c->depth--;
		c->flag = savedFlag;
		c->markSet = savedSet;
		/* what came after moved with what was added or taken away */
		delta = c->buf->count - before;
		for (k = (int)seq + 1; k < inputCount; k++)
			pos[k] = pos[k] + delta > pos[seq] ? pos[k] + delta : pos[seq];
		end += delta;
	}
	if (end > c->buf->count)
		end = c->buf->count;
	return end > pos[0] ? end : pos[0] + 1;
}

/* --- the lookup types --------------------------------------------------- */

static int singleSubst(Ctx *c, size_t st, int i)
{
	W_LayoutGlyph *g = &c->buf->glyphs[i];
	unsigned format = u16(&c->t, st);
	int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), g->glyph);

	if (index < 0)
		return -1;
	if (format == 1) {
		setGlyph(c, g, (g->glyph + u16(&c->t, st + 4)) & 0xFFFFu);
		return i + 1;
	}
	if (format == 2 && (unsigned)index < u16(&c->t, st + 4)) {
		setGlyph(c, g, u16(&c->t, st + 6 + 2 * (size_t)index));
		return i + 1;
	}
	return -1;
}

static int multipleSubst(Ctx *c, size_t st, int i)
{
	int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), c->buf->glyphs[i].glyph);
	size_t seq;
	unsigned n, k;

	if (u16(&c->t, st) != 1 || index < 0 || (unsigned)index >= u16(&c->t, st + 4))
		return -1;
	seq = st + u16(&c->t, st + 6 + 2 * (size_t)index);
	n = u16(&c->t, seq);
	if (n == 0) {
		removeGlyph(c, i);
		return i;
	}
	if (!replaceWithMany(c, i, (int)n))
		return -1;
	for (k = 0; k < n; k++)
		setGlyph(c, &c->buf->glyphs[i + (int)k], u16(&c->t, seq + 2 + 2 * (size_t)k));
	return i + (int)n;
}

static int alternateSubst(Ctx *c, size_t st, int i)
{
	int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), c->buf->glyphs[i].glyph);
	size_t set;

	if (u16(&c->t, st) != 1 || index < 0 || (unsigned)index >= u16(&c->t, st + 4))
		return -1;
	set = st + u16(&c->t, st + 6 + 2 * (size_t)index);
	if (u16(&c->t, set) == 0)
		return -1;
	setGlyph(c, &c->buf->glyphs[i], u16(&c->t, set + 2));	/* none chosen: the first */
	return i + 1;
}

static int ligatureSubst(Ctx *c, size_t st, unsigned mask, int i)
{
	int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), c->buf->glyphs[i].glyph);
	size_t set;
	unsigned n, l;

	if (u16(&c->t, st) != 1 || index < 0 || (unsigned)index >= u16(&c->t, st + 4))
		return -1;
	set = st + u16(&c->t, st + 6 + 2 * (size_t)index);
	n = u16(&c->t, set);
	for (l = 0; l < n; l++) {
		size_t lig = set + u16(&c->t, set + 2 + 2 * (size_t)l);
		unsigned components = u16(&c->t, lig + 2), k;
		int pos[64], j = i;

		if (components == 0 || components > 64)
			continue;
		pos[0] = i;
		for (k = 1; k < components; k++) {
			j = nextGlyph(c, j);
			if (j < 0 || !(c->buf->glyphs[j].mask & mask) ||
			    c->buf->glyphs[j].glyph != u16(&c->t, lig + 4 + 2 * (size_t)(k - 1)))
				break;
			pos[k] = j;
		}
		if (k < components)
			continue;
		/* one glyph for them; the marks passed over stay after it, all one cluster, each knowing the
		 * component it was on (GPOS puts it there) */
		for (k = 1; k < components; k++)
			for (int m = pos[k - 1] + 1; m < pos[k]; m++)
				c->buf->glyphs[m].ligComponent = (unsigned char)(k < 255 ? k : 255);
		for (int m = pos[components - 1] + 1; m < c->buf->count && c->buf->glyphs[m].glyphClass == CLASS_MARK; m++)
			if (c->buf->glyphs[m].ligComponent == 0)
				c->buf->glyphs[m].ligComponent = (unsigned char)(components < 255 ? components : 255);
		mergeClusters(c, i, pos[components - 1]);
		setGlyph(c, &c->buf->glyphs[i], u16(&c->t, lig));
		for (k = components - 1; k >= 1; k--)
			removeGlyph(c, pos[k]);
		return i + 1;
	}
	return -1;
}

static int contextSubst(Ctx *c, size_t st, int i)
{
	unsigned format = u16(&c->t, st), glyph = c->buf->glyphs[i].glyph;
	int pos[64];

	if (format == 1 || format == 2) {
		Matcher m = { format == 1 ? MATCH_GLYPH : MATCH_CLASS, format == 2 ? st + u16(&c->t, st + 4) : 0 };
		int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), glyph);
		size_t sets = format == 1 ? st + 4 : st + 6, set;
		unsigned which, n, r;

		if (index < 0)
			return -1;
		which = format == 1 ? (unsigned)index : classOf(&c->t, m.base, glyph);
		if (which >= u16(&c->t, sets) || u16(&c->t, sets + 2 + 2 * (size_t)which) == 0)
			return -1;
		set = st + u16(&c->t, sets + 2 + 2 * (size_t)which);
		n = u16(&c->t, set);
		for (r = 0; r < n; r++) {
			size_t rule = set + u16(&c->t, set + 2 + 2 * (size_t)r);
			unsigned count = u16(&c->t, rule), records = u16(&c->t, rule + 2);

			if (count == 0 || count > 64)
				continue;
			if (matchInput(c, &m, i, rule + 4, count - 1, pos))
				return applyRecords(c, pos, (int)count, rule + 4 + 2 * (size_t)(count - 1), records);
		}
		return -1;
	}
	if (format == 3) {
		Matcher m = { MATCH_COVERAGE, st };
		unsigned count = u16(&c->t, st + 2), records = u16(&c->t, st + 4);

		if (count == 0 || count > 64 || coverageIndex(&c->t, st + u16(&c->t, st + 6), glyph) < 0)
			return -1;
		if (matchInput(c, &m, i, st + 8, count - 1, pos))
			return applyRecords(c, pos, (int)count, st + 6 + 2 * (size_t)count, records);
	}
	return -1;
}

static int chainSubst(Ctx *c, size_t st, int i)
{
	unsigned format = u16(&c->t, st), glyph = c->buf->glyphs[i].glyph;
	int pos[64];

	if (format == 1 || format == 2) {
		Matcher back = { format == 1 ? MATCH_GLYPH : MATCH_CLASS, format == 2 ? st + u16(&c->t, st + 4) : 0 };
		Matcher input = { back.kind, format == 2 ? st + u16(&c->t, st + 6) : 0 };
		Matcher ahead = { back.kind, format == 2 ? st + u16(&c->t, st + 8) : 0 };
		int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), glyph);
		size_t sets = format == 1 ? st + 4 : st + 10, set;
		unsigned which, n, r;

		if (index < 0)
			return -1;
		which = format == 1 ? (unsigned)index : classOf(&c->t, input.base, glyph);
		if (which >= u16(&c->t, sets) || u16(&c->t, sets + 2 + 2 * (size_t)which) == 0)
			return -1;
		set = st + u16(&c->t, sets + 2 + 2 * (size_t)which);
		n = u16(&c->t, set);
		for (r = 0; r < n; r++) {
			size_t rule = set + u16(&c->t, set + 2 + 2 * (size_t)r), p = rule;
			unsigned backCount = u16(&c->t, p), inputCount, aheadCount, records;
			size_t backOff = p + 2, inputOff, aheadOff;

			p = backOff + 2 * (size_t)backCount;
			inputCount = u16(&c->t, p);
			inputOff = p + 2;
			if (inputCount == 0 || inputCount > 64)
				continue;
			p = inputOff + 2 * (size_t)(inputCount - 1);
			aheadCount = u16(&c->t, p);
			aheadOff = p + 2;
			p = aheadOff + 2 * (size_t)aheadCount;
			records = u16(&c->t, p);
			if (matchInput(c, &input, i, inputOff, inputCount - 1, pos) &&
			    matchBacktrack(c, &back, i, backOff, backCount) &&
			    matchLookahead(c, &ahead, pos[inputCount - 1], aheadOff, aheadCount))
				return applyRecords(c, pos, (int)inputCount, p + 2, records);
		}
		return -1;
	}
	if (format == 3) {
		Matcher m = { MATCH_COVERAGE, st };
		size_t p = st + 2, backOff, inputOff, aheadOff;
		unsigned backCount, inputCount, aheadCount, records;

		backCount = u16(&c->t, p);
		backOff = p + 2;
		p = backOff + 2 * (size_t)backCount;
		inputCount = u16(&c->t, p);
		inputOff = p + 2;
		if (inputCount == 0 || inputCount > 64 || coverageIndex(&c->t, st + u16(&c->t, inputOff), glyph) < 0)
			return -1;
		p = inputOff + 2 * (size_t)inputCount;
		aheadCount = u16(&c->t, p);
		aheadOff = p + 2;
		p = aheadOff + 2 * (size_t)aheadCount;
		records = u16(&c->t, p);
		if (matchInput(c, &m, i, inputOff + 2, inputCount - 1, pos) &&
		    matchBacktrack(c, &m, i, backOff, backCount) &&
		    matchLookahead(c, &m, pos[inputCount - 1], aheadOff, aheadCount))
			return applyRecords(c, pos, (int)inputCount, p + 2, records);
	}
	return -1;
}

static int reverseChainSubst(Ctx *c, size_t st, int i)
{
	Matcher m = { MATCH_COVERAGE, st };
	W_LayoutGlyph *g = &c->buf->glyphs[i];
	int index = coverageIndex(&c->t, st + u16(&c->t, st + 2), g->glyph);
	size_t p = st + 4, backOff, aheadOff;
	unsigned backCount, aheadCount, count;

	if (u16(&c->t, st) != 1 || index < 0)
		return -1;
	backCount = u16(&c->t, p);
	backOff = p + 2;
	p = backOff + 2 * (size_t)backCount;
	aheadCount = u16(&c->t, p);
	aheadOff = p + 2;
	p = aheadOff + 2 * (size_t)aheadCount;
	count = u16(&c->t, p);
	if ((unsigned)index >= count || !matchBacktrack(c, &m, i, backOff, backCount) ||
	    !matchLookahead(c, &m, i, aheadOff, aheadCount))
		return -1;
	setGlyph(c, g, u16(&c->t, p + 2 + 2 * (size_t)index));
	return i + 1;
}

/* --- GPOS: marks on their bases ------------------------------------------- */

static Bool anchor(Ctx *c, size_t off, int *x, int *y)
{
	unsigned format = u16(&c->t, off);

	if (format < 1 || format > 3)
		return False;
	*x = s16(&c->t, off + 2);	/* formats 2 and 3 add a contour point and device tables: not used */
	*y = s16(&c->t, off + 4);
	return True;
}

/* the mark at i placed on glyph j: its own anchor (of its mark record) on the other's */
static int attach(Ctx *c, int i, int j, size_t markArray, unsigned markIndex, size_t base)
{
	W_LayoutGlyph *m = &c->buf->glyphs[i];
	int mx, my, bx, by;

	if (markIndex >= u16(&c->t, markArray) ||
	    !anchor(c, markArray + u16(&c->t, markArray + 4 + 4 * (size_t)markIndex), &mx, &my) ||
	    !anchor(c, base, &bx, &by))
		return -1;
	m->attachTo = j;
	m->dx = bx - mx;
	m->dy = by - my;
	return i + 1;
}

static unsigned markClassOf(Ctx *c, size_t markArray, unsigned markIndex)
{
	return markIndex < u16(&c->t, markArray) ? u16(&c->t, markArray + 2 + 4 * (size_t)markIndex) : 0xFFFF;
}

static int markToBase(Ctx *c, size_t st, int i)
{
	int mi = coverageIndex(&c->t, st + u16(&c->t, st + 2), c->buf->glyphs[i].glyph), bi, j;
	unsigned classes = u16(&c->t, st + 6), markClass;
	size_t markArray = st + u16(&c->t, st + 8), baseArray = st + u16(&c->t, st + 10), off;

	if (u16(&c->t, st) != 1 || mi < 0)
		return -1;
	/* the base: the glyph before that is not a mark */
	for (j = i - 1; j >= 0 && c->buf->glyphs[j].glyphClass == CLASS_MARK; j--)
		;
	if (j < 0 || (bi = coverageIndex(&c->t, st + u16(&c->t, st + 4), c->buf->glyphs[j].glyph)) < 0)
		return -1;
	markClass = markClassOf(c, markArray, (unsigned)mi);
	if (markClass >= classes || (unsigned)bi >= u16(&c->t, baseArray))
		return -1;
	off = u16(&c->t, baseArray + 2 + 2 * ((size_t)bi * classes + markClass));
	return off ? attach(c, i, j, markArray, (unsigned)mi, baseArray + off) : -1;
}

static int markToLigature(Ctx *c, size_t st, int i)
{
	int mi = coverageIndex(&c->t, st + u16(&c->t, st + 2), c->buf->glyphs[i].glyph), li, j;
	unsigned classes = u16(&c->t, st + 6), markClass, components, comp;
	size_t markArray = st + u16(&c->t, st + 8), ligArray = st + u16(&c->t, st + 10), lig, off;

	if (u16(&c->t, st) != 1 || mi < 0)
		return -1;
	for (j = i - 1; j >= 0 && c->buf->glyphs[j].glyphClass == CLASS_MARK; j--)
		;
	if (j < 0 || (li = coverageIndex(&c->t, st + u16(&c->t, st + 4), c->buf->glyphs[j].glyph)) < 0)
		return -1;
	markClass = markClassOf(c, markArray, (unsigned)mi);
	if (markClass >= classes || (unsigned)li >= u16(&c->t, ligArray))
		return -1;
	lig = ligArray + u16(&c->t, ligArray + 2 + 2 * (size_t)li);
	components = u16(&c->t, lig);
	if (components == 0)
		return -1;
	/* the component the mark was on, else the last */
	comp = c->buf->glyphs[i].ligComponent;
	if (comp == 0 || comp > components)
		comp = components;
	off = u16(&c->t, lig + 2 + 2 * ((size_t)(comp - 1) * classes + markClass));
	return off ? attach(c, i, j, markArray, (unsigned)mi, lig + off) : -1;
}

static int markToMark(Ctx *c, size_t st, int i)
{
	int mi = coverageIndex(&c->t, st + u16(&c->t, st + 2), c->buf->glyphs[i].glyph), m2, j;
	unsigned classes = u16(&c->t, st + 6), markClass;
	size_t markArray = st + u16(&c->t, st + 8), mark2Array = st + u16(&c->t, st + 10), off;

	if (u16(&c->t, st) != 1 || mi < 0)
		return -1;
	/* the mark before it (the lookup's flags say which pass) */
	j = prevGlyph(c, i);
	if (j < 0 || c->buf->glyphs[j].glyphClass != CLASS_MARK ||
	    (m2 = coverageIndex(&c->t, st + u16(&c->t, st + 4), c->buf->glyphs[j].glyph)) < 0)
		return -1;
	markClass = markClassOf(c, markArray, (unsigned)mi);
	if (markClass >= classes || (unsigned)m2 >= u16(&c->t, mark2Array))
		return -1;
	off = u16(&c->t, mark2Array + 2 + 2 * ((size_t)m2 * classes + markClass));
	return off ? attach(c, i, j, markArray, (unsigned)mi, mark2Array + off) : -1;
}

/* a lookup's table, its type, flags and mark filtering set */
static size_t lookupTable(Ctx *c, unsigned index, unsigned *type)
{
	size_t lookup;

	if (index >= u16(&c->t, c->lookupList))
		return 0;
	lookup = c->lookupList + u16(&c->t, c->lookupList + 2 + 2 * (size_t)index);
	*type = typeOf(c->gpos, u16(&c->t, lookup));
	c->flag = u16(&c->t, lookup + 2);
	c->markSet = 0;
	if ((c->flag & LOOKUP_MARK_FILTERING_SET) && c->gdef.markSets) {
		unsigned set = u16(&c->t, lookup + 6 + 2 * (size_t)u16(&c->t, lookup + 4));

		if (set < u16(&c->gdef.t, c->gdef.markSets + 2))
			c->markSet = c->gdef.markSets + u32(&c->gdef.t, c->gdef.markSets + 4 + 4 * (size_t)set);
	}
	return lookup;
}

/* a subtable, through an extension (7) to the one it points at */
static size_t subtable(Ctx *c, size_t lookup, unsigned k, unsigned *type)
{
	size_t st = lookup + u16(&c->t, lookup + 6 + 2 * (size_t)k);

	if (*type == TYPE_EXTENSION && u16(&c->t, st) == 1) {
		*type = typeOf(c->gpos, u16(&c->t, st + 2));
		st += u32(&c->t, st + 4);
	}
	return st;
}

/* the lookup's subtables at glyph i, the first that applies; where to go on from, -1 if none did */
static int applySubtables(Ctx *c, size_t lookup, unsigned lookupType, unsigned mask, int i)
{
	unsigned n = u16(&c->t, lookup + 4), k;

	for (k = 0; k < n; k++) {
		unsigned type = lookupType;
		size_t st = subtable(c, lookup, k, &type);
		int next = -1;

		switch (type) {
		case 1: next = singleSubst(c, st, i); break;
		case 2: next = multipleSubst(c, st, i); break;
		case 3: next = alternateSubst(c, st, i); break;
		case 4: next = ligatureSubst(c, st, mask, i); break;
		case 5: next = contextSubst(c, st, i); break;
		case 6: next = chainSubst(c, st, i); break;
		case 8: next = reverseChainSubst(c, st, i); break;
		case TYPE_MARK_TO_BASE: next = markToBase(c, st, i); break;
		case TYPE_MARK_TO_LIGATURE: next = markToLigature(c, st, i); break;
		case TYPE_MARK_TO_MARK: next = markToMark(c, st, i); break;
		default: break;
		}
		if (next >= 0)
			return next;
	}
	return -1;
}

/* a lookup called by a contextual one, at one glyph */
static int applyAt(Ctx *c, unsigned lookupIndex, int i)
{
	unsigned type;
	size_t lookup = lookupTable(c, lookupIndex, &type);

	if (!lookup || i >= c->buf->count)
		return -1;
	return applySubtables(c, lookup, type, ~0u, i);
}

static void applyLookup(Ctx *c, const LookupRef *ref, unsigned numGlyphs)
{
	unsigned type, mask = ref->mask;
	size_t lookup;
	int i;

	/* none of the run's glyphs is one it starts at: nothing to do */
	if (ref->glyphs) {
		for (i = 0; i < c->buf->count; i++) {
			unsigned g = c->buf->glyphs[i].glyph;

			if (g < numGlyphs && (ref->glyphs[g >> 3] & (1u << (g & 7))))
				break;
		}
		if (i == c->buf->count)
			return;
	}
	lookup = lookupTable(c, ref->index, &type);

	if (!lookup)
		return;
	if (type == TYPE_EXTENSION && u16(&c->t, lookup + 4) > 0) {
		unsigned real = type;

		subtable(c, lookup, 0, &real);
		if (real == 8)
			type = 8;
	}
	if (type == 8) {
		/* from the end back */
		for (i = c->buf->count - 1; i >= 0; i--)
			if ((c->buf->glyphs[i].mask & mask) && !ignored(c, &c->buf->glyphs[i]))
				applySubtables(c, lookup, typeOf(c->gpos, u16(&c->t, lookup)), mask, i);
		return;
	}
	for (i = 0; i < c->buf->count;) {
		W_LayoutGlyph *g = &c->buf->glyphs[i];
		int next;

		if (!(g->mask & mask) ||
		    (ref->glyphs && (g->glyph >= numGlyphs || !(ref->glyphs[g->glyph >> 3] & (1u << (g->glyph & 7))))) ||
		    ignored(c, g)) {
			i++;
			continue;
		}
		next = applySubtables(c, lookup, type, mask, i);
		i = next >= 0 ? next : i + 1;
	}
}

static void applyTable(W_FontFile *file, const char *tag, unsigned scriptTag, Bool joining, W_LayoutBuffer *buf)
{
	Ctx c;
	Plan *plan;
	int s, k;

	memset(&c, 0, sizeof(c));
	c.gpos = strcmp(tag, "GPOS") == 0;
	c.t.data = W_FontFileTable(file, tag, &c.t.size);
	readGdef(file, &c.gdef);
	for (k = 0; k < buf->count; k++)
		buf->glyphs[k].glyphClass = (unsigned char)classOfGlyph(&c, buf->glyphs[k].glyph);
	if (c.t.data == NULL || c.t.size < 10)
		return;
	c.file = file;
	c.buf = buf;
	c.lookupList = u16(&c.t, 8);
	if (!c.lookupList)
		return;
	plan = planFor(file, &c.t, c.gpos, scriptTag, joining);
	for (s = 0; s < plan->stageCount; s++)
		for (k = 0; k < plan->stages[s].count; k++)
			applyLookup(&c, &plan->stages[s].lookups[k], plan->numGlyphs);
}

void W_ApplyGSUB(W_FontFile *file, unsigned scriptTag, Bool joining, W_LayoutBuffer *buf)
{
	applyTable(file, "GSUB", scriptTag, joining, buf);
}

void W_ApplyGPOS(W_FontFile *file, unsigned scriptTag, W_LayoutBuffer *buf)
{
	applyTable(file, "GPOS", scriptTag, False, buf);
}
