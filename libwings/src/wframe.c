/*
 * wframe.c -- WMFrame: a titled relief around a group of widgets
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static int heightForWidth(WMWidget *w, int width);
static Bool measuresItself(WMWidget *w);
static const WMMeasureProcs measureProcs = { measuresItself, preferredSize, heightForWidth };

typedef struct W_Frame {
	W_Class widgetClass;
	W_View *view;
	char *caption;
	WMColor *textColor;
	WMTitlePosition titlePosition;
	WMReliefType relief;
} Frame;

#define DEFAULT_RELIEF WRGroove
#define DEFAULT_TITLE_POSITION WTPAtTop
#define DEFAULT_WIDTH 40
#define DEFAULT_HEIGHT 40
#define TITLE_GAP 4	/* a title outside the border, or inside it: this far from it */

static void paintFrame(WMView *view, WMPainter *p, void *data)
{
	Frame *fPtr = data;
	WMScreen *scr = view->screen;
	WMFont *font = scr->normalFont;
	int tx = 0, ty, tw = 0, th, fy, fh, tlen;
	Bool drawTitle;

	tlen = fPtr->caption ? (int)strlen(fPtr->caption) : 0;
	th = tlen ? (int)WMFontHeight(font) : 0;

	switch (fPtr->titlePosition) {
	case WTPAboveTop:
		ty = 0;
		fy = th + TITLE_GAP;
		fh = (int)view->size.height - fy;
		break;
	case WTPAtTop:
		ty = 0;
		fy = th / 2;
		fh = (int)view->size.height - fy;
		break;
	case WTPBelowTop:
		ty = TITLE_GAP;
		fy = 0;
		fh = (int)view->size.height;
		break;
	case WTPAboveBottom:
		ty = (int)view->size.height - th - TITLE_GAP;
		fy = 0;
		fh = (int)view->size.height;
		break;
	case WTPAtBottom:
		ty = (int)view->size.height - th;
		fy = 0;
		fh = (int)view->size.height - th / 2;
		break;
	case WTPBelowBottom:
		ty = (int)view->size.height - th;
		fy = 0;
		fh = (int)view->size.height - th - TITLE_GAP;
		break;
	default:
		ty = 0;
		fy = 0;
		fh = (int)view->size.height;
		break;
	}
	drawTitle = tlen > 0 && fPtr->titlePosition != WTPNoTitle;
	if (drawTitle) {
		tw = WMWidthOfString(font, fPtr->caption, tlen);
		tx = ((int)view->size.width - tw) / 2;
	}

	if (fh > 0)
		W_PaintViewBezel(p, view, W_BezelGroup, 0, fy, view->size.width, (unsigned)fh, fPtr->relief);
	if (drawTitle) {
		/* the title cuts the relief: clear behind it, then draw */
		WMPaintFillRect(p, view->backColor, tx, ty, (unsigned)tw, (unsigned)th);
		WMPaintString(p, font, fPtr->textColor ? fPtr->textColor : W_ViewTextColor(view), tx, ty,
			      fPtr->caption, tlen);
	}
}

static void handleEvents(WMEvent *event, void *data)
{
	Frame *fPtr = data;

	if (event->type == DestroyNotify) {
		wfree(fPtr->caption);
		WMReleaseColor(fPtr->textColor);
		wfree(fPtr);
	}
}

/* untitled and not flat, the whole frame is its relief: rounded in the soft look, what is behind in its corners */
static void updateRound(Frame *fPtr)
{
	Bool titled = fPtr->caption && *fPtr->caption && fPtr->titlePosition != WTPNoTitle;

	W_SetViewRoundKind(fPtr->view, !titled && fPtr->relief != WRFlat ? W_BezelGroup : -1);
}

WMFrame *WMCreateFrame(WMWidget *parent)
{
	Frame *fPtr = wmalloc(sizeof(Frame));

	fPtr->widgetClass = WC_Frame;
	fPtr->view = W_CreateView(W_VIEW(parent));
	fPtr->view->self = fPtr;
	fPtr->view->measure = &measureProcs;
	fPtr->relief = DEFAULT_RELIEF;
	fPtr->titlePosition = DEFAULT_TITLE_POSITION;
	WMSetViewPaintProc(fPtr->view, paintFrame, fPtr);
	WMCreateEventHandler(fPtr->view, StructureNotifyMask, handleEvents, fPtr);
	updateRound(fPtr);
	W_ResizeView(fPtr->view, DEFAULT_WIDTH, DEFAULT_HEIGHT);
	return fPtr;
}

void WMSetFrameTitlePosition(WMFrame *fPtr, WMTitlePosition position)
{
	fPtr->titlePosition = position;
	updateRound(fPtr);
	W_InvalidateView(fPtr->view);
}

void WMSetFrameRelief(WMFrame *fPtr, WMReliefType relief)
{
	fPtr->relief = relief;
	updateRound(fPtr);
	W_InvalidateView(fPtr->view);
}

void WMSetFrameTitle(WMFrame *fPtr, const char *title)
{
	wfree(fPtr->caption);
	fPtr->caption = title ? wstrdup(title) : NULL;
	updateRound(fPtr);
	W_InvalidateView(fPtr->view);
}

char *WMGetFrameTitle(WMFrame *fPtr)
{
	return fPtr->caption;
}

void WMSetFrameTitleColor(WMFrame *fPtr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(fPtr->textColor);
	fPtr->textColor = color;
	W_InvalidateView(fPtr->view);
}

/* --- what it needs (layout.c): a frame filled by a box, the box and its edges ------------------ */

/* the one view inside it that fills it and measures itself (a box): its content */
static W_View *content(W_View *frame)
{
	W_View *child, *found = NULL;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(frame->children, child, iter) {
		if (!child->flags.expandsToParent || child->self == NULL || !W_WidgetMeasures(child->self))
			continue;
		if (found)
			return NULL;
		found = child;
	}
	return found;
}

static Bool measuresItself(WMWidget *w)
{
	return content(W_VIEW(w)) != NULL;
}

static WMSize preferredSize(WMWidget *w)
{
	W_View *c = content(W_VIEW(w));
	WMSize size;

	if (c == NULL)
		return W_VIEW(w)->size;
	size = WMGetWidgetPreferredSize(c->self);
	size.width += (unsigned)(c->expandLeft + c->expandRight);
	size.height += (unsigned)(c->expandTop + c->expandBottom);
	return size;
}

static int heightForWidth(WMWidget *w, int width)
{
	W_View *c = content(W_VIEW(w));
	int h;

	if (c == NULL)
		return -1;
	h = W_PreferredHeightForWidth(c->self, width - c->expandLeft - c->expandRight);
	if (h < 0)
		h = (int)WMGetWidgetPreferredSize(c->self).height;
	return h + c->expandTop + c->expandBottom;
}
