/* The texts of wmed in the language of the session: the window's
 * translations (po/<language>.po, the table po2c makes of them), the
 * language that of the locale: LC_ALL, LC_MESSAGES, LANG
 * (lang_COUNTRY.ENCODING@MODIFIER).  A catalog of the same language and
 * country is taken first, then one of the same language (pt_PT reads
 * pt_BR); C, POSIX and English are none.  Texts without a translation
 * stay in English. */
#include <stdlib.h>
#include <string.h>
#define WM_NO_GETTEXT_MACROS
#include <WINGs/WUtil.h>	/* WMCatalog: the type of the table, no more */
#include "console.h"

extern const WMCatalog WMEditCatalogs[];	/* src/wings/catalog.c, made from po/ */

static const WMCatalog *chosen;
static char resolved;

static const char *
locale_language(void)
{
	static const char *const vars[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
	const char *v;
	size_t i;

	for(i = 0; i < sizeof vars / sizeof vars[0]; i++)
		if((v = getenv(vars[i])) != 0 && *v)
			return v;
	return 0;
}

static void
resolve(void)
{
	char lang[32];
	const char *v = locale_language();
	const WMCatalog *c;
	size_t n = 0, base;

	resolved = 1;
	if(v == 0 || strcmp(v, "C") == 0 || strcmp(v, "POSIX") == 0 || strncmp(v, "C.", 2) == 0)
		return;
	while(v[n] && v[n] != '.' && v[n] != '@' && v[n] != ':' && n + 1 < sizeof lang) {
		lang[n] = v[n];
		n++;
	}
	lang[n] = 0;
	base = strcspn(lang, "_");
	if(base == 2 && strncmp(lang, "en", 2) == 0)
		return;
	for(c = WMEditCatalogs; c->language; c++)
		if(strcmp(c->language, lang) == 0) {
			chosen = c;
			return;
		}
	/* the same language of another country */
	for(c = WMEditCatalogs; c->language; c++)
		if(strncmp(c->language, lang, base) == 0 &&
		   (c->language[base] == 0 || c->language[base] == '_')) {
			chosen = c;
			return;
		}
}

const char *
tr(const char *msgid)
{
	int lo, hi, mid, d;

	if(!resolved)
		resolve();
	if(chosen == 0 || msgid == 0 || *msgid == 0)
		return msgid;
	lo = 0;
	hi = chosen->count - 1;
	while(lo <= hi) {	/* the pairs sorted by msgid */
		mid = (lo + hi) / 2;
		d = strcmp(msgid, chosen->strings[2 * mid]);
		if(d == 0)
			return *chosen->strings[2 * mid + 1] ? chosen->strings[2 * mid + 1] : msgid;
		if(d < 0)
			hi = mid - 1;
		else
			lo = mid + 1;
	}
	return msgid;
}
