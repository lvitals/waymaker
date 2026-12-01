/*
 * wkeyboardview.c -- the keyboard on the screen as a widget of a window
 * (WVirtualKeyboard.h: WMKeyboardView)
 *
 * The keys are vkeyboard.c's, drawn at the device's resolution; a press on
 * one (a finger: touch.c makes it a click) shows it pressed, the release
 * types it: a KeyPress and a KeyRelease to the target window, which gives
 * them to its focused view as from the real keyboard (the text of the key
 * included, so a text field inserts it). Keys that repeat (Backspace, the
 * arrows, space) are typed again while held, as the compositor's keyboard.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "xkbmap.h"
#include <WINGs/WVirtualKeyboard.h>

#include <stdlib.h>
#include <string.h>

#define REPEAT_DELAY 450
#define REPEAT_RATE 60

struct W_KeyboardView {
	W_Class widgetClass;
	W_View *view;

	WMVirtualKeyboard *kb;
	char *layout;
	uint32_t *pixels;
	int pw, ph;	/* the pixels' size: the view in device pixels */
	double scale;	/* device pixels per view unit, as last painted */
	int pressed;	/* the key down, -1: none */
	WMHandlerID repeat;
	WMView *target;	/* NULL: the keyboard's own window */
	WMAction *hideAction;
	void *hideData;
};

static int keyboardViewClass;

static void paintKeyboard(WMView *view, WMPainter *p, void *data)
{
	WMKeyboardView *kv = data;
	WMSize size = WMGetViewSize(view);
	double scale = WMPainterDeviceScale(p);
	int w = (int)(size.width * scale + 0.5), h = (int)(size.height * scale + 0.5);

	if (w <= 0 || h <= 0)
		return;
	if (w != kv->pw || h != kv->ph || kv->pixels == NULL) {
		wfree(kv->pixels);
		kv->pixels = wmalloc((size_t)w * (size_t)h * 4);
		kv->pw = w;
		kv->ph = h;
		WMVirtualKeyboardSetSize(kv->kb, w, h);
	}
	kv->scale = scale;
	memset(kv->pixels, 0, (size_t)w * (size_t)h * 4);
	WMPaintVirtualKeyboard(WMPainterScreen(p), kv->kb, kv->pixels, (size_t)w * 4);
	WMPaintDeviceARGB(p, kv->pixels, (unsigned)w, (unsigned)h, (unsigned)w, 0, 0);
}

static unsigned stateOf(unsigned mods)
{
	return ((mods & WMVKModShift) ? ShiftMask : 0) | ((mods & WMVKModControl) ? ControlMask : 0) |
		((mods & WMVKModAlt) ? Mod1Mask : 0);
}

void WMKeyboardViewSend(WMKeyboardView *kv, const WMVKOutput *out)
{
	WMEvent ev;
	unsigned long cp;
	W_View *top;

	if (out == NULL || out->keysym == 0)
		return;
	top = kv->target ? kv->target : W_TopLevelOfView(kv->view);
	if (top == NULL || top->flags.dead)
		return;
	memset(&ev, 0, sizeof(ev));
	ev.type = KeyPress;
	ev.window = top;
	ev.keysym = out->keysym;
	ev.state = stateOf(out->mods);
	/* the text it types: none with Ctrl or Alt (a shortcut), none for the keys that edit */
	cp = W_KeysymToUcs(out->keysym);
	if (cp >= 0x20 && cp != 0x7f && !(out->mods & (WMVKModControl | WMVKModAlt)))
		ev.text[wutf8_encode((unsigned)cp, ev.text)] = 0;
	W_RetainView(top);
	WMHandleEvent(&ev);
	if (!top->flags.dead) {
		ev.type = KeyRelease;
		ev.time = 0;
		WMHandleEvent(&ev);
	}
	W_ReleaseView(top);
}

static void stopRepeat(WMKeyboardView *kv)
{
	if (kv->repeat)
		WMDeleteTimerHandler(kv->repeat);
	kv->repeat = NULL;
}

static void repeatKey(void *data)
{
	WMKeyboardView *kv = data;
	WMVKOutput out;

	kv->repeat = WMAddTimerHandler(REPEAT_RATE, repeatKey, kv);
	if (WMVirtualKeyboardRepeat(kv->kb, &out))
		WMKeyboardViewSend(kv, &out);
}

static int keyAt(WMKeyboardView *kv, int x, int y)
{
	double s = kv->scale > 0 ? kv->scale : 1.0;

	return WMVirtualKeyboardKeyAt(kv->kb, (int)(x * s), (int)(y * s));
}

static void handleEvents(WMEvent *event, void *data)
{
	WMKeyboardView *kv = data;
	WMVKOutput out;
	int key;

	switch (event->type) {
	case ButtonPress:
		if (event->button != Button1 && event->button != Button3)
			break;
		key = keyAt(kv, event->x, event->y);
		kv->pressed = key;
		WMVirtualKeyboardPress(kv->kb, key);
		stopRepeat(kv);
		if (key >= 0 && WMVirtualKeyboardKeyRepeats(kv->kb, key))
			kv->repeat = WMAddTimerHandler(REPEAT_DELAY, repeatKey, kv);
		WMRedisplayView(kv->view);
		break;
	case MotionNotify:
		/* the finger slid off the key: nothing typed */
		if (kv->pressed >= 0 && keyAt(kv, event->x, event->y) != kv->pressed) {
			stopRepeat(kv);
			WMVirtualKeyboardCancel(kv->kb);
			kv->pressed = -1;
			WMRedisplayView(kv->view);
		}
		break;
	case ButtonRelease:
		if (kv->pressed < 0)
			break;
		kv->pressed = -1;
		stopRepeat(kv);
		if (WMVirtualKeyboardRelease(kv->kb, &out)) {
			if (out.hide) {
				WMRedisplayView(kv->view);
				if (kv->hideAction)
					kv->hideAction(kv, kv->hideData);
				break;
			}
			WMKeyboardViewSend(kv, &out);
		}
		WMRedisplayView(kv->view);
		break;
	case DestroyNotify:
		stopRepeat(kv);
		WMDestroyVirtualKeyboard(kv->kb);
		wfree(kv->pixels);
		wfree(kv->layout);
		wfree(kv);
		break;
	}
}

WMKeyboardView *WMCreateKeyboardView(WMWidget *parent, const char *layout)
{
	WMKeyboardView *kv = wmalloc(sizeof(*kv));
	WMScreen *scr = WMWidgetScreen(parent);
	int w, h;

	if (keyboardViewClass == 0)
		keyboardViewClass = W_RegisterUserWidget();
	kv->widgetClass = (W_Class)keyboardViewClass;
	kv->view = WMCreateView(WMWidgetView(parent), kv);
	kv->layout = wstrdup(layout ? layout : "us");
	kv->kb = WMCreateVirtualKeyboard(kv->layout);
	kv->pressed = -1;
	kv->scale = 1.0;
	WMSetViewPaintProc(kv->view, paintKeyboard, kv);
	WMSetViewTransparent(kv->view, True);
	WMCreateEventHandler(kv->view, ButtonPressMask | ButtonReleaseMask | ButtonMotionMask | StructureNotifyMask,
			     handleEvents, kv);
	WMVirtualKeyboardPreferredSize((int)WMScreenWidth(scr), (int)WMScreenHeight(scr), &w, &h);
	WMVirtualKeyboardSetSize(kv->kb, w, h);
	WMSetWidgetPreferredSize(kv, (unsigned)w, (unsigned)h);
	WMResizeWidget(kv, (unsigned)w, (unsigned)h);
	return kv;
}

void WMSetKeyboardViewLayout(WMKeyboardView *kv, const char *layout)
{
	if (layout == NULL)
		layout = "us";
	if (strcmp(layout, kv->layout) == 0)
		return;
	wfree(kv->layout);
	kv->layout = wstrdup(layout);
	WMDestroyVirtualKeyboard(kv->kb);
	kv->kb = WMCreateVirtualKeyboard(layout);
	kv->pw = kv->ph = 0;	/* laid out again at the next paint */
	kv->pressed = -1;
	stopRepeat(kv);
	WMRedisplayView(kv->view);
}

void WMSetKeyboardViewTarget(WMKeyboardView *kv, WMWidget *window)
{
	kv->target = window ? W_TopLevelOfView(W_VIEW(window)) : NULL;
}

void WMSetKeyboardViewHideAction(WMKeyboardView *kv, WMAction *action, void *clientData)
{
	kv->hideAction = action;
	kv->hideData = clientData;
}

void WMResetKeyboardView(WMKeyboardView *kv)
{
	stopRepeat(kv);
	kv->pressed = -1;
	WMVirtualKeyboardCancel(kv->kb);
	WMVirtualKeyboardReset(kv->kb);
	WMRedisplayView(kv->view);
}

WMVirtualKeyboard *WMGetKeyboardViewKeyboard(WMKeyboardView *kv)
{
	return kv->kb;
}
