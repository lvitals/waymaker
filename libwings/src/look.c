/*
 * look.c -- InterfaceStyle: the classic reliefs or the soft look
 *
 * Widgets draw their borders through W_PaintBezel and the focus through
 * W_PaintFocusRect. In the classic look these are WINGs' reliefs, pixel
 * for pixel; in the soft look the same rectangles get rounded corners, a
 * thin border and a ring of the accent color, all from one geometry:
 *
 *   radius   small 4, control 6, card 8, menu 8, window 10 (InterfaceCornerScale times)
 *   inside   a radius one less for each pixel inside a border (concentric)
 *
 * The corners outside a rounded shape are filled with the color behind
 * the widget: views have no surface of their own, they paint into their
 * top level's.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>
#include <stdlib.h>
#include <strings.h>

const char *WMInterfaceStyleDidChangeNotification = "WMInterfaceStyleDidChangeNotification";

#define MIN_SCALE 0.5
#define MAX_SCALE 1.5

/* the radii at scale 1, by WMInterfaceCorner */
static const int baseRadius[] = { 4, 6, 8, 8, 10 };

/* a number written with a point or a comma, whatever the language: 0 when it is none */
static double parseScale(const char *s)
{
	double v = 0, unit = 1;
	Bool frac = False;

	if (s == NULL)
		return 0;
	for (; *s; s++) {
		if (*s >= '0' && *s <= '9') {
			if (frac) {
				unit /= 10;
				v += (*s - '0') * unit;
			} else {
				v = v * 10 + (*s - '0');
			}
		} else if ((*s == '.' || *s == ',') && !frac) {
			frac = True;
		} else {
			return 0;
		}
	}
	return v;
}

/* InterfaceStyle, InterfaceCornerScale (WMGLOBAL or the application domain): True when they changed */
Bool W_LoadLookDefaults(WMScreen *scr)
{
	WMUserDefaults *ud = WMGetStandardUserDefaults();
	const char *style;
	Bool soft = scr->look.soft;
	double scale = 1.0;

	if (!scr->look.own) {
		style = ud ? WMGetUDStringForKey(ud, "InterfaceStyle") : NULL;
		/* unset: the soft look (modern); the classic one only when it is asked */
		soft = !(style && strcasecmp(style, "classic") == 0);
	}
	if (ud && WMGetUDStringForKey(ud, "InterfaceCornerScale"))
		scale = parseScale(WMGetUDStringForKey(ud, "InterfaceCornerScale"));
	if (!(scale >= MIN_SCALE && scale <= MAX_SCALE))
		scale = 1.0;
	if (soft == scr->look.soft && scale == scr->look.scale)
		return False;
	scr->look.soft = soft;
	scr->look.scale = scale;
	return True;
}

WMInterfaceStyle WMGetInterfaceStyle(WMScreen *scr)
{
	return scr->look.soft ? WISSoft : WISClassic;
}

void WMSetInterfaceStyle(WMScreen *scr, WMInterfaceStyle style)
{
	W_View *top;
	WMArrayIterator iter;

	scr->look.own = True;
	if (scr->look.soft == (style == WISSoft))
		return;
	scr->look.soft = style == WISSoft;
	W_ReleaseDecorations(scr);
	WMPostNotificationName(WMInterfaceStyleDidChangeNotification, scr, NULL);
	WM_ITERATE_ARRAY(scr->topLevels, top, iter) {
		W_RedisplayView(top);
	}
}

int WMInterfaceCornerRadius(WMScreen *scr, WMInterfaceCorner corner)
{
	if (!scr->look.soft || (int)corner < 0 || corner > WICWindow)
		return 0;
	return (int)floor(baseRadius[corner] * (scr->look.scale > 0 ? scr->look.scale : 1.0) + 0.5);
}

/* --- the borders of the widgets ----------------------------------------- */

/* the kind of corner of each kind of border; -1: a pill (half the short side) */
static const int bezelCorner[] = {
	[W_BezelButton] = WICControl,
	[W_BezelPopUp] = WICControl,
	[W_BezelField] = WICControl,
	[W_BezelCard] = WICCard,
	[W_BezelGroup] = WICCard,
	[W_BezelTab] = WICSmall,
	[W_BezelTrack] = -1,
	[W_BezelKnob] = WICSmall,
	[W_BezelWell] = WICControl,
	[W_BezelPanel] = WICMenu
};

int W_BezelRadius(WMScreen *scr, W_BezelKind kind, unsigned width, unsigned height)
{
	int shortSide = (int)WMIN(width, height), r;

	if (!scr->look.soft)
		return 0;
	r = bezelCorner[kind] < 0 ? shortSide / 2 : WMInterfaceCornerRadius(scr, (WMInterfaceCorner)bezelCorner[kind]);
	return WMIN(r, shortSide / 2);
}

/* the color a view is painted in */
static WMColor *faceOf(W_View *view)
{
	W_View *v = view ? W_ViewPaintedBy(view) : NULL;

	return v && v->backColor ? v->backColor : NULL;
}

/* the color behind a view, where its rounded corners leave it; False: an image, or none (a top level) */
static Bool behind(W_View *view, uint32_t *px)
{
	W_View *parent = view && view->parent ? W_ViewPaintedBy(view->parent) : NULL;

	if (parent == NULL || parent->backImage)
		return False;
	*px = W_ColorToPixel(parent->backColor ? parent->backColor : view->screen->gray);
	return True;
}

static Bool heldDown(W_BezelKind kind, WMReliefType relief)
{
	if (relief == WRPushed)
		return True;
	return relief == WRSunken && (kind == W_BezelButton || kind == W_BezelPopUp || kind == W_BezelTab ||
				      kind == W_BezelKnob || kind == W_BezelPanel || kind == W_BezelWell);
}

static void softBezel(WMPainter *p, W_View *view, W_BezelKind kind, int x, int y, unsigned width, unsigned height,
		      WMReliefType relief)
{
	WMScreen *scr = p->screen;
	WMColor *own = faceOf(view);
	uint32_t text = W_ColorToPixel(scr->text), face, under = 0, line;
	double r = W_BezelRadius(scr, kind, width, height);
	Bool whole = view && x == 0 && y == 0 && width == view->size.width && height == view->size.height;
	Bool corners = True;

	if (relief == WRFlat || width == 0 || height == 0)
		return;
	face = W_ColorToPixel(own ? own : scr->gray);
	if (whole)
		corners = behind(view, &under);
	else
		under = face;	/* a part of the view: its own color around it */
	if (heldDown(kind, relief))
		W_PaintRoundRect(p, W_ScalePixel(text, 0.12), W_ScalePixel(text, 0.12), x, y, width, height, r);
	/* the corners: the color behind the widget, or the widget's own around a part of it */
	if (corners)
		W_PaintRoundCorners(p, under, x, y, width, height, r);
	switch (relief) {
	case WRGroove:
	case WRRidge:
		line = W_ColorToPixel(scr->separator);
		break;
	case WRSimple:
		line = W_MixPixels(face, text, 0.5);
		break;
	default:
		line = W_MixPixels(face, text, kind == W_BezelTrack ? 0.22 : 0.3);
		break;
	}
	W_PaintRoundRectOutline(p, line, x, y, width, height, r, 1);
}

void W_PaintBezel(WMPainter *p, W_View *view, W_BezelKind kind, int x, int y, unsigned width, unsigned height,
		  WMReliefType relief)
{
	if (p->screen->look.soft)
		softBezel(p, view, kind, x, y, width, height, relief);
	else
		WMPaintRelief(p, x, y, width, height, relief);
}

void W_PaintViewBezel(WMPainter *p, W_View *view, W_BezelKind kind, int x, int y, unsigned width,
		      unsigned height, WMReliefType relief)
{
	if (p->screen->look.soft)
		softBezel(p, view, kind, x, y, width, height, relief);
	else
		W_PaintViewRelief(p, view, x, y, width, height, relief);
}

/*
 * The corners of a view outside a rounding: made transparent on a top level
 * (a menu, a balloon: what is under it shows), in the color behind it
 * inside another view (a menu drawn in a window, as the menu editor's).
 */
void W_RoundViewCorners(WMPainter *p, W_View *view, double x, double y, double w, double h, double r)
{
	uint32_t under;

	if (view->parent == NULL)
		W_ClearRoundCorners(p, x, y, w, h, r);
	else if (behind(view, &under))
		W_PaintRoundCorners(p, under, x, y, w, h, r);
}

/* --- a picture of each look: the choice of a settings page ------------------------------ */

/* a line of text, as a picture this small shows it: a bar of the ink, its ends round */
static void textBar(WMPainter *p, uint32_t ink, double x, double cy, double w)
{
	W_PaintRoundRect(p, ink, ink, x, cy - 1.5, w, 3, 1.5);
}

/* a push button, the default one (what Return does) as each look marks it */
static void previewButton(WMPainter *p, int x, int y, int w, int h, Bool isDefault)
{
	WMScreen *scr = p->screen;
	uint32_t face = W_ColorToPixel(scr->gray), text = W_ColorToPixel(scr->text), ink = text;

	if (scr->look.soft) {
		uint32_t fill = isDefault ? W_ColorToPixel(scr->accent) : face;
		double r = W_BezelRadius(scr, W_BezelButton, (unsigned)w, (unsigned)h);

		W_PaintRoundRect(p, W_MixPixels(fill, 0xffffffffu, 0.3), fill, x, y, w, h, r);
		W_PaintRoundRectOutline(p, isDefault ? W_MixPixels(fill, 0xff000000u, 0.25) : W_MixPixels(face, text, 0.3),
					x, y, w, h, r, 1);
		if (isDefault)
			ink = W_ColorToPixel(scr->nextWhite);
		textBar(p, W_ScalePixel(ink, 0.8), x + w / 4.0, y + h / 2.0, w / 2.0);
		return;
	}
	WMPaintFillRect(p, scr->gray, x, y, (unsigned)w, (unsigned)h);
	WMPaintRelief(p, x, y, (unsigned)w, (unsigned)h, WRRaised);
	textBar(p, W_ScalePixel(ink, 0.8), x + w / 5.0, y + h / 2.0, w * (isDefault ? 0.4 : 0.6));
	if (isDefault) {
		WMPixmap *arrow = W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW);

		if (arrow) {
			WMSize s = WMGetPixmapSize(arrow);

			WMPaintPixmap(p, arrow, x + w - (int)s.width - 5, y + (h - (int)s.height) / 2);
		}
	}
}

void WMPaintInterfacePreview(WMScreen *scr, WMPainter *p, int x, int y, int width, int height,
			     WMInterfaceStyle style)
{
	Bool was = scr->look.soft;
	WMDecoration d;
	uint32_t face, text, base;
	int th, by, bw, bh = 20, pad = 12, fh = 20, gap = 8, row;
	double r;

	scr->look.soft = style == WISSoft;
	face = W_ColorToPixel(scr->gray);
	text = W_ColorToPixel(scr->text);
	base = W_ColorToPixel(scr->base);
	r = WMInterfaceCornerRadius(scr, WICWindow);
	/* the title bar as the compositor draws it in that look, no title */
	memset(&d, 0, sizeof(d));
	d.title = "";
	d.width = (unsigned)width;
	d.focused = True;
	WMPaintDecorationTitlePreview(scr, p, x, y, &d, scr->look.soft ? "modern" : "classic", NULL, 0, NULL);
	th = WMDecorationTitleHeight(scr);
	/* the window: the face under the bar, rounded at the bottom in the soft look */
	WMPainterPushClip(p, x, y + th, (unsigned)width, (unsigned)WMAX(height - th, 1));
	if (scr->look.soft) {
		W_PaintRoundRect(p, face, face, x, y, width, height, r);
		W_PaintRoundRectOutline(p, W_MixPixels(face, text, 0.35), x, y, width, height, r, 1);
	} else {
		WMPaintFillRect(p, scr->gray, x, y + th, (unsigned)width, (unsigned)(height - th));
		WMPaintRect(p, scr->black, x, y, (unsigned)width, (unsigned)height);
	}
	WMPainterPopClip(p);
	/* labels and their fields, as many as fit above the buttons with a gap between them */
	for (row = 0; th + pad + (row + 1) * (fh + gap) + gap + bh + pad <= height; row++) {
		int fx = x + pad + width / 5 + 8, fy = y + th + pad + row * (fh + gap), fw = width - (fx - x) - pad;

		textBar(p, W_ScalePixel(text, 0.7), x + pad, fy + fh / 2.0, width / (row % 2 ? 7.0 : 5.0));
		if (scr->look.soft) {
			double fr = W_BezelRadius(scr, W_BezelField, (unsigned)fw, (unsigned)fh);

			W_PaintRoundRect(p, base, base, fx, fy, fw, fh, fr);
			W_PaintRoundRectOutline(p, W_MixPixels(face, text, 0.3), fx, fy, fw, fh, fr, 1);
		} else {
			WMPaintFillRect(p, scr->base, fx, fy, (unsigned)fw, (unsigned)fh);
			WMPaintRelief(p, fx, fy, (unsigned)fw, (unsigned)fh, WRSunken);
		}
		textBar(p, W_ScalePixel(text, 0.45), fx + 6, fy + fh / 2.0, fw / (row % 2 ? 3.0 : 2.0));
	}
	/* two buttons at the bottom right, the default one last */
	bw = (width - 2 * pad - 8) / 3;
	by = y + height - pad - bh;
	previewButton(p, x + width - pad - 2 * bw - 8, by, bw, bh, False);
	previewButton(p, x + width - pad - bw, by, bw, bh, True);
	scr->look.soft = was;
}
