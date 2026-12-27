/*
 * texture.c -- Window Maker's textures (texture.c of Window Maker)
 *
 * The textures of the styles and themes, as property lists:
 *   (solid, color)
 *   (hgradient | vgradient | dgradient, from, to)
 *   (mhgradient | mvgradient | mdgradient, color1, color2, ...)
 *   (igradient, from1, to1, thickness1, from2, to2, thickness2)
 *   (thgradient | tvgradient | tdgradient, file, opacity, from, to)
 *   (tpixmap | spixmap | cpixmap | mpixmap | fpixmap, file, color): tiled, scaled,
 *     centered, as large as it fits, or filling the area cut at its edges
 * or a color alone. Images are looked up as given, then in the directory
 * of the style that named them (WMSetTextureDirectory) and the PixmapPath
 * of the defaults. "function" and "builtin" textures (Window Maker's
 * plugins) give nothing.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static const char *item(WMPropList *pl, int i)
{
	WMPropList *v = WMIsPLArray(pl) && i < WMGetPropListItemCount(pl) ? WMGetFromPLArray(pl, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static RColor colorOf(const char *spec, RColor fallback)
{
	RColor c = fallback;

	if (spec == NULL || !RParseColor(spec, &c))
		c = fallback;
	c.alpha = 255;
	return c;
}

/* an image of a texture: as given (~ and $VAR too), in PixmapPath */
static char *findImage(const char *name)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	WMPropList *path = ud ? WMGetUDObjectForKey(ud, "PixmapPath") : NULL;
	char *full = wexpandpath(name);
	int i;

	if (full && access(full, R_OK) == 0)
		return full;
	wfree(full);
	for (i = 0; path && WMIsPLArray(path) && i < WMGetPropListItemCount(path); i++) {
		const char *dir = item(path, i);
		char *d = dir ? wexpandpath(dir) : NULL, *f;

		if (d == NULL)
			continue;
		f = wstrprintf("%s/%s", d, name);
		wfree(d);
		if (access(f, R_OK) == 0)
			return f;
		wfree(f);
	}
	{
		/* where the themes put their images: ours (the configuration, then the data
		 * folders' waymaker/, the user's first), then Window Maker's own folders */
		static const char *const wmaker[] = { "~/GNUstep/Library/WindowMaker", "/usr/share/WindowMaker",
			"/usr/local/share/WindowMaker" };
		static const char *const subs[] = { "Backgrounds", "Pixmaps" };
		WMArray *places = wxdgsearchpath(WXDGData, "waymaker");
		char *found = NULL;
		size_t w;
		int i, k;

		WMInsertInArray(places, 0, wstrdup(wuserconfigpath()));
		for (w = 0; w < sizeof(wmaker) / sizeof(wmaker[0]); w++)
			WMAddToArray(places, wexpandpath(wmaker[w]));
		for (i = 0; i < (int)WMGetArrayItemCount(places) && found == NULL; i++)
			for (k = 0; k < 2 && found == NULL; k++) {
				char *f = wstrprintf("%s/%s/%s", (char *)WMGetFromArray(places, i), subs[k], name);

				if (access(f, R_OK) == 0)
					found = f;
				else
					wfree(f);
			}
		WMFreeArray(places);
		return found;
	}
}

char *WMFindTextureImage(const char *name)
{
	return name && *name ? findImage(name) : NULL;
}

const char *WMTextureImageName(WMPropList *texture)
{
	const char *type = texture && WMIsPLArray(texture) ? item(texture, 0) : NULL;
	size_t n = type ? strlen(type) : 0;

	if (n == 7 && strcasecmp(type + 1, "pixmap") == 0)
		return item(texture, 1);
	if (n == 10 && (type[0] == 't' || type[0] == 'T') && strcasecmp(type + 2, "gradient") == 0)
		return item(texture, 1);
	return NULL;
}

/* width: for a drawing (SVG), as wide as that, its proportions kept; 0 its own size */
static RImage *loadImageAt(const char *name, unsigned width)
{
	char *file = name ? findImage(name) : NULL;
	RImage *img = file ? (width ? RLoadImageAtSize(file, (int)width, 0) : RLoadImage(file, 0)) : NULL;

	wfree(file);
	return img;
}

static RImage *loadImage(const char *name)
{
	return loadImageAt(name, 0);
}

static int gradientStyle(char c)
{
	return c == 'h' ? RHorizontalGradient : c == 'v' ? RVerticalGradient : RDiagonalGradient;
}

static RImage *solid(RColor c, unsigned w, unsigned h)
{
	RImage *img = RCreateImage(w, h, 0);

	if (img)
		RFillImage(img, &c);
	return img;
}

/*
 * Where to cut a filled picture along one axis, from 0 (keep its start) to
 * 1 (keep its end): what stands out of its main color keeps its margins in
 * proportion, so a subject in a corner stays in the corner whatever the
 * shape of the screen; nothing standing out (or all of it) is cut evenly
 */
static double fillAnchor(RImage *img, int vertical)
{
	enum { BINS = 256 };
	int bpp = img->format == RRGBAFormat ? 4 : 3;
	int len = vertical ? img->height : img->width, across = vertical ? img->width : img->height;
	int step = (len > across ? len : across) / BINS + 1, n = (len + step - 1) / step, i, j, lo, hi;
	double prof[BINS + 1], mean[3] = { 0, 0, 0 }, base = -1, top = 0, count = 0;

	if (n > BINS + 1)
		n = BINS + 1;
	/* the main color: the mean of the whole */
	for (i = 0; i < img->height; i += step)
		for (j = 0; j < img->width; j += step) {
			const unsigned char *p = img->data + ((size_t)i * img->width + j) * bpp;

			mean[0] += p[0];
			mean[1] += p[1];
			mean[2] += p[2];
			count++;
		}
	if (count == 0)
		return 0.5;
	mean[0] /= count;
	mean[1] /= count;
	mean[2] /= count;
	/* how much of each line across stands out of it */
	for (i = 0; i < n; i++) {
		prof[i] = 0;
		for (j = 0; j < across; j += step) {
			int x = vertical ? j : i * step, y = vertical ? i * step : j;
			const unsigned char *p = img->data + ((size_t)y * img->width + x) * bpp;
			double d = (p[0] > mean[0] ? p[0] - mean[0] : mean[0] - p[0]) +
				   (p[1] > mean[1] ? p[1] - mean[1] : mean[1] - p[1]) +
				   (p[2] > mean[2] ? p[2] - mean[2] : mean[2] - p[2]);

			if (d > 60)
				prof[i]++;
		}
	}
	/* what all lines share (a band across the whole) is not the subject */
	for (i = 0; i < n; i++)
		if (base < 0 || prof[i] < base)
			base = prof[i];
	for (i = 0; i < n; i++) {
		prof[i] -= base;
		if (prof[i] > top)
			top = prof[i];
	}
	if (top < 2)
		return 0.5;
	for (lo = 0; lo < n && prof[lo] < top / 10; lo++)
		;
	for (hi = n - 1; hi > lo && prof[hi] < top / 10; hi--)
		;
	if (lo + (n - 1 - hi) == 0)
		return 0.5;
	return (double)lo / (lo + (n - 1 - hi));
}

RImage *WMRenderTexture(WMPropList *texture, unsigned w, unsigned h)
{
	RColor gray = { 0xae, 0xaa, 0xae, 255 }, black = { 0, 0, 0, 255 };
	const char *type;
	size_t n;

	if (texture == NULL || w == 0 || h == 0)
		return NULL;
	if (WMIsPLString(texture))	/* a color alone */
		return solid(colorOf(WMGetFromPLString(texture), gray), w, h);
	type = item(texture, 0);
	if (type == NULL)
		return NULL;
	n = strlen(type);
	if (strcasecmp(type, "solid") == 0)
		return solid(colorOf(item(texture, 1), gray), w, h);
	if (n == 9 && strcasecmp(type + 1, "gradient") == 0 && strchr("hvd", type[0])) {
		RColor from = colorOf(item(texture, 1), gray), to = colorOf(item(texture, 2), black);

		return RRenderGradient(w, h, &from, &to, gradientStyle(type[0]));
	}
	if (n == 10 && type[0] == 'm' && strcasecmp(type + 2, "gradient") == 0) {
		int count = WMGetPropListItemCount(texture) - 1, i;
		RColor *colors, **list;
		RImage *img;

		if (count < 2)
			return NULL;
		colors = wmalloc(sizeof(RColor) * (size_t)count);
		list = wmalloc(sizeof(RColor *) * (size_t)(count + 1));
		for (i = 0; i < count; i++) {
			colors[i] = colorOf(item(texture, i + 1), gray);
			list[i] = &colors[i];
		}
		list[count] = NULL;
		img = RRenderMultiGradient(w, h, list, gradientStyle(type[1]));
		wfree(list);
		wfree(colors);
		return img;
	}
	if (strcasecmp(type, "igradient") == 0) {
		RColor c1[2], c2[2];
		const char *t1 = item(texture, 3), *t2 = item(texture, 6);

		c1[0] = colorOf(item(texture, 1), gray);
		c1[1] = colorOf(item(texture, 2), black);
		c2[0] = colorOf(item(texture, 4), gray);
		c2[1] = colorOf(item(texture, 5), black);
		return RRenderInterwovenGradient(w, h, c1, t1 ? atoi(t1) : 1, c2, t2 ? atoi(t2) : 1);
	}
	if (n == 10 && type[0] == 't' && strcasecmp(type + 2, "gradient") == 0) {
		/* an image tiled over a gradient, at an opacity */
		RColor from = colorOf(item(texture, 3), gray), to = colorOf(item(texture, 4), black);
		RImage *img = RRenderGradient(w, h, &from, &to, gradientStyle(type[1]));
		RImage *tile = loadImage(item(texture, 1)), *tiled;
		const char *op = item(texture, 2);

		if (img && tile && (tiled = RMakeTiledImage(tile, w, h)) != NULL) {
			RCombineAreaWithOpaqueness(img, tiled, 0, 0, w, h, 0, 0, op ? atoi(op) : 128);
			RReleaseImage(tiled);
		}
		if (tile)
			RReleaseImage(tile);
		return img;
	}
	if (n == 7 && strcasecmp(type + 1, "pixmap") == 0) {
		/* scaled ones: a drawing made as large as the area, not enlarged after */
		RImage *file = loadImageAt(item(texture, 1), strchr("sSfFmM", type[0]) ? w : 0), *img = NULL;
		RColor under = colorOf(item(texture, 2), black);

		if (file == NULL)
			return solid(under, w, h);
		switch (type[0]) {
		case 't':
		case 'T':
			img = RMakeTiledImage(file, w, h);
			break;
		case 's':
		case 'S':
			img = RSmoothScaleImage(file, w, h);
			break;
		case 'f':
		case 'F': {
			/* filled, its proportions kept: what passes the edges is cut, around what stands out */
			double sx = (double)w / file->width, sy = (double)h / file->height, s = sx > sy ? sx : sy;
			unsigned fw = (unsigned)(file->width * s + 0.5), fh = (unsigned)(file->height * s + 0.5);
			RImage *scaled = RSmoothScaleImage(file, fw < w ? w : fw, fh < h ? h : fh);

			if (scaled) {
				img = RCreateImage(w, h, 0);
				if (img) {
					int dx = (int)(scaled->width - w), dy = (int)(scaled->height - h);

					dx = dx > 0 ? (int)(dx * fillAnchor(scaled, 0) + 0.5) : 0;
					dy = dy > 0 ? (int)(dy * fillAnchor(scaled, 1) + 0.5) : 0;
					RCopyArea(img, scaled, dx, dy, w, h, 0, 0);
				}
				RReleaseImage(scaled);
			}
			break;
		}
		case 'm':
		case 'M': {
			/* as large as it fits, its proportions kept, centered */
			double sx = (double)w / file->width, sy = (double)h / file->height, s = sx < sy ? sx : sy;
			RImage *scaled = RSmoothScaleImage(file, (unsigned)(file->width * s + 0.5),
							   (unsigned)(file->height * s + 0.5));

			if (scaled) {
				img = RMakeCenteredImage(scaled, w, h, &under);
				RReleaseImage(scaled);
			}
			break;
		}
		default:
			img = RMakeCenteredImage(file, w, h, &under);
			break;
		}
		RReleaseImage(file);
		return img;
	}
	return NULL;	/* function, builtin, parent: not here */
}

/*
 * A key of the style (Window Maker's: MenuTitleBack, HighlightColor,
 * MenuStyle...): the program's defaults and WMGLOBAL first, then the
 * session's own domain ($XDG_CONFIG_HOME/waymaker/Waymaker), where WPrefs
 * puts the theme. So the menus and title bars of every libwings program
 * wear the style of the compositor's. Read again when the file changes.
 */
WMPropList *W_GetStyleObject(const char *key)
{
	static WMPropList *session;
	static char *path;
	static struct timespec mtime;
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	WMPropList *v = ud ? WMGetUDObjectForKey(ud, key) : NULL;
	WMPropList *k;
	struct stat st;

	if (v)
		return v;
	if (path == NULL)
		path = wdefaultspathfordomain("Waymaker");
	if (stat(path, &st) != 0) {
		if (session)
			WMReleasePropList(session);
		session = NULL;
		mtime.tv_sec = 0;
		return NULL;
	}
	if (session == NULL || st.st_mtim.tv_sec != mtime.tv_sec || st.st_mtim.tv_nsec != mtime.tv_nsec) {
		if (session)
			WMReleasePropList(session);
		session = WMReadPropListFromFile(path);
		if (session && !WMIsPLDictionary(session)) {
			WMReleasePropList(session);
			session = NULL;
		}
		mtime = st.st_mtim;
	}
	if (session == NULL)
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(session, k);
	WMReleasePropList(k);
	return v;
}

/* the texture of a key of the defaults, NULL when it has none */
RImage *WMRenderDefaultsTexture(const char *key, unsigned w, unsigned h)
{
	WMPropList *t = W_GetStyleObject(key);

	return t ? WMRenderTexture(t, w, h) : NULL;
}

/* a color of the defaults (FTitleColor...), the fallback when it has none */
/*
 * The color a texture of the defaults is made of, for what is drawn on it:
 * that of (solid, c), the first of the gradients, that of the pixmaps
 * ((spixmap, file, c)): its first element that is a color.
 */
WMColor *WMCreateDefaultsTextureColor(WMScreen *scr, const char *key, WMColor *fallback)
{
	WMPropList *v = W_GetStyleObject(key);
	RColor c;
	int i;

	for (i = 1; v && WMIsPLArray(v) && i < WMGetPropListItemCount(v); i++) {
		WMPropList *e = WMGetFromPLArray(v, i);

		if (WMIsPLString(e) && RParseColor(WMGetFromPLString(e), &c))
			return WMCreateRGBColor(scr, (unsigned short)(c.red * 257), (unsigned short)(c.green * 257),
						(unsigned short)(c.blue * 257), True);
	}
	return WMRetainColor(fallback);
}

WMColor *WMCreateDefaultsColor(WMScreen *scr, const char *key, WMColor *fallback)
{
	WMPropList *v = W_GetStyleObject(key);
	RColor c;

	if (v && WMIsPLString(v) && RParseColor(WMGetFromPLString(v), &c))
		return WMCreateRGBColor(scr, (unsigned short)(c.red * 257), (unsigned short)(c.green * 257),
					(unsigned short)(c.blue * 257), True);
	return WMRetainColor(fallback);
}

/* --- text that reads on a texture ------------------------------------------- */

/*
 * A style of Window Maker sets the color of a text and the texture under it
 * apart: on a gradient the text may fall where the texture is as dark (or as
 * light) as it is. The text keeps its color where it reads on what is under
 * it (a contrast of READABLE_CONTRAST); else it goes toward white or black, as
 * little as it takes, to the color that reads on the most of it.
 */
#define READABLE_CONTRAST 4.5
#define READABLE_SAMPLES 4096	/* of what is under the text, at most */

/* the relative luminance of 8 bit sRGB */
static double channelLinear(unsigned v)
{
	double c = v / 255.0;

	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double luminanceRGB(unsigned r, unsigned g, unsigned b)
{
	return 0.2126 * channelLinear(r) + 0.7152 * channelLinear(g) + 0.0722 * channelLinear(b);
}

static double contrastOf(double a, double b)
{
	return a > b ? (a + 0.05) / (b + 0.05) : (b + 0.05) / (a + 0.05);
}

/* how much of what is under it (luminances) a text of luminance l reads on */
static double coverage(double l, const double *under, int n)
{
	int i, ok = 0;

	for (i = 0; i < n; i++)
		ok += contrastOf(l, under[i]) >= READABLE_CONTRAST;
	return (double)ok / n;
}

static WMColor *readableOn(WMScreen *scr, WMColor *ink, const double *under, int n)
{
	unsigned r = WMRedComponentOfColor(ink) >> 8, g = WMGreenComponentOfColor(ink) >> 8,
		 b = WMBlueComponentOfColor(ink) >> 8, bestTo = 0;
	double best = coverage(luminanceRGB(r, g, b), under, n), bestT = 0;
	int to, step;

	/* toward white, toward black: the least change that reads on it all, else on the most */
	for (step = 1; step <= 10 && best < 1.0; step++) {
		double t = step / 10.0;

		for (to = 0; to <= 1; to++) {
			unsigned end = to ? 0 : 255;
			double c = coverage(luminanceRGB((unsigned)(r + (end - (double)r) * t + 0.5),
							 (unsigned)(g + (end - (double)g) * t + 0.5),
							 (unsigned)(b + (end - (double)b) * t + 0.5)), under, n);

			if (c > best + 0.02) {
				best = c;
				bestT = t;
				bestTo = end;
			}
		}
	}
	if (bestT == 0)
		return WMRetainColor(ink);
	return WMCreateRGBColor(scr, (unsigned short)((r + (bestTo - (double)r) * bestT) * 257),
				(unsigned short)((g + (bestTo - (double)g) * bestT) * 257),
				(unsigned short)((b + (bestTo - (double)b) * bestT) * 257), True);
}

/* every step pixels of (x, y, w, h) in a w x h grid of at most READABLE_SAMPLES */
static int sampleStep(int w, int h)
{
	int step = 1;

	while ((long)(w / step + 1) * (h / step + 1) > READABLE_SAMPLES)
		step++;
	return step;
}

WMColor *WMCreateReadableColor(WMScreen *scr, WMColor *ink, RImage *back, int x, int y, int w, int h)
{
	double under[READABLE_SAMPLES];
	int bpp, i, j, x1, y1, step, n = 0;

	if (ink == NULL || back == NULL)
		return ink ? WMRetainColor(ink) : NULL;
	bpp = back->format == RRGBAFormat ? 4 : 3;
	x1 = x + w > back->width ? back->width : x + w;
	y1 = y + h > back->height ? back->height : y + h;
	x = x < 0 ? 0 : x;
	y = y < 0 ? 0 : y;
	step = sampleStep(x1 - x, y1 - y);
	for (j = y; j < y1; j += step)
		for (i = x; i < x1 && n < READABLE_SAMPLES; i += step) {
			const unsigned char *d = back->data + ((size_t)j * (size_t)back->width + (size_t)i) * (size_t)bpp;

			under[n++] = luminanceRGB(d[0], d[1], d[2]);
		}
	return n ? readableOn(scr, ink, under, n) : WMRetainColor(ink);
}

WMColor *WMCreateReadableColorOn(WMScreen *scr, WMColor *ink, WMColor *back)
{
	double l;

	if (ink == NULL || back == NULL)
		return ink ? WMRetainColor(ink) : NULL;
	l = luminanceRGB(WMRedComponentOfColor(back) >> 8, WMGreenComponentOfColor(back) >> 8,
			 WMBlueComponentOfColor(back) >> 8);
	return readableOn(scr, ink, &l, 1);
}

WMColor *W_CreateReadableColorOnPixels(WMScreen *scr, WMColor *ink, const uint32_t *pixels, size_t stride, int x,
				       int y, int w, int h)
{
	double under[READABLE_SAMPLES];
	int i, j, step = sampleStep(w, h), n = 0;

	for (j = y; j < y + h; j += step)
		for (i = x; i < x + w && n < READABLE_SAMPLES; i += step) {
			uint32_t px = pixels[(size_t)j * stride + (size_t)i];

			under[n++] = luminanceRGB(px >> 16 & 0xff, px >> 8 & 0xff, px & 0xff);
		}
	return n ? readableOn(scr, ink, under, n) : WMRetainColor(ink);
}
