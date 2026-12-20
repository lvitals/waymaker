/*
 * layout.c -- the size a widget needs for what it shows
 *
 * Labels and buttons from their text in their font and their image,
 * tab views from their largest page under the row of tabs,
 * pop-up buttons from their longest item, text fields from their font,
 * sliders, progress indicators and color wells from the named metrics,
 * scroll views and texts from rows and lines of their font, boxes from
 * what they hold. A widget given a size of its own
 * (WMSetWidgetPreferredSize) keeps it; one this does not know keeps the
 * size it has. WMBox lays out with these sizes (WMAddBoxWidget) and a
 * window with a layout never gets smaller than its box needs
 * (WMSetWindowLayout, wwindow.c): texts that grow, another language, a
 * larger font move the widgets instead of cutting them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static W_View *frameContent(W_View *frame);

int WMLettersWidth(WMFont *font, int letters)
{
	return letters * WMWidthOfString(font, "n", 1);
}

/* the widget measures itself, or was given a size of its own */
Bool W_WidgetMeasures(WMWidget *w)
{
	W_View *view = W_VIEW(w);

	if (view->preferred.width && view->preferred.height)
		return True;
	switch (W_CLASS(w)) {
	case WC_Label:
	case WC_Button:
	case WC_PopUpButton:
	case WC_TextField:
	case WC_Slider:
	case WC_List:
	case WC_Box:
	case WC_ProgressIndicator:
	case WC_ColorWell:
	case WC_ScrollView:
	case WC_Text:
	case WC_MenuBar:
	case WC_TabBar:
		return True;
	case WC_TabView:
		return W_TabViewMeasures(w);	/* its pages boxes: the largest of them */
	case WC_Frame:
		return frameContent(view) != NULL;	/* a frame filled by a box: the box and its edges */
	default:
		return False;
	}
}

WMSize WMGetWidgetPreferredSize(WMWidget *w)
{
	W_View *view = W_VIEW(w);
	WMSize size = view->size;

	if (view->preferred.width && view->preferred.height)
		return view->preferred;
	switch (W_CLASS(w)) {
	case WC_Label:
		size = W_LabelPreferredSize(w);
		break;
	case WC_Button:
		size = W_ButtonPreferredSize(w);
		break;
	case WC_PopUpButton:
		size = W_PopUpButtonPreferredSize(w);
		break;
	case WC_TextField:
		size = W_TextFieldPreferredSize(w);
		break;
	case WC_Slider:
		size = W_SliderPreferredSize(w);
		break;
	case WC_MenuBar:
		size = W_MenuBarPreferredSize(w);
		break;
	case WC_TabBar:
		size = W_TabBarPreferredSize(w);
		break;
	case WC_TabView:
		size = W_TabViewPreferredSize(w);
		break;
	case WC_List:
		size = W_ListPreferredSize(w);
		break;
	case WC_ProgressIndicator:
		size = W_ProgressIndicatorPreferredSize(w);
		break;
	case WC_ColorWell:
		size = W_ColorWellPreferredSize(w);
		break;
	case WC_ScrollView:
		size = W_ScrollViewPreferredSize(w);
		break;
	case WC_Text:
		size = W_TextPreferredSize(w);
		break;
	case WC_Box:
		size = W_BoxPreferredSize(w);
		break;
	case WC_Frame: {
		W_View *c = frameContent(view);

		if (c) {
			size = WMGetWidgetPreferredSize(c->self);
			size.width += (unsigned)(c->expandLeft + c->expandRight);
			size.height += (unsigned)(c->expandTop + c->expandBottom);
		}
		break;
	}
	default:
		break;	/* the size it was given */
	}
	/* one side given, the other measured: a text that wraps as tall as it is at the width given */
	if (view->preferred.width) {
		size.width = view->preferred.width;
		if (!view->preferred.height) {
			int h = W_PreferredHeightForWidth(w, (int)size.width);

			if (h >= 0)
				size.height = (unsigned)h;
		}
	}
	if (view->preferred.height)
		size.height = view->preferred.height;
	return size;
}

void WMSetWidgetPreferredSize(WMWidget *w, unsigned width, unsigned height)
{
	W_VIEW(w)->preferred.width = width;
	W_VIEW(w)->preferred.height = height;
}

/* the one view inside a frame that fills it (a box): the frame's content */
static W_View *frameContent(W_View *frame)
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

int W_PreferredHeightForWidth(WMWidget *w, int width)
{
	W_View *c;
	int h;

	if (W_VIEW(w)->preferred.height)
		return -1;
	switch (W_CLASS(w)) {
	case WC_Label:
		return W_LabelHeightForWidth(w, width);
	case WC_Button:
		return W_ButtonHeightForWidth(w, width);
	case WC_Box:
		return W_BoxHeightForWidth(w, width);
	case WC_TabView:
		return W_TabViewHeightForWidth(w, width);
	case WC_Frame:
		if ((c = frameContent(W_VIEW(w))) == NULL)
			return -1;
		h = W_PreferredHeightForWidth(c->self, width - c->expandLeft - c->expandRight);
		if (h < 0)
			h = (int)WMGetWidgetPreferredSize(c->self).height;
		return h + c->expandTop + c->expandBottom;
	default:
		return -1;
	}
}

unsigned WMGetWidgetHeightForWidth(WMWidget *w, unsigned width)
{
	int h = W_WidgetMeasures(w) ? W_PreferredHeightForWidth(w, (int)width) : -1;

	return h >= 0 ? (unsigned)h : WMGetWidgetPreferredSize(w).height;
}

void WMRelayoutBox(WMBox *box)
{
	W_RelayoutBox(box);
}

/* --- a drawing area: a view of one's own (a paint procedure, events) that boxes lay out --- */

typedef struct W_DrawingArea {
	W_Class widgetClass;
	W_View *view;
} DrawingArea;

static void drawingAreaEvents(WMEvent *event, void *data)
{
	if (event->type == DestroyNotify)
		wfree(data);
}

WMWidget *WMCreateDrawingArea(WMWidget *parent)
{
	static int widgetClass;
	DrawingArea *a = wmalloc(sizeof(DrawingArea));

	if (widgetClass == 0)
		widgetClass = W_RegisterUserWidget();
	a->widgetClass = (W_Class)widgetClass;
	a->view = W_CreateView(W_VIEW(parent));
	a->view->self = a;
	WMCreateEventHandler(a->view, StructureNotifyMask, drawingAreaEvents, a);
	return a;
}
