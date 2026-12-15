/*
 * balloon.c -- help balloons (tooltips)
 *
 * A balloon is a tooltip surface with the rounded, pointed shape of the
 * WINGs balloons, drawn with antialiased edges into an ARGB buffer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <math.h>

#define SMALL_VIEW 48	/* this wide or less (zoomed): the balloon at its middle */
#define DEFAULT_DELAY 500
#define SPACE 12	/* height of the pointer */
#define RADIUS 7
#define TEXT_X 8	/* the text inside the balloon */
#define TEXT_Y 5
#define MAX_TEXT_W 300	/* a longer text wraps */
#define BALLOON_FONT 12	/* the balloons' text, in pixels */

struct W_Balloon {
	W_View *view;	/* the tooltip top level */
	WMColor *backColor;
	WMColor *textColor;
	WMFont *font;
	WMAlignment alignment;
	int delay;
	Bool enabled;
	Bool visible;
	WMHandlerID timer;
	W_View *forView;
	char *text;
	unsigned textWidth, textHeight;
	/* what it points at, in root coordinates: the x of its tip, the view's top and bottom */
	int anchorX, anchorTop, anchorBottom;
};

/*
 * Inside the balloon at a point (x, y), its edges inset by `inset`: the
 * rounded body, and the pointer, a right triangle whose base lies on the
 * body's edge from `tip` along it and whose point reaches the outer edge
 * at `tip` (the WINGs balloon's). tipSide: TIP_UP, TIP_DOWN, TIP_LEFT,
 * TIP_RIGHT; flip: the triangle's base goes the other way along the edge.
 */
enum { TIP_UP, TIP_DOWN, TIP_LEFT, TIP_RIGHT };

static Bool inBalloon(double x, double y, int w, int h, int tipSide, int tip, Bool flip, double inset)
{
	double l = inset, r = w - inset, t = inset, b = h - inset, rad = RADIUS - inset, along, out, frac;

	if (tipSide == TIP_UP)
		t += SPACE;
	else if (tipSide == TIP_DOWN)
		b -= SPACE;
	else if (tipSide == TIP_LEFT)
		l += SPACE;
	else
		r -= SPACE;
	if (x >= l && x <= r && y >= t && y <= b) {
		double cx = x < l + rad ? l + rad : (x > r - rad ? r - rad : x);
		double cy = y < t + rad ? t + rad : (y > b - rad ? b - rad : y);

		if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= rad * rad)
			return True;
	}
	/* the pointer: how far out from the body (0 at its edge, 1 at the point), where along the edge */
	switch (tipSide) {
	case TIP_UP:
		out = (t - y) / (SPACE - inset * 1.5);
		along = x;
		break;
	case TIP_DOWN:
		out = (y - b) / (SPACE - inset * 1.5);
		along = x;
		break;
	case TIP_LEFT:
		out = (l - x) / (SPACE - inset * 1.5);
		along = y;
		break;
	default:
		out = (x - r) / (SPACE - inset * 1.5);
		along = y;
		break;
	}
	if (out < 0 || out > 1)
		return False;
	frac = 1 - out;	/* the width of the triangle there, in SPACEs */
	along = flip ? tip - along : along - tip;
	return along >= inset * 0.5 - 0.5 && along <= frac * SPACE - inset * 0.5;
}

/* a color between two: t = 0 the first, 1 the second (premultiplied ARGB) */
static uint32_t mixPixel(uint32_t a, uint32_t b, unsigned t)
{
	unsigned i, out = 0;

	for (i = 0; i < 32; i += 8) {
		unsigned ca = (a >> i) & 0xff, cb = (b >> i) & 0xff;

		out |= ((ca * (255 - t) + cb * t) / 255) << i;
	}
	return out;
}

/*
 * The balloon: its fill, a one pixel line around it (counted apart from the
 * fill, so it stays sharp), the text. Classic WINGs colors, or the theme's.
 */
static void drawBalloon(WMPainter *p, W_Balloon *bal, WMScreen *scr, const char *text, int tipSide, int tip, Bool flip,
			int w, int h)
{
	WMColor *back = scr->themed ? scr->base : bal->backColor;
	WMColor *ink = scr->themed ? scr->text : bal->textColor;
	WMColor *line = scr->themed ? scr->text : scr->black;
	uint32_t fill = W_ColorToPixel(back), edge = W_ColorToPixel(line);

	/* the soft look: the shape kept, in the panels' colors: the base, the text, a quiet line */
	if (scr->look.soft) {
		ink = scr->text;
		fill = W_ColorToPixel(scr->base);
		edge = W_MixPixels(fill, W_ColorToPixel(scr->text), 0.3);
	}
	int x, y, tx = TEXT_X, ty = TEXT_Y, tw = w - 2 * TEXT_X;

	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			int sx, sy, outer = 0, inner = 0;

			for (sy = 0; sy < 5; sy++)
				for (sx = 0; sx < 5; sx++) {
					double px = x + (sx + 0.5) / 5.0, py = y + (sy + 0.5) / 5.0;

					if (inBalloon(px, py, w, h, tipSide, tip, flip, 0.0)) {
						outer++;
						if (inBalloon(px, py, w, h, tipSide, tip, flip, 1.0))
							inner++;
					}
				}
			if (outer) {
				/* the line where outer and inner differ, the fill inside; the coverage as alpha */
				uint32_t px = mixPixel(fill, edge, (unsigned)((outer - inner) * 255 / outer));
				unsigned cov = (unsigned)(outer * 255 / 25);

				W_PaintSetRect(p, x, y, 1, 1, mixPixel(0, px, cov));
			}
		}
	}
	if (tipSide == TIP_UP)
		ty += SPACE;
	else if (tipSide == TIP_LEFT)
		tx += SPACE;
	if (tipSide == TIP_LEFT || tipSide == TIP_RIGHT)
		tw -= SPACE;
	WMPaintText(p, bal->font, ink, tx, ty, tw, bal->alignment, True, text, (int)strlen(text));
}


/*
 * Where the tip goes, from where the balloon is (the backend may have put
 * it elsewhere than asked: flipped over its view, slid along the edge of
 * the output): pointing down when it is over the view, else up; at the x
 * of the anchor, its triangle turned the other way near the right end.
 */
static void balloonTip(W_Balloon *bal, int w, int *tipSide, int *tip, Bool *flip)
{
	W_View *v = bal->view;
	double z = W_ViewZoom(v);
	int bh = (int)floor(v->size.height * z + 0.5);
	int t = (int)floor((bal->anchorX - v->pos.x) / z + 0.5);

	/* over the view: its bottom no lower than the view's middle */
	*tipSide = v->pos.y + bh <= (bal->anchorTop + bal->anchorBottom) / 2 ? TIP_DOWN : TIP_UP;
	t = WMAX(RADIUS, WMIN(w - RADIUS, t));
	*flip = t + SPACE > w - RADIUS && t - SPACE >= RADIUS;
	*tip = t;
}

static void paintBalloon(WMView *view, WMPainter *p, void *data)
{
	W_Balloon *bal = data;
	int w = (int)view->size.width, h = (int)view->size.height, tipSide, tip;
	Bool flip;

	balloonTip(bal, w, &tipSide, &tip, &flip);
	drawBalloon(p, bal, view->screen, bal->text, tipSide, tip, flip, w, h);
}

void W_InitBalloons(WMScreen *scr)
{
	W_Balloon *bal = wmalloc(sizeof(W_Balloon));

	bal->backColor = WMCreateRGBColor(scr, 0xffff, 0xffff, 0xd9d9, True);
	bal->textColor = WMRetainColor(scr->black);
	bal->font = WMSystemFontOfSize(scr, BALLOON_FONT);
	bal->alignment = WALeft;
	bal->delay = DEFAULT_DELAY;
	bal->enabled = True;
	scr->balloon = bal;
}

void W_ReleaseBalloons(WMScreen *scr)
{
	W_Balloon *bal = scr->balloon;

	if (bal == NULL)
		return;
	if (bal->timer)
		WMDeleteTimerHandler(bal->timer);
	if (bal->view) {
		W_DestroyView(bal->view);	/* no-op if the screen already did */
		W_ReleaseView(bal->view);
	}
	WMReleaseColor(bal->backColor);
	WMReleaseColor(bal->textColor);
	WMReleaseFont(bal->font);
	wfree(bal->text);
	wfree(bal);
	scr->balloon = NULL;
}

void W_BalloonHide(WMScreen *scr)
{
	W_Balloon *bal = scr->balloon;

	if (bal == NULL)
		return;
	if (bal->timer) {
		WMDeleteTimerHandler(bal->timer);
		bal->timer = NULL;
	}
	if (bal->visible && bal->view)
		W_UnmapView(bal->view);
	bal->visible = False;
	bal->forView = NULL;
}

static void showBalloon(void *data)
{
	W_View *view = data;
	WMScreen *scr = view->screen;
	W_Balloon *bal = scr->balloon;
	WMPoint pos;
	int w, h, x, y, anchor, maxText = MAX_TEXT_W;
	Bool same = False;
	WMRect area;

	bal->timer = NULL;
	if (view->flags.dead || view->balloonText == NULL || !W_IsViewVisible(view))
		return;

	wfree(bal->text);
	bal->text = wstrdup(view->balloonText);
	bal->textWidth = (unsigned)WMWidthOfString(bal->font, bal->text, -1);
	if (bal->textWidth > (unsigned)maxText)
		bal->textWidth = (unsigned)maxText;
	bal->textHeight = (unsigned)WMGetTextHeight(bal->font, bal->text, (int)bal->textWidth, True);
	w = (int)bal->textWidth + 2 * TEXT_X;
	h = (int)bal->textHeight + 2 * TEXT_Y + SPACE;

	/*
	 * Under the view, its tip under the pointer: a wide view (a check box
	 * with its label, a row the width of the window) does not get its
	 * balloon far away at its middle. The middle when the pointer is
	 * elsewhere (shown from the keyboard), and for a small view. Over the
	 * view when there is no room under it, slid along to stay on the
	 * output: never on the view it is about. Where the window is only the
	 * compositor may know, so the backend is given the view's rectangle
	 * (the surface's anchor) and says where the balloon went; the tip is
	 * drawn from there (balloonTip).
	 */
	pos = WMGetViewScreenPosition(view);
	{
		double z = W_ViewZoom(view);
		int vw = (int)floor(view->size.width * z + 0.5), vh = (int)floor(view->size.height * z + 0.5);
		/* the balloon at the zoom of its window: its size on the screen */
		int bw = (int)floor(w * z + 0.5), bh = (int)floor(h * z + 0.5), offset = (int)floor(2 * SPACE * z + 0.5);

		anchor = pos.x + vw / 2;
		/* a small view (an icon, a mark over a picture): its middle, not the edge the pointer came in by */
		if (vw > SMALL_VIEW && scr->pointerWindow == W_TopLevelOfView(view) && scr->lastX >= pos.x && scr->lastX < pos.x + vw &&
		    scr->lastY >= pos.y && scr->lastY < pos.y + vh)
			anchor = scr->lastX;
		bal->anchorX = anchor;
		bal->anchorTop = pos.y;
		bal->anchorBottom = pos.y + vh;

		/* where it goes when the backend places nothing itself (the area known here) */
		area = WMGetScreenAreaAt(scr, anchor, pos.y + vh / 2);
		x = anchor - offset;
		y = pos.y + vh;
		if (y + bh > area.pos.y + (int)area.size.height && pos.y - bh >= area.pos.y)
			y = pos.y - bh;
		if (x + bw > area.pos.x + (int)area.size.width)
			x = area.pos.x + (int)area.size.width - bw;
		if (x < area.pos.x)
			x = area.pos.x;

		if (bal->view == NULL) {
			bal->view = W_CreateTopView(scr, WMSurfaceTooltip);
			W_RetainView(bal->view);
			bal->view->flags.transparent = 1;
			bal->view->flags.ignoreMouse = 1;
			bal->view->level = WMPopUpWindowLevel;
			WMSetViewPaintProc(bal->view, paintBalloon, bal);
		}
		bal->view->ownerView = W_TopLevelOfView(view);
		W_FollowOwnerZoom(bal->view);
		if (bal->view->surface == NULL)
			W_RealizeView(bal->view);
		if (bal->view->surface) {
			WMSurface *s = bal->view->surface;
			Bool moved = s->anchor.pos.x != anchor || s->anchor.pos.y != pos.y ||
				     (int)s->anchor.size.height != WMAX(1, vh) || bal->view->size.width != (unsigned)w ||
				     bal->view->size.height != (unsigned)h;

			/* shown for another view (the pointer gone on to the next one, a child of it): a
			 * popup takes its place when mapped, so mapped again where it now belongs */
			if (bal->visible && bal->view->flags.mapped && moved)
				W_UnmapView(bal->view);
			same = bal->visible && bal->view->flags.mapped;	/* where the backend put it, kept */
			s->anchor.pos.x = anchor;
			s->anchor.pos.y = pos.y;
			s->anchor.size.width = 1;
			s->anchor.size.height = (unsigned)WMAX(1, vh);
			s->anchorOffset = -offset;
		}
	}
	if (!same) {
		W_MoveView(bal->view, x, y);
		W_ResizeView(bal->view, (unsigned)w, (unsigned)h);
	}
	W_MapView(bal->view);
	W_InvalidateView(bal->view);
	bal->visible = True;
	bal->forView = view;
}

void W_BalloonHandleEnterView(W_View *view)
{
	W_Balloon *bal = view->screen->balloon;

	if (bal == NULL || !bal->enabled || view->balloonText == NULL)
		return;
	if (bal->timer)
		WMDeleteTimerHandler(bal->timer);
	if (bal->visible) {
		/* moving between views with balloons shows the next at once */
		showBalloon(view);
		return;
	}
	bal->timer = WMAddTimerHandler(bal->delay, showBalloon, view);
}

void W_BalloonHandleLeaveView(W_View *view)
{
	W_Balloon *bal = view->screen->balloon;

	if (bal == NULL)
		return;
	if (bal->forView == view || (bal->timer && view->balloonText))
		W_BalloonHide(view->screen);
}

void WMSetBalloonTextForView(const char *text, WMView *view)
{
	wfree(view->balloonText);
	view->balloonText = text ? wstrdup(text) : NULL;
}

void WMSetBalloonTextAlignment(WMScreen *scr, WMAlignment alignment)
{
	scr->balloon->alignment = alignment;
}

void WMSetBalloonFont(WMScreen *scr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(scr->balloon->font);
	scr->balloon->font = font;
}

void WMSetBalloonTextColor(WMScreen *scr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(scr->balloon->textColor);
	scr->balloon->textColor = color;
}

void WMSetBalloonDelay(WMScreen *scr, int delay)
{
	scr->balloon->delay = delay;
}

void WMSetBalloonEnabled(WMScreen *scr, Bool flag)
{
	scr->balloon->enabled = flag;
	if (!flag)
		W_BalloonHide(scr);
}

Bool WMIsBalloonVisible(WMScreen *scr)
{
	return scr->balloon && scr->balloon->visible;
}

/*
 * A balloon drawn into a painter of the caller's (the compositor's
 * balloons over the icons of the dock and the title bars): the size it
 * needs for a text, then the drawing, pointing up at the left by default.
 */
WMSize WMBalloonSizeForText(WMScreen *scr, const char *text, Bool sideways)
{
	W_Balloon *bal = scr->balloon;
	WMSize s = { 0, 0 };
	unsigned tw;

	if (bal == NULL || text == NULL)
		return s;
	tw = (unsigned)WMWidthOfString(bal->font, text, -1);
	if (tw > MAX_TEXT_W)
		tw = MAX_TEXT_W;
	s.width = tw + 2 * TEXT_X + (sideways ? SPACE : 0);
	s.height = (unsigned)WMGetTextHeight(bal->font, text, (int)tw, True) + 2 * TEXT_Y + (sideways ? 0 : SPACE);
	return s;
}

void WMPaintBalloon(WMPainter *p, WMScreen *scr, const char *text, int width, int height, WMBalloonPoint point,
		    int tip, Bool flip)
{
	static const int sides[] = { TIP_UP, TIP_DOWN, TIP_LEFT, TIP_RIGHT };

	if (scr->balloon == NULL || text == NULL)
		return;
	drawBalloon(p, scr->balloon, scr, text, sides[point], tip, flip, width, height);
}
