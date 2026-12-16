/*
 * attributes.c -- the attributes of windows (Window Maker's
 * WMWindowAttributes)
 *
 * $XDG_CONFIG_HOME/waymaker/WMWindowAttributes, beside the Waymaker
 * domain, a property list dictionary as Window Maker's: a key for some
 * windows, the attributes they take, YES or NO:
 *
 *   {
 *     "Loading.myapp" = { NoTitlebar = YES; NoResizebar = YES; NoBorder = YES; };
 *     myapp = { NoResizebar = YES; };
 *     "*" = { };
 *   }
 *
 * A window's key, the most precise first, as Window Maker looks them up:
 * "instance.class", "class", "instance", then "*" for all. An X11 window's
 * instance and class are those of its WM_CLASS; a Wayland window has its
 * app_id for a class and, for an instance, the tag its program gives it
 * (xdg-toplevel-tag: "splash", "settings"), else its title as it opens (a
 * program's splash and its main window share their app_id but not their
 * title). Each attribute is taken from the first key that has it.
 *
 * Attributes known: NoTitlebar, NoResizebar, NoBorder (the sides); all
 * three: no frame at all, as a window that asks for none. NoAppIcon: no
 * icon of its application in the docks for it (a splash under another
 * app_id than the main window's). They are read when a window opens
 * (the file again when it changed); the window menu's Options sets the
 * frame's for the window's class, and the window takes them at once.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <wlr/util/log.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/xwayland/xwayland.h>

#include <WINGs/WINGs.h>

static struct {
	char path[1024];
	long long mtime;
	WMPropList *dict;	/* as read; NULL: none */
} attr;

static const char *const names[ATTR_COUNT] = { "NoTitlebar", "NoResizebar", "NoBorder", "NoAppIcon" };

static void file_path(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");

	if (attr.path[0])
		return;
	if (xdg && *xdg)
		snprintf(attr.path, sizeof(attr.path), "%s/waymaker/WMWindowAttributes", xdg);
	else
		snprintf(attr.path, sizeof(attr.path), "%s/.config/waymaker/WMWindowAttributes", home ? home : ".");
}

/* the file, read again when it changed since */
static WMPropList *dictionary(void)
{
	struct stat st;
	long long m;

	file_path();
	m = stat(attr.path, &st) == 0 ? (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec : 0;
	if (m == attr.mtime && (attr.dict || m == 0))
		return attr.dict;
	attr.mtime = m;
	if (attr.dict)
		WMReleasePropList(attr.dict);
	attr.dict = m ? WMReadPropListFromFile(attr.path) : NULL;
	if (attr.dict && !WMIsPLDictionary(attr.dict)) {
		WMReleasePropList(attr.dict);
		attr.dict = NULL;
	}
	return attr.dict;
}

/* a window's instance and class, as its key has them */
static void instance_class(struct wm_view *view, const char **instance, const char **klass)
{
	if (view->xsurface) {
		*instance = view->xsurface->instance;
		*klass = view->xsurface->class;
	} else {
		/* what the program calls the window (xdg-toplevel-tag), else its title */
		*instance = view->tag ? view->tag : view->toplevel->title;
		*klass = view->toplevel->app_id;
	}
	if (*instance && **instance == 0)
		*instance = NULL;
	if (*klass && **klass == 0)
		*klass = NULL;
}

static WMPropList *entry(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = WMGetFromPLDictionary(dict, k);

	WMReleasePropList(k);
	return v && WMIsPLDictionary(v) ? v : NULL;
}

/* the value of an attribute in one entry: 1 YES, 0 NO, -1 not there */
static int value_in(WMPropList *e, const char *name)
{
	WMPropList *k, *v;
	const char *s;

	if (e == NULL)
		return -1;
	k = WMCreatePLString(name);
	v = WMGetFromPLDictionary(e, k);
	WMReleasePropList(k);
	if (v == NULL || !WMIsPLString(v))
		return -1;
	s = WMGetFromPLString(v);
	return strcasecmp(s, "YES") == 0 || strcasecmp(s, "Y") == 0 || strcmp(s, "1") == 0 ||
		strcasecmp(s, "TRUE") == 0;
}

void attributes_load(struct wm_view *view)
{
	WMPropList *dict = dictionary(), *found[4];
	const char *instance, *klass;
	char both[512];
	int n = 0, i, j;

	memset(view->attr, 0, sizeof(view->attr));
	view->attr_loaded = true;
	if (dict == NULL)
		return;
	instance_class(view, &instance, &klass);
	if (instance && klass) {
		snprintf(both, sizeof(both), "%s.%s", instance, klass);
		found[n++] = entry(dict, both);
	}
	if (klass)
		found[n++] = entry(dict, klass);
	if (instance)
		found[n++] = entry(dict, instance);
	found[n++] = entry(dict, "*");
	for (i = 0; i < ATTR_COUNT; i++)
		for (j = 0; j < n; j++) {
			int v = value_in(found[j], names[i]);

			if (v >= 0) {
				view->attr[i] = v != 0;
				break;
			}
		}
}

bool attributes_bare(struct wm_view *view)
{
	if (!view->attr_loaded)
		attributes_load(view);
	return view->attr[ATTR_NO_TITLEBAR] && view->attr[ATTR_NO_RESIZEBAR] && view->attr[ATTR_NO_BORDER];
}

bool attributes_no_appicon(struct wm_view *view)
{
	if (!view->attr_loaded)
		attributes_load(view);
	return view->attr[ATTR_NO_APPICON];
}

/* an attribute of a class written in the file (the others kept as they are) */
static void save(const char *klass, int which, bool on)
{
	WMPropList *dict = dictionary(), *key = WMCreatePLString(klass), *name = WMCreatePLString(names[which]);
	WMPropList *value = WMCreatePLString(on ? "YES" : "NO"), *e;

	dict = dict ? WMDeepCopyPropList(dict) : WMCreatePLDictionary(NULL, NULL);
	e = WMGetFromPLDictionary(dict, key);
	e = e && WMIsPLDictionary(e) ? WMDeepCopyPropList(e) : WMCreatePLDictionary(NULL, NULL);
	WMPutInPLDictionary(e, name, value);
	WMPutInPLDictionary(dict, key, e);
	if (!WMWritePropListToFile(dict, attr.path))
		wlr_log(WLR_ERROR, "attributes: not written: %s", attr.path);
	attr.mtime = -1;	/* read again for the next window */
	WMReleasePropList(e);
	WMReleasePropList(value);
	WMReleasePropList(name);
	WMReleasePropList(key);
	WMReleasePropList(dict);
}

/*
 * An attribute set for the window's class (its app_id, the class of its
 * WM_CLASS), as Window Maker's inspector saves for a class: kept in the
 * file, taken by the window at once and by the others of its class when
 * they open.
 */
void attributes_set(struct wm_view *view, int which, bool on)
{
	const char *instance, *klass;

	if (which < 0 || which >= ATTR_COUNT)
		return;
	instance_class(view, &instance, &klass);
	view->attr[which] = on;
	view->attr_loaded = true;
	if (klass)
		save(klass, which, on);
	view_frame_changed(view);
}
