/*
 * mywidget.c -- how to write a widget of your own
 *
 * Only the public API is used: a widget is a struct that starts with an
 * int class id and the WMView; the view gets a paint procedure and event
 * handlers. It tells the size its text needs, so boxes lay it out as any
 * other widget.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>

#include <stdlib.h>
#include <string.h>

typedef struct MyWidget {
	/* these two fields must come first, in this order */
	int widgetClass;
	WMView *view;
	/* our own state */
	char *text;
	int clicks;
} MyWidget;

static int myWidgetClass = 0;

static void paintMyWidget(WMView *view, WMPainter *p, void *data)
{
	MyWidget *mPtr = data;
	WMScreen *scr = WMPainterScreen(p);
	WMColor *white = WMWhiteColor(scr);
	WMSize size = WMGetViewSize(view);
	WMFont *font = WMDefaultSystemFont(scr);

	WMPaintRelief(p, 0, 0, size.width, size.height, WRSunken);
	if (mPtr->text)
		WMPaintText(p, font, white, 0, ((int)size.height - (int)WMFontHeight(font)) / 2,
			    (int)size.width, WACenter, False, mPtr->text, (int)strlen(mPtr->text));
	WMReleaseFont(font);
	WMReleaseColor(white);
}

static void handleEvents(WMEvent *event, void *data)
{
	MyWidget *mPtr = data;

	switch (event->type) {
	case ButtonPress:
		mPtr->clicks++;
		WMBell(WMWidgetScreen(mPtr));
		WMRedisplayView(mPtr->view);
		break;
	case DestroyNotify:
		free(mPtr->text);
		free(mPtr);
		break;
	}
}

static MyWidget *CreateMyWidget(WMWidget *parent)
{
	MyWidget *mPtr = calloc(1, sizeof(MyWidget));

	if (myWidgetClass == 0)
		myWidgetClass = W_RegisterUserWidget();
	mPtr->widgetClass = myWidgetClass;
	mPtr->view = WMCreateView(WMWidgetView(parent), mPtr);
	WMSetViewPaintProc(mPtr->view, paintMyWidget, mPtr);
	WMCreateEventHandler(mPtr->view, ButtonPressMask | StructureNotifyMask, handleEvents, mPtr);
	return mPtr;
}

static void SetMyWidgetText(MyWidget *mPtr, const char *text)
{
	WMFont *font = WMDefaultSystemFont(WMWidgetScreen(mPtr));

	free(mPtr->text);
	mPtr->text = wstrdup(text);
	/* the room it asks a box for: the text on one line, clear of the relief */
	WMSetWidgetPreferredSize(mPtr, (unsigned)WMWidthOfString(font, text, -1) + 2 * WMButtonTextMargin,
				 WMFontHeight(font) + WMControlPadding);
	WMReleaseFont(font);
	WMRedisplayView(mPtr->view);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content;
	MyWidget *thing;
	WMColor *back;

	WMInitializeApplication("Test", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	win = WMCreateWindow(scr, "test");
	WMResizeWidget(win, 150, 50);
	WMSetWindowTitle(win, "My Widget");
	WMSetWindowCloseAction(win, WMQuitAction, NULL);
	content = WMCreateWindowBox(win);
	thing = CreateMyWidget(content);
	SetMyWidgetText(thing, "The Test");
	back = WMCreateNamedColor(scr, "dark slate gray", True);
	WMSetWidgetBackgroundColor(thing, back);
	WMReleaseColor(back);
	WMAddBoxWidget(content, thing, True, True);	/* it follows the window */
	return WMRunWindow(win);
}
