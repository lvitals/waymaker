/*
 * desktopcolors.c -- the colors of the GTK and Qt themes of the desktop
 *
 * libwings programs can wear the colors of the theme the user chose for
 * GTK or for Qt, and only its colors: the shapes stay those of WINGs
 * (reliefs, NeXT check marks, stippled scrollers). screen.c maps what is
 * read here onto the tones of the reliefs.
 *
 * GTK:  GTK_THEME, else the GNOME settings in dconf (gtk-theme,
 *       color-scheme, accent-color), else gtk-{4.0,3.0}/settings.ini.
 *       The theme's gtk-3.0/gtk.css (gtk-dark.css for a dark variant)
 *       gives its @define-color; Adwaita, which GTK keeps inside itself,
 *       the colors of libadwaita. The user's gtk-{3.0,4.0}/gtk.css can
 *       change any of them.
 * Qt:   qt6ct/qt5ct with a custom palette (QT_QPA_PLATFORMTHEME), Kvantum
 *       (QT_STYLE_OVERRIDE or the qtct style), else the KDE color scheme
 *       of kdeglobals (or the .colors file it names), else Breeze.
 *
 * The dconf database is read directly: a GVDB file, whose hash items
 * name a parent item and the rest of their key.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* --- small helpers ------------------------------------------------------ */

/* the files the colors were last read from, and those that would come before them: what to follow */
static WMArray *sources;

static void noteSource(const char *path)
{
	const char *have;
	WMArrayIterator iter;

	if (sources == NULL || path == NULL)
		return;
	WM_ITERATE_ARRAY(sources, have, iter)
		if (strcmp(have, path) == 0)
			return;
	WMAddToArray(sources, wstrdup(path));
}

WMArray *W_DesktopColorsSources(void)
{
	return sources;
}

static Bool isThere(const char *path)
{
	noteSource(path);
	return access(path, R_OK) == 0;
}

static WMKeyFile *readKeyFile(const char *path)
{
	noteSource(path);
	return WMReadKeyFile(path);
}

/* rel in the user's folder of kind, or else the system's (a new string; NULL: in none) */
static char *findFile(WXDGKind kind, const char *rel)
{
	char *own = wxdguserdir(kind, rel);

	noteSource(own);	/* made later, it comes first */
	wfree(own);
	return wxdgfindfile(kind, rel);
}

static char *slurp(const char *path, size_t *len)
{
	FILE *f = path ? fopen(path, "rb") : NULL;
	char *buf = NULL;
	size_t cap = 0, n = 0;

	noteSource(path);
	if (f == NULL)
		return NULL;
	for (;;) {
		size_t got;

		if (cap - n < 4096) {
			if (cap > (size_t)16 << 20)
				break;	/* nothing we read is this large */
			cap = cap ? cap * 2 : 8192;
			buf = wrealloc(buf, cap + 1);
		}
		got = fread(buf + n, 1, cap - n, f);
		n += got;
		if (got == 0)
			break;
	}
	fclose(f);
	buf[n] = 0;
	if (len)
		*len = n;
	return buf;
}

static char *configHome(void)
{
	return wxdguserdir(WXDGConfig, NULL);
}

static void setHex(char *dst, RColor c)
{
	snprintf(dst, 8, "#%02x%02x%02x", c.red, c.green, c.blue);
}

static Bool isSet(const char *c)
{
	return c[0] == '#';
}

static RColor blend(RColor fg, int alpha, RColor bg)
{
	RColor c;

	c.red = (unsigned char)((fg.red * alpha + bg.red * (255 - alpha) + 127) / 255);
	c.green = (unsigned char)((fg.green * alpha + bg.green * (255 - alpha) + 127) / 255);
	c.blue = (unsigned char)((fg.blue * alpha + bg.blue * (255 - alpha) + 127) / 255);
	c.alpha = 255;
	return c;
}

/* --- dconf (GVDB) ------------------------------------------------------- */

typedef struct {
	const unsigned char *d;
	size_t len;
	Bool swap;
} Gvdb;

static unsigned int g32(const Gvdb *g, size_t off)
{
	const unsigned char *p = g->d + off;

	if (g->swap)
		return (unsigned int)p[3] | (unsigned int)p[2] << 8 | (unsigned int)p[1] << 16 |
		       (unsigned int)p[0] << 24;
	return (unsigned int)p[0] | (unsigned int)p[1] << 8 | (unsigned int)p[2] << 16 | (unsigned int)p[3] << 24;
}

static unsigned int g16(const Gvdb *g, size_t off)
{
	const unsigned char *p = g->d + off;

	return g->swap ? (unsigned int)p[1] | (unsigned int)p[0] << 8 : (unsigned int)p[0] | (unsigned int)p[1] << 8;
}

/* the full key of item i: its parents' keys, then its own; False if malformed */
static Bool gvdbKey(const Gvdb *g, size_t items, size_t n, size_t i, char *out, size_t cap, int depth)
{
	size_t it = items + i * 24, ks, kl, have;
	unsigned int parent;

	if (depth > 64)
		return False;
	parent = g32(g, it + 4);
	ks = g32(g, it + 8);
	kl = g16(g, it + 12);
	if (ks > g->len || kl > g->len - ks)
		return False;
	if (parent == 0xffffffffu)
		out[0] = 0;
	else if (parent >= n || !gvdbKey(g, items, n, parent, out, cap, depth + 1))
		return False;
	have = strlen(out);
	if (have + kl + 1 > cap)
		return False;
	memcpy(out + have, g->d + ks, kl);
	out[have + kl] = 0;
	return True;
}

/* a string value of the user's dconf database ("/org/gnome/desktop/interface/color-scheme") */
static char *dconfString(const char *key)
{
	char *cfg = configHome(), *path, *data, *result = NULL;
	size_t len = 0;
	Gvdb g;

	path = wstrprintf("%s/dconf/user", cfg);
	wfree(cfg);
	data = slurp(path, &len);
	wfree(path);
	if (data == NULL)
		return NULL;
	g.d = (const unsigned char *)data;
	g.len = len;
	g.swap = False;
	if (len >= 24 && memcmp(data, "GVariant", 8) == 0)
		g.swap = False;
	else if (len >= 24 && memcmp(data, "raVGtnai", 8) == 0)
		g.swap = True;
	else
		len = 0;
	if (len) {
		size_t start = g32(&g, 16), end = g32(&g, 20), items, n, i;
		unsigned int bloom, buckets;

		if (start <= end && end <= len && end - start >= 8) {
			bloom = g32(&g, start) & ((1u << 27) - 1);
			buckets = g32(&g, start + 4);
			items = start + 8 + (size_t)bloom * 4 + (size_t)buckets * 4;
			n = items <= end ? (end - items) / 24 : 0;
			for (i = 0; i < n && result == NULL; i++) {
				char full[512];
				size_t it = items + i * 24, vs, ve;

				if (g.d[it + 14] != 'v' || !gvdbKey(&g, items, n, i, full, sizeof(full), 0) ||
				    strcmp(full, key) != 0)
					continue;
				vs = g32(&g, it + 16);
				ve = g32(&g, it + 20);
				/* a variant: the value, a 0, its type; a string is "text\0" */
				if (vs < ve && ve <= len && ve - vs >= 3 && g.d[ve - 1] == 's' && g.d[ve - 2] == 0) {
					size_t sl = 0;

					while (vs + sl < ve - 2 && g.d[vs + sl])
						sl++;
					result = wstrndup((const char *)g.d + vs, sl);
				}
			}
		}
	}
	wfree(data);
	return result;
}

/* --- GTK ---------------------------------------------------------------- */

typedef struct {
	char *name, *value;
} CssColor;

typedef struct {
	CssColor *v;
	int n, cap;
} CssColors;

static void cssPut(CssColors *cs, const char *name, size_t nl, const char *value, size_t vl)
{
	int i;

	for (i = 0; i < cs->n; i++)
		if (strlen(cs->v[i].name) == nl && strncmp(cs->v[i].name, name, nl) == 0) {
			wfree(cs->v[i].value);
			cs->v[i].value = wstrndup(value, vl);
			return;
		}
	if (cs->n == cs->cap) {
		cs->cap = cs->cap ? cs->cap * 2 : 64;
		cs->v = wrealloc(cs->v, sizeof(CssColor) * (size_t)cs->cap);
	}
	cs->v[cs->n].name = wstrndup(name, nl);
	cs->v[cs->n].value = wstrndup(value, vl);
	cs->n++;
}

static void cssFree(CssColors *cs)
{
	int i;

	for (i = 0; i < cs->n; i++) {
		wfree(cs->v[i].name);
		wfree(cs->v[i].value);
	}
	wfree(cs->v);
	cs->v = NULL;
	cs->n = cs->cap = 0;
}

/* every @define-color of a style sheet, and of those it @imports (files only) */
static void cssRead(CssColors *cs, const char *path, int depth)
{
	char *css = depth < 8 ? slurp(path, NULL) : NULL, *p;

	if (css == NULL)
		return;
	for (p = css; *p; p++) {
		if (p[0] == '/' && p[1] == '*') {
			char *e = strstr(p + 2, "*/");

			if (e == NULL)
				break;
			p = e + 1;
			continue;
		}
		if (*p != '@')
			continue;
		if (strncmp(p, "@define-color", 13) == 0 && isspace((unsigned char)p[13])) {
			char *name = p + 13, *ne, *val, *ve;

			while (isspace((unsigned char)*name))
				name++;
			for (ne = name; *ne && (isalnum((unsigned char)*ne) || *ne == '_' || *ne == '-'); ne++)
				;
			val = ne;
			while (isspace((unsigned char)*val))
				val++;
			ve = strchr(val, ';');
			if (ve == NULL)
				break;
			while (ve > val && isspace((unsigned char)ve[-1]))
				ve--;
			if (ne > name && ve > val)
				cssPut(cs, name, (size_t)(ne - name), val, (size_t)(ve - val));
			p = ve;
		} else if (strncmp(p, "@import", 7) == 0) {
			char *q = strchr(p, '"'), *qe, *end = strchr(p, ';');

			if (q && end && q < end && (qe = strchr(q + 1, '"')) != NULL && qe < end) {
				char *ref = wstrndup(q + 1, (size_t)(qe - q - 1)), *full = NULL;

				if (strncmp(ref, "file://", 7) == 0)
					full = wstrdup(ref + 7);
				else if (ref[0] == '/')
					full = wstrdup(ref);
				else if (strchr(ref, ':') == NULL) {
					const char *slash = strrchr(path, '/');

					full = slash ? wstrprintf("%.*s/%s", (int)(slash - path), path, ref) : wstrdup(ref);
				}
				if (full)
					cssRead(cs, full, depth + 1);
				wfree(full);
				wfree(ref);
			}
			if (end)
				p = end;
		}
	}
	wfree(css);
}

static const char *cssGet(const CssColors *cs, const char *name)
{
	int i;

	for (i = cs->n - 1; i >= 0; i--)
		if (strcmp(cs->v[i].name, name) == 0)
			return cs->v[i].value;
	return NULL;
}

/*
 * A color of GTK CSS: #rgb, #rrggbb, rgb(), rgba(), a name, @another,
 * alpha(c, a) and mix(a, b, t); alpha is returned apart (0..255).
 */
static Bool cssColor(const CssColors *cs, const char *v, RColor *c, int *alpha, int depth)
{
	char buf[160];
	size_t n;

	*alpha = 255;
	while (isspace((unsigned char)*v))
		v++;
	n = strlen(v);
	while (n && isspace((unsigned char)v[n - 1]))
		n--;
	if (depth > 16 || n == 0 || n >= sizeof(buf))
		return False;
	memcpy(buf, v, n);
	buf[n] = 0;
	if (buf[0] == '@') {
		const char *ref = cssGet(cs, buf + 1);

		return ref && cssColor(cs, ref, c, alpha, depth + 1);
	}
	if (strncmp(buf, "rgb", 3) == 0) {
		double r, g, b, a = 1;
		char *open = strchr(buf, '(');

		if (open == NULL)
			return False;
		if (sscanf(open + 1, " %lf , %lf , %lf , %lf", &r, &g, &b, &a) < 3 &&
		    sscanf(open + 1, " %lf %lf %lf / %lf", &r, &g, &b, &a) < 3)
			return False;
		c->red = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r + 0.5);
		c->green = (unsigned char)(g < 0 ? 0 : g > 255 ? 255 : g + 0.5);
		c->blue = (unsigned char)(b < 0 ? 0 : b > 255 ? 255 : b + 0.5);
		c->alpha = 255;
		*alpha = (int)(a < 0 ? 0 : a > 1 ? 255 : a * 255 + 0.5);
		return True;
	}
	if (strncmp(buf, "alpha(", 6) == 0 || strncmp(buf, "mix(", 4) == 0) {
		/* split the arguments at the commas of this level */
		char *args[3], *p = strchr(buf, '(') + 1, *close = strrchr(buf, ')');
		int na = 0, level = 0;

		if (close == NULL)
			return False;
		*close = 0;
		args[na++] = p;
		for (; *p; p++) {
			if (*p == '(')
				level++;
			else if (*p == ')')
				level--;
			else if (*p == ',' && level == 0 && na < 3) {
				*p = 0;
				args[na++] = p + 1;
			}
		}
		if (buf[0] == 'a' && na == 2) {
			if (!cssColor(cs, args[0], c, alpha, depth + 1))
				return False;
			*alpha = (int)(*alpha * atof(args[1]) + 0.5);
			if (*alpha > 255)
				*alpha = 255;
			return True;
		}
		if (buf[0] == 'm' && na == 3) {
			RColor a, b;
			int aa, ab;
			double t = atof(args[2]);

			if (!cssColor(cs, args[0], &a, &aa, depth + 1) || !cssColor(cs, args[1], &b, &ab, depth + 1))
				return False;
			if (t < 0)
				t = 0;
			if (t > 1)
				t = 1;
			*c = blend(b, (int)(t * 255 + 0.5), a);
			*alpha = (int)(aa + (ab - aa) * t + 0.5);
			return True;
		}
		return False;
	}
	if (buf[0] == '#' && n == 9) {
		/* #rrggbbaa */
		unsigned int r, g, b, a;

		if (sscanf(buf + 1, "%2x%2x%2x%2x", &r, &g, &b, &a) != 4)
			return False;
		c->red = (unsigned char)r;
		c->green = (unsigned char)g;
		c->blue = (unsigned char)b;
		c->alpha = 255;
		*alpha = (int)a;
		return True;
	}
	return RParseColor(buf, c) != 0;
}

/* name (or the first of a few names) as a solid color: over "over" when translucent */
static Bool cssPick(const CssColors *cs, const char *const *names, const RColor *over, RColor *out)
{
	for (; *names; names++) {
		const char *v = cssGet(cs, *names);
		int a;

		if (v && cssColor(cs, v, out, &a, 0)) {
			if (a < 255 && over)
				*out = blend(*out, a, *over);
			return True;
		}
	}
	return False;
}

static void setFromCss(WMDesktopColors *dc, const CssColors *cs)
{
	static const char *const bg[] = { "window_bg_color", "theme_bg_color", NULL };
	static const char *const fg[] = { "window_fg_color", "theme_fg_color", NULL };
	static const char *const base[] = { "view_bg_color", "theme_base_color", NULL };
	static const char *const sel[] = { "theme_selected_bg_color", "accent_bg_color", NULL };
	static const char *const selFg[] = { "theme_selected_fg_color", "accent_fg_color", NULL };
	static const char *const accent[] = { "accent_bg_color", "accent_color", "theme_selected_bg_color", NULL };
	RColor c, back;

	if (cssPick(cs, bg, NULL, &c))
		setHex(dc->window, c);
	if (!isSet(dc->window) || !RParseColor(dc->window, &back))
		back = (RColor){ 255, 255, 255, 255 };
	if (cssPick(cs, fg, &back, &c))
		setHex(dc->windowText, c);
	if (cssPick(cs, base, &back, &c))
		setHex(dc->base, c);
	if (cssPick(cs, sel, &back, &c))
		setHex(dc->selected, c);
	if (cssPick(cs, selFg, &back, &c))
		setHex(dc->selectedText, c);
	if (cssPick(cs, accent, &back, &c))
		setHex(dc->accent, c);
}

/* GNOME's accent-color names (GNOME 47), as libadwaita draws them */
static const char *accentHex(const char *name)
{
	static const struct {
		const char *name, *hex;
	} accents[] = {
		{ "blue", "#3584e4" }, { "teal", "#2190a4" }, { "green", "#3a944a" },
		{ "yellow", "#c88800" }, { "orange", "#ed5b00" }, { "red", "#e62d42" },
		{ "pink", "#d56199" }, { "purple", "#9141ac" }, { "slate", "#6f8396" },
	};
	size_t i;

	for (i = 0; name && i < sizeof(accents) / sizeof(accents[0]); i++)
		if (strcmp(accents[i].name, name) == 0)
			return accents[i].hex;
	return NULL;
}

static void setAll(WMDesktopColors *dc, const char *window, const char *text, const char *base,
		   const char *sel, const char *selText, const char *accent)
{
	snprintf(dc->window, sizeof(dc->window), "%s", window);
	snprintf(dc->windowText, sizeof(dc->windowText), "%s", text);
	snprintf(dc->base, sizeof(dc->base), "%s", base);
	snprintf(dc->selected, sizeof(dc->selected), "%s", sel);
	snprintf(dc->selectedText, sizeof(dc->selectedText), "%s", selText);
	snprintf(dc->accent, sizeof(dc->accent), "%s", accent);
}

static Bool settingsBool(const char *v)
{
	return v && (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "yes") == 0);
}

static Bool gtkColors(WMDesktopColors *dc)
{
	char *cfg = configHome(), *theme = NULL, *scheme, *accentName;
	const char *env = getenv("GTK_THEME"), *accent;
	Bool dark = False, found = False;
	CssColors cs = { NULL, 0, 0 };
	int i;

	/* the theme and whether the dark variant is asked for */
	for (i = 0; i < 2; i++) {
		char *path = wstrprintf("%s/gtk-%s/settings.ini", cfg, i == 0 ? "4.0" : "3.0");
		WMKeyFile *kf = readKeyFile(path);

		wfree(path);
		if (kf) {
			const char *v = WMKeyFileString(kf, "Settings", "gtk-theme-name");

			if (theme == NULL && v && *v)
				theme = wstrdup(v);
			if (settingsBool(WMKeyFileString(kf, "Settings", "gtk-application-prefer-dark-theme")))
				dark = True;
			WMFreeKeyFile(kf);
		}
	}
	{
		char *v = dconfString("/org/gnome/desktop/interface/gtk-theme");

		if (v && *v) {
			wfree(theme);
			theme = v;
		} else
			wfree(v);
	}
	scheme = dconfString("/org/gnome/desktop/interface/color-scheme");
	if (scheme && strcmp(scheme, "prefer-dark") == 0)
		dark = True;
	else if (scheme && strcmp(scheme, "prefer-light") == 0)
		dark = False;
	wfree(scheme);
	if (env && *env) {
		const char *colon = strchr(env, ':');

		wfree(theme);
		theme = colon ? wstrndup(env, (size_t)(colon - env)) : wstrdup(env);
		dark = colon && strcmp(colon + 1, "dark") == 0;
	}
	if (theme) {
		size_t n = strlen(theme);

		if (n > 5 && strcasecmp(theme + n - 5, "-dark") == 0)
			dark = True;
	}
	dc->dark = dark;

	/* the theme's colors, unless it is one GTK keeps inside itself */
	if (theme && strcasecmp(theme, "Adwaita") != 0 && strcasecmp(theme, "Adwaita-dark") != 0 &&
	    strcasecmp(theme, "Default") != 0 && strcasecmp(theme, "HighContrast") != 0) {
		char *home = getenv("HOME") ? wstrprintf("%s/.themes", getenv("HOME")) : NULL;
		const char *sheets[] = { "gtk-3.0/gtk-dark.css", "gtk-3.0/gtk.css", "gtk-4.0/gtk-dark.css", "gtk-4.0/gtk.css" };
		int s;

		for (s = dark ? 0 : 1; s < 4 && !found; s += (dark ? 1 : 2)) {
			char *rel = wstrprintf("themes/%s/%s", theme, sheets[s]), *path = NULL;

			if (home) {
				char *p = wstrprintf("%s/%s/%s", home, theme, sheets[s]);

				if (isThere(p))
					path = p;
				else
					wfree(p);
			}
			if (path == NULL)
				path = findFile(WXDGData, rel);
			wfree(rel);
			if (path) {
				cssRead(&cs, path, 0);
				found = cssGet(&cs, "theme_bg_color") != NULL || cssGet(&cs, "window_bg_color") != NULL;
				if (!found)
					cssFree(&cs);
				wfree(path);
			}
		}
		wfree(home);
	}
	if (found)
		setFromCss(dc, &cs);
	else if (dark)
		setAll(dc, "#222226", "#ffffff", "#1d1d20", "#3584e4", "#ffffff", "#3584e4");
	else
		setAll(dc, "#fafafb", "#2e2e32", "#ffffff", "#3584e4", "#ffffff", "#3584e4");

	/* GNOME's accent, for Adwaita (other themes keep their own) */
	accentName = dconfString("/org/gnome/desktop/interface/accent-color");
	if (!found && (accent = accentHex(accentName)) != NULL) {
		snprintf(dc->accent, sizeof(dc->accent), "%s", accent);
		snprintf(dc->selected, sizeof(dc->selected), "%s", accent);
	}
	wfree(accentName);

	/* the user's own style sheets come last */
	cssFree(&cs);
	for (i = 0; i < 2; i++) {
		char *path = wstrprintf("%s/gtk-%s/gtk.css", cfg, i == 0 ? "3.0" : "4.0");

		cssRead(&cs, path, 0);
		wfree(path);
	}
	if (cs.n)
		setFromCss(dc, &cs);
	cssFree(&cs);
	snprintf(dc->source, sizeof(dc->source), "gtk:%s", theme ? theme : "Adwaita");
	wfree(theme);
	wfree(cfg);
	return True;
}

/* --- Qt ----------------------------------------------------------------- */

/* "r,g,b" of KDE, or #rrggbb / #aarrggbb of Qt */
static Bool qtColor(const char *v, RColor *c)
{
	int r, g, b;
	unsigned int a, rr, gg, bb;

	if (v == NULL)
		return False;
	while (isspace((unsigned char)*v))
		v++;
	if (v[0] == '#' && strlen(v) >= 9 && sscanf(v + 1, "%2x%2x%2x%2x", &a, &rr, &gg, &bb) == 4) {
		c->red = (unsigned char)rr;
		c->green = (unsigned char)gg;
		c->blue = (unsigned char)bb;
		c->alpha = 255;
		return True;
	}
	if (v[0] == '#')
		return RParseColor(v, c) != 0;
	if (sscanf(v, "%d , %d , %d", &r, &g, &b) == 3) {
		c->red = (unsigned char)(r & 255);
		c->green = (unsigned char)(g & 255);
		c->blue = (unsigned char)(b & 255);
		c->alpha = 255;
		return True;
	}
	return RParseColor(v, c) != 0;
}

static Bool kfColor(WMKeyFile *kf, const char *group, const char *key, char *dst)
{
	RColor c;

	if (kf && qtColor(WMKeyFileString(kf, group, key), &c)) {
		setHex(dst, c);
		return True;
	}
	return False;
}

/* a KDE color scheme: kdeglobals or a .colors file */
static Bool kdeScheme(WMKeyFile *kf, WMDesktopColors *dc)
{
	if (!kfColor(kf, "Colors:Window", "BackgroundNormal", dc->window))
		return False;
	kfColor(kf, "Colors:Window", "ForegroundNormal", dc->windowText);
	kfColor(kf, "Colors:View", "BackgroundNormal", dc->base);
	kfColor(kf, "Colors:Selection", "BackgroundNormal", dc->selected);
	kfColor(kf, "Colors:Selection", "ForegroundNormal", dc->selectedText);
	if (!kfColor(kf, "General", "AccentColor", dc->accent))
		kfColor(kf, "Colors:Selection", "BackgroundNormal", dc->accent);
	return True;
}

/* qt5ct/qt6ct: active_colors in the order of QPalette::ColorRole */
static Bool qtctScheme(const char *path, WMDesktopColors *dc)
{
	WMKeyFile *kf = readKeyFile(path);
	const char *v = kf ? WMKeyFileString(kf, "ColorScheme", "active_colors") : NULL;
	char *list, *p, *next;
	RColor roles[22];
	int n = 0;

	if (v == NULL) {
		if (kf)
			WMFreeKeyFile(kf);
		return False;
	}
	list = wstrdup(v);
	for (p = list; p && *p && n < 22; p = next) {
		next = strchr(p, ',');
		if (next)
			*next++ = 0;
		if (!qtColor(p, &roles[n]))
			break;
		n++;
	}
	wfree(list);
	WMFreeKeyFile(kf);
	if (n < 14)
		return False;
	/* WindowText 0, Text 6, Base 9, Window 10, Highlight 12, HighlightedText 13, Accent 21 */
	setHex(dc->windowText, roles[0]);
	setHex(dc->base, roles[9]);
	setHex(dc->window, roles[10]);
	setHex(dc->selected, roles[12]);
	setHex(dc->selectedText, roles[13]);
	setHex(dc->accent, n > 21 ? roles[21] : roles[12]);
	return True;
}

static Bool kvantumScheme(const char *cfg, WMDesktopColors *dc)
{
	char *path = wstrprintf("%s/Kvantum/kvantum.kvconfig", cfg), *theme, *file = NULL;
	WMKeyFile *kf = readKeyFile(path);
	const char *v = kf ? WMKeyFileString(kf, "General", "theme") : NULL;
	Bool ok = False;

	wfree(path);
	theme = wstrdup(v && *v ? v : "Default");
	if (kf)
		WMFreeKeyFile(kf);
	{
		/* <theme>/<theme>.kvconfig, or the dark variant inside its light theme's folder */
		size_t n = strlen(theme);
		char *base = n > 4 && strcmp(theme + n - 4, "Dark") == 0 ? wstrndup(theme, n - 4) : NULL;
		const char *dirs[2];
		int d;

		dirs[0] = theme;
		dirs[1] = base;
		for (d = 0; d < 2 && file == NULL; d++) {
			char *rel;

			if (dirs[d] == NULL)
				continue;
			file = wstrprintf("%s/Kvantum/%s/%s.kvconfig", cfg, dirs[d], theme);
			if (isThere(file))
				break;
			wfree(file);
			rel = wstrprintf("Kvantum/%s/%s.kvconfig", dirs[d], theme);
			file = findFile(WXDGData, rel);
			wfree(rel);
		}
		wfree(base);
	}
	kf = file ? readKeyFile(file) : NULL;
	if (kf && kfColor(kf, "GeneralColors", "window.color", dc->window)) {
		if (!kfColor(kf, "GeneralColors", "window.text.color", dc->windowText))
			kfColor(kf, "GeneralColors", "text.color", dc->windowText);
		kfColor(kf, "GeneralColors", "base.color", dc->base);
		kfColor(kf, "GeneralColors", "highlight.color", dc->selected);
		kfColor(kf, "GeneralColors", "highlight.text.color", dc->selectedText);
		kfColor(kf, "GeneralColors", "highlight.color", dc->accent);
		snprintf(dc->source, sizeof(dc->source), "kvantum:%s", theme);
		ok = True;
	}
	if (kf)
		WMFreeKeyFile(kf);
	wfree(file);
	wfree(theme);
	return ok;
}

static Bool qtColors(WMDesktopColors *dc)
{
	char *cfg = configHome(), *path;
	const char *qpa = getenv("QT_QPA_PLATFORMTHEME"), *style = getenv("QT_STYLE_OVERRIDE");
	Bool kvantum = style && strncasecmp(style, "kvantum", 7) == 0, ok = False;
	WMKeyFile *kf;

	/* qt6ct / qt5ct */
	if (qpa && (strstr(qpa, "qt6ct") || strstr(qpa, "qt5ct"))) {
		const char *tool = strstr(qpa, "qt6ct") ? "qt6ct" : "qt5ct";

		path = wstrprintf("%s/%s/%s.conf", cfg, tool, tool);
		kf = readKeyFile(path);
		wfree(path);
		if (kf) {
			const char *st = WMKeyFileString(kf, "Appearance", "style");
			const char *scheme = WMKeyFileString(kf, "Appearance", "color_scheme_path");

			if (st && strncasecmp(st, "kvantum", 7) == 0)
				kvantum = True;
			if (!kvantum && settingsBool(WMKeyFileString(kf, "Appearance", "custom_palette")) && scheme &&
			    qtctScheme(scheme, dc)) {
				const char *slash = strrchr(scheme, '/');

				snprintf(dc->source, sizeof(dc->source), "%s:%s", tool, slash ? slash + 1 : scheme);
				ok = True;
			}
			WMFreeKeyFile(kf);
		}
	}
	if (!ok && kvantum)
		ok = kvantumScheme(cfg, dc);

	/* KDE's color scheme */
	if (!ok) {
		path = findFile(WXDGConfig, "kdeglobals");
		kf = path ? readKeyFile(path) : NULL;
		wfree(path);
		if (kf && kdeScheme(kf, dc)) {
			const char *name = WMKeyFileString(kf, "General", "ColorScheme");

			snprintf(dc->source, sizeof(dc->source), "kde:%s", name ? name : "kdeglobals");
			ok = True;
		} else if (kf) {
			const char *name = WMKeyFileString(kf, "General", "ColorScheme");

			if (name && *name) {
				char *rel = wstrprintf("color-schemes/%s.colors", name);
				char *file = findFile(WXDGData, rel);
				WMKeyFile *scheme = file ? readKeyFile(file) : NULL;

				if (scheme && kdeScheme(scheme, dc)) {
					snprintf(dc->source, sizeof(dc->source), "kde:%s", name);
					ok = True;
				}
				if (scheme)
					WMFreeKeyFile(scheme);
				wfree(file);
				wfree(rel);
			}
		}
		if (kf)
			WMFreeKeyFile(kf);
	}
	if (!ok) {
		setAll(dc, "#eff0f1", "#232629", "#ffffff", "#3daee9", "#ffffff", "#3daee9");
		snprintf(dc->source, sizeof(dc->source), "qt:Breeze");
	}
	wfree(cfg);
	return True;
}

/* --- entry point --------------------------------------------------------- */

const char *WMDesktopToolkit(void)
{
	const char *d = getenv("XDG_CURRENT_DESKTOP");
	static const char *const qtDesktops[] = { "KDE", "LXQt", "Trinity", "Razor", "Deepin", "DDE", "UKUI" };
	size_t i;

	for (i = 0; d && i < sizeof(qtDesktops) / sizeof(qtDesktops[0]); i++) {
		const char *p = d;
		size_t n = strlen(qtDesktops[i]);

		/* an entry of the ':' list */
		while ((p = strstr(p, qtDesktops[i])) != NULL) {
			if ((p == d || p[-1] == ':') && (p[n] == 0 || p[n] == ':'))
				return "qt";
			p += n;
		}
	}
	return "gtk";
}

Bool WMGetDesktopColors(const char *toolkit, WMDesktopColors *colors)
{
	RColor back;
	Bool ok;

	if (colors == NULL)
		return False;
	memset(colors, 0, sizeof(*colors));
	WMFreeArray(sources);
	sources = WMCreateArrayWithDestructor(8, wfree);
	if (toolkit == NULL || strcasecmp(toolkit, "desktop") == 0 || strcasecmp(toolkit, "auto") == 0)
		toolkit = WMDesktopToolkit();
	if (strcasecmp(toolkit, "gtk") == 0)
		ok = gtkColors(colors);
	else if (strcasecmp(toolkit, "qt") == 0 || strcasecmp(toolkit, "kde") == 0)
		ok = qtColors(colors);
	else
		return False;
	if (!ok || !isSet(colors->window) || !RParseColor(colors->window, &back))
		return False;
	/* what a scheme left out comes from what it gave */
	colors->dark = back.red * 299 + back.green * 587 + back.blue * 114 < 128 * 1000;
	if (!isSet(colors->windowText))
		snprintf(colors->windowText, sizeof(colors->windowText), "%s", colors->dark ? "#ffffff" : "#000000");
	if (!isSet(colors->base)) {
		if (colors->dark) {
			RColor b = blend((RColor){ 0, 0, 0, 255 }, 51, back);

			setHex(colors->base, b);
		} else
			snprintf(colors->base, sizeof(colors->base), "#ffffff");
	}
	if (!isSet(colors->accent))
		snprintf(colors->accent, sizeof(colors->accent), "%s",
			 isSet(colors->selected) ? colors->selected : "#3584e4");
	if (!isSet(colors->selected))
		snprintf(colors->selected, sizeof(colors->selected), "%s", colors->accent);
	if (!isSet(colors->selectedText))
		snprintf(colors->selectedText, sizeof(colors->selectedText), "#ffffff");
	return True;
}
