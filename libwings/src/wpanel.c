/*
 * wpanel.c -- alert, input and generic panels
 *
 * Layout and keyboard behaviour of WINGs/wpanel.c: Return presses the
 * default button, Escape the other/alternate one.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdint.h>

/* sizes scaled from the system font, as in WINGs */
#define WMScaleX(value) ((int)((double)(value) / 177.0 * (double)wmScaleWidth + 0.5))
#define WMScaleY(value) ((int)((double)(value) / 15.0 * (double)wmScaleHeight + 0.5))
#define ALERT_BUTTONS 3	/* default, alternate, other */
#define ALERT_W 400	/* WINGs' widths, at its scale: wider as the texts need */
#define INPUT_W 320
#define FIRST_H 100	/* taller as the content needs */
#define GENERIC_W 400	/* the generic panel, before its content is known */
#define GENERIC_H 180
#define CONTENT_MIN 50	/* its content's place: at least this */

static void centerPanel(WMScreen *scr, WMWindow *win, WMWindow *owner)
{
	WMView *view = WMWidgetView(win);
	int px, py;

	if (owner) {
		WMView *oview = WMWidgetView(owner);
		WMPoint pt = WMGetViewScreenPosition(oview);

		px = pt.x + ((int)oview->size.width - (int)view->size.width) / 2;
		py = pt.y + ((int)oview->size.height - (int)view->size.height) / 2;
	} else {
		px = ((int)scr->width - (int)view->size.width) / 2;
		py = ((int)scr->height - (int)view->size.height) / 2;
	}
	WMSetWindowInitialPosition(win, px, py);
}

static WMButton *createCommandButton(WMWidget *parent)
{
	return WMCreateCustomButton(parent, WBBSpringLoadedMask | WBBPushInMask | WBBPushLightMask |
				    WBBPushChangeMask);
}

static void setDefaultButtonLook(WMScreen *scr, WMButton *b)
{
	WMSetButtonImage(b, W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW));
	WMSetButtonAltImage(b, W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW_PUSHED));
	WMSetButtonImagePosition(b, WIPRight);
	W_SetButtonDefault(b, True);
}

static WMWindow *createPanelWindow(WMScreen *scr, WMWindow *owner, const char *name)
{
	WMWindow *win;

	if (owner)
		win = WMCreatePanelWithStyleForWindow(owner, name, WMTitledWindowMask);
	else
		win = WMCreateWindowWithStyle(scr, name, WMTitledWindowMask);
	WMSetWindowTitle(win, "");
	WMSetWindowLevel(win, WMModalPanelWindowLevel);
	return win;
}

/* the icon and big title row shared by alert, input and generic panels */
static WMBox *createHeader(WMScreen *scr, WMBox *vbox, const char *title, WMLabel **iLbl, WMLabel **tLbl)
{
	WMBox *hbox = WMCreateRowBox(vbox);
	WMPixmap *icon, *app = scr->applicationIconPixmap;

	WMSetBoxSpacing(hbox, WMLargeSpacing);
	*iLbl = WMCreateLabel(hbox);
	WMSetLabelImagePosition(*iLbl, WIPImageOnly);
	/* the application's icon drawn as shapes (WMCreateScalableIconPixmap): as
	 * it is, sharp at any scale; else transparent on the panel's face,
	 * whatever the theme */
	if (app && app->draw)
		icon = WMRetainPixmap(app);
	else
		icon = WMGetApplicationIconImage(scr) ? WMCreatePixmapFromRImage(scr, WMGetApplicationIconImage(scr), 0) :
			WMCreateApplicationIconBlendedPixmap(scr, NULL);
	if (icon && icon == app) {
		WMSetLabelImage(*iLbl, icon);
		WMReleasePixmap(icon);
	} else if (icon) {
		WMSetPixmapOutlined(icon, WMGetApplicationIconImage(scr) != NULL);
		WMSetLabelImage(*iLbl, icon);
		WMReleasePixmap(icon);
	} else {
		WMSetLabelImage(*iLbl, WMGetApplicationIconPixmap(scr));
	}
	WMSetWidgetPreferredSize(*iLbl, WMPanelIconSize, WMPanelIconSize);
	WMAddBoxWidget(hbox, *iLbl, False, False);
	if (title) {
		WMFont *largeFont = WMBoldSystemFontOfSize(scr, WMPanelTitlePixels);

		*tLbl = WMCreateLabel(hbox);
		WMSetLabelText(*tLbl, title);
		WMSetLabelTextAlignment(*tLbl, WALeft);
		WMSetLabelFont(*tLbl, largeFont);
		WMReleaseFont(largeFont);
		WMAddBoxWidget(hbox, *tLbl, True, False);
	}
	WMAddBoxWidget(vbox, hbox, False, True);
	return hbox;
}

/* the groove under the header, across the panel */
static WMFrame *createLine(WMBox *vbox)
{
	WMFrame *line = WMCreateFrame(vbox);

	WMSetFrameRelief(line, WRGroove);
	WMResizeWidget(line, 2, 2);
	WMMapWidget(line);
	WMAddBoxSubview(vbox, WMWidgetView(line), False, True, 2, 2, 0);
	return line;
}

/* the buttons at the bottom right, the default one last, all as wide as the widest */
static WMBox *createButtonRow(WMBox *vbox, WMButton **buttons, int count)
{
	WMBox *row = WMCreateRowBox(vbox);
	unsigned widest = 0;
	int i;

	WMAddBoxSpace(row, 0, True);
	for (i = 0; i < count; i++)
		if (buttons[i])
			widest = WMAX(widest, WMGetWidgetPreferredSize(buttons[i]).width);
	for (i = 0; i < count; i++)
		if (buttons[i]) {
			WMSetWidgetPreferredSize(buttons[i], WMAX(widest, WMMinButtonWidth), 0);
			WMAddBoxWidget(row, buttons[i], False, False);
		}
	WMAddBoxWidget(vbox, row, False, True);
	return row;
}

static WMButton *panelButton(WMScreen *scr, WMWidget *parent, const char *text, Bool isDefault, WMAction *action,
			     void *data)
{
	WMButton *b;

	if (text == NULL)
		return NULL;
	b = createCommandButton(parent);
	WMSetButtonText(b, text);
	WMSetButtonAction(b, action, data);
	if (isDefault)
		setDefaultButtonLook(scr, b);
	return b;
}

WMBox *WMAddDialogButtons(WMBox *column, const char *cancel, WMAction *cancelAction, const char *ok,
			  WMAction *okAction, void *clientData)
{
	WMScreen *scr = WMWidgetScreen(column);
	WMButton *buttons[2];

	buttons[0] = panelButton(scr, (WMWidget *)column, cancel, False, cancelAction, clientData);
	buttons[1] = panelButton(scr, (WMWidget *)column, ok, True, okAction, clientData);
	if (buttons[0])
		WMSetButtonKeyEquivalent(buttons[0], WK_Escape, 0);
	if (buttons[1])
		WMSetButtonKeyEquivalent(buttons[1], WK_Return, 0);
	return createButtonRow(column, buttons, 2);
}

/* ------------------------------------------------------------------ */
/* Alert panel                                                        */
/* ------------------------------------------------------------------ */

static void finishLater(void *data);

static void alertPanelOnClick(WMWidget *self, void *clientData)
{
	WMAlertPanel *panel = clientData;

	if (!panel->done)
		WMBreakModalLoop(WMWidgetScreen(self));
	if (self == panel->defBtn)
		panel->result = WAPRDefault;
	else if (self == panel->othBtn)
		panel->result = WAPROther;
	else if (self == panel->altBtn)
		panel->result = WAPRAlternate;
	if (panel->done)
		WMAddIdleHandler(finishLater, panel);	/* not inside the button's own handler */
}

static void alertKeyPress(WMEvent *event, void *clientData)
{
	WMAlertPanel *panel = clientData;

	if ((event->keysym == WK_Return || event->keysym == WK_KP_Enter) && panel->defBtn) {
		WMPerformButtonClick(panel->defBtn);
	} else if (event->keysym == WK_Escape) {
		if (panel->altBtn || panel->othBtn) {
			WMPerformButtonClick(panel->othBtn ? panel->othBtn : panel->altBtn);
		} else {
			panel->result = WAPRDefault;
			if (panel->done)
				WMAddIdleHandler(finishLater, panel);
			else
				WMBreakModalLoop(WMWidgetScreen(panel->win));
		}
	}
}

/* closed by its title bar: no answer (WAPRError), never one of its buttons (one may delete) */
static void alertClosed(WMWidget *w, void *data)
{
	WMAlertPanel *panel = data;

	(void)w;
	panel->result = WAPRError;
	if (panel->done)
		WMAddIdleHandler(finishLater, panel);
	else
		WMBreakModalLoop(WMWidgetScreen(panel->win));
}

/*
 * The header (icon, title), a groove, the message wrapped in the room
 * there is, the buttons at the bottom right: rows and columns measured
 * from their texts, so a long title, a long message or another language
 * widen or lengthen the panel instead of being cut.
 */
WMAlertPanel *WMCreateScaledAlertPanel(WMScreen *scr, WMWindow *owner, const char *title,
				       const char *msg, const char *defaultButton,
				       const char *alternateButton, const char *otherButton)
{
	WMAlertPanel *panel = wmalloc(sizeof(WMAlertPanel));
	WMButton *buttons[ALERT_BUTTONS];
	int wmScaleWidth, wmScaleHeight;

	panel->win = createPanelWindow(scr, owner, "alertPanel");
	WMGetScaleBaseFromSystemFont(scr, &wmScaleWidth, &wmScaleHeight);
	WMResizeWidget(panel->win, (unsigned)WMScaleX(ALERT_W), FIRST_H);	/* WINGs' width; taller as it needs */
	panel->vbox = WMCreateWindowBox(panel->win);
	WMSetBoxSpacing(panel->vbox, WMPanelMargin);
	createHeader(scr, panel->vbox, title, &panel->iLbl, &panel->tLbl);
	panel->line = createLine(panel->vbox);

	if (msg) {
		panel->mLbl = WMCreateLabel(panel->vbox);
		WMSetLabelWraps(panel->mLbl, True);
		WMSetLabelText(panel->mLbl, msg);
		WMSetLabelTextAlignment(panel->mLbl, WACenter);
		WMAddBoxWidget(panel->vbox, panel->mLbl, True, True);
	} else {
		WMAddBoxSpace(panel->vbox, 0, True);
	}

	panel->othBtn = panelButton(scr, (WMWidget *)panel->vbox, otherButton, False, alertPanelOnClick, panel);
	panel->altBtn = panelButton(scr, (WMWidget *)panel->vbox, alternateButton, False, alertPanelOnClick, panel);
	panel->defBtn = panelButton(scr, (WMWidget *)panel->vbox, defaultButton, True, alertPanelOnClick, panel);
	buttons[0] = panel->othBtn;
	buttons[1] = panel->altBtn;
	buttons[2] = panel->defBtn;
	panel->hbox = createButtonRow(panel->vbox, buttons, ALERT_BUTTONS);

	WMCreateEventHandler(WMWidgetView(panel->win), KeyPressMask, alertKeyPress, panel);
	WMSetWindowCloseAction(panel->win, alertClosed, panel);
	/* one size: WINGs' width, as tall as its message wrapped at it; neither resized nor maximized */
	WMSetWindowMinSize(panel->win, (unsigned)WMScaleX(ALERT_W), 0);
	WMSetWindowFixedSize(panel->win, True);
	WMRealizeWidget(panel->win);
	WMMapSubwidgets(panel->win);
	centerPanel(scr, panel->win, owner);
	return panel;
}

WMAlertPanel *WMCreateAlertPanel(WMScreen *scr, WMWindow *owner, const char *title,
				 const char *msg, const char *defaultButton,
				 const char *alternateButton, const char *otherButton)
{
	return WMCreateScaledAlertPanel(scr, owner, title, msg, defaultButton, alternateButton,
					otherButton);
}

/* the icon of a panel by its name, drawn as shapes where it is painted
 * (sharp at any scale and zoom): False if the themes have none */
static Bool setIconNamed(WMWindow *win, WMLabel *label, const char *name)
{
	WMPixmap *pix;

	if (label == NULL || name == NULL || *name == 0)
		return False;
	pix = WMCreateScalableIconPixmap(WMWidgetScreen(win), name, WMPanelIconSize);
	if (pix == NULL)
		return False;
	WMSetLabelImage(label, pix);
	WMReleasePixmap(pix);
	return True;
}

Bool WMSetAlertPanelIconName(WMAlertPanel *panel, const char *name)
{
	return panel != NULL && setIconNamed(panel->win, panel->iLbl, name);
}

WMButton *WMAddAlertPanelSwitch(WMAlertPanel *panel, const char *text, Bool selected)
{
	if (panel == NULL || text == NULL || panel->swBtn)
		return panel ? panel->swBtn : NULL;
	/* the row of buttons taken out and put back under it: the switch between the message and them */
	WMRemoveBoxSubview(panel->vbox, WMWidgetView(panel->hbox));
	panel->swBtn = WMCreateButton(panel->vbox, WBTSwitch);
	WMSetButtonText(panel->swBtn, text);
	WMSetButtonSelected(panel->swBtn, selected ? 1 : 0);
	WMAddBoxWidget(panel->vbox, panel->swBtn, False, False);
	WMAddBoxWidget(panel->vbox, panel->hbox, False, True);
	WMFitWindow(panel->win);
	return panel->swBtn;
}

Bool WMSetInputPanelIconName(WMInputPanel *panel, const char *name)
{
	return panel != NULL && setIconNamed(panel->win, panel->iLbl, name);
}

#define INPUT_EYE_SIZE 16	/* the eye at the end of a password */

static void inputEyeClicked(WMWidget *w, void *data);

/*
 * The eye at the end of the password, as the file panel's: open, a click shows
 * what is typed; struck through, a click hides it again. A symbolic icon, in
 * the ink of the field's text (light and dark themes), sharp at any zoom.
 */
static void inputShowEye(WMInputPanel *panel)
{
	WMPixmap *eye = panel->secret ?
		WMCreateSymbolicIconPixmap(WMWidgetScreen(panel->win),
					   panel->revealed ? "view-conceal-symbolic" : "view-reveal-symbolic",
					   INPUT_EYE_SIZE) : NULL;

	WMSetTextFieldIcon(panel->text, WTFIconEnd, eye, eye ? inputEyeClicked : NULL, panel);
	if (eye)
		WMReleasePixmap(eye);
	WMSetTextFieldSecure(panel->text, panel->secret && !panel->revealed);
	WMSetBalloonTextForView(!panel->secret ? NULL : panel->revealed ? _("Hide the password") :
				_("Show the password"), WMWidgetView(panel->text));
}

static void inputEyeClicked(WMWidget *w, void *data)
{
	WMInputPanel *panel = data;

	(void)w;
	panel->revealed = !panel->revealed;
	inputShowEye(panel);
	WMSetFocusToWidget(panel->text);
}

void WMSetInputPanelSecret(WMInputPanel *panel, Bool flag)
{
	if (panel == NULL)
		return;
	panel->secret = flag ? True : False;
	panel->revealed = False;	/* shown only when asked, each time */
	inputShowEye(panel);
}

void WMDestroyAlertPanel(WMAlertPanel *panel)
{
	WMUnmapWidget(panel->win);
	WMDestroyWidget(panel->win);
	wfree(panel);
}

static void finishLater(void *data)
{
	WMAlertPanel *panel = data;

	if (panel->done)
		panel->done(panel, panel->result, panel->doneData);
	WMDestroyAlertPanel(panel);
}

static void alertNoAnswer(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)result;
	(void)data;
}

WMAlertPanel *WMShowAlertPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *msg,
			       const char *defaultButton, const char *alternateButton, const char *otherButton,
			       void (*done)(WMAlertPanel *panel, int result, void *data), void *data)
{
	WMAlertPanel *panel = WMCreateAlertPanel(scr, owner, title, msg, defaultButton, alternateButton,
						 otherButton);

	panel->result = WAPRError;
	panel->done = done ? done : alertNoAnswer;	/* NULL: only shown, then gone */
	panel->doneData = data;
	WMMapWidget(panel->win);
	return panel;
}

int WMRunAlertPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *msg,
		    const char *defaultButton, const char *alternateButton, const char *otherButton)
{
	return WMRunAlertPanelWithIconName(scr, owner, NULL, title, msg, defaultButton, alternateButton, otherButton);
}

int WMRunAlertPanelWithIconName(WMScreen *scr, WMWindow *owner, const char *iconName, const char *title,
				const char *msg, const char *defaultButton, const char *alternateButton,
				const char *otherButton)
{
	WMAlertPanel *panel = WMCreateAlertPanel(scr, owner, title, msg, defaultButton,
						 alternateButton, otherButton);
	int tmp;

	WMSetAlertPanelIconName(panel, iconName);
	panel->result = WAPRError;
	WMMapWidget(panel->win);
	WMRunModalLoop(scr, WMWidgetView(panel->win));
	tmp = panel->result;
	WMDestroyAlertPanel(panel);
	return tmp;
}

/* ------------------------------------------------------------------ */
/* Input panel                                                        */
/* ------------------------------------------------------------------ */

static void inputFinishLater(void *data);

static void inputBoxOnClick(WMWidget *self, void *clientData)
{
	WMInputPanel *panel = clientData;

	if (!panel->done)
		WMBreakModalLoop(WMWidgetScreen(self));
	if (self == panel->defBtn)
		panel->result = WAPRDefault;
	else if (self == panel->altBtn)
		panel->result = WAPRAlternate;
	if (panel->done)
		WMAddIdleHandler(inputFinishLater, panel);
}

static void inputKeyPress(WMEvent *event, void *clientData)
{
	WMInputPanel *panel = clientData;

	if ((event->keysym == WK_Return || event->keysym == WK_KP_Enter) && panel->defBtn) {
		WMPerformButtonClick(panel->defBtn);
	} else if (event->keysym == WK_Escape) {
		if (panel->altBtn) {
			WMPerformButtonClick(panel->altBtn);
		} else {
			panel->result = WAPRDefault;
			if (panel->done)
				WMAddIdleHandler(inputFinishLater, panel);
			else
				WMBreakModalLoop(WMWidgetScreen(panel->win));
		}
	}
}

/* closed by its title bar: no answer, as Cancel (WAPRError: no text) */
static void inputClosed(WMWidget *w, void *data)
{
	WMInputPanel *panel = data;

	(void)w;
	panel->result = WAPRError;
	if (panel->done)
		WMAddIdleHandler(inputFinishLater, panel);
	else
		WMBreakModalLoop(WMWidgetScreen(panel->win));
}

/* the title, the message, the field across the panel, the buttons at the bottom right */
WMInputPanel *WMCreateScaledInputPanel(WMScreen *scr, WMWindow *owner, const char *title,
				       const char *msg, const char *defaultText,
				       const char *okButton, const char *cancelButton)
{
	WMInputPanel *panel = wmalloc(sizeof(WMInputPanel));
	WMButton *buttons[2];
	WMBox *vbox;
	int wmScaleWidth, wmScaleHeight;

	panel->win = createPanelWindow(scr, owner, "inputPanel");
	WMGetScaleBaseFromSystemFont(scr, &wmScaleWidth, &wmScaleHeight);
	WMResizeWidget(panel->win, (unsigned)WMScaleX(INPUT_W), FIRST_H);
	vbox = WMCreateWindowBox(panel->win);

	/* the icon (the application's, or what it asks: WMSetInputPanelIconName)
	 * and the title, as an alert panel has them */
	createHeader(scr, vbox, title, &panel->iLbl, &panel->tLbl);
	if (msg) {
		panel->mLbl = WMCreateLabel(vbox);
		WMSetLabelWraps(panel->mLbl, True);
		WMSetLabelText(panel->mLbl, msg);
		WMSetLabelTextAlignment(panel->mLbl, WALeft);
		WMAddBoxWidget(vbox, panel->mLbl, False, True);
	}
	panel->text = WMCreateTextField(vbox);
	WMSetTextFieldText(panel->text, defaultText);
	WMSelectTextFieldRange(panel->text, wmkrange(0, defaultText ? (int)strlen(defaultText) : 0));
	WMAddBoxWidget(vbox, panel->text, False, True);
	WMAddBoxSpace(vbox, WMSmallSpacing, True);

	panel->altBtn = panelButton(scr, (WMWidget *)vbox, cancelButton, False, inputBoxOnClick, panel);
	panel->defBtn = panelButton(scr, (WMWidget *)vbox, okButton, True, inputBoxOnClick, panel);
	buttons[0] = panel->altBtn;
	buttons[1] = panel->defBtn;
	createButtonRow(vbox, buttons, 2);
	/* Return and Escape in the text field reach the window through the
	 * responder chain, where this handler takes them */
	WMCreateEventHandler(WMWidgetView(panel->win), KeyPressMask, inputKeyPress, panel);
	WMSetWindowCloseAction(panel->win, inputClosed, panel);
	/* one size: WINGs' width, as tall as what it holds; neither resized nor maximized */
	WMSetWindowMinSize(panel->win, (unsigned)WMScaleX(INPUT_W), 0);
	WMSetWindowFixedSize(panel->win, True);
	WMRealizeWidget(panel->win);
	WMMapSubwidgets(panel->win);
	WMSetFocusToWidget(panel->text);
	centerPanel(scr, panel->win, owner);
	return panel;
}

WMInputPanel *WMCreateInputPanel(WMScreen *scr, WMWindow *owner, const char *title,
				 const char *msg, const char *defaultText, const char *okButton,
				 const char *cancelButton)
{
	return WMCreateScaledInputPanel(scr, owner, title, msg, defaultText, okButton, cancelButton);
}

void WMDestroyInputPanel(WMInputPanel *panel)
{
	WMUnmapWidget(panel->win);
	WMDestroyWidget(panel->win);
	wfree(panel);
}

static void inputFinishLater(void *data)
{
	WMInputPanel *panel = data;
	char *text = panel->result == WAPRDefault ? WMGetTextFieldText(panel->text) : NULL;

	if (panel->done)
		panel->done(panel, text, panel->doneData);
	wfree(text);
	WMDestroyInputPanel(panel);
}

WMInputPanel *WMShowInputPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *msg,
			       const char *defaultText, const char *okButton, const char *cancelButton,
			       void (*done)(WMInputPanel *panel, const char *text, void *data), void *data)
{
	WMInputPanel *panel = WMCreateInputPanel(scr, owner, title, msg, defaultText, okButton, cancelButton);

	panel->result = WAPRError;
	panel->done = done;
	panel->doneData = data;
	WMMapWidget(panel->win);
	WMSetFocusToWidget(panel->text);
	return panel;
}

char *WMRunInputPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *msg,
		      const char *defaultText, const char *okButton, const char *cancelButton)
{
	WMInputPanel *panel = WMCreateInputPanel(scr, owner, title, msg, defaultText, okButton,
						 cancelButton);
	char *tmp;

	panel->result = WAPRError;
	WMMapWidget(panel->win);
	WMRunModalLoop(scr, WMWidgetView(panel->win));
	tmp = panel->result == WAPRDefault ? WMGetTextFieldText(panel->text) : NULL;
	WMDestroyInputPanel(panel);
	return tmp;
}

/* ------------------------------------------------------------------ */
/* Generic panel                                                      */
/* ------------------------------------------------------------------ */

static void genericOnClick(WMWidget *self, void *clientData)
{
	WMGenericPanel *panel = clientData;

	WMBreakModalLoop(WMWidgetScreen(self));
	if (self == panel->defBtn)
		panel->result = WAPRDefault;
	else if (self == panel->altBtn)
		panel->result = WAPRAlternate;
}

static void genericKeyPress(WMEvent *event, void *clientData)
{
	WMGenericPanel *panel = clientData;

	if ((event->keysym == WK_Return || event->keysym == WK_KP_Enter) && panel->defBtn) {
		WMPerformButtonClick(panel->defBtn);
	} else if (event->keysym == WK_Escape) {
		if (panel->altBtn) {
			WMPerformButtonClick(panel->altBtn);
		} else {
			panel->result = WAPRDefault;
			WMBreakModalLoop(WMWidgetScreen(panel->win));
		}
	}
}

/* the header, a groove, the caller's content taking the room, the buttons at the bottom right */
WMGenericPanel *WMCreateGenericPanel(WMScreen *scr, WMWindow *owner, const char *title,
				     const char *defaultButton, const char *alternateButton)
{
	WMGenericPanel *panel = wmalloc(sizeof(WMGenericPanel));
	WMButton *buttons[2];

	panel->win = createPanelWindow(scr, owner, "genericPanel");
	WMResizeWidget(panel->win, GENERIC_W, GENERIC_H);
	panel->vbox = WMCreateWindowBox(panel->win);
	WMSetBoxSpacing(panel->vbox, WMPanelMargin);
	createHeader(scr, panel->vbox, title, &panel->iLbl, &panel->tLbl);
	panel->line = createLine(panel->vbox);

	/* the caller places its widgets in it (a box of its own makes it responsive too) */
	panel->content = WMCreateFrame(panel->vbox);
	WMSetFrameRelief(panel->content, WRFlat);
	WMResizeWidget(panel->content, CONTENT_MIN, CONTENT_MIN);
	WMMapWidget(panel->content);
	WMAddBoxSubview(panel->vbox, WMWidgetView(panel->content), True, True, CONTENT_MIN, 0, 0);

	panel->altBtn = panelButton(scr, (WMWidget *)panel->vbox, alternateButton, False, genericOnClick, panel);
	panel->defBtn = panelButton(scr, (WMWidget *)panel->vbox, defaultButton, True, genericOnClick, panel);
	buttons[0] = panel->altBtn;
	buttons[1] = panel->defBtn;
	panel->buttonBox = createButtonRow(panel->vbox, buttons, 2);
	WMCreateEventHandler(WMWidgetView(panel->win), KeyPressMask, genericKeyPress, panel);
	WMRealizeWidget(panel->win);
	WMMapSubwidgets(panel->win);
	centerPanel(scr, panel->win, owner);
	return panel;
}

void WMDestroyGenericPanel(WMGenericPanel *panel)
{
	WMUnmapWidget(panel->win);
	WMDestroyWidget(panel->win);
	wfree(panel);
}
