/*
 * mywidget.c -- how to write a widget of your own
 *
 * Port of WINGs/Tests/mywidget.c and testmywidget.c. Only the public API
 * is used: a widget is a struct that starts with an int class id and the
 * WMView; the view gets a paint procedure and event handlers.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>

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
	free(mPtr->text);
	mPtr->text = wstrdup(text);
	WMRedisplayView(mPtr->view);
}

static void quit(WMWidget *self, void *data)
{
	(void)self;
	(void)data;
	exit(0);
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	MyWidget *thing;
	WMColor *back;
	const char *snap = NULL;

	WMInitializeApplication("Test", &argc, argv);
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0)
		snap = argv[2];
	scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(320, 200)) : WMOpenScreen(NULL);
	if (scr == NULL)
		exit(1);
	win = WMCreateWindow(scr, "test");
	WMResizeWidget(win, 150, 50);
	WMSetWindowTitle(win, "My Widget");
	WMSetWindowCloseAction(win, quit, NULL);
	thing = CreateMyWidget(win);
	SetMyWidgetText(thing, "The Test");
	back = WMCreateNamedColor(scr, "dark slate gray", True);
	WMSetWidgetBackgroundColor(thing, back);
	WMReleaseColor(back);
	/* the widget follows the window, 10 pixels inside it */
	WMSetViewExpandsToParent(thing->view, 10, 10, 10, 10);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	if (snap) {
		RImage *img;

		WMFlushScreen(scr);
		img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
		if (img == NULL || !RSaveImage(img, snap, "PNG"))
			return 1;
		RReleaseImage(img);
		return 0;
	}
	WMScreenMainLoop(scr);
	return 0;
}
