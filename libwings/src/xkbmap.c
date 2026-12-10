/*
 * xkbmap.c -- reading XKB keymaps (text format v1)
 *
 * Only what turns key events into keysyms is read:
 *   xkb_keycodes  <NAME> = code;  alias <A> = <B>;
 *   xkb_types     type "T" { modifiers= ...; map[...]= level; };
 *                 virtual_modifiers A,B=0x4000,...;
 *   xkb_symbols   key <NAME> { type[...]= "T", symbols[g]= [ ... ] };
 * Keys without an explicit type get one by the rules of xkbcomp
 * (ONE_LEVEL, TWO_LEVEL, ALPHABETIC, KEYPAD, FOUR_LEVEL...).
 * Virtual modifiers without an explicit mapping use the usual one
 * (Alt/Meta = Mod1, NumLock = Mod2, LevelFive = Mod3, Super/Hyper = Mod4,
 * LevelThree = Mod5), which is what xkeyboard-config produces.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"
#include "xkbmap.h"

#include <WINGs/WINGs.h>	/* WMKeysymForName, WMNameForKeysym, WMKeysymToUnicode: exported */

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_LEVELS 8
#define MAX_GROUPS 4

typedef struct {
	char *name;
	unsigned mask;	/* modifiers that matter */
	int nmaps;
	unsigned mapMods[32];
	int mapLevel[32];
} KeyType;

typedef struct {
	int type[MAX_GROUPS];	/* index into types, -1 = infer */
	int nsyms[MAX_GROUPS];
	unsigned long syms[MAX_GROUPS][MAX_LEVELS];
	int ngroups;
} KeyEntry;

typedef struct {
	char name[8];
	unsigned code;
} KeyName;

typedef struct {
	char name[32];
	unsigned mask;
} VMod;

struct W_XkbKeymap {
	KeyName *names;
	int nnames, capnames;
	KeyType *types;
	int ntypes;
	VMod vmods[32];
	int nvmods;
	KeyEntry *keys;	/* indexed by key code */
	unsigned nkeys;
};

/* ------------------------------------------------------------------ */
/* Keysyms                                                            */
/* ------------------------------------------------------------------ */

static int cmpName(const void *key, const void *elem)
{
	return strcmp(key, ((const W_KeysymName *)elem)->name);
}

unsigned long W_KeysymFromName(const char *name)
{
	const W_KeysymName *k;

	if (strncmp(name, "0x", 2) == 0)
		return strtoul(name + 2, NULL, 16);
	if (name[0] == 'U' && strlen(name) >= 5 && strspn(name + 1, "0123456789abcdefABCDEF") == strlen(name + 1))
		return 0x1000000UL + strtoul(name + 1, NULL, 16);
	if (strcmp(name, "NoSymbol") == 0 || strcmp(name, "VoidSymbol") == 0)
		return 0;
	k = bsearch(name, W_KeysymNames, (size_t)W_KeysymNameCount, sizeof(W_KeysymName), cmpName);
	return k ? k->sym : 0;
}

static int cmpSym(const void *key, const void *elem)
{
	unsigned long a = *(const unsigned long *)key, b = ((const W_KeysymUcs *)elem)->sym;

	return (a > b) - (a < b);
}

unsigned long W_KeysymToUcs(unsigned long sym)
{
	const W_KeysymUcs *e;

	if ((sym >= 0x20 && sym <= 0x7e) || (sym >= 0xa0 && sym <= 0xff))
		return sym;
	if (sym >= 0x1000100 && sym <= 0x110ffff)
		return sym - 0x1000000;
	/* keypad keys that produce text */
	if (sym >= 0xffb0 && sym <= 0xffb9)
		return '0' + (sym - 0xffb0);
	switch (sym) {
	case 0xff80: return ' ';	/* KP_Space */
	case 0xffaa: return '*';
	case 0xffab: return '+';
	case 0xffac: return ',';
	case 0xffad: return '-';
	case 0xffae: return '.';
	case 0xffaf: return '/';
	case 0xffbd: return '=';
	default: break;
	}
	e = bsearch(&sym, W_KeysymUcsTable, (size_t)W_KeysymUcsCount, sizeof(W_KeysymUcs), cmpSym);
	return e ? e->ucs : 0;
}

int W_XkbIsModifierKey(unsigned long sym)
{
	return (sym >= 0xffe1 && sym <= 0xffee) || (sym >= 0xfe01 && sym <= 0xfe13) ||
		sym == 0xff7e /* Mode_switch */ || sym == 0xff7f /* Num_Lock */;
}

/* ------------------------------------------------------------------ */
/* Tokenizer                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *p, *end;
} Cursor;

static void skipSpace(Cursor *c)
{
	while (c->p < c->end) {
		if (isspace((unsigned char)*c->p)) {
			c->p++;
		} else if (*c->p == '/' && c->p + 1 < c->end && c->p[1] == '/') {
			while (c->p < c->end && *c->p != '\n')
				c->p++;
		} else if (*c->p == '#') {
			while (c->p < c->end && *c->p != '\n')
				c->p++;
		} else if (*c->p == '/' && c->p + 1 < c->end && c->p[1] == '*') {
			c->p += 2;
			while (c->p + 1 < c->end && !(c->p[0] == '*' && c->p[1] == '/'))
				c->p++;
			c->p += 2;
		} else {
			break;
		}
	}
}

/* identifiers, numbers and keysym names: letters, digits, _ . */
static int word(Cursor *c, char *buf, size_t size)
{
	size_t n = 0;

	skipSpace(c);
	while (c->p < c->end && (isalnum((unsigned char)*c->p) || *c->p == '_' || *c->p == '.')) {
		if (n + 1 < size)
			buf[n++] = *c->p;
		c->p++;
	}
	buf[n] = 0;
	return n > 0;
}

static int accept(Cursor *c, char ch)
{
	skipSpace(c);
	if (c->p < c->end && *c->p == ch) {
		c->p++;
		return 1;
	}
	return 0;
}

/* <NAME> */
static int keyName(Cursor *c, char *buf, size_t size)
{
	size_t n = 0;

	if (!accept(c, '<'))
		return 0;
	while (c->p < c->end && *c->p != '>') {
		if (n + 1 < size)
			buf[n++] = *c->p;
		c->p++;
	}
	buf[n] = 0;
	if (c->p < c->end)
		c->p++;
	return 1;
}

static int quoted(Cursor *c, char *buf, size_t size)
{
	size_t n = 0;

	if (!accept(c, '"'))
		return 0;
	while (c->p < c->end && *c->p != '"') {
		if (n + 1 < size)
			buf[n++] = *c->p;
		c->p++;
	}
	buf[n] = 0;
	if (c->p < c->end)
		c->p++;
	return 1;
}

/* skips a balanced { ... } block or a statement up to ';' */
static void skipStatement(Cursor *c)
{
	int depth = 0;

	while (c->p < c->end) {
		char ch = *c->p++;

		if (ch == '{' || ch == '[' || ch == '(')
			depth++;
		else if (ch == '}' || ch == ']' || ch == ')') {
			if (--depth < 0) {
				c->p--;
				return;
			}
		} else if (ch == ';' && depth == 0)
			return;
		else if (ch == '"') {
			while (c->p < c->end && *c->p != '"')
				c->p++;
			if (c->p < c->end)
				c->p++;
		}
	}
}

/* finds the body of "section_keyword ... {" and returns a cursor on it */
static int findSection(const char *text, size_t len, const char *keyword, Cursor *out)
{
	const char *p = text, *end = text + len;
	size_t klen = strlen(keyword);

	while (p + klen < end) {
		const char *hit = NULL;
		const char *q;

		for (q = p; q + klen <= end; q++)
			if (memcmp(q, keyword, klen) == 0 && (q == text || !isalnum((unsigned char)q[-1]))) {
				hit = q;
				break;
			}
		if (hit == NULL)
			return 0;
		q = hit + klen;
		while (q < end && *q != '{' && *q != ';')
			q++;
		if (q < end && *q == '{') {
			int depth = 1;
			const char *body = q + 1;

			q++;
			while (q < end && depth > 0) {
				if (*q == '{')
					depth++;
				else if (*q == '}')
					depth--;
				q++;
			}
			out->p = body;
			out->end = q - 1;
			return 1;
		}
		p = q;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Sections                                                           */
/* ------------------------------------------------------------------ */

static void addKeyName(W_XkbKeymap *km, const char *name, unsigned code)
{
	if (km->nnames == km->capnames) {
		km->capnames = km->capnames ? km->capnames * 2 : 512;
		km->names = wrealloc(km->names, sizeof(KeyName) * (size_t)km->capnames);
	}
	wstrlcpy(km->names[km->nnames].name, name, sizeof(km->names[0].name));
	km->names[km->nnames].code = code;
	km->nnames++;
}

static int codeOfName(W_XkbKeymap *km, const char *name)
{
	int i;

	for (i = 0; i < km->nnames; i++)
		if (strcmp(km->names[i].name, name) == 0)
			return (int)km->names[i].code;
	return -1;
}

static void parseKeycodes(W_XkbKeymap *km, Cursor c)
{
	char name[16], other[16], w[64];

	for (;;) {
		skipSpace(&c);
		if (c.p >= c.end)
			break;
		if (*c.p == '<') {
			keyName(&c, name, sizeof(name));
			if (accept(&c, '=') && word(&c, w, sizeof(w)))
				addKeyName(km, name, (unsigned)strtoul(w, NULL, 0));
			skipStatement(&c);
		} else if (word(&c, w, sizeof(w)) && strcmp(w, "alias") == 0) {
			if (keyName(&c, name, sizeof(name)) && accept(&c, '=') &&
			    keyName(&c, other, sizeof(other))) {
				int code = codeOfName(km, other);

				if (code >= 0)
					addKeyName(km, name, (unsigned)code);
			}
			skipStatement(&c);
		} else {
			skipStatement(&c);
		}
	}
}

static unsigned modOfName(W_XkbKeymap *km, const char *name)
{
	static const struct {
		const char *name;
		unsigned mask;
	} real[] = {
		{ "Shift", XKBM_SHIFT }, { "Lock", XKBM_LOCK }, { "Control", XKBM_CONTROL },
		{ "Mod1", XKBM_MOD1 }, { "Mod2", XKBM_MOD2 }, { "Mod3", XKBM_MOD3 },
		{ "Mod4", XKBM_MOD4 }, { "Mod5", XKBM_MOD5 },
		/* virtual modifiers and their usual real mapping */
		{ "Alt", XKBM_MOD1 }, { "Meta", XKBM_MOD1 }, { "NumLock", XKBM_MOD2 },
		{ "LevelFive", XKBM_MOD3 }, { "Super", XKBM_MOD4 }, { "Hyper", XKBM_MOD4 },
		{ "LevelThree", XKBM_MOD5 }, { "AltGr", XKBM_MOD5 }, { "ScrollLock", 0 }
	};
	size_t i;
	int v;

	for (v = 0; v < km->nvmods; v++)
		if (strcasecmp(km->vmods[v].name, name) == 0)
			return km->vmods[v].mask;
	for (i = 0; i < sizeof(real) / sizeof(real[0]); i++)
		if (strcasecmp(real[i].name, name) == 0)
			return real[i].mask;
	if (strcasecmp(name, "none") == 0)
		return 0;
	return 0;
}

/* "Shift+LevelThree" */
static unsigned modExpression(W_XkbKeymap *km, Cursor *c)
{
	unsigned mask = 0;
	char w[64];

	do {
		if (!word(c, w, sizeof(w)))
			break;
		mask |= modOfName(km, w);
	} while (accept(c, '+'));
	return mask;
}

static void parseVirtualModifiers(W_XkbKeymap *km, Cursor *c)
{
	char w[64];

	do {
		if (!word(c, w, sizeof(w)))
			break;
		if (km->nvmods < 32) {
			VMod *v = &km->vmods[km->nvmods];

			wstrlcpy(v->name, w, sizeof(v->name));
			v->mask = 0;
			if (accept(c, '=')) {
				char val[64];

				if (word(c, val, sizeof(val)))
					v->mask = (unsigned)strtoul(val, NULL, 0);
			} else {
				/* keep the usual mapping */
				v->mask = (unsigned)-1;
			}
			km->nvmods++;
		}
	} while (accept(c, ','));
	skipStatement(c);
	/* entries without a value fall back to the static table */
	{
		int i;

		for (i = 0; i < km->nvmods; i++)
			if (km->vmods[i].mask == (unsigned)-1) {
				char name[32];
				int saved = km->nvmods;

				wstrlcpy(name, km->vmods[i].name, sizeof(name));
				km->nvmods = 0;
				km->vmods[i].mask = modOfName(km, name);
				km->nvmods = saved;
			}
	}
}

static int levelNumber(const char *w)
{
	if (strncasecmp(w, "Level", 5) == 0)
		w += 5;
	return atoi(w);
}

static void parseTypes(W_XkbKeymap *km, Cursor c)
{
	char w[64], name[64];

	for (;;) {
		skipSpace(&c);
		if (c.p >= c.end)
			break;
		if (!word(&c, w, sizeof(w))) {
			skipStatement(&c);
			continue;
		}
		if (strcmp(w, "virtual_modifiers") == 0) {
			parseVirtualModifiers(km, &c);
		} else if (strcmp(w, "type") == 0 && quoted(&c, name, sizeof(name)) && accept(&c, '{')) {
			KeyType *t;

			km->types = wrealloc(km->types, sizeof(KeyType) * (size_t)(km->ntypes + 1));
			t = &km->types[km->ntypes++];
			memset(t, 0, sizeof(*t));
			t->name = wstrdup(name);
			for (;;) {
				skipSpace(&c);
				if (c.p >= c.end || accept(&c, '}'))
					break;
				if (!word(&c, w, sizeof(w))) {
					skipStatement(&c);
					continue;
				}
				if (strcmp(w, "modifiers") == 0 && accept(&c, '=')) {
					t->mask = modExpression(km, &c);
				} else if (strcmp(w, "map") == 0 && accept(&c, '[')) {
					unsigned mods = modExpression(km, &c);

					if (accept(&c, ']') && accept(&c, '=') && word(&c, w, sizeof(w)) && t->nmaps < 32) {
						t->mapMods[t->nmaps] = mods;
						t->mapLevel[t->nmaps] = levelNumber(w);
						t->nmaps++;
					}
				}
				skipStatement(&c);
			}
			accept(&c, ';');
		} else {
			skipStatement(&c);
		}
	}
}

static int typeIndex(W_XkbKeymap *km, const char *name)
{
	int i;

	for (i = 0; i < km->ntypes; i++)
		if (strcmp(km->types[i].name, name) == 0)
			return i;
	return -1;
}

static void parseSymbolList(Cursor *c, KeyEntry *k, int group)
{
	char w[64];
	int n = 0;

	if (!accept(c, '['))
		return;
	do {
		if (!word(c, w, sizeof(w)))
			break;
		if (n < MAX_LEVELS)
			k->syms[group][n++] = W_KeysymFromName(w);
	} while (accept(c, ','));
	accept(c, ']');
	if (group < MAX_GROUPS) {
		k->nsyms[group] = n;
		if (group + 1 > k->ngroups)
			k->ngroups = group + 1;
	}
}

static void parseSymbols(W_XkbKeymap *km, Cursor c)
{
	char w[64], name[16];

	for (;;) {
		skipSpace(&c);
		if (c.p >= c.end)
			break;
		if (!word(&c, w, sizeof(w))) {
			skipStatement(&c);
			continue;
		}
		if (strcmp(w, "key") == 0 && keyName(&c, name, sizeof(name)) && accept(&c, '{')) {
			int code = codeOfName(km, name), g;
			KeyEntry k;
			int defaultType = -1;

			memset(&k, 0, sizeof(k));
			for (g = 0; g < MAX_GROUPS; g++)
				k.type[g] = -1;
			for (;;) {
				skipSpace(&c);
				if (c.p >= c.end || accept(&c, '}'))
					break;
				if (*c.p == '[') {
					parseSymbolList(&c, &k, 0);
				} else if (word(&c, w, sizeof(w))) {
					int group = 0;

					if (accept(&c, '[')) {
						char gw[16];

						if (word(&c, gw, sizeof(gw)))
							group = levelNumber(strncasecmp(gw, "Group", 5) == 0 ? gw + 5 : gw) - 1;
						accept(&c, ']');
					} else {
						group = -1;
					}
					if (!accept(&c, '=')) {
						skipStatement(&c);
						continue;
					}
					if (strcmp(w, "type") == 0) {
						char tn[64];

						if (quoted(&c, tn, sizeof(tn))) {
							if (group < 0)
								defaultType = typeIndex(km, tn);
							else if (group < MAX_GROUPS)
								k.type[group] = typeIndex(km, tn);
						}
					} else if (strcmp(w, "symbols") == 0 && group >= 0 && group < MAX_GROUPS) {
						parseSymbolList(&c, &k, group);
					} else {
						/* actions, virtualMods, repeat...: not needed */
						int depth = 0;

						while (c.p < c.end) {
							if (*c.p == '[' || *c.p == '{' || *c.p == '(')
								depth++;
							else if (*c.p == ']' || *c.p == '}' || *c.p == ')') {
								if (depth == 0)
									break;
								depth--;
							} else if (*c.p == ',' && depth == 0)
								break;
							c.p++;
						}
					}
				}
				if (!accept(&c, ','))
					accept(&c, ';');
			}
			accept(&c, ';');
			if (code < 0)
				continue;
			for (g = 0; g < MAX_GROUPS; g++)
				if (k.type[g] < 0)
					k.type[g] = defaultType;
			if ((unsigned)code >= km->nkeys) {
				unsigned n = (unsigned)code + 64;

				km->keys = wrealloc(km->keys, sizeof(KeyEntry) * n);
				memset(km->keys + km->nkeys, 0, sizeof(KeyEntry) * (n - km->nkeys));
				km->nkeys = n;
			}
			km->keys[code] = k;
		} else {
			skipStatement(&c);
		}
	}
}

W_XkbKeymap *W_XkbParseKeymap(const char *text, size_t length)
{
	W_XkbKeymap *km = wmalloc(sizeof(W_XkbKeymap));
	Cursor c;

	if (findSection(text, length, "xkb_keycodes", &c))
		parseKeycodes(km, c);
	if (findSection(text, length, "xkb_types", &c))
		parseTypes(km, c);
	if (findSection(text, length, "xkb_symbols", &c))
		parseSymbols(km, c);
	if (km->nnames == 0 || km->nkeys == 0) {
		W_XkbFreeKeymap(km);
		return NULL;
	}
	return km;
}

void W_XkbFreeKeymap(W_XkbKeymap *km)
{
	int i;

	if (km == NULL)
		return;
	for (i = 0; i < km->ntypes; i++)
		wfree(km->types[i].name);
	wfree(km->types);
	wfree(km->names);
	wfree(km->keys);
	wfree(km);
}

/* ------------------------------------------------------------------ */
/* Lookup                                                             */
/* ------------------------------------------------------------------ */

static int isLowerUpper(unsigned long lower, unsigned long upper)
{
	unsigned long a = W_KeysymToUcs(lower), b = W_KeysymToUcs(upper);

	if (a == 0 || b == 0 || a == b)
		return 0;
	/* Latin-1 and the ASCII range of Unicode */
	if (a < 0x100 && b < 0x100)
		return (islower((int)a) && toupper((int)a) == (int)b) ||
			(a >= 0xe0 && a <= 0xfe && a != 0xf7 && b == a - 0x20);
	return 0;
}

static int isKeypad(unsigned long sym)
{
	return sym >= 0xff80 && sym <= 0xffbd;
}

/* the type xkbcomp gives a key that does not name one */
static int inferredLevel(const KeyEntry *k, int g, unsigned mods)
{
	int n = k->nsyms[g];
	Bool shift = (mods & XKBM_SHIFT) != 0, lock = (mods & XKBM_LOCK) != 0;
	Bool l3 = (mods & XKBM_MOD5) != 0, numlock = (mods & XKBM_MOD2) != 0;

	if (n <= 1)
		return 1;
	if (n == 2) {
		if (isKeypad(k->syms[g][0]) || isKeypad(k->syms[g][1]))
			return (shift != numlock) ? 2 : 1;	/* KEYPAD */
		if (isLowerUpper(k->syms[g][0], k->syms[g][1]))
			return (shift || lock) ? 2 : 1;	/* ALPHABETIC */
		return shift ? 2 : 1;	/* TWO_LEVEL */
	}
	{
		Bool alpha = isLowerUpper(k->syms[g][0], k->syms[g][1]);
		Bool alpha2 = n >= 4 && isLowerUpper(k->syms[g][2], k->syms[g][3]);
		int level;

		if (alpha && alpha2)	/* FOUR_LEVEL_ALPHABETIC */
			level = (shift != lock) ? 2 : 1;
		else if (alpha)	/* FOUR_LEVEL_SEMIALPHABETIC */
			level = (l3 ? ((shift) ? 2 : 1) : ((shift || lock) ? 2 : 1));
		else	/* FOUR_LEVEL */
			level = shift ? 2 : 1;
		if (l3)
			level += 2;
		return level;
	}
}

unsigned long W_XkbKeysym(W_XkbKeymap *km, unsigned keycode, unsigned mods, unsigned group)
{
	const KeyEntry *k;
	int g, level = 1, t;

	if (km == NULL || keycode >= km->nkeys)
		return 0;
	k = &km->keys[keycode];
	if (k->ngroups == 0)
		return 0;
	g = (int)(group % (unsigned)k->ngroups);
	if (k->nsyms[g] == 0)
		g = 0;
	t = k->type[g];
	if (t >= 0) {
		const KeyType *type = &km->types[t];
		unsigned m = mods & type->mask;
		int i;

		for (i = 0; i < type->nmaps; i++)
			if (type->mapMods[i] == m) {
				level = type->mapLevel[i];
				break;
			}
	} else {
		level = inferredLevel(k, g, mods);
	}
	if (level < 1 || level > k->nsyms[g])
		level = 1;
	return k->syms[g][level - 1];
}

/* ------------------------------------------------------------------ */
/* Dead keys                                                          */
/* ------------------------------------------------------------------ */

typedef struct {
	unsigned short dead;	/* low 16 bits of the dead keysym */
	unsigned char spacing;	/* the accent alone: the dead key twice */
	unsigned char space;	/* the dead key, then the space bar: the ASCII sign, as the Compose file */
	const char *bases;	/* base letters ... */
	const char *results;	/* ... and what they compose to (Latin-1) */
} DeadKey;

static const DeadKey deadKeys[] = {
	{ 0xfe50, '`', '`', "AEIOUaeiou", "\xc0\xc8\xcc\xd2\xd9\xe0\xe8\xec\xf2\xf9" },
	{ 0xfe51, 0xb4, '\'', "AEIOUYaeiouyCc", "\xc1\xc9\xcd\xd3\xda\xdd\xe1\xe9\xed\xf3\xfa\xfd\xc7\xe7" },
	{ 0xfe52, '^', '^', "AEIOUaeiou", "\xc2\xca\xce\xd4\xdb\xe2\xea\xee\xf4\xfb" },
	{ 0xfe53, '~', '~', "AONaon", "\xc3\xd5\xd1\xe3\xf5\xf1" },
	{ 0xfe57, 0xa8, '"', "AEIOUaeiouy", "\xc4\xcb\xcf\xd6\xdc\xe4\xeb\xef\xf6\xfc\xff" },
	{ 0xfe58, 0xb0, 0xb0, "Aa", "\xc5\xe5" },
	{ 0xfe5b, 0xb8, 0xb8, "Cc", "\xc7\xe7" },
};

unsigned long W_XkbCompose(W_XkbComposeState *st, unsigned long sym)
{
	size_t i;

	st->prefix = 0;

	if (sym >= 0xfe50 && sym <= 0xfe8f) {
		if (st->pendingDead == sym) {
			/* the same dead key twice: the accent itself */
			st->pendingDead = 0;
			for (i = 0; i < sizeof(deadKeys) / sizeof(deadKeys[0]); i++)
				if (deadKeys[i].dead == sym)
					return deadKeys[i].spacing;
			return 0;
		}
		st->pendingDead = sym;
		return 0;
	}
	if (W_XkbIsModifierKey(sym))
		return 0;
	if (st->pendingDead) {
		unsigned long dead = st->pendingDead, ucs = W_KeysymToUcs(sym);

		st->pendingDead = 0;
		for (i = 0; i < sizeof(deadKeys) / sizeof(deadKeys[0]); i++) {
			const DeadKey *d = &deadKeys[i];

			if (d->dead != dead)
				continue;
			/* the space bar: what the system's Compose file gives, the ASCII
			 * sign (" ' ` ^ ~), not the accent alone (¨ ´), which is the dead key twice;
			 * on the Brazilian and international layouts " and ' are dead keys */
			if (ucs == ' ')
				return d->space;
			if (ucs > 0 && ucs < 0x80) {
				const char *at = strchr(d->bases, (int)ucs);

				if (at)
					return (unsigned char)d->results[at - d->bases];
			}
			/* no composition: the dead key's sign, then the key ("T: "T), as GNOME;
			 * a key that types nothing (an arrow) drops it */
			if (ucs >= 0x20)
				st->prefix = d->space;
			return ucs;
		}
		return ucs;
	}
	return W_KeysymToUcs(sym);
}

unsigned int WMKeysymForName(const char *name)
{
	/* one character stands for itself: "c", "+", "0" */
	if (name && name[0] && !name[1] && (unsigned char)name[0] >= 0x20 && (unsigned char)name[0] < 0x7f)
		return (unsigned char)name[0];
	return name ? (unsigned int)W_KeysymFromName(name) : 0;
}

/* the X name of a keysym ("F12", "Escape", "a"), as key bindings are written; NULL if unknown */
unsigned int WMKeysymToUnicode(unsigned int keysym)
{
	return (unsigned)W_KeysymToUcs(keysym);
}

const char *WMNameForKeysym(unsigned int sym)
{
	static char one[2];
	int i;

	if (sym >= 0x21 && sym <= 0x7e && !(sym >= 'A' && sym <= 'Z')) {
		/* letters, digits and signs: the X names of signs are words ("plus") */
		if ((sym >= 'a' && sym <= 'z') || (sym >= '0' && sym <= '9')) {
			one[0] = (char)sym;
			one[1] = 0;
			return one;
		}
	}
	for (i = 0; i < W_KeysymNameCount; i++)
		if (W_KeysymNames[i].sym == sym)
			return W_KeysymNames[i].name;
	return NULL;
}
