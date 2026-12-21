/*
 * widgets.c -- functions common to every widget
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static int userWidgetCount = 0;

int W_RegisterUserWidget(void)
{
	userWidgetCount++;
	return WC_UserWidget + userWidgetCount - 1;
}

WMPoint wmkpoint(int x, int y)
{
	WMPoint point;

	point.x = x;
	point.y = y;
	return point;
}

WMSize wmksize(unsigned int width, unsigned int height)
{
	WMSize size;

	size.width = width;
	size.height = height;
	return size;
}

WMRect wmkrect(int x, int y, unsigned int width, unsigned int height)
{
	WMRect rect;

	rect.pos.x = x;
	rect.pos.y = y;
	rect.size.width = width;
	rect.size.height = height;
	return rect;
}

WMScreen *WMWidgetScreen(WMWidget *w)
{
	return W_VIEW(w)->screen;
}

WMView *WMWidgetView(WMWidget *w)
{
	return W_VIEW(w);
}

void WMUnmapWidget(WMWidget *w)
{
	W_UnmapView(W_VIEW(w));
}

void WMMapWidget(WMWidget *w)
{
	W_MapView(W_VIEW(w));
}

Bool WMWidgetIsMapped(WMWidget *w)
{
	return W_VIEW(w)->flags.mapped;
}

void WMRaiseWidget(WMWidget *w)
{
	W_RaiseView(W_VIEW(w));
}

void WMLowerWidget(WMWidget *w)
{
	W_LowerView(W_VIEW(w));
}

void WMMoveWidget(WMWidget *w, int x, int y)
{
	W_MoveView(W_VIEW(w), x, y);
}

void WMResizeWidget(WMWidget *w, unsigned int width, unsigned int height)
{
	W_ResizeView(W_VIEW(w), width, height);
}

void WMSetWidgetBackgroundColor(WMWidget *w, WMColor *color)
{
	W_SetViewBackgroundColor(W_VIEW(w), color);
}

WMColor *WMGetWidgetBackgroundColor(WMWidget *w)
{
	return W_VIEW(w)->backColor;
}

void WMSetWidgetBackgroundPixmap(WMWidget *w, WMPixmap *pix)
{
	W_SetViewBackgroundPixmap(W_VIEW(w), pix);
}

WMPixmap *WMGetWidgetBackgroundPixmap(WMWidget *w)
{
	return W_VIEW(w)->backImage;
}

void WMMapSubwidgets(WMWidget *w)
{
	W_MapSubviews(W_VIEW(w));
}

void WMUnmapSubwidgets(WMWidget *w)
{
	W_UnmapSubviews(W_VIEW(w));
}

void WMSetWidgetResizeAction(WMWidget *w, WMAction *action, void *clientData)
{
	W_VIEW(w)->resizeAction = action;
	W_VIEW(w)->resizeData = clientData;
}

void WMRealizeWidget(WMWidget *w)
{
	W_RealizeView(W_VIEW(w));
}

void WMReparentWidget(WMWidget *w, WMWidget *newParent, int x, int y)
{
	W_ReparentView(W_VIEW(w), W_VIEW(newParent), x, y);
}

void WMDestroyWidget(WMWidget *widget)
{
	W_View *view = W_VIEW(widget);

	if (view == NULL || view->flags.destroying)
		return;
	W_UnmapView(view);
	W_DestroyView(view);
}

void WMHangData(WMWidget *widget, void *data)
{
	W_VIEW(widget)->hangedData = data;
}

void *WMGetHangedData(WMWidget *widget)
{
	return W_VIEW(widget)->hangedData;
}

unsigned int WMWidgetWidth(WMWidget *w)
{
	W_SettleLayout(W_VIEW(w));
	return W_VIEW(w)->size.width;
}

unsigned int WMWidgetHeight(WMWidget *w)
{
	W_SettleLayout(W_VIEW(w));
	return W_VIEW(w)->size.height;
}

void WMRedisplayWidget(WMWidget *w)
{
	W_InvalidateView(W_VIEW(w));
}

void WMSetWidgetCursor(WMWidget *w, WMCursorShape cursor)
{
	W_SetViewCursor(W_VIEW(w), cursor);
}

Bool WMWidgetIsFocusable(WMWidget *w)
{
	return W_VIEW(w)->flags.acceptsFocus;
}
