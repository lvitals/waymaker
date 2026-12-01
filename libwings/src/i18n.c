/*
 * i18n.c -- the language of the session and the texts in it
 *
 * Every program of Waymaker writes its texts in English, marked with _()
 * (or N_() where a table holds them, translated where they show), and
 * links the translations of its domain: tables made at build time from
 * gettext .po files (tools/po2c.c, po/<language>.po in each component),
 * given to WMAddCatalogs(). libwings adds its own. No libintl: a sorted
 * table and a binary search.
 *
 * The language is Language in WMGLOBAL (WPrefs; every program's), when
 * it names one, else that of the locale: LC_ALL, LC_MESSAGES, LANG
 * (lang_COUNTRY.ENCODING@MODIFIER). A catalog of the same language and
 * country is taken first, then one of the same language (pt_PT reads
 * pt_BR). Texts without a translation stay in English. When WPrefs saves
 * another language the running programs read it again (WMReloadLanguage,
 * from the screen's watch of WMGLOBAL), libwings posts
 * WMLanguageDidChangeNotification and each program sets its texts again.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_DOMAINS 16

static struct {
	Bool resolved;
	Bool chosen;	/* set by the program (WMSetLanguage): WMReloadLanguage keeps it */
	char language[32];	/* "pt_BR", "ja"; "" English */
	struct {
		const WMCatalog *catalogs;
		const WMCatalog *chosen;	/* the one of the language, or NULL */
	} domains[MAX_DOMAINS];
	int ndomains;
} I;

extern const WMCatalog W_LibwingsCatalogs[];

/* "pt_BR.UTF-8@euro" as "pt_BR"; C and POSIX are no language */
static void plainLanguage(const char *value, char *out, size_t size)
{
	size_t n = 0;

	out[0] = 0;
	if (value == NULL || strcmp(value, "C") == 0 || strcmp(value, "POSIX") == 0 || strncmp(value, "C.", 2) == 0)
		return;
	while (value[n] && value[n] != '.' && value[n] != '@' && value[n] != ':' && n + 1 < size) {
		out[n] = value[n];
		n++;
	}
	out[n] = 0;
}

static const char *environmentLanguage(void)
{
	static const char *const vars[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
	size_t i;

	for (i = 0; i < sizeof(vars) / sizeof(vars[0]); i++) {
		const char *v = getenv(vars[i]);

		if (v && *v)
			return v;
	}
	return NULL;
}

/*
 * Language of WMGLOBAL, read from its file: the standard user defaults are
 * not made for it, since a text may be asked for before the program named
 * itself (WMInitializeApplication), as --help does. NULL when it is not
 * there, or Auto.
 */
static const char *preferredLanguage(void)
{
	static char value[32];
	char *path = wdefaultspathfordomain("WMGLOBAL");
	WMPropList *global = path ? WMReadPropListFromFile(path) : NULL;
	WMPropList *key, *v = NULL;

	wfree(path);
	value[0] = 0;
	if (global && WMIsPLDictionary(global)) {
		key = WMCreatePLString("Language");
		v = WMGetFromPLDictionary(global, key);
		WMReleasePropList(key);
		if (v && WMIsPLString(v))
			wstrlcpy(value, WMGetFromPLString(v), sizeof(value));
	}
	if (global)
		WMReleasePropList(global);
	if (value[0] == 0 || strcasecmp(value, "Auto") == 0)
		return NULL;
	return value;
}

static const WMCatalog *catalogFor(const WMCatalog *list)
{
	const WMCatalog *c;
	size_t base = strcspn(I.language, "_");

	if (I.language[0] == 0 || list == NULL)
		return NULL;
	for (c = list; c->language; c++)
		if (strcmp(c->language, I.language) == 0)
			return c;
	/* the same language of another country */
	for (c = list; c->language; c++)
		if (strncmp(c->language, I.language, base) == 0 && (c->language[base] == 0 || c->language[base] == '_'))
			return c;
	return NULL;
}

static void resolve(void)
{
	const char *lang;
	int i;

	if (I.resolved)
		return;
	I.resolved = True;
	lang = preferredLanguage();
	plainLanguage(lang ? lang : environmentLanguage(), I.language, sizeof(I.language));
	if (strcmp(I.language, "en") == 0 || strncmp(I.language, "en_", 3) == 0)
		I.language[0] = 0;
	if (I.ndomains == 0 && I.ndomains < MAX_DOMAINS)
		I.domains[I.ndomains++].catalogs = W_LibwingsCatalogs;
	for (i = 0; i < I.ndomains; i++)
		I.domains[i].chosen = catalogFor(I.domains[i].catalogs);
}

void WMAddCatalogs(const WMCatalog *catalogs)
{
	int i;

	if (I.ndomains == 0)
		I.domains[I.ndomains++].catalogs = W_LibwingsCatalogs;
	for (i = 0; i < I.ndomains; i++)
		if (I.domains[i].catalogs == catalogs)
			return;
	if (I.ndomains >= MAX_DOMAINS)
		return;
	I.domains[I.ndomains].catalogs = catalogs;
	I.domains[I.ndomains].chosen = I.resolved ? catalogFor(catalogs) : NULL;
	I.ndomains++;
}

const char *WMGetLanguage(void)
{
	resolve();
	return I.language;
}

/* Language in WMGLOBAL (or the locale's) read again; True when it is another */
Bool WMReloadLanguage(void)
{
	char before[sizeof(I.language)];

	resolve();
	if (I.chosen)
		return False;	/* the program's choice (a login screen's), not WMGLOBAL's */
	wstrlcpy(before, I.language, sizeof(before));
	I.resolved = False;
	resolve();
	return strcmp(before, I.language) != 0;
}

/* the languages written from right to left: Hebrew, Yiddish, Arabic, Persian, Urdu */
Bool WMLanguageIsRightToLeft(void)
{
	static const char *const rtl[] = { "he", "iw", "yi", "ar", "fa", "ur", NULL };
	size_t base;
	int i;

	resolve();
	base = strcspn(I.language, "_");
	for (i = 0; rtl[i]; i++)
		if (strlen(rtl[i]) == base && strncmp(I.language, rtl[i], base) == 0)
			return True;
	return False;
}

void WMSetLanguage(const char *language)
{
	int i;

	plainLanguage(language, I.language, sizeof(I.language));
	if (strcmp(I.language, "en") == 0 || strncmp(I.language, "en_", 3) == 0)
		I.language[0] = 0;
	I.resolved = True;
	I.chosen = language != NULL;	/* NULL: WMGLOBAL's or the locale's again at the next reload */
	if (I.ndomains == 0)
		I.domains[I.ndomains++].catalogs = W_LibwingsCatalogs;
	for (i = 0; i < I.ndomains; i++)
		I.domains[i].chosen = catalogFor(I.domains[i].catalogs);
}

static const char *lookup(const WMCatalog *c, const char *msgid)
{
	int lo = 0, hi = c->count - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2, d = strcmp(msgid, c->strings[2 * mid]);

		if (d == 0)
			return c->strings[2 * mid + 1];
		if (d < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	return NULL;
}

const char *WMLocalizedString(const char *msgid)
{
	int i;

	if (msgid == NULL || *msgid == 0)
		return msgid;
	resolve();
	if (I.language[0] == 0)
		return msgid;
	/* the program's own first: the last added */
	for (i = I.ndomains - 1; i >= 0; i--) {
		const char *t = I.domains[i].chosen ? lookup(I.domains[i].chosen, msgid) : NULL;

		if (t && *t)
			return t;
	}
	return msgid;
}
