/*
 * wbutton.c -- WMButton: push buttons, toggles, switches and radio buttons
 *
 * The behaviour masks and their meaning come from WINGs:
 *   springLoaded   the state goes back on release (momentary)
 *   pushIn         draws pushed while held
 *   pushChange     alternate image/text while held
 *   pushLight      white background while held
 *   stateLight     white background while selected
 *   stateChange    alternate image/text while selected
 *   statePush      sunken while selected
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "bidi.h"

static WMSize preferredSize(WMWidget *w);
static int heightForWidth(WMWidget *w, int width);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, heightForWidth };

typedef struct W_Button {
	W_Class widgetClass;
	W_View *view;

	char *caption;
	char *altCaption;
	WMFont *font;
	WMColor *textColor;
	WMColor *altTextColor;
	WMColor *disTextColor;
	WMPixmap *image;
	WMPixmap *altImage;
	WMPixmap *tsImage;	/* tristate "mixed" image */
	WMPixmap *dimage;	/* disabled image */

	void *clientData;
	WMAction *action;
	int tag;
	int groupIndex;
	float periodicDelay;
	float periodicInterval;
	WMHandlerID timer;
	unsigned keySym, keyMods;

	struct {
		WMButtonType type;
		WMAlignment alignment;
		WMImagePosition imagePosition;
		unsigned int selected:2;	/* 0 off, 1 on, 2 mixed */
		unsigned int enabled:1;
		unsigned int dimsWhenDisabled:1;
		unsigned int bordered:1;
		unsigned int isDefault:1;	/* what Return does (W_SetButtonDefault): filled with the accent in the soft look */
		unsigned int springLoaded:1;
		unsigned int pushIn:1;
		unsigned int pushLight:1;
		unsigned int pushChange:1;
		unsigned int stateLight:1;
		unsigned int stateChange:1;
		unsigned int statePush:1;
		unsigned int continuous:1;
		unsigned int prevSelected:2;
		unsigned int pushed:1;
		unsigned int wasPushed:1;
		unsigned int addedObserver:1;
	} flags;
} Button;

#define DEFAULT_BUTTON_WIDTH 60
#define DEFAULT_BUTTON_HEIGHT 24
#define DEFAULT_RADIO_WIDTH 100
#define DEFAULT_RADIO_HEIGHT 20
#define DEFAULT_SWITCH_WIDTH 100
#define DEFAULT_SWITCH_HEIGHT 20

#define FOCUS_INSET 3	/* the focus ring of a button the keyboard reached: this far inside */

static const char *WMPushedRadioNotification = "WMPushedRadioNotification";

static void paintButton(WMView *view, WMPainter *p, void *data)
{
	Button *bPtr = data;
	WMScreen *scr = view->screen;
	WMReliefType relief = bPtr->flags.bordered ? WRRaised : WRFlat;
	int offset = 0;
	char *caption = bPtr->caption;
	WMPixmap *image;
	WMColor *textColor, *backColor = NULL;

	if (bPtr->flags.enabled)
		textColor = bPtr->textColor ? bPtr->textColor : W_ViewTextColor(view);
	else
		textColor = bPtr->disTextColor ? bPtr->disTextColor : scr->disabledText;

	image = (bPtr->flags.enabled || !bPtr->dimage) ? bPtr->image : bPtr->dimage;

	if (bPtr->flags.selected) {
		if (bPtr->flags.stateLight) {
			backColor = scr->selected;
			textColor = scr->selectedText;
		}
		if (bPtr->flags.stateChange) {
			if (bPtr->altCaption)
				caption = bPtr->altCaption;
			if (bPtr->flags.selected == 2)
				image = bPtr->tsImage;
			else if (bPtr->altImage)
				image = bPtr->altImage;
			if (bPtr->altTextColor)
				textColor = bPtr->altTextColor;
		}
		if (bPtr->flags.statePush && bPtr->flags.bordered) {
			relief = WRSunken;
			offset = 1;
		}
	}
	/* a disabled switch: dimmed, on or off as it is (unless given pictures of its own) */
	if (!bPtr->flags.enabled && bPtr->flags.dimsWhenDisabled) {
		if (image == W_SysPixmap(scr, W_SYSIMG_SLIDE_OFF))
			image = W_SysPixmap(scr, W_SYSIMG_SLIDE_OFF_DIM);
		else if (image == W_SysPixmap(scr, W_SYSIMG_SLIDE_ON))
			image = W_SysPixmap(scr, W_SYSIMG_SLIDE_ON_DIM);
	}
	if (bPtr->flags.pushed) {
		if (bPtr->flags.pushIn) {
			relief = WRPushed;
			offset = 1;
		}
		if (bPtr->flags.pushLight) {
			backColor = scr->selected;
			textColor = scr->selectedText;
		}
		if (bPtr->flags.pushChange) {
			if (bPtr->altCaption)
				caption = bPtr->altCaption;
			if (bPtr->altImage)
				image = bPtr->altImage;
			if (bPtr->altTextColor)
				textColor = bPtr->altTextColor;
		}
	}

	/*
	 * The soft look: the default button (what Return does) filled with the
	 * accent, its text white; its return arrow (a sign of the classic look) left out
	 */
	if (scr->look.soft && bPtr->flags.isDefault && bPtr->flags.bordered) {
		/* held down too: the accent stays (the push its pressed relief), not the light of the classic look */
		if (bPtr->flags.enabled && (backColor == NULL || (bPtr->flags.pushed && bPtr->flags.pushLight))) {
			backColor = scr->accent;
			textColor = scr->nextWhite;
		}
		/* the arrow, whether shown held, dimmed or as it is */
		if (image && (image == W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW) ||
			      image == W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW_PUSHED) ||
			      (image == bPtr->dimage && bPtr->image == W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW))))
			image = NULL;
	}
	/* a theme: bordered buttons stand a shade apart from the window */
	if (backColor == NULL && bPtr->flags.bordered && relief != WRFlat && !WMIsColorEqualToColor(scr->control, scr->gray) &&
	    !W_ViewHasOwnColor(view))
		backColor = scr->control;
	W_PaintTextAndImage(p, view, True, textColor, bPtr->font ? bPtr->font : scr->normalFont,
			    relief, W_BezelButton, caption, bPtr->flags.alignment, image, bPtr->flags.imagePosition,
			    backColor, offset);
	/* the soft look: the default button's edge a darker accent */
	if (scr->look.soft && backColor == scr->accent && bPtr->flags.isDefault)
		W_PaintRoundRectOutline(p, W_MixPixels(W_ColorToPixel(scr->accent), 0xff000000u, 0.25), 0, 0,
					view->size.width, view->size.height,
					W_BezelRadius(scr, W_BezelButton, view->size.width, view->size.height), 1);
	/* the soft look: the ring of the accent along its edge */
	if (scr->look.soft) {
		if (view->flags.acceptsFocus && W_FocusedViewIsKey(view) && bPtr->flags.bordered)
			W_PaintFocusRing(p, 0, 0, view->size.width, view->size.height,
					 W_BezelRadius(scr, W_BezelButton, view->size.width, view->size.height));
		else if (view->flags.acceptsFocus && W_FocusedViewIsKey(view))
			W_PaintFocusRect(p, 0, 0, view->size.width, view->size.height);
		return;
	}
	/* reached with the keyboard (Tab): the dotted ring inside it */
	if (view->flags.acceptsFocus && W_FocusedViewIsKey(view) && view->size.width > 2 * FOCUS_INSET &&
	    view->size.height > 2 * FOCUS_INSET)
		W_PaintFocusRect(p, FOCUS_INSET, FOCUS_INSET, view->size.width - 2 * FOCUS_INSET,
				 view->size.height - 2 * FOCUS_INSET);
}

static void redisplay(Button *bPtr)
{
	W_InvalidateView(bPtr->view);
}

static void autoRepeat(void *data)
{
	Button *bPtr = data;

	if (bPtr->action && bPtr->flags.pushed)
		bPtr->action(bPtr, bPtr->clientData);
	bPtr->timer = WMAddTimerHandler((int)(bPtr->periodicInterval * 1000), autoRepeat, bPtr);
}

/* the widest line of a caption */
static int captionWidth(WMFont *font, const char *text)
{
	int widest = 0;

	while (text && *text) {
		const char *end = strchr(text, '\n');
		int n = end ? (int)(end - text) : (int)strlen(text);

		widest = WMAX(widest, WMWidthOfString(font, text, n));
		text = end ? end + 1 : NULL;
	}
	return widest;
}

/*
 * What a click acts on. A push button: all of it. A switch or a radio: its
 * mark and its text, as W_PaintTextAndImage lays them; the rest of a view
 * stretched across its row is empty, a click there is not on the switch.
 */
static Bool contentAt(Button *bPtr, int x, int y)
{
	WMFont *font = bPtr->font ? bPtr->font : bPtr->view->screen->normalFont;
	int vw = (int)bPtr->view->size.width, vh = (int)bPtr->view->size.height;
	int left = 0, inner, text, textH = 0, h;
	const char *caption = bPtr->caption;

	if (x < 0 || y < 0 || x >= vw || y >= vh)
		return False;
	if ((bPtr->flags.type != WBTSwitch && bPtr->flags.type != WBTRadio && bPtr->flags.type != WBTTriState &&
	     bPtr->flags.type != WBTSlideSwitch) ||
	    bPtr->flags.bordered || bPtr->flags.alignment != WALeft || bPtr->flags.imagePosition != WIPLeft ||
	    bPtr->image == NULL)
		return True;
	if (bPtr->flags.selected && bPtr->altCaption)
		caption = bPtr->altCaption;
	left = bPtr->image->image->width + W_IMAGE_GAP;
	inner = vw - left - 2 * W_TEXT_INSET;
	h = bPtr->image->image->height;
	if (caption && *caption && inner > 0) {
		textH = WMGetTextHeight(font, caption, inner, True);
		h = WMAX(h, textH);
	}
	h += 2 * W_LINE_PAD;
	if (y < (vh - h) / 2 || y >= (vh + h + 1) / 2)
		return False;
	if (x < left)
		return True;
	if (textH == 0)
		return False;
	text = WMIN(captionWidth(font, caption), inner) + 2 * W_TEXT_INSET;
	/* written from right to left: at the right of the view (WMPaintText) */
	if (W_BidiParagraphLevel(caption, (int)strlen(caption)) == 1)
		return x >= vw - text;
	return x < left + text;
}

static void handleActionEvents(WMEvent *event, void *data)
{
	Button *bPtr = data;
	int doclick = 0, dopaint = 0;

	if (!bPtr->flags.enabled)
		return;

	switch (event->type) {
	case EnterNotify:
		if (bPtr->groupIndex == 0) {
			bPtr->flags.pushed = bPtr->flags.wasPushed;
			if (bPtr->flags.pushed) {
				bPtr->flags.selected = bPtr->flags.type == WBTTriState ?
					bPtr->flags.selected : !bPtr->flags.prevSelected;
				dopaint = 1;
			}
		}
		break;

	case LeaveNotify:
		if (bPtr->groupIndex == 0) {
			bPtr->flags.wasPushed = bPtr->flags.pushed;
			if (bPtr->flags.pushed) {
				bPtr->flags.selected = bPtr->flags.prevSelected;
				dopaint = 1;
			}
			bPtr->flags.pushed = 0;
		}
		break;

	case ButtonPress:
		if (event->button == Button1 && contentAt(bPtr, event->x, event->y)) {
			static const unsigned int nextState[3] = { 1, 2, 0 };

			bPtr->flags.prevSelected = bPtr->flags.selected;
			bPtr->flags.wasPushed = 0;
			bPtr->flags.pushed = 1;
			if (bPtr->groupIndex > 0) {
				bPtr->flags.selected = 1;
				dopaint = 1;
				break;
			}
			if (bPtr->flags.type == WBTTriState)
				bPtr->flags.selected = nextState[bPtr->flags.selected];
			else
				bPtr->flags.selected = !bPtr->flags.selected;
			dopaint = 1;
			if (bPtr->flags.continuous && !bPtr->timer)
				bPtr->timer = WMAddTimerHandler((int)(bPtr->periodicDelay * 1000), autoRepeat, bPtr);
		}
		break;

	case ButtonRelease:
		if (event->button == Button1) {
			if (bPtr->flags.pushed) {
				if (bPtr->groupIndex == 0 || (bPtr->flags.selected && bPtr->groupIndex > 0))
					doclick = 1;
				dopaint = 1;
				if (bPtr->flags.springLoaded)
					bPtr->flags.selected = bPtr->flags.prevSelected;
			}
			bPtr->flags.pushed = 0;
		}
		if (bPtr->timer) {
			WMDeleteTimerHandler(bPtr->timer);
			bPtr->timer = NULL;
		}
		break;
	}

	if (dopaint)
		redisplay(bPtr);
	if (doclick) {
		if (bPtr->flags.selected && bPtr->groupIndex > 0)
			WMPostNotificationName(WMPushedRadioNotification, bPtr, NULL);
		if (bPtr->action)
			bPtr->action(bPtr, bPtr->clientData);
	}
}

/*
 * A button that takes the focus (WMSetViewAcceptsFocus): Tab reaches it,
 * Space, Return or Enter click it; the other keys go on to the window.
 */
static void handleKeyEvents(WMEvent *event, void *data)
{
	Button *bPtr = data;

	switch (event->type) {
	case FocusIn:
	case FocusOut:
		redisplay(bPtr);
		break;
	case KeyPress:
		if (bPtr->flags.enabled && !(event->state & (ControlMask | Mod1Mask | Mod4Mask)) &&
		    (event->keysym == WK_space || event->keysym == WK_Return || event->keysym == WK_KP_Enter)) {
			WMPerformButtonClick(bPtr);
			return;
		}
		WMRelayToNextResponder(bPtr->view, event);
		break;
	}
}

static void destroyButton(Button *bPtr)
{
	if (bPtr->flags.addedObserver)
		WMRemoveNotificationObserver(bPtr);
	if (bPtr->timer)
		WMDeleteTimerHandler(bPtr->timer);
	wfree(bPtr->caption);
	wfree(bPtr->altCaption);
	WMReleaseFont(bPtr->font);
	WMReleaseColor(bPtr->textColor);
	WMReleaseColor(bPtr->altTextColor);
	WMReleaseColor(bPtr->disTextColor);
	WMReleasePixmap(bPtr->image);
	WMReleasePixmap(bPtr->altImage);
	WMReleasePixmap(bPtr->tsImage);
	WMReleasePixmap(bPtr->dimage);
	wfree(bPtr);
}

static void handleEvents(WMEvent *event, void *data)
{
	if (event->type == DestroyNotify)
		destroyButton(data);
}

WMButton *WMCreateCustomButton(WMWidget *parent, int behaviourMask)
{
	Button *bPtr = wmalloc(sizeof(Button));

	bPtr->widgetClass = WC_Button;
	bPtr->view = W_CreateView(W_VIEW(parent));
	bPtr->view->self = bPtr;
	bPtr->view->measure = &measureProcs;

	bPtr->flags.springLoaded = (behaviourMask & WBBSpringLoadedMask) != 0;
	bPtr->flags.pushIn = (behaviourMask & WBBPushInMask) != 0;
	bPtr->flags.pushChange = (behaviourMask & WBBPushChangeMask) != 0;
	bPtr->flags.pushLight = (behaviourMask & WBBPushLightMask) != 0;
	bPtr->flags.stateLight = (behaviourMask & WBBStateLightMask) != 0;
	bPtr->flags.stateChange = (behaviourMask & WBBStateChangeMask) != 0;
	bPtr->flags.statePush = (behaviourMask & WBBStatePushMask) != 0;
	bPtr->flags.alignment = WACenter;
	bPtr->flags.bordered = 1;
	bPtr->flags.enabled = 1;
	bPtr->flags.dimsWhenDisabled = 1;
	bPtr->periodicDelay = 0.4f;
	bPtr->periodicInterval = 0.1f;

	WMSetViewPaintProc(bPtr->view, paintButton, bPtr);
	WMCreateEventHandler(bPtr->view, StructureNotifyMask, handleEvents, bPtr);
	WMCreateEventHandler(bPtr->view, ButtonPressMask | ButtonReleaseMask | EnterWindowMask |
			     LeaveWindowMask, handleActionEvents, bPtr);
	WMCreateEventHandler(bPtr->view, KeyPressMask | FocusChangeMask, handleKeyEvents, bPtr);
	W_ResizeView(bPtr->view, DEFAULT_BUTTON_WIDTH, DEFAULT_BUTTON_HEIGHT);
	return bPtr;
}

WMButton *WMCreateButton(WMWidget *parent, WMButtonType type)
{
	WMScreen *scr = W_VIEW(parent)->screen;
	Button *bPtr;

	switch (type) {
	case WBTMomentaryPush:
		bPtr = WMCreateCustomButton(parent, WBBSpringLoadedMask | WBBPushInMask | WBBPushLightMask);
		break;
	case WBTMomentaryChange:
		bPtr = WMCreateCustomButton(parent, WBBSpringLoadedMask | WBBPushChangeMask);
		break;
	case WBTPushOnPushOff:
		bPtr = WMCreateCustomButton(parent, WBBPushInMask | WBBStatePushMask | WBBStateLightMask);
		break;
	case WBTToggle:
		bPtr = WMCreateCustomButton(parent, WBBPushInMask | WBBStateChangeMask | WBBStatePushMask);
		break;
	case WBTOnOff:
		bPtr = WMCreateCustomButton(parent, WBBStateLightMask);
		break;
	case WBTSwitch:
		bPtr = WMCreateCustomButton(parent, WBBStateChangeMask);
		bPtr->flags.bordered = 0;
		bPtr->image = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_CHECK_OFF));
		bPtr->altImage = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_CHECK_ON));
		break;
	case WBTSlideSwitch:
		bPtr = WMCreateCustomButton(parent, WBBStateChangeMask);
		bPtr->flags.bordered = 0;
		bPtr->image = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_SLIDE_OFF));
		bPtr->altImage = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_SLIDE_ON));
		break;
	case WBTRadio:
		bPtr = WMCreateCustomButton(parent, WBBStateChangeMask);
		bPtr->flags.bordered = 0;
		bPtr->image = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_RADIO_OFF));
		bPtr->altImage = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_RADIO_ON));
		break;
	case WBTTriState:
		bPtr = WMCreateCustomButton(parent, WBBStateChangeMask);
		bPtr->flags.bordered = 0;
		bPtr->image = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_TRISTATE_OFF));
		bPtr->altImage = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_TRISTATE_ON));
		bPtr->tsImage = WMRetainPixmap(W_SysPixmap(scr, W_SYSIMG_TRISTATE_TRI));
		break;
	case WBTMomentaryLight:
	default:
		bPtr = WMCreateCustomButton(parent, WBBSpringLoadedMask | WBBPushLightMask);
		bPtr->flags.bordered = 1;
		break;
	}
	bPtr->flags.type = type;

	if (type == WBTRadio) {
		W_ResizeView(bPtr->view, DEFAULT_RADIO_WIDTH, DEFAULT_RADIO_HEIGHT);
		WMSetButtonText(bPtr, "Radio");
		bPtr->flags.alignment = WALeft;
		bPtr->flags.imagePosition = WIPLeft;
	} else if (type == WBTSwitch || type == WBTTriState || type == WBTSlideSwitch) {
		W_ResizeView(bPtr->view, DEFAULT_SWITCH_WIDTH, DEFAULT_SWITCH_HEIGHT);
		WMSetButtonText(bPtr, "Switch");
		bPtr->flags.alignment = WALeft;
		bPtr->flags.imagePosition = WIPLeft;
	}
	return bPtr;
}

WMButton *WMCreateButtonWithText(WMWidget *parent, WMButtonType type, const char *text, WMAction *action,
				 void *clientData)
{
	WMButton *b = WMCreateButton(parent, type);

	WMSetButtonText(b, text);
	if (action)
		WMSetButtonAction(b, action, clientData);
	return b;
}

static void updateDisabledImage(Button *bPtr)
{
	WMReleasePixmap(bPtr->dimage);
	bPtr->dimage = NULL;
	if (bPtr->image && bPtr->flags.dimsWhenDisabled && (bPtr->dimage = W_CreateDimmedPixmap(bPtr->image)) != NULL)
		return;	/* drawn at the device's scale, in the ink of the disabled */
	if (bPtr->image && bPtr->flags.dimsWhenDisabled) {
		RImage *img = RCloneImage(bPtr->image->image);

		if (img) {
			RDimImage(img, 0.5f);
			bPtr->dimage = WMCreatePixmapFromRImage(bPtr->view->screen, img, 0);
			WMSetPixmapOutlined(bPtr->dimage, bPtr->image->outlined);
			if (bPtr->dimage)
				bPtr->dimage->inInk = bPtr->image->inInk;
			RReleaseImage(img);
		}
	}
}

void WMSetButtonImageDefault(WMButton *bPtr)
{
	WMSetButtonImage(bPtr, W_SysPixmap(bPtr->view->screen, W_SYSIMG_BUTTON_ARROW));
	WMSetButtonAltImage(bPtr, W_SysPixmap(bPtr->view->screen, W_SYSIMG_BUTTON_ARROW_PUSHED));
}

void WMSetButtonImage(WMButton *bPtr, WMPixmap *image)
{
	WMRetainPixmap(image);
	WMReleasePixmap(bPtr->image);
	bPtr->image = image;
	updateDisabledImage(bPtr);
	redisplay(bPtr);
	W_InvalidateLayout(bPtr->view);
}

void WMSetButtonAltImage(WMButton *bPtr, WMPixmap *image)
{
	WMRetainPixmap(image);
	WMReleasePixmap(bPtr->altImage);
	bPtr->altImage = image;
	redisplay(bPtr);
	W_InvalidateLayout(bPtr->view);
}

void WMSetButtonImagePosition(WMButton *bPtr, WMImagePosition position)
{
	bPtr->flags.imagePosition = position;
	redisplay(bPtr);
	W_InvalidateLayout(bPtr->view);
}

void WMSetButtonFont(WMButton *bPtr, WMFont *font)
{
	WMRetainFont(font);
	WMReleaseFont(bPtr->font);
	bPtr->font = font;
	redisplay(bPtr);
	W_InvalidateLayout(bPtr->view);
}

/*
 * Room for the caption on one line (the longer of the two captions) and for
 * the image beside it: the inset of the text inside the relief
 * (W_PaintTextAndImage) and a margin on each side, so the label never wraps.
 */
unsigned WMGetButtonPreferredWidth(WMButton *bPtr)
{
	WMFont *font = bPtr->font ? bPtr->font : bPtr->view->screen->normalFont;
	int text = WMAX(captionWidth(font, bPtr->caption), captionWidth(font, bPtr->altCaption));
	int w = text + 2 * WMButtonTextMargin;

	if (bPtr->image && bPtr->flags.imagePosition != WIPNoImage) {
		int iw = bPtr->image->image->width;

		switch (bPtr->flags.imagePosition) {
		case WIPLeft:
		case WIPRight:
			w += iw + W_IMAGE_GAP + W_IMAGE_RIGHT_GAP;
			break;
		case WIPImageOnly:
			w = iw + 2 * WMButtonTextMargin;
			break;
		default:
			w = WMAX(w, iw + 2 * WMButtonTextMargin);
			break;
		}
	}
	return (unsigned)w;
}

void WMSetButtonTextAlignment(WMButton *bPtr, WMAlignment alignment)
{
	bPtr->flags.alignment = alignment;
	redisplay(bPtr);
}

void WMSetButtonText(WMButton *bPtr, const char *text)
{
	wfree(bPtr->caption);
	bPtr->caption = text ? wstrdup(text) : NULL;
	redisplay(bPtr);
	W_InvalidateLayout(bPtr->view);
}

char *WMGetButtonText(WMButton *bPtr)
{
	return bPtr->caption;
}

void WMSetButtonAltText(WMButton *bPtr, const char *text)
{
	wfree(bPtr->altCaption);
	bPtr->altCaption = text ? wstrdup(text) : NULL;
	redisplay(bPtr);
	W_InvalidateLayout(bPtr->view);
}

void WMSetButtonTextColor(WMButton *bPtr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(bPtr->textColor);
	bPtr->textColor = color;
	redisplay(bPtr);
}

void WMSetButtonAltTextColor(WMButton *bPtr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(bPtr->altTextColor);
	bPtr->altTextColor = color;
	redisplay(bPtr);
}

void WMSetButtonDisabledTextColor(WMButton *bPtr, WMColor *color)
{
	WMRetainColor(color);
	WMReleaseColor(bPtr->disTextColor);
	bPtr->disTextColor = color;
	redisplay(bPtr);
}

void WMSetButtonSelected(WMButton *bPtr, int isSelected)
{
	if (bPtr->flags.type == WBTTriState && isSelected < 0)
		bPtr->flags.selected = 2;
	else
		bPtr->flags.selected = isSelected ? 1 : 0;
	redisplay(bPtr);
	if (bPtr->groupIndex > 0 && bPtr->flags.selected)
		WMPostNotificationName(WMPushedRadioNotification, bPtr, NULL);
}

int WMGetButtonSelected(WMButton *bPtr)
{
	if (bPtr->flags.type == WBTTriState && bPtr->flags.selected == 2)
		return -1;
	return bPtr->flags.selected;
}

void WMSetButtonBordered(WMButton *bPtr, int isBordered)
{
	bPtr->flags.bordered = isBordered ? 1 : 0;
	redisplay(bPtr);
}

void WMSetButtonEnabled(WMButton *bPtr, Bool flag)
{
	bPtr->flags.enabled = flag ? 1 : 0;
	if (!flag) {
		bPtr->flags.pushed = 0;
		if (bPtr->timer) {
			WMDeleteTimerHandler(bPtr->timer);
			bPtr->timer = NULL;
		}
	}
	redisplay(bPtr);
}

int WMGetButtonEnabled(WMButton *bPtr)
{
	return bPtr->flags.enabled;
}

void WMSetButtonImageDimsWhenDisabled(WMButton *bPtr, Bool flag)
{
	bPtr->flags.dimsWhenDisabled = flag ? 1 : 0;
	updateDisabledImage(bPtr);
	redisplay(bPtr);
}

void WMSetButtonTag(WMButton *bPtr, int tag)
{
	bPtr->tag = tag;
}

int WMGetButtonTag(WMButton *bPtr)
{
	return bPtr->tag;
}

static void radioPushObserver(void *observerData, WMNotification *notification)
{
	Button *bPtr = observerData;
	Button *pushed = WMGetNotificationObject(notification);

	if (bPtr != pushed && pushed->groupIndex == bPtr->groupIndex && bPtr->groupIndex != 0 &&
	    bPtr->flags.selected) {
		bPtr->flags.selected = 0;
		redisplay(bPtr);
	}
}

void WMGroupButtons(WMButton *bPtr, WMButton *newMember)
{
	static int tagIndex = 0;

	if (!bPtr->flags.addedObserver) {
		WMAddNotificationObserver(radioPushObserver, bPtr, WMPushedRadioNotification, NULL);
		bPtr->flags.addedObserver = 1;
	}
	if (!newMember->flags.addedObserver) {
		WMAddNotificationObserver(radioPushObserver, newMember, WMPushedRadioNotification, NULL);
		newMember->flags.addedObserver = 1;
	}
	if (bPtr->groupIndex == 0)
		bPtr->groupIndex = ++tagIndex;
	newMember->groupIndex = bPtr->groupIndex;
}

void WMPerformButtonClick(WMButton *bPtr)
{
	if (!bPtr->flags.enabled)
		return;
	if (bPtr->groupIndex > 0) {
		bPtr->flags.selected = 1;
	} else if (!bPtr->flags.springLoaded) {
		static const unsigned int nextState[3] = { 1, 2, 0 };

		bPtr->flags.selected = bPtr->flags.type == WBTTriState ?
			nextState[bPtr->flags.selected] : !bPtr->flags.selected;
	}
	redisplay(bPtr);
	if (bPtr->groupIndex > 0)
		WMPostNotificationName(WMPushedRadioNotification, bPtr, NULL);
	if (bPtr->action)
		bPtr->action(bPtr, bPtr->clientData);
}

void WMSetButtonAction(WMButton *bPtr, WMAction *action, void *clientData)
{
	bPtr->action = action;
	bPtr->clientData = clientData;
}

void WMSetButtonContinuous(WMButton *bPtr, Bool flag)
{
	bPtr->flags.continuous = flag ? 1 : 0;
	if (!flag && bPtr->timer) {
		WMDeleteTimerHandler(bPtr->timer);
		bPtr->timer = NULL;
	}
}

void WMSetButtonPeriodicDelay(WMButton *bPtr, float delay, float interval)
{
	bPtr->periodicDelay = delay;
	bPtr->periodicInterval = interval;
}

void W_SetButtonDefault(WMButton *bPtr, Bool isDefault)
{
	if (bPtr->flags.isDefault == (unsigned)(isDefault != False))
		return;
	bPtr->flags.isDefault = isDefault != False;
	W_InvalidateView(bPtr->view);
}

void WMSetButtonKeyEquivalent(WMButton *bPtr, unsigned int keysym, unsigned int modifiers)
{
	bPtr->keySym = keysym;
	bPtr->keyMods = modifiers;
	W_SetButtonDefault(bPtr, modifiers == 0 && (keysym == WK_Return || keysym == WK_KP_Enter));
}

static Bool findEquivalent(W_View *view, WMEvent *event)
{
	W_View *child;
	WMArrayIterator iter;

	if (!view->flags.mapped)
		return False;
	if (view->self && W_CLASS(view->self) == WC_Button) {
		Button *b = view->self;

		if (b->flags.enabled && W_KeyEquivalentMatches(event->keysym, event->state, b->keySym,
								 b->keyMods)) {
			WMPerformButtonClick(b);
			return True;
		}
	}
	WM_ITERATE_ARRAY(view->children, child, iter) {
		if (!child->flags.topLevel && findEquivalent(child, event))
			return True;
	}
	return False;
}

Bool W_HandleButtonKeyEquivalent(W_View *top, WMEvent *event)
{
	if (event->type != KeyPress)
		return False;
	return findEquivalent(top, event);
}

/* a push button: WMGetButtonPreferredWidth and a line of text; a switch or a radio: its mark and its text */
static WMSize preferredSize(WMWidget *w)
{
	Button *bPtr = (Button *)w;
	WMFont *font = bPtr->font ? bPtr->font : bPtr->view->screen->normalFont;
	int fh = (int)WMFontHeight(font), ih = 0, iw = 0, width, height;
	WMSize size;

	if (bPtr->image && bPtr->flags.imagePosition != WIPNoImage) {
		iw = bPtr->image->image->width;
		ih = bPtr->image->image->height;
	}
	if (!bPtr->flags.bordered) {
		int text = WMAX(captionWidth(font, bPtr->caption), captionWidth(font, bPtr->altCaption));
		/* a long text beside its mark wraps (W_ButtonHeightForWidth) at the measure of a wrapped text */
		int measure = WMLettersWidth(font, WMWrapMeasureLetters);

		/* drawn flat: the mark, the gap, the text inset at each side (W_PaintTextAndImage) */
		width = bPtr->flags.imagePosition == WIPImageOnly ? iw + 2 * W_LINE_PAD :
			iw + (iw ? W_IMAGE_GAP : 0) + WMIN(text, measure) + 2 * W_TEXT_INSET;
		height = WMAX(fh, ih) + 2 * W_LINE_PAD;
		if (text > measure && bPtr->caption)
			height = WMAX(height, heightForWidth(bPtr, width));
	} else {
		width = (int)WMGetButtonPreferredWidth(bPtr);
		height = WMAX(fh + WMControlPadding, ih + 2 * W_TEXT_INSET);
		if (bPtr->flags.imagePosition == WIPAbove || bPtr->flags.imagePosition == WIPBelow)
			height = fh + ih + WMControlPadding;
	}
	size.width = (unsigned)width;
	size.height = (unsigned)height;
	return size;
}

/* a switch or a radio whose text wraps beside its mark: how tall at this width; -1 for others */
static int heightForWidth(WMWidget *w, int width)
{
	Button *bPtr = (Button *)w;
	WMFont *font = bPtr->font ? bPtr->font : bPtr->view->screen->normalFont;
	int iw = 0, ih = 0, inner;

	if (bPtr->flags.bordered || bPtr->caption == NULL || bPtr->flags.imagePosition == WIPImageOnly)
		return -1;
	if (bPtr->image && bPtr->flags.imagePosition != WIPNoImage) {
		iw = bPtr->image->image->width;
		ih = bPtr->image->image->height;
	}
	/* as W_PaintTextAndImage lays it, flat: the mark, the gap, the text inset at each side */
	inner = width - (iw ? iw + W_IMAGE_GAP : 0) - 2 * W_TEXT_INSET;
	if (inner < 1)
		return -1;
	return WMAX(WMGetTextHeight(font, bPtr->caption, inner, True), ih) + 2 * W_LINE_PAD;
}

/* the screen reader (accessibility.c): a push button, a switch, a radio button... */
WMButtonType W_ButtonType(WMButton *bPtr)
{
	return bPtr->flags.type;
}
