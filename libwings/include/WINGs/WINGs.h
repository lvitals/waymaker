/*
 * WINGs.h -- the libwings widget toolkit
 *
 * Part of Waymaker, derived from the WINGs toolkit of Window Maker.
 * Copyright (c) 1997-2003 Alfredo K. Kojima
 * Copyright (c) 1998-2003 Dan Pascu
 * Copyright (c) 2026 Waymaker contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Names, types and semantics follow the original WINGs.h. What was tied to
 * the old display system changed:
 *   - a WMScreen is created on a WMBackend (see WBackend.h), not a Display;
 *   - WMEvent replaces XEvent; event type, mask, modifier and keysym
 *     constants keep the X names and values;
 *   - selections take a WMSelectionType and MIME types instead of Atoms;
 *   - drawing goes through WMPainter instead of Drawables and GCs.
 * Only ISO C99 and POSIX are used.
 */
#ifndef _WINGS_H_
#define _WINGS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WUtil.h>
#include <wraster.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WINGS_H_VERSION 20261114

/*
 * Who owns what is handed back
 *
 * Strings. A char * from a WMGet... is borrowed: the widget's own text,
 * good until it is changed or the widget destroyed; copy it to keep it.
 * The ones marked "new string" (or malloc'ed) are the caller's, to give
 * back with wfree: those read out of an editable text (WMGetTextFieldText,
 * WMGetTextStream), made up when asked (WMGetBrowserPath,
 * WMGetColorRGBDescription) and the answers of the panels (WMRunInputPanel,
 * WMGetFilePanelFileName, WMGetFontPanelFontName). A string handed in is
 * copied, unless said otherwise.
 *
 * Fonts, colors, pixmaps. Counted references: a WMCreate..., WMCopy... or
 * WM...OfSize is the caller's, to give back with WMRelease...; a WMGet...
 * of a widget (WMGetLabelFont, WMGetColorWellColor) is borrowed, WMRetain...
 * it to keep it. Retained, to be released, like a create: the screen's
 * defaults, WMDefaultSystemFont and its Bold and Large ones, and the named
 * colors (WMBlackColor, WMTextColor...), and what is marked "retained".
 * A widget given one retains it: release yours once it is set.
 *
 * Arrays and property lists: the caller's when marked "new" (with what
 * is in them as said: "new strings" are the caller's too, WMFreeArray
 * frees them); borrowed otherwise. Widgets are the parent's: destroying
 * a window destroys what is in it.
 *
 * What is left for later about a widget, timers and idle handlers with
 * it (or its view) as client data, observers it is and observations of
 * it, goes with it when it is destroyed.
 */

/* ------------------------------------------------------------------ */
/* Events                                                             */
/* ------------------------------------------------------------------ */

/* event types (X values) */
#define KeyPress		2
#define KeyRelease		3
#define ButtonPress		4
#define ButtonRelease		5
#define MotionNotify		6
#define EnterNotify		7
#define LeaveNotify		8
#define FocusIn			9
#define FocusOut		10
#define Expose			12
#define DestroyNotify		17
#define UnmapNotify		18
#define MapNotify		19
#define ConfigureNotify		22
#define ClientMessage		33
/* touchscreens (libwings): a finger down, moved, up, or taken back by the compositor */
#define TouchBegin		40
#define TouchUpdate		41
#define TouchEnd		42
#define TouchCancel		43
/* an input method (libwings): the text it composes, or writes, to the view with the focus */
#define TextInput		44

/* event masks (X values) */
#define NoEventMask		0L
#define KeyPressMask		(1L << 0)
#define KeyReleaseMask		(1L << 1)
#define ButtonPressMask		(1L << 2)
#define ButtonReleaseMask	(1L << 3)
#define EnterWindowMask		(1L << 4)
#define LeaveWindowMask		(1L << 5)
#define PointerMotionMask	(1L << 6)
#define ButtonMotionMask	(1L << 13)
#define ExposureMask		(1L << 15)
#define StructureNotifyMask	(1L << 17)
#define FocusChangeMask		(1L << 21)
#define TouchMask		(1L << 22)	/* libwings: the fingers as they are (TouchBegin...) */
#define TextInputMask		(1L << 23)	/* libwings: an input method's text (TextInput) */
#define ClientMessageMask	(1L << 30)	/* libwings: close requests */

/* modifier and button state bits (X values) */
#define ShiftMask		(1 << 0)
#define LockMask		(1 << 1)
#define ControlMask		(1 << 2)
#define Mod1Mask		(1 << 3)	/* Alt */
#define Mod2Mask		(1 << 4)	/* Num Lock */
#define Mod3Mask		(1 << 5)
#define Mod4Mask		(1 << 6)	/* Super */
#define Mod5Mask		(1 << 7)
#define Button1Mask		(1 << 8)
#define Button2Mask		(1 << 9)
#define Button3Mask		(1 << 10)
#define Button4Mask		(1 << 11)
#define Button5Mask		(1 << 12)

#define Button1			1
#define Button2			2
#define Button3			3
#define Button4			4	/* wheel up */
#define Button5			5	/* wheel down */
#define Button6			6	/* wheel left */
#define Button7			7	/* wheel right */
#define Button8			8	/* back (a mouse's side button) */
#define Button9			9	/* forward */

/* ClientMessage kinds */
#define WMWindowCloseRequest	1
/* ConfigureNotify detail: the size is imposed (maximized, fullscreen, tiled) */
#define WMConfigureExact	1

/* TextInput detail: string the text being composed ("": none any more), its cursor from byte
 * cursorBegin to cursorEnd (-1: hidden); or string written */
#define WMTextInputPreedit	1
#define WMTextInputCommit	2

/* KeyPress detail: the key held down repeats (the backend's repeat) */
#define WMKeyRepeated		1

/* Enter/Leave/Focus detail */
#define NotifyNormal		0
#define NotifyGrab		1
#define NotifyUngrab		2

/* keysyms used by the toolkit (X keysym values, so xkbcommon output fits) */
#define WK_BackSpace		0xff08
#define WK_Tab			0xff09
#define WK_ISO_Left_Tab		0xfe20
#define WK_Linefeed		0xff0a
#define WK_Clear		0xff0b
#define WK_Return		0xff0d
#define WK_Pause		0xff13
#define WK_Escape		0xff1b
#define WK_Delete		0xffff
#define WK_Home			0xff50
#define WK_Left			0xff51
#define WK_Up			0xff52
#define WK_Right		0xff53
#define WK_Down			0xff54
#define WK_Page_Up		0xff55
#define WK_Page_Down		0xff56
#define WK_End			0xff57
#define WK_Begin		0xff58
#define WK_Insert		0xff63
#define WK_Menu			0xff67
#define WK_KP_Enter		0xff8d
#define WK_KP_Home		0xff95
#define WK_KP_Left		0xff96
#define WK_KP_Up		0xff97
#define WK_KP_Right		0xff98
#define WK_KP_Down		0xff99
#define WK_KP_Page_Up		0xff9a
#define WK_KP_Page_Down		0xff9b
#define WK_KP_End		0xff9c
#define WK_KP_Delete		0xff9f
#define WK_KP_Add		0xffab
#define WK_KP_Subtract		0xffad
#define WK_KP_0			0xffb0
#define WK_F1			0xffbe
#define WK_F2			0xffbf
#define WK_F3			0xffc0
#define WK_F4			0xffc1
#define WK_F5			0xffc2
#define WK_F6			0xffc3
#define WK_F7			0xffc4
#define WK_F8			0xffc5
#define WK_F9			0xffc6
#define WK_F10			0xffc7
#define WK_F11			0xffc8
#define WK_F12			0xffc9
#define WK_Shift_L		0xffe1
#define WK_Shift_R		0xffe2
#define WK_Control_L		0xffe3
#define WK_Control_R		0xffe4
#define WK_Alt_L		0xffe9
#define WK_Alt_R		0xffea
#define WK_Super_L		0xffeb
#define WK_space		0x0020
#define WK_XF86PowerOff		0x1008ff2a	/* the power button */

typedef struct W_View WMView;
typedef struct W_Screen WMScreen;

typedef struct WMEvent {
	int type;
	WMView *window;	/* top level view that received it from the backend */
	WMView *view;	/* view the event is delivered to (set by the toolkit) */
	unsigned long time;	/* milliseconds */
	int x, y;	/* pointer, relative to `view` */
	int x_root, y_root;	/* pointer, screen coordinates */
	unsigned int state;	/* modifiers and buttons before the event */
	unsigned int button;	/* ButtonPress, ButtonRelease */
	unsigned int keysym;	/* KeyPress, KeyRelease */
	char text[8];	/* KeyPress: UTF-8 produced by the key, NUL terminated */
	int width, height;	/* ConfigureNotify */
	int detail;	/* Enter/Leave/Focus detail, ClientMessage kind, KeyPress WMKeyRepeated */
	int touchId;	/* TouchBegin...: the finger, the same from its begin to its end */
	/* KeyPress, KeyRelease: the key's first level, without Shift ('1' for '!'); 0 not known.
	 * Last: the fields before it keep their places for programs built before it. */
	unsigned int baseKeysym;
	/* TextInput: the text, valid while the event is handled; its cursor (bytes) */
	const char *string;
	int cursorBegin, cursorEnd;
} WMEvent;

typedef void WMEventProc(WMEvent *event, void *clientData);
typedef int WMEventHook(WMEvent *event);	/* return non zero to consume */

/* ------------------------------------------------------------------ */
/* Basic types                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
	int x;
	int y;
} WMPoint;

typedef struct {
	unsigned int width;
	unsigned int height;
} WMSize;

typedef struct {
	WMPoint pos;
	WMSize size;
} WMRect;

WMPoint wmkpoint(int x, int y);
WMSize wmksize(unsigned int width, unsigned int height);
WMRect wmkrect(int x, int y, unsigned int width, unsigned int height);

typedef unsigned long WMPixel;	/* 0xAARRGGBB */

typedef enum {
	WRFlat,
	WRSimple,
	WRRaised,
	WRSunken,
	WRGroove,
	WRRidge,
	WRPushed
} WMReliefType;

typedef enum {
	WALeft,
	WACenter,
	WARight,
	WAJustified
} WMAlignment;

typedef enum {
	WIPNoImage,
	WIPImageOnly,
	WIPLeft,
	WIPRight,
	WIPBelow,
	WIPAbove,
	WIPOverlaps
} WMImagePosition;

typedef enum {
	WBBSpringLoadedMask = (1 << 0),
	WBBPushInMask = (1 << 1),
	WBBPushChangeMask = (1 << 2),
	WBBPushLightMask = (1 << 3),
	WBBStateLightMask = (1 << 5),
	WBBStateChangeMask = (1 << 6),
	WBBStatePushMask = (1 << 7)
} WMButtonBehaviorMask;

typedef enum {
	WBTMomentaryPush = 0,
	WBTPushOnPushOff = 1,
	WBTToggle = 2,
	WBTSwitch = 3,	/* a check box */
	WBTRadio = 4,
	WBTMomentaryChange = 5,
	WBTOnOff = 6,
	WBTMomentaryLight = 7,
	WBTTriState = 8,
	WBTSlideSwitch = 9	/* a switch: a knob that slides, for a setting that is on or off at once */
} WMButtonType;

typedef enum {
	WSAMaxEnd,
	WSAMinEnd,
	WSANone
} WMScrollArrowPosition;

/* look of scrollers; the default comes from the ScrollerStyle user default */
typedef enum {
	WSClassicStyle,	/* arrows, stippled slot, raised knob with a dimple */
	WSModernStyle	/* no arrows, flat track, round knob */
} WMScrollerStyle;

/* the look of every widget; the default comes from the InterfaceStyle user default */
typedef enum {
	WISClassic,	/* the reliefs of WINGs: square, a light and a dark edge */
	WISSoft	/* rounded corners, thin borders, a ring of the accent around the keyboard's focus */
} WMInterfaceStyle;

/* the radii of the soft look, smallest to largest (WMInterfaceCornerRadius) */
typedef enum {
	WICSmall,	/* checks, a chosen row, a tab */
	WICControl,	/* buttons, fields, pop up buttons */
	WICCard,	/* boxes, lists, tab views */
	WICMenu,	/* menus, balloons, pop overs */
	WICWindow	/* windows, panels */
} WMInterfaceCorner;

typedef enum {
	WSDecrementPage,
	WSIncrementPage,
	WSDecrementLine,
	WSIncrementLine,
	WSDecrementWheel,
	WSIncrementWheel,
	WSKnob,
	WSKnobSlot,
	WSNoPart
} WMScrollerPart;

typedef enum {
	WSUNoParts,
	WSUOnlyArrows,
	WSUAllParts
} WMUsableScrollerParts;

typedef enum {
	WTPNoTitle,
	WTPAboveTop,
	WTPAtTop,
	WTPBelowTop,
	WTPAboveBottom,
	WTPAtBottom,
	WTPBelowBottom
} WMTitlePosition;

typedef enum {
	WTTopTabsBevelBorder,
	WTNoTabsBevelBorder,
	WTNoTabsLineBorder,
	WTNoTabsNoBorder,
	WTTopTabsUnderline	/* the names in a row, the selected one underlined in the accent; no border */
} WMTabViewType;

typedef enum {
	WTDefaultTab,
	WTRightTab,
	WTCenterTab,
	WTDecimalTab
} WMTabType;

/* window styles */
enum {
	WMBorderlessWindowMask = 0,
	WMTitledWindowMask = 1,
	WMClosableWindowMask = 2,
	WMMiniaturizableWindowMask = 4,
	WMResizableWindowMask = 8
};

/* window levels (hints; meaningful to the embedded backend) */
enum {
	WMDesktopWindowLevel = -1000,
	WMNormalWindowLevel = 0,
	WMFloatingWindowLevel = 3,
	WMDockWindowLevel = 5,
	WMSubmenuWindowLevel = 15,
	WMMainMenuWindowLevel = 20,
	WMStatusWindowLevel = 21,
	WMModalPanelWindowLevel = 100,
	WMPopUpWindowLevel = 101,
	WMScreenSaverWindowLevel = 1000
};

/* system images */
#define WSIReturnArrow			1
#define WSIHighlightedReturnArrow	2
#define WSIScrollerDimple		3
#define WSIArrowLeft			4
#define WSIHighlightedArrowLeft		5
#define WSIArrowRight			6
#define WSIHighlightedArrowRight	7
#define WSIArrowUp			8
#define WSIHighlightedArrowUp		9
#define WSIArrowDown			10
#define WSIHighlightedArrowDown		11
#define WSICheckMark			12
#define WSISwitchOff			13	/* a switch's (WBTSwitch) box, unchecked */
#define WSISwitchOn			14	/* checked */

/* alert panel return codes */
enum {
	WAPRDefault = 0,
	WAPRAlternate = 1,
	WAPROther = -1,
	WAPRError = -2
};

enum {
	WLNotFound = -1
};

typedef enum {
	WDOperationNone = 0,
	WDOperationCopy,
	WDOperationMove,
	WDOperationLink,
	WDOperationAsk,
	WDOperationPrivate
} WMDragOperationType;

typedef enum {
	WMGrayModeColorPanel = 1,
	WMRGBModeColorPanel = 2,
	WMCMYKModeColorPanel = 3,
	WMHSBModeColorPanel = 4,
	WMCustomPaletteModeColorPanel = 5,
	WMColorListModeColorPanel = 6,
	WMWheelModeColorPanel = 7
} WMColorPanelMode;

typedef enum {
	WFNormal = 0,
	WFBold = 1,
	WFItalic = 2,
	WFBoldItalic = 3
} WMFontStyle;

typedef enum {
	WMSelectionPrimary,
	WMSelectionClipboard
} WMSelectionType;

/* cursor shapes (names from the cursor-shape protocol) */
typedef enum {
	WCDefault,
	WCText,
	WCPointer,
	WCMove,
	WCResizeH,
	WCResizeV,
	WCWait,
	WCCrosshair,
	WCNotAllowed
} WMCursorShape;

/* ------------------------------------------------------------------ */
/* Opaque types                                                       */
/* ------------------------------------------------------------------ */

typedef void WMWidget;
typedef struct W_Backend WMBackend;
typedef struct W_Color WMColor;
typedef struct W_Font WMFont;
typedef struct W_Pixmap WMPixmap;
typedef struct W_Painter WMPainter;

typedef struct W_Frame WMFrame;
typedef struct W_Button WMButton;
typedef struct W_Label WMLabel;
typedef struct W_TextField WMTextField;
typedef struct W_Scroller WMScroller;
typedef struct W_ScrollView WMScrollView;
typedef struct W_List WMList;
typedef struct W_Browser WMBrowser;
typedef struct W_PopUpButton WMPopUpButton;
typedef struct W_ProgressIndicator WMProgressIndicator;
typedef struct W_ColorWell WMColorWell;
typedef struct W_Slider WMSlider;
typedef struct W_Matrix WMMatrix;
typedef struct W_SplitView WMSplitView;
typedef struct W_TabView WMTabView;
typedef struct W_TabViewItem WMTabViewItem;
typedef struct W_Box WMBox;
typedef struct W_Text WMText;
typedef struct W_Ruler WMRuler;
typedef struct W_Window WMWindow;
typedef struct W_Window WMPanel;
typedef struct W_MenuItem WMMenuItem;
typedef struct W_Menu WMMenu;
typedef struct W_FilePanel WMFilePanel;
typedef WMFilePanel WMOpenPanel;
typedef WMFilePanel WMSavePanel;
typedef struct W_FontPanel WMFontPanel;
typedef struct W_ColorPanel WMColorPanel;
typedef struct W_DraggingInfo WMDraggingInfo;
typedef struct W_DragOperationItem WMDragOperationItem;

typedef void WMAction(WMWidget *self, void *clientData);
typedef void WMAction2(void *self, void *clientData);

/* ------------------------------------------------------------------ */
/* Delegates and callbacks                                            */
/* ------------------------------------------------------------------ */

typedef struct WMListItem {
	char *text;
	void *clientData;
	char *key;	/* WMSetListItemKey: who it is when its text is not (an update finds it by this) */
	unsigned int uflags:16;	/* for the application */
	unsigned int selected:1;
	unsigned int disabled:1;
	unsigned int isBranch:1;
	unsigned int loaded:1;
} WMListItem;

/* WMList user drawing: state bits */
enum {
	WLDSSelected = (1 << 16),
	WLDSDisabled = (1 << 17),
	WLDSFocused = (1 << 18),
	WLDSIsBranch = (1 << 19),
	WLDSDragged = (1 << 20)	/* the copy carried under the pointer: what the row shows, at rect's start */
};

typedef void WMListDrawProc(WMList *lPtr, int index, WMPainter *painter, char *text,
			    int state, WMRect *rect);

typedef void WMBrowserFillColumnProc(WMBrowser *bPtr, int column);

typedef struct WMBrowserDelegate {
	void *data;
	void (*createRowsForColumn)(struct WMBrowserDelegate *self, WMBrowser *sender,
				    int column, WMList *list);
	char *(*titleOfColumn)(struct WMBrowserDelegate *self, WMBrowser *sender, int column);
	void (*didScroll)(struct WMBrowserDelegate *self, WMBrowser *sender);
	void (*willScroll)(struct WMBrowserDelegate *self, WMBrowser *sender);
} WMBrowserDelegate;

typedef struct WMTextFieldDelegate {
	void *data;
	void (*didBeginEditing)(struct WMTextFieldDelegate *self, WMNotification *notif);
	void (*didChange)(struct WMTextFieldDelegate *self, WMNotification *notif);
	void (*didEndEditing)(struct WMTextFieldDelegate *self, WMNotification *notif);
	Bool (*shouldBeginEditing)(struct WMTextFieldDelegate *self, WMTextField *tPtr);
	Bool (*shouldEndEditing)(struct WMTextFieldDelegate *self, WMTextField *tPtr);
} WMTextFieldDelegate;

typedef struct WMTextDelegate {
	void *data;
	Bool (*didChange)(struct WMTextDelegate *self, WMNotification *notif);
	Bool (*didBeginEditing)(struct WMTextDelegate *self, WMNotification *notif);
	Bool (*didEndEditing)(struct WMTextDelegate *self, WMNotification *notif);
	Bool (*shouldBeginEditing)(struct WMTextDelegate *self, WMText *tPtr);
	Bool (*shouldEndEditing)(struct WMTextDelegate *self, WMText *tPtr);
} WMTextDelegate;

typedef struct WMTabViewDelegate {
	void *data;
	void (*didChangeNumberOfItems)(struct WMTabViewDelegate *self, WMTabView *tabView);
	void (*didSelectItem)(struct WMTabViewDelegate *self, WMTabView *tabView, WMTabViewItem *item);
	Bool (*shouldSelectItem)(struct WMTabViewDelegate *self, WMTabView *tabView, WMTabViewItem *item);
	void (*willSelectItem)(struct WMTabViewDelegate *self, WMTabView *tabView, WMTabViewItem *item);
} WMTabViewDelegate;

typedef void WMSplitViewConstrainProc(WMSplitView *sPtr, int indView, int *minSize, int *maxSize);
typedef void WMSplitViewResizeSubviewsProc(WMSplitView *sPtr, unsigned int oldWidth,
					   unsigned int oldHeight);

typedef struct WMRulerMargins {
	int left;	/* left margin marker */
	int right;	/* right margin marker */
	int first;	/* indentation of the first line */
	int body;	/* indentation of the other lines */
	WMArray *tabs;	/* tab stops, in pixels (int stored as pointers) */
} WMRulerMargins;

typedef WMData *WMSelectionConvertProc(WMView *view, WMSelectionType selection,
				       const char *mimeType, void *cdata);
typedef void WMSelectionLostProc(WMView *view, WMSelectionType selection, void *cdata);

typedef struct WMSelectionProcs {
	WMSelectionConvertProc *convertSelection;
	WMSelectionLostProc *selectionLost;
	void (*selectionDone)(WMView *view, WMSelectionType selection, const char *mimeType, void *cdata);
} WMSelectionProcs;

typedef void WMSelectionCallback(WMView *view, WMSelectionType selection, const char *mimeType,
				 WMData *data, void *cdata);

typedef struct WMDragSourceProcs {
	WMArray *(*dropDataTypes)(WMView *self);	/* char* MIME types */
	WMDragOperationType (*wantedDropOperation)(WMView *self);
	WMArray *(*askedOperations)(WMView *self);
	Bool (*acceptDropOperation)(WMView *self, WMDragOperationType operation);
	void (*beganDrag)(WMView *self, WMPoint *point);
	void (*endedDrag)(WMView *self, WMPoint *point, Bool deposited);
	WMData *(*fetchDragData)(WMView *self, char *type);
} WMDragSourceProcs;

typedef struct WMDragDestinationProcs {
	void (*prepareForDragOperation)(WMView *self);
	WMArray *(*requiredDataTypes)(WMView *self, WMDragOperationType request,
				      WMArray *sourceDataTypes);
	WMDragOperationType (*allowedOperation)(WMView *self, WMDragOperationType request,
						WMArray *sourceDataTypes);
	Bool (*inspectDropData)(WMView *self, WMArray *dropData);
	void (*performDragOperation)(WMView *self, WMArray *dropData, WMArray *operations,
				     WMPoint *dropLocation);
	void (*concludeDragOperation)(WMView *self);
} WMDragDestinationProcs;

typedef void WMViewPaintProc(WMView *view, WMPainter *painter, void *clientData);

/* ------------------------------------------------------------------ */
/* Notification names                                                 */
/* ------------------------------------------------------------------ */

extern const char *WMViewSizeDidChangeNotification;
extern const char *WMWindowZoomDidChangeNotification;	/* object: the WMWindow */
extern const char *WMViewFocusDidChangeNotification;
extern const char *WMViewRealizedNotification;
extern const char *WMTextDidChangeNotification;
extern const char *WMTextDidBeginEditingNotification;
extern const char *WMTextDidEndEditingNotification;
extern const char *WMListDidScrollNotification;
extern const char *WMScrollerDidScrollNotification;
/* a scroll view's content moved in it: scrolled, or clamped after a resize */
extern const char *WMScrollViewDidScrollNotification;
extern const char *WMListSelectionDidChangeNotification;
extern const char *WMSplitViewDidResizeSubviewsNotification;
extern const char *WMSplitViewWillResizeSubviewsNotification;
extern const char *WMColorPanelColorChangedNotification;
extern const char *WMColorPanelDidCloseNotification;	/* the panel closed: the well that opened it no longer pressed */
extern const char *WMFontPanelFontChangedNotification;

/* text movement codes in WMTextDidEndEditingNotification client data */
enum {
	WMIllegalTextMovement,
	WMReturnTextMovement,
	WMEscapeTextMovement,
	WMTabTextMovement,
	WMBacktabTextMovement,
	WMLeftTextMovement,
	WMRightTextMovement,
	WMUpTextMovement,
	WMDownTextMovement
};

/* ------------------------------------------------------------------ */
/* Application and screen                                             */
/* ------------------------------------------------------------------ */

void WMInitializeApplication(const char *applicationName, int *argc, char **argv);
void WMReleaseApplication(void);
void WMSetResourcePath(const char *path);
char *WMGetApplicationName(void);
char *WMPathForResourceOfType(const char *resource, const char *ext);	/* new string */

WMScreen *WMCreateScreen(WMBackend *backend);
WMScreen *WMCreateSimpleApplicationScreen(WMBackend *backend);
/* connects to the Wayland display (NULL: $WAYLAND_DISPLAY); NULL on failure */
WMScreen *WMOpenScreen(const char *display);
void WMDestroyScreen(WMScreen *scr);
WMBackend *WMScreenBackend(WMScreen *scr);
unsigned int WMScreenWidth(WMScreen *scr);
unsigned int WMScreenHeight(WMScreen *scr);
/* the monitors a fullscreen window can be put on (1 when the backend cannot tell) */
int WMScreenOutputCount(WMScreen *scr);
/* one was plugged in or unplugged, or their order is another (object: the screen): the numbers of
 * WMSetWindowFullscreenOutput may be other monitors now. Several in a row for one change */
extern const char *WMScreenOutputsDidChangeNotification;
/* the box of the monitor at a point (the nearest one when outside them all): the whole
 * screen when the backend cannot tell */
WMRect WMGetScreenAreaAt(WMScreen *scr, int x, int y);
int WMScreenDepth(WMScreen *scr);
RImage *WMGetApplicationIconImage(WMScreen *scr);
void WMSetApplicationIconImage(WMScreen *scr, RImage *image);
void WMSetApplicationIconPixmap(WMScreen *scr, WMPixmap *icon);
WMPixmap *WMGetApplicationIconPixmap(WMScreen *scr);
WMPixmap *WMCreateApplicationIconBlendedPixmap(WMScreen *scr, const RColor *color);
void WMBell(WMScreen *scr);

void WMScreenMainLoop(WMScreen *scr);
void WMBreakMainLoop(WMScreen *scr);

/*
 * A program in a few lines:
 *
 *   WMInitializeApplication("App", &argc, argv);
 *   scr = WMOpenApplicationScreen(&argc, argv);
 *   win = WMCreateWindow(scr, "app");  ...its widgets...
 *   return WMRunWindow(win);
 *
 * With -snapshot FILE [WxH] among its arguments (taken out of them) the
 * screen is drawn off screen, without a display, and WMRunWindow writes the
 * window to FILE (PNG; at WxH when given) instead of running: the pictures
 * of the documentation and of the tests.
 */
WMScreen *WMOpenApplicationScreen(int *argc, char **argv);	/* NULL: no display */
/* the FILE of -snapshot; NULL when the program runs on a display */
const char *WMGetScreenSnapshotFile(WMScreen *scr);
/* a window not shown yet realized (measured: as large as its content needs; for -snapshot WxH,
 * that size) and shown with its widgets */
void WMShowWindow(WMWindow *win);
/* WMShowWindow, then the main loop until WMBreakMainLoop (0), or, for -snapshot, the window
 * written to its file (0; 1 if it could not be) */
int WMRunWindow(WMWindow *win);
/* the window as drawn now (repainted first); the whole screen without a display (else NULL) */
RImage *WMSnapshotWindow(WMWindow *win);
RImage *WMSnapshotScreen(WMScreen *scr);
/* the images side by side (one: itself) written to the -snapshot file, then released;
 * an image NULL is left out. True if written */
Bool WMSaveScreenSnapshot(WMScreen *scr, RImage **images, int count);
/* a WMAction: the main loop ends (the close button of the program's window, its Quit) */
void WMQuitAction(WMWidget *self, void *clientData);
void WMRunModalLoop(WMScreen *scr, WMView *view);
void WMBreakModalLoop(WMScreen *scr);
/* One iteration: dispatch backend events, timers, idle work, repaint. */
Bool WMProcessEvents(WMScreen *scr, int timeout_ms);
Bool WMScreenPending(WMScreen *scr);
void WMFlushScreen(WMScreen *scr);	/* repaint and present what is dirty */

/* Event entry point used by backends (and tests). */
int WMHandleEvent(WMEvent *event);
/* keysym of an X keysym name ("Page_Up", "plus", "KP_Add", "c"); 0 if unknown */
unsigned int WMKeysymForName(const char *name);
const char *WMNameForKeysym(unsigned int keysym);
unsigned int WMKeysymToUnicode(unsigned int keysym);	/* the character a keysym types; 0 none */
WMEventHook *WMHookEventHandler(WMEventHook *handler);
void WMCreateEventHandler(WMView *view, unsigned long mask, WMEventProc *eventProc,
			  void *clientData);
void WMDeleteEventHandler(WMView *view, unsigned long mask, WMEventProc *eventProc,
			  void *clientData);
int WMIsDoubleClick(WMEvent *event);
void WMSetViewNextResponder(WMView *view, WMView *responder);
void WMRelayToNextResponder(WMView *view, WMEvent *event);
void WMSetFocusToWidget(WMWidget *widget);
void WMSetFocusToView(WMView *view);
WMView *WMGetFocusedView(WMWidget *window);
void WMSetDoubleClickDelay(int milliseconds);

/* ------------------------------------------------------------------ */
/* Selections (primary selection and clipboard)                       */
/* ------------------------------------------------------------------ */

Bool WMCreateSelectionHandler(WMView *view, WMSelectionType selection,
			      WMSelectionProcs *procs, void *cdata);
/* the same, offering these MIME types (NULL ended) instead of text */
Bool WMCreateSelectionHandlerWithTypes(WMView *view, WMSelectionType selection, WMSelectionProcs *procs,
				       void *cdata, const char *const *mimeTypes);
void WMDeleteSelectionHandler(WMView *view, WMSelectionType selection);
Bool WMRequestSelection(WMView *view, WMSelectionType selection, const char *mimeType,
			WMSelectionCallback *callback, void *cdata);
/* convenience: own the selection with a fixed UTF-8 text */
void WMSetSelectionText(WMView *view, WMSelectionType selection, const char *text);
/* the view of this program owning the selection, NULL when another program (or none) has it */
WMView *WMGetSelectionOwnerView(WMScreen *scr, WMSelectionType selection);

/* ------------------------------------------------------------------ */
/* Drag and drop                                                      */
/* ------------------------------------------------------------------ */

WMArray *WMCreateDragOperationArray(int initialSize);
WMDragOperationItem *WMCreateDragOperationItem(WMDragOperationType type, char *text);
WMDragOperationType WMGetDragOperationItemType(WMDragOperationItem *item);
char *WMGetDragOperationItemText(WMDragOperationItem *item);
void WMSetViewDragImage(WMView *view, WMPixmap *dragImage);
void WMReleaseViewDragImage(WMView *view);
void WMSetViewDragSourceProcs(WMView *view, WMDragSourceProcs *procs);
Bool WMIsDraggingFromView(WMView *view);
void WMDragImageFromView(WMView *view, WMEvent *event);
void WMSetViewDraggable(WMView *view, WMDragSourceProcs *procs, WMPixmap *dragImage);
void WMUnsetViewDraggable(WMView *view);
void WMRegisterViewForDraggedTypes(WMView *view, WMArray *acceptedTypes);
void WMUnregisterViewDraggedTypes(WMView *view);
void WMSetViewDragDestinationProcs(WMView *view, WMDragDestinationProcs *procs);
/* where a drag over view is now, in its coordinates: for its destination procs (allowedOperation) */
WMPoint WMGetDragLocationInView(WMView *view);

/* ------------------------------------------------------------------ */
/* Fonts                                                              */
/* ------------------------------------------------------------------ */

/*
 * Font names use the fontconfig pattern syntax WINGs used:
 * "Sans:pixelsize=12", "sans serif:bold:pixelsize=14", "Mono:size=10".
 * Fonts are built in (GNU FreeSans and FreeMono, baked at several pixel
 * sizes); the closest available size is used.
 */
Bool WMIsAntialiasingEnabled(WMScreen *scr);
WMFont *WMCreateFont(WMScreen *scr, const char *fontName);
WMFont *WMCopyFontWithStyle(WMScreen *scr, WMFont *font, WMFontStyle style);
/* the family of a font: "Sans", "Mono" (built in) or an installed family */
const char *WMGetFontFamily(WMFont *font);
/* the same family and style at another pixel size (zooming) */
WMFont *WMCopyFontWithSize(WMScreen *scr, WMFont *font, int pixelSize);
WMFont *WMRetainFont(WMFont *font);
void WMReleaseFont(WMFont *font);
char *WMGetFontName(WMFont *font);
unsigned int WMFontHeight(WMFont *font);
int WMFontAscent(WMFont *font);
int WMFontPixelSize(WMFont *font);
WMFontStyle WMGetFontStyle(WMFont *font);
void WMGetScaleBaseFromSystemFont(WMScreen *scr, int *alphabetWidth, int *fontHeight);
void WMSetWidgetDefaultFont(WMScreen *scr, WMFont *font);
void WMSetWidgetDefaultBoldFont(WMScreen *scr, WMFont *font);
WMFont *WMDefaultSystemFont(WMScreen *scr);	/* retained, release it */
WMFont *WMDefaultBoldSystemFont(WMScreen *scr);	/* retained, release it */
/* the system font larger, for names and lists read at a glance (the file panel's text); retained,
 * release it. Asked for again after WMSystemFontsDidChangeNotification: of the size chosen then */
WMFont *WMDefaultLargeSystemFont(WMScreen *scr);
WMFont *WMSystemFontOfSize(WMScreen *scr, int size);
WMFont *WMBoldSystemFontOfSize(WMScreen *scr, int size);
WMFont *WMMonospaceFontOfSize(WMScreen *scr, int size);

/*
 * The double quote " drawn readable at text sizes: in most fonts its strokes
 * are about a pixel wide and short, grey smudges at the top of a cell; each
 * is made two pixels wide and 0.3 of the size long (5 pixels at 15) on the
 * pixel grid. Every other glyph stays as the font draws it. Monospace fonts by default (StrongQuotes = YES in
 * WMGLOBAL; All, NO); call before the fonts draw text.
 */
typedef enum {
	WMStrongQuotesOff,
	WMStrongQuotesMonospace,
	WMStrongQuotesAll
} WMStrongQuotes;

void WMSetStrongQuotes(WMScreen *scr, WMStrongQuotes which);
int WMWidthOfString(WMFont *font, const char *text, int length);
/* True if the font, or its fallback family, has a glyph for the code point */
Bool WMFontHasGlyph(WMFont *font, unsigned int codepoint);
WMArray *WMGetAvailableFontFamilies(void);	/* char* (static) */
WMArray *WMGetAvailableFontSizes(const char *family, WMFontStyle style);	/* int as pointers */

/* ------------------------------------------------------------------ */
/* Colors                                                             */
/* ------------------------------------------------------------------ */

/* the tones of the reliefs: shadow, dark edge, face, light edge (NeXT's, or of the theme).
 * WMWhiteColor and WMBlackColor are white and black, as in WINGs, whatever the theme;
 * WMLightEdgeColor and WMShadowColor are the edges of the theme (white and black without one).
 * All of these named colors are retained: release them */
WMColor *WMDarkGrayColor(WMScreen *scr);
WMColor *WMGrayColor(WMScreen *scr);
WMColor *WMBlackColor(WMScreen *scr);
WMColor *WMWhiteColor(WMScreen *scr);
WMColor *WMLightEdgeColor(WMScreen *scr);
WMColor *WMShadowColor(WMScreen *scr);
/* what is written and filled: text, dimmed text, text fields, chosen rows and their text, accent */
WMColor *WMTextColor(WMScreen *scr);
WMColor *WMDisabledTextColor(WMScreen *scr);
WMColor *WMBaseColor(WMScreen *scr);
WMColor *WMSelectedColor(WMScreen *scr);
WMColor *WMSelectedTextColor(WMScreen *scr);
WMColor *WMAccentColor(WMScreen *scr);
/* thin lines between parts of a window; text that reads as a caption (dimmer than the text, not disabled) */
WMColor *WMSeparatorColor(WMScreen *scr);
WMColor *WMSecondaryTextColor(WMScreen *scr);
/* a side column of a window (a list of places, of pages): a shade under the face */
WMColor *WMSidebarColor(WMScreen *scr);
/*
 * WMGLOBAL read again (WPrefs saved it): the widgets' colors (WidgetBackColor...), the
 * fonts (SystemFont, BoldSystemFont, MonospaceFont, DefaultFontSize) and the language.
 * The fonts are made again where they are; another language posts
 * WMLanguageDidChangeNotification, other fonts WMSystemFontsDidChangeNotification
 * (object: the screen), for the program to set its texts and sizes again; other colors
 * WMPaletteDidChangeNotification, for the icons drawn in the old ones (whose ink is
 * that of the text: WMCreatePixmapFromIconName) to be made again; then the
 * windows are repainted. Programs on Wayland do it by themselves when the file changes.
 */
void WMReloadWidgetPalette(WMScreen *scr);
/* the icons read from the disk again, as for new colors (WMPaletteDidChangeNotification) */
void WMReloadIcons(WMScreen *scr);
/* only the colors and the fonts (WMSetUDGlobalOverrides): the language stays the one the program set */
void WMReloadWidgetTheme(WMScreen *scr);
extern const char *WMLanguageDidChangeNotification;
extern const char *WMSystemFontsDidChangeNotification;
extern const char *WMPaletteDidChangeNotification;
/* the program's icon was set again (WMSetApplicationIconImage, WMSetApplicationIconPixmap): its windows show the new one */
extern const char *WMApplicationIconDidChangeNotification;
WMColor *WMCreateRGBColor(WMScreen *scr, unsigned short red, unsigned short green,
			  unsigned short blue, Bool exact);
WMColor *WMCreateRGBAColor(WMScreen *scr, unsigned short red, unsigned short green,
			   unsigned short blue, unsigned short alpha, Bool exact);
WMColor *WMCreateNamedColor(WMScreen *scr, const char *name, Bool exact);
WMColor *WMCreateColorWithRColor(WMScreen *scr, const RColor *color);
RColor WMGetRColorFromColor(WMColor *color);
WMColor *WMRetainColor(WMColor *color);
void WMReleaseColor(WMColor *color);
void WMSetColorAlpha(WMColor *color, unsigned short alpha);
unsigned short WMRedComponentOfColor(WMColor *color);
unsigned short WMGreenComponentOfColor(WMColor *color);
unsigned short WMBlueComponentOfColor(WMColor *color);
unsigned short WMGetColorAlpha(WMColor *color);
char *WMGetColorRGBDescription(WMColor *color);	/* "#rrggbb", new string */
WMPixel WMColorPixel(WMColor *color);
Bool WMIsColorEqualToColor(WMColor *c1, WMColor *c2);

/* ------------------------------------------------------------------ */
/* Pixmaps                                                            */
/* ------------------------------------------------------------------ */

/*
 * The outline of the icons: WMPaintPixmap draws a faint dark line around an
 * icon painted over something light (a light theme, a white list), so that
 * a pale one shows; nothing over something dark. It looks at what is already
 * painted there: no widget and no window has anything to do. The icons have
 * it as they are made (by a theme name, of a program, builtin); a symbolic one,
 * in the ink of the text, does not; nor does a picture, unless this sets it
 * (an icon made of an RImage). IconOutline = NO turns it off everywhere.
 */
void WMSetPixmapOutlined(WMPixmap *pixmap, Bool flag);
WMPixmap *WMRetainPixmap(WMPixmap *pixmap);
void WMReleasePixmap(WMPixmap *pixmap);
WMPixmap *WMCreatePixmap(WMScreen *scr, int width, int height, int depth, Bool masked);
WMPixmap *WMCreatePixmapFromRImage(WMScreen *scr, RImage *image, int threshold);
/*
 * A picture that is made again for the size it takes on the device: at a
 * zoom or an output scale other than 1, render(data, width, height) gives it
 * at that size in pixels (a drawing rendered again stays sharp, a photo is
 * read again from its file) and it is painted one to one. image is the
 * picture at scale 1 (its size is the pixmap's; copied). render may return
 * NULL: the image is then scaled smoothly. freeData releases data with the
 * pixmap (NULL: kept).
 */
typedef RImage *WMPixmapRenderProc(void *data, unsigned width, unsigned height);
WMPixmap *WMCreatePixmapWithRenderer(WMScreen *scr, RImage *image, WMPixmapRenderProc *render, void *data,
				     void (*freeData)(void *data));
WMPixmap *WMCreatePixmapFromXPMData(WMScreen *scr, char **data);
WMPixmap *WMCreatePixmapFromFile(WMScreen *scr, const char *fileName);
WMPixmap *WMCreateBlendedPixmapFromRImage(WMScreen *scr, RImage *image, const RColor *color);
WMPixmap *WMCreateBlendedPixmapFromFile(WMScreen *scr, const char *fileName, const RColor *color);
WMPixmap *WMCreateScaledBlendedPixmapFromFile(WMScreen *scr, const char *fileName,
					      const RColor *color, unsigned int width,
					      unsigned int height);
WMSize WMGetPixmapSize(WMPixmap *pixmap);
RImage *WMGetPixmapRImage(WMPixmap *pixmap);	/* not retained */
WMPixmap *WMGetSystemPixmap(WMScreen *scr, int image);	/* retained, release it */

/* ------------------------------------------------------------------ */
/* Painting                                                           */
/* ------------------------------------------------------------------ */

/* Coordinates are relative to the view being painted; output is clipped. */
WMScreen *WMPainterScreen(WMPainter *p);
void WMPaintFillRect(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height);
/* the rectangle made the color, its alpha too, not blended: a see-through background painted again */
void WMPaintSetRect(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height);
void WMPaintRect(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height);
void WMPaintLine(WMPainter *p, WMColor *color, int x1, int y1, int x2, int y2);
void WMPaintPoint(WMPainter *p, WMColor *color, int x, int y);
void WMPaintRelief(WMPainter *p, int x, int y, unsigned width, unsigned height,
		   WMReliefType relief);
/* the same with tones of one's own (shadow, dark edge, face, light edge), for surfaces in other colors */
void WMPaintReliefWithColors(WMPainter *p, int x, int y, unsigned width, unsigned height,
			     WMReliefType relief, WMColor *black, WMColor *dark, WMColor *light, WMColor *white);
void WMPaintPixmap(WMPainter *p, WMPixmap *pixmap, int x, int y);
void WMPaintPixmapArea(WMPainter *p, WMPixmap *pixmap, int sx, int sy, unsigned width,
		       unsigned height, int x, int y);
void WMPaintRImage(WMPainter *p, RImage *image, int x, int y);
/* premultiplied ARGB32 pixels (the painter's own format), stride in pixels: no conversion */
void WMPaintARGB(WMPainter *p, const uint32_t *pixels, unsigned width, unsigned height, unsigned stride,
		 int x, int y);
/* the same pixels drawn into width x height of the view (dstWidth x dstHeight units), the nearest of them */
void WMPaintScaledARGB(WMPainter *p, const uint32_t *pixels, unsigned width, unsigned height, unsigned stride,
		       int x, int y, unsigned dstWidth, unsigned dstHeight);
/* device pixels per view unit (the output scale times the zoom) */
double WMPainterDeviceScale(WMPainter *p);
/* the same pixels at the device's resolution (width x height device pixels), one to one from (x, y) */
void WMPaintDeviceARGB(WMPainter *p, const uint32_t *pixels, unsigned width, unsigned height,
		       unsigned stride, int x, int y);
void WMPaintString(WMPainter *p, WMFont *font, WMColor *color, int x, int y,
		   const char *text, int length);	/* y = top of the text line */
/* with a thin outline around its letters (over pictures, over other text) */
void WMPaintOutlinedString(WMPainter *p, WMFont *font, WMColor *color, WMColor *outline, int x, int y,
			   const char *text, int length);
void WMPaintImageString(WMPainter *p, WMFont *font, WMColor *color, WMColor *background,
			int x, int y, const char *text, int length);
void WMPaintText(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int width,
		 WMAlignment alignment, Bool wrap, const char *text, int length);
void WMPaintColorSwatch(WMPainter *p, WMColor *color, int x, int y, unsigned width,
			unsigned height);
void WMPaintStipple(WMPainter *p, WMColor *color, int x, int y, unsigned width, unsigned height);
/* antialiased segment with round ends, `radius` thick on each side (a disc when the ends
 * meet); fractional coordinates; the color may be translucent */
void WMPaintCapsule(WMPainter *p, WMColor *color, double x0, double y0, double x1, double y1,
		    double radius);
/* antialiased filled triangle; fractional coordinates; the color may be translucent */
void WMPaintTriangle(WMPainter *p, WMColor *color, double x0, double y0, double x1, double y1, double x2,
		     double y2);
/* antialiased rectangle with rounded corners, filled or a line along its inside; fractional coordinates */
void WMPaintRoundRect(WMPainter *p, WMColor *color, double x, double y, double width, double height, double radius);
void WMPaintRoundRectOutline(WMPainter *p, WMColor *color, double x, double y, double width, double height,
			     double radius, double lineWidth);
void WMPainterPushClip(WMPainter *p, int x, int y, unsigned width, unsigned height);
void WMPainterPopClip(WMPainter *p);
/* the area being repainted, in the coordinates of the view being painted */
WMRect WMPainterGetClip(WMPainter *p);
/* everything painted next is blended at this opacity (0-1): fades */
void WMPainterSetOpacity(WMPainter *p, float opacity);
float WMPainterGetOpacity(WMPainter *p);
int WMGetTextHeight(WMFont *font, const char *text, int width, Bool wrap);

/* ------------------------------------------------------------------ */
/* Views and generic widget functions                                 */
/* ------------------------------------------------------------------ */

WMScreen *WMWidgetScreen(WMWidget *w);
WMView *WMWidgetView(WMWidget *w);
WMWidget *WMWidgetOfView(WMView *view);
void WMUnmapWidget(WMWidget *w);
void WMMapWidget(WMWidget *w);
Bool WMWidgetIsMapped(WMWidget *w);
void WMRaiseWidget(WMWidget *w);
void WMLowerWidget(WMWidget *w);
void WMMoveWidget(WMWidget *w, int x, int y);
void WMResizeWidget(WMWidget *w, unsigned int width, unsigned int height);
void WMSetWidgetBackgroundColor(WMWidget *w, WMColor *color);
WMColor *WMGetWidgetBackgroundColor(WMWidget *w);
void WMSetWidgetBackgroundPixmap(WMWidget *w, WMPixmap *pix);
WMPixmap *WMGetWidgetBackgroundPixmap(WMWidget *w);
void WMMapSubwidgets(WMWidget *w);
void WMUnmapSubwidgets(WMWidget *w);
void WMRealizeWidget(WMWidget *w);
void WMReparentWidget(WMWidget *w, WMWidget *newParent, int x, int y);
void WMDestroyWidget(WMWidget *widget);
void WMHangData(WMWidget *widget, void *data);
void *WMGetHangedData(WMWidget *widget);
unsigned int WMWidgetWidth(WMWidget *w);
unsigned int WMWidgetHeight(WMWidget *w);
void WMRedisplayWidget(WMWidget *w);
/*
 * The view takes text from an input method (the keyboard of a language
 * that composes, a virtual keyboard): while active, TextInput events come
 * to it with the focus; the cursor's box (in the view) tells the input
 * method where to show its candidates. Called again as the cursor moves.
 */
void WMSetViewTextInput(WMView *view, Bool active, int x, int y, unsigned width, unsigned height);

/* the pointer's shape over the widget, or the view: changed at once if the pointer is over it */
void WMSetWidgetCursor(WMWidget *w, WMCursorShape cursor);
void WMSetViewCursor(WMView *view, WMCursorShape cursor);
Bool WMWidgetIsFocusable(WMWidget *w);

/* views of custom widgets */
WMView *WMCreateView(WMView *parent, void *widget);	/* widget: owner, may be NULL */
void WMSetViewPaintProc(WMView *view, WMViewPaintProc *proc, void *clientData);
void WMSetViewAcceptsFocus(WMView *view, Bool flag);
/*
 * A view and all it holds painted at this opacity (0-1) over what is
 * under it: fades, cross-fades between two panels. 1, as made: opaque.
 */
void WMSetViewOpacity(WMView *view, float opacity);
float WMGetViewOpacity(WMView *view);
void WMSetViewHandlesTab(WMView *view, Bool flag);	/* Tab goes to the view, not focus cycling */
void WMSetViewHandlesZoomKeys(WMView *view, Bool flag);	/* Ctrl + - 0 go to the view while focused, not the window zoom */
/* the wheel over it comes to it, not to the scroll view it is in */
void WMSetViewHandlesWheel(WMView *view, Bool flag);
void WMSetViewTransparent(WMView *view, Bool flag);	/* no background fill */
void WMSetViewNotifySizeChanges(WMView *view, Bool flag);
/* called each time the widget gets another size (a window: or another zoom), what is in it laid out
 * already: the widgets a program places itself follow it */
void WMSetWidgetResizeAction(WMWidget *w, WMAction *action, void *clientData);
void WMSetViewExpandsToParent(WMView *view, int topOffs, int leftOffs, int rightOffs,
			      int bottomOffs);
WMSize WMGetViewSize(WMView *view);
WMPoint WMGetViewPosition(WMView *view);
WMPoint WMGetViewScreenPosition(WMView *view);
void WMMoveView(WMView *view, int x, int y);
void WMResizeView(WMView *view, unsigned int width, unsigned int height);
void WMMapView(WMView *view);
void WMUnmapView(WMView *view);
void WMDestroyView(WMView *view);
void WMRedisplayView(WMView *view);
/* repaints only part of a view */
void WMRedisplayViewRect(WMView *view, int x, int y, unsigned width, unsigned height);
WMView *WMGetViewParent(WMView *view);
WMView *WMGetViewTopLevel(WMView *view);
WMView *WMViewAtPoint(WMView *topLevel, int x, int y);	/* deepest mapped view */

/* registers a widget class for custom widgets (returns the class id) */
int W_RegisterUserWidget(void);

/*
 * How a widget measures itself for the boxes that lay it out: each widget
 * of libwings sets its own when it is made, one of a program sets it with
 * WMSetWidgetMeasureProcs. A widget without them keeps the size it was
 * given (WMSetWidgetPreferredSize).
 */
typedef struct WMMeasureProcs {
	Bool (*measures)(WMWidget *w);	/* NULL: always; False now: the size it was given */
	WMSize (*preferredSize)(WMWidget *w);	/* the size it needs for what it shows */
	int (*heightForWidth)(WMWidget *w, int width);	/* NULL, or -1: as tall at any width */
} WMMeasureProcs;

/* procs stay the caller's (a static table) */
void WMSetWidgetMeasureProcs(WMWidget *w, const WMMeasureProcs *procs);

/* ------------------------------------------------------------------ */
/* Balloons (tooltips)                                                */
/* ------------------------------------------------------------------ */

void WMSetBalloonTextForView(const char *text, WMView *view);
void WMSetBalloonTextAlignment(WMScreen *scr, WMAlignment alignment);
void WMSetBalloonFont(WMScreen *scr, WMFont *font);
void WMSetBalloonTextColor(WMScreen *scr, WMColor *color);
void WMSetBalloonDelay(WMScreen *scr, int delay);
void WMSetBalloonEnabled(WMScreen *scr, Bool flag);
Bool WMIsBalloonVisible(WMScreen *scr);
/*
 * A balloon drawn by the caller (a compositor): its size for a text (sideways: its point at
 * the left or the right), its picture into a painter, pointing up, down, left or right, the
 * point `tip` pixels along that edge, the pointer's base going on from there (flip: back).
 */
typedef enum { WMBalloonPointUp, WMBalloonPointDown, WMBalloonPointLeft, WMBalloonPointRight } WMBalloonPoint;
WMSize WMBalloonSizeForText(WMScreen *scr, const char *text, Bool sideways);
void WMPaintBalloon(WMPainter *p, WMScreen *scr, const char *text, int width, int height, WMBalloonPoint point,
		    int tip, Bool flip);

/* ------------------------------------------------------------------ */
/* On-screen display of a level                                       */
/* ------------------------------------------------------------------ */

/*
 * The capsule a compositor shows when a level changes from the keyboard:
 * the symbol of what changed, a bar of the level (0 to 100) and its
 * percentage in font, in the style of the menu titles (MenuTitleBack,
 * MenuTitleColor). WMPaintOSD draws it into a clear area of WMOSDSize.
 */
typedef enum { WMOSDVolume, WMOSDMicrophone, WMOSDBrightness, WMOSDKeyboardLight } WMOSDKind;
WMSize WMOSDSize(WMScreen *scr, WMFont *font);
void WMPaintOSD(WMPainter *p, WMScreen *scr, WMFont *font, WMOSDKind kind, int percent, Bool muted, int width,
		int height);
/* the same capsule with a text and a number in large digits (a countdown: "Screenshot in  3") */
WMSize WMOSDCountdownSize(WMScreen *scr, WMFont *font, WMFont *digits, const char *text);
void WMPaintOSDCountdown(WMPainter *p, WMScreen *scr, WMFont *font, WMFont *digits, const char *text, int number,
			 int width, int height);

/* ------------------------------------------------------------------ */
/* Window                                                             */
/* ------------------------------------------------------------------ */

WMWindow *WMCreateWindow(WMScreen *screen, const char *name);
WMWindow *WMCreateWindowWithStyle(WMScreen *screen, const char *name, int style);
WMWindow *WMCreatePanelWithStyleForWindow(WMWindow *owner, const char *name, int style);
WMWindow *WMCreatePanelForWindow(WMWindow *owner, const char *name);
/*
 * A dockapp, as Window Maker's: a small window that lives in a tile of the
 * Dock. On a compositor with zwlmaker_icon_manager_v1 (Waymaker)
 * its surface becomes the content of a tile, sized by the compositor
 * (WMViewSizeDidChangeNotification tells the new size); elsewhere it is an
 * ordinary window. The size given with WMResizeWidget is the one asked for.
 */
WMWindow *WMCreateDockAppWindow(WMScreen *screen, const char *name);
/* true once the compositor shows it as a tile of the Dock */
Bool WMIsWindowDocked(WMWindow *win);
/*
 * Before the window is realized: the dockapp gets MotionNotify for the
 * pointer outside it too (wayeyes), its coordinates beyond its size, where
 * the compositor tells (Waymaker's zwaymaker_dockapp_pointer_v1).
 */
void WMSetDockAppFollowsPointer(WMWindow *win, Bool flag);
/*
 * Before the window is shown: it is the dialog of a window of another
 * program, which exported it (xdg-foreign) and gave this handle: the
 * compositor keeps it over that window and places it there, as a dialog of
 * that program (the file chooser of a portal, over the browser asking).
 */
void WMSetWindowForeignParent(WMWindow *win, const char *handle);
/* before the window is realized: it asks for the whole screen, without a frame */
void WMSetWindowFullscreen(WMWindow *win, Bool flag);
/* fullscreen on a monitor: 1 to WMScreenOutputCount(), as the compositor lists them (before it is
 * shown; shown, it is asked to go there: a compositor may not move a window it placed) */
void WMSetWindowFullscreenOutput(WMWindow *win, int output);
/* never the window that types: clicked or shown, the keys stay where they were (a picture on another monitor) */
void WMSetWindowRefusesKeyboard(WMWindow *win, Bool flag);
void WMChangePanelOwner(WMWindow *win, WMWindow *newOwner);
void WMSetWindowTitle(WMWindow *wPtr, const char *title);
char *WMGetWindowTitle(WMWindow *wPtr);
void WMSetWindowMiniwindowTitle(WMWindow *win, const char *title);
void WMSetWindowMiniwindowImage(WMWindow *win, RImage *image);
void WMSetWindowMiniwindowPixmap(WMWindow *win, WMPixmap *pixmap);
void WMSetWindowCloseAction(WMWindow *win, WMAction *action, void *clientData);
void WMSetWindowInitialPosition(WMWindow *win, int x, int y);
void WMSetWindowUserPosition(WMWindow *win, int x, int y);
void WMSetWindowAspectRatio(WMWindow *win, int minX, int minY, int maxX, int maxY);
void WMSetWindowMaxSize(WMWindow *win, unsigned width, unsigned height);
void WMSetWindowMinSize(WMWindow *win, unsigned width, unsigned height);
/* one size, that of what it shows (its layout), fitted again as it changes, smaller too: no room left
 * empty; neither resized nor maximized (the compositor told its smallest and largest are the same); it
 * grows and shrinks with its zoom (Ctrl + - 0). Only for popups looked at briefly (an alert, a password
 * asked, the progress of a job, a text to read that scrolls): not for a window people work in for long,
 * resize or keep moving */
void WMSetWindowFixedSize(WMWindow *win, Bool flag);
/* the box fills the window and follows its size; the window never smaller than the box needs */
void WMSetWindowLayout(WMWindow *win, WMBox *box);
/* a column filling the window, with WMDefaultMargin around and WMDefaultSpacing between rows */
WMBox *WMCreateWindowBox(WMWindow *win);
/* measured again (after texts changed): the minimum, the size if smaller, every box */
void WMRelayoutWindow(WMWindow *win);
/* the window at the size of its box now, its texts wrapped at that width:
 * smaller too (a window only grows by itself); before it is shown again */
void WMFitWindow(WMWindow *win);
/* while True the compositor's own key bindings reach the window (capturing a key) */
/*
 * An activation token another program gave (the startup id of a D-Bus
 * call, the XDG_ACTIVATION_TOKEN of a second instance): the next window
 * shown is raised and focused with it, as the compositor allows.
 */
void WMSetNextWindowActivationToken(WMScreen *scr, const char *token);
void WMSetWindowInhibitsShortcuts(WMWindow *win, Bool flag);
void WMSetWindowBaseSize(WMWindow *win, unsigned width, unsigned height);
void WMSetWindowResizeIncrements(WMWindow *win, unsigned wIncr, unsigned hIncr);
void WMSetWindowLevel(WMWindow *win, int level);
/*
 * Zoom: the window content drawn larger or smaller, sharp at any zoom (the
 * fonts and images are rendered at the device size). Ctrl + / Ctrl - /
 * Ctrl 0 change it on every window and panel unless disabled; Ctrl 0 goes
 * back to UIZoom of WMGLOBAL (default 1). By default the window keeps its
 * size and the content is laid out again in the space that is left (a
 * WMViewSizeDidChangeNotification); with WMSetWindowZoomResizesWindow the
 * window grows or shrinks instead.
 */
void WMSetWindowZoom(WMWindow *win, double zoom);	/* 0.5 to 4 */
double WMGetWindowZoom(WMWindow *win);
/* maximized, fullscreen or tiled: its size the compositor's, not one to remember */
Bool WMIsWindowSizeImposed(WMWindow *win);
/* the largest size the compositor has room for (the screen less its Dock and panels): False when unknown */
Bool WMGetWindowBounds(WMWindow *win, unsigned *width, unsigned *height);
void WMSetWindowZoomEnabled(WMWindow *win, Bool flag);	/* the keys; default True */
void WMSetWindowZoomResizesWindow(WMWindow *win, Bool flag);	/* default False */
/* for a zoom of one's own (the content of a window, the window keeping its size): the
 * browsers' steps, 1.0 for direction 0; and the direction of a zoom key, 2 for another key */
double WMNextZoomStep(double zoom, int direction);
int WMZoomKeyDirection(const WMEvent *event);
void WMSetWindowDocumentEdited(WMWindow *win, Bool flag);
void WMCloseWindow(WMWindow *win);	/* runs the close action, or unmaps */
int WMGetWindowStyle(WMWindow *win);

/* ------------------------------------------------------------------ */
/* Frame, label, button                                               */
/* ------------------------------------------------------------------ */

WMFrame *WMCreateFrame(WMWidget *parent);
void WMSetFrameTitlePosition(WMFrame *fPtr, WMTitlePosition position);
void WMSetFrameRelief(WMFrame *fPtr, WMReliefType relief);
void WMSetFrameTitle(WMFrame *fPtr, const char *title);
void WMSetFrameTitleColor(WMFrame *fPtr, WMColor *color);
char *WMGetFrameTitle(WMFrame *fPtr);

WMLabel *WMCreateLabel(WMWidget *parent);
WMLabel *WMCreateLabelWithText(WMWidget *parent, const char *text);
void WMSetLabelWraps(WMLabel *lPtr, Bool flag);
/* how tall its text is in a label that wide, in as many lines as its wrapping takes */
unsigned WMGetLabelTextHeight(WMLabel *lPtr, unsigned width);
void WMSetLabelImage(WMLabel *lPtr, WMPixmap *image);
WMPixmap *WMGetLabelImage(WMLabel *lPtr);
char *WMGetLabelText(WMLabel *lPtr);
void WMSetLabelImagePosition(WMLabel *lPtr, WMImagePosition position);
void WMSetLabelTextAlignment(WMLabel *lPtr, WMAlignment alignment);
void WMSetLabelRelief(WMLabel *lPtr, WMReliefType relief);
void WMSetLabelText(WMLabel *lPtr, const char *text);
WMFont *WMGetLabelFont(WMLabel *lPtr);
void WMSetLabelFont(WMLabel *lPtr, WMFont *font);
void WMSetLabelTextColor(WMLabel *lPtr, WMColor *color);
/* its text can be chosen with the pointer (a double click: all of it) and copied
 * with Ctrl C (all of it when nothing is chosen); it looks the same otherwise */
void WMSetLabelSelectable(WMLabel *lPtr, Bool flag);
Bool WMGetLabelSelectable(WMLabel *lPtr);
char *WMGetLabelSelectedText(WMLabel *lPtr);	/* new string, NULL when nothing is chosen */
void WMSelectLabelText(WMLabel *lPtr, WMRange range);

WMButton *WMCreateButton(WMWidget *parent, WMButtonType type);
/* the button, its text and what pushing it does (action NULL: nothing) */
WMButton *WMCreateButtonWithText(WMWidget *parent, WMButtonType type, const char *text, WMAction *action,
				 void *clientData);
WMButton *WMCreateCustomButton(WMWidget *parent, int behaviourMask);
void WMSetButtonAction(WMButton *bPtr, WMAction *action, void *clientData);
void WMSetButtonImageDefault(WMButton *bPtr);
void WMSetButtonImage(WMButton *bPtr, WMPixmap *image);
void WMSetButtonAltImage(WMButton *bPtr, WMPixmap *image);
void WMSetButtonImagePosition(WMButton *bPtr, WMImagePosition position);
void WMSetButtonFont(WMButton *bPtr, WMFont *font);
/* as wide as its caption needs on one line (and its image beside it): for laying buttons out by their texts */
unsigned WMGetButtonPreferredWidth(WMButton *bPtr);
void WMSetButtonTextAlignment(WMButton *bPtr, WMAlignment alignment);
void WMSetButtonText(WMButton *bPtr, const char *text);
void WMSetButtonAltText(WMButton *bPtr, const char *text);
char *WMGetButtonText(WMButton *bPtr);
void WMSetButtonTextColor(WMButton *bPtr, WMColor *color);
void WMSetButtonAltTextColor(WMButton *bPtr, WMColor *color);
void WMSetButtonDisabledTextColor(WMButton *bPtr, WMColor *color);
void WMSetButtonSelected(WMButton *bPtr, int isSelected);	/* -1 = mixed (tristate) */
int WMGetButtonSelected(WMButton *bPtr);
void WMSetButtonBordered(WMButton *bPtr, int isBordered);
void WMSetButtonEnabled(WMButton *bPtr, Bool flag);
int WMGetButtonEnabled(WMButton *bPtr);
void WMSetButtonImageDimsWhenDisabled(WMButton *bPtr, Bool flag);
void WMSetButtonTag(WMButton *bPtr, int tag);
int WMGetButtonTag(WMButton *bPtr);
void WMGroupButtons(WMButton *bPtr, WMButton *newMember);
void WMPerformButtonClick(WMButton *bPtr);
void WMSetButtonContinuous(WMButton *bPtr, Bool flag);
void WMSetButtonPeriodicDelay(WMButton *bPtr, float delay, float interval);
void WMSetButtonKeyEquivalent(WMButton *bPtr, unsigned int keysym, unsigned int modifiers);

/* ------------------------------------------------------------------ */
/* Text field                                                         */
/* ------------------------------------------------------------------ */

WMTextField *WMCreateTextField(WMWidget *parent);
void WMInsertTextFieldText(WMTextField *tPtr, const char *text, int position);
void WMDeleteTextFieldRange(WMTextField *tPtr, WMRange range);
char *WMGetTextFieldText(WMTextField *tPtr);	/* new string */
void WMSetTextFieldText(WMTextField *tPtr, const char *text);
void WMSetTextFieldAlignment(WMTextField *tPtr, WMAlignment alignment);
void WMSetTextFieldFont(WMTextField *tPtr, WMFont *font);
WMFont *WMGetTextFieldFont(WMTextField *tPtr);
void WMSetTextFieldBordered(WMTextField *tPtr, Bool bordered);
void WMSetTextFieldBeveled(WMTextField *tPtr, Bool flag);
Bool WMGetTextFieldEditable(WMTextField *tPtr);
void WMSetTextFieldEditable(WMTextField *tPtr, Bool flag);
void WMSetTextFieldSecure(WMTextField *tPtr, Bool flag);
/* a hint shown dimmed while the field is empty ("Search"); NULL or "" for none */
void WMSetTextFieldPlaceholder(WMTextField *tPtr, const char *text);
/*
 * An icon inside the field, at its start or its end (a magnifier, the eye
 * of a password): drawn over the field's background (its own may be
 * transparent), the text kept clear of it. With an action it is clickable,
 * a click on it calling action(field, data) instead of moving the cursor.
 * NULL takes it away.
 */
typedef enum { WTFIconStart, WTFIconEnd } WMTextFieldIconPosition;
void WMSetTextFieldIcon(WMTextField *tPtr, WMTextFieldIconPosition where, WMPixmap *icon, WMAction *action,
			void *clientData);
const char *WMGetTextFieldPlaceholder(WMTextField *tPtr);
void WMSelectTextFieldRange(WMTextField *tPtr, WMRange range);
WMRange WMGetTextFieldSelectedRange(WMTextField *tPtr);
void WMSetTextFieldCursorPosition(WMTextField *tPtr, unsigned int position);
unsigned WMGetTextFieldCursorPosition(WMTextField *tPtr);
void WMSetTextFieldNextTextField(WMTextField *tPtr, WMTextField *next);
void WMSetTextFieldPrevTextField(WMTextField *tPtr, WMTextField *prev);
void WMSetTextFieldDelegate(WMTextField *tPtr, WMTextFieldDelegate *delegate);
/* called each time its text is changed in it (typed, pasted, cut; not WMSetTextFieldText) */
void WMSetTextFieldAction(WMTextField *tPtr, WMAction *action, void *clientData);
WMTextFieldDelegate *WMGetTextFieldDelegate(WMTextField *tPtr);

/* ------------------------------------------------------------------ */
/* Scroller and scroll view                                           */
/* ------------------------------------------------------------------ */

WMScroller *WMCreateScroller(WMWidget *parent);
void WMSetScrollerParameters(WMScroller *sPtr, float floatValue, float knobProportion);
float WMGetScrollerKnobProportion(WMScroller *sPtr);
float WMGetScrollerValue(WMScroller *sPtr);
WMScrollerPart WMGetScrollerHitPart(WMScroller *sPtr);
void WMSetScrollerAction(WMScroller *sPtr, WMAction *action, void *clientData);
void WMSetScrollerArrowsPosition(WMScroller *sPtr, WMScrollArrowPosition position);
void WMSetScrollerStyle(WMScroller *sPtr, WMScrollerStyle style);
WMScrollerStyle WMGetScrollerStyle(WMScroller *sPtr);
/* the style new scrollers take */
void WMSetDefaultScrollerStyle(WMScreen *scr, WMScrollerStyle style);
/*
 * The scroll bars of every program (WMGLOBAL, set in WPrefs): ScrollerStyle
 * (classic, modern), ScrollerPosition (right, left) and ScrollerVisibility
 * (automatic: over the content, shown while it scrolls or the pointer reaches
 * them; always: in their own column). Lists, scroll views, texts and browsers
 * place theirs so and again when they change; a program that places its own
 * scroll bars asks for them, and WMScrollerDefaultsDidChangeNotification
 * (object: the screen) tells when WMReloadWidgetPalette found them changed.
 */
WMScrollerStyle WMGetDefaultScrollerStyle(WMScreen *scr);
/*
 * The look of every program (WMGLOBAL, set in WPrefs): InterfaceStyle
 * classic (unset: the same) or modern, the soft look; InterfaceCornerScale
 * (0.5 to 1.5) makes all its radii larger or smaller. ScrollerStyle and
 * TitleBarStyle left unset follow it. The windows are drawn again when
 * WMReloadWidgetPalette finds it changed, and
 * WMInterfaceStyleDidChangeNotification (object: the screen) tells the
 * program, for what it draws itself. WMSetInterfaceStyle: the program's own,
 * kept over the defaults.
 */
WMInterfaceStyle WMGetInterfaceStyle(WMScreen *scr);
void WMSetInterfaceStyle(WMScreen *scr, WMInterfaceStyle style);
/* the radius of a kind of corner in logical pixels: 0 in the classic look */
int WMInterfaceCornerRadius(WMScreen *scr, WMInterfaceCorner corner);
/* a small window drawn in that look whatever look is in use (a settings page's choice): its title
 * bar, a field, two buttons; width x height at x, y */
void WMPaintInterfacePreview(WMScreen *scr, WMPainter *p, int x, int y, int width, int height,
			     WMInterfaceStyle style);
extern const char *WMInterfaceStyleDidChangeNotification;
Bool WMDefaultScrollersOnLeft(WMScreen *scr);
Bool WMDefaultScrollersAlwaysShown(WMScreen *scr);
extern const char *WMScrollerDefaultsDidChangeNotification;
/* overlay: the scroller is drawn over the content without taking space, hidden
 * until the pointer reaches it, then faded in and out. As the pointer moves over
 * its parent, or WMFlashScroller() is called, only a thin line shows where the
 * knob is; the owner places it over the scrolled view */
void WMSetScrollerOverlay(WMScroller *sPtr, Bool overlay);
Bool WMGetScrollerOverlay(WMScroller *sPtr);
#define WMScrollerFadeTime 150	/* ms: an overlay scroller fading, by default */
#define WMScrollerHideDelay 800	/* ms: still before it fades */
void WMSetScrollerFadeTimes(WMScroller *sPtr, int fadeMs, int hideDelayMs);
/* as the system's lists and scroll views show theirs: over the content
 * (WMDefaultScrollersAlwaysShown False), WMScrollerOverlayWidth thin, their
 * trough and fade times; else in a column of W_GetScrollerWidth(). For a
 * program that places its own: the same again changes nothing */
#define WMScrollerOverlayWidth 14
void WMSetScrollerShownAsSystem(WMScroller *sPtr, Bool overlay);
void WMFlashScroller(WMScroller *sPtr);	/* show its line for a moment (the content scrolled) */
/* width of a vertical scroller, height of a horizontal one (default 20; at least 14 in
 * the classic style, so the knob keeps its shape) */
void WMSetScrollerThickness(WMScroller *sPtr, int pixels);
/* trough (slot or track) and knob colors; the classic relief is made from the knob
 * color; NULL gives back the WINGs grays */
void WMSetScrollerColors(WMScroller *sPtr, WMColor *trough, WMColor *knob);
int W_GetScrollerWidth(void);	/* thickness of scrollers: 20 */
#define WMScrollerWidth 20

WMScrollView *WMCreateScrollView(WMWidget *parent);
void WMResizeScrollViewContent(WMScrollView *sPtr, unsigned int width, unsigned int height);
void WMSetScrollViewHasHorizontalScroller(WMScrollView *sPtr, Bool flag);
void WMSetScrollViewHasVerticalScroller(WMScrollView *sPtr, Bool flag);
void WMSetScrollViewContentView(WMScrollView *sPtr, WMView *view);
void WMSetScrollViewRelief(WMScrollView *sPtr, WMReliefType type);
WMRect WMGetScrollViewVisibleRect(WMScrollView *sPtr);
void WMScrollViewScrollPoint(WMScrollView *sPtr, WMPoint point);
WMScroller *WMGetScrollViewHorizontalScroller(WMScrollView *sPtr);
WMScroller *WMGetScrollViewVerticalScroller(WMScrollView *sPtr);
void WMSetScrollViewLineScroll(WMScrollView *sPtr, int amount);
void WMSetScrollViewPageScroll(WMScrollView *sPtr, int amount);

/* ------------------------------------------------------------------ */
/* List                                                               */
/* ------------------------------------------------------------------ */

WMList *WMCreateList(WMWidget *parent);
void WMSetListAllowMultipleSelection(WMList *lPtr, Bool flag);
void WMSetListAllowEmptySelection(WMList *lPtr, Bool flag);
#define WMAddListItem(lPtr, text) WMInsertListItem((lPtr), -1, (text))
WMListItem *WMInsertListItem(WMList *lPtr, int row, const char *text);
void WMSortListItems(WMList *lPtr);
void WMSortListItemsWithComparer(WMList *lPtr, WMCompareDataProc *func);
int WMFindRowOfListItemWithTitle(WMList *lPtr, const char *title);
WMListItem *WMGetListItem(WMList *lPtr, int row);
WMArray *WMGetListItems(WMList *lPtr);
void WMRemoveListItem(WMList *lPtr, int row);
void WMSelectListItem(WMList *lPtr, int row);
void WMUnselectListItem(WMList *lPtr, int row);
void WMSetListSelectionToRange(WMList *lPtr, WMRange range);
void WMSelectListItemsInRange(WMList *lPtr, WMRange range);
void WMSelectAllListItems(WMList *lPtr);
void WMUnselectAllListItems(WMList *lPtr);
void WMSetListUserDrawProc(WMList *lPtr, WMListDrawProc *proc);
void WMSetListUserDrawItemHeight(WMList *lPtr, unsigned short height);
/*
 * A list drawn by its user gets each row's background already painted, the
 * selection included, as the list paints its own rows: the proc draws only
 * what is in the row. The text in that state (WLDSSelected, WLDSDisabled):
 */
WMColor *WMListItemTextColor(WMScreen *scr, int state);	/* retained, release it */
/* without the sunken border, the items from edge to edge (a sidebar) */
void WMSetListFlat(WMList *lPtr, Bool flag);
/* the first row kept at the top while the others scroll under it (a heading) */
void WMSetListFirstRowSticky(WMList *lPtr, Bool flag);
/* True while the first row is shown over the others: sticky, the rows scrolled */
Bool WMIsListFirstRowStuck(WMList *lPtr);
/*
 * Rows moved by dragging them (Window Maker's menu editor): while dragged a line
 * shows the gap they would go to, or a frame the row they would go into
 * (allowInto: the middle of a row, a submenu). On release proc(list, from,
 * to, into, data): to is the gap (0 .. rows: before row to) or, into, the
 * row. Not called when the row would stay where it is.
 */
typedef void WMListReorderProc(WMList *lPtr, int from, int to, Bool into, void *data);
void WMSetListReorderable(WMList *lPtr, WMListReorderProc *proc, void *data, Bool allowInto);
/*
 * Dragged rows only into rows (a tree's folders): target(list, from, row,
 * data) says the row the one dragged would go into with the pointer over
 * row (-1: past the last), -1 none. Resting on that row a moment,
 * spring(list, from, it, data) (a folder opened): it says where the one
 * dragged is now, the rows listed again, -1 the drag ended. The data of
 * WMSetListReorderable; either may be NULL.
 */
typedef int WMListDropTargetProc(WMList *lPtr, int from, int row, void *data);
typedef int WMListSpringProc(WMList *lPtr, int from, int row, void *data);
void WMSetListDropProcs(WMList *lPtr, WMListDropTargetProc *target, WMListSpringProc *spring);
int WMGetListItemHeight(WMList *lPtr);
WMArray *WMGetListSelectedItems(WMList *lPtr);
WMListItem *WMGetListSelectedItem(WMList *lPtr);
int WMGetListSelectedItemRow(WMList *lPtr);
void WMSetListAction(WMList *lPtr, WMAction *action, void *clientData);
void WMSetListDoubleAction(WMList *lPtr, WMAction *action, void *clientData);
void WMClearList(WMList *lPtr);
/*
 * The rows made again from the program's data, the list kept as it was:
 *
 *   WMBeginListUpdate(list);
 *   WMClearList(list);
 *   for (...) WMAddListItem(list, ...)->clientData = ...;
 *   WMEndListUpdate(list);
 *
 * At the end the rows chosen before are chosen again where they are now,
 * known by their key (WMSetListItemKey) when they had one, else by their
 * clientData when they had one and a row has it still, else by their text
 * (each one once); the ones gone are no longer chosen. What
 * the program selects during the update stands instead. The list stays
 * scrolled where it was. Nothing is told during the update: at the end one
 * WMListSelectionDidChangeNotification, the list whole by then, and only if
 * what is chosen changed. The texts are the list's copies; clientData stays
 * the program's. Updates nest.
 */
void WMBeginListUpdate(WMList *lPtr);
void WMEndListUpdate(WMList *lPtr);
/* who the row is, when its text may change or be shared (a uuid, an address): an update finds it by this
 * alone. Copied; WMSetListItemKey(WMAddListItem(list, name), uuid) */
void WMSetListItemKey(WMListItem *item, const char *key);
int WMGetListNumberOfRows(WMList *lPtr);
void WMSetListPosition(WMList *lPtr, int row);
void WMSetListBottomPosition(WMList *lPtr, int row);
int WMGetListPosition(WMList *lPtr);
int WMGetListRowAtY(WMList *lPtr, int y);	/* the row at y in the list, -1: none */
Bool WMListAllowsMultipleSelection(WMList *lPtr);
Bool WMListAllowsEmptySelection(WMList *lPtr);

/* ------------------------------------------------------------------ */
/* Browser                                                            */
/* ------------------------------------------------------------------ */

WMBrowser *WMCreateBrowser(WMWidget *parent);
void WMSetBrowserAllowMultipleSelection(WMBrowser *bPtr, Bool flag);
void WMSetBrowserAllowEmptySelection(WMBrowser *bPtr, Bool flag);
void WMSetBrowserPathSeparator(WMBrowser *bPtr, const char *separator);
void WMSetBrowserTitled(WMBrowser *bPtr, Bool flag);

/* NULL: the system's bold font; the titles grow with it */
void WMSetBrowserTitleFont(WMBrowser *bPtr, WMFont *font);
void WMLoadBrowserColumnZero(WMBrowser *bPtr);
int WMAddBrowserColumn(WMBrowser *bPtr);
void WMRemoveBrowserItem(WMBrowser *bPtr, int column, int row);
void WMSetBrowserMaxVisibleColumns(WMBrowser *bPtr, int columns);
void WMSetBrowserColumnTitle(WMBrowser *bPtr, int column, const char *title);
WMListItem *WMInsertBrowserItem(WMBrowser *bPtr, int column, int row, const char *text,
				Bool isBranch);
void WMSortBrowserColumn(WMBrowser *bPtr, int column);
void WMSortBrowserColumnWithComparer(WMBrowser *bPtr, int column, WMCompareDataProc *func);
/* NULL when all of it was found, else where in path (not a copy) the part not found starts */
char *WMSetBrowserPath(WMBrowser *bPtr, char *path);
char *WMGetBrowserPath(WMBrowser *bPtr);	/* new string */
char *WMGetBrowserPathToColumn(WMBrowser *bPtr, int column);	/* new string */
WMArray *WMGetBrowserPaths(WMBrowser *bPtr);	/* new strings */
void WMSetBrowserAction(WMBrowser *bPtr, WMAction *action, void *clientData);
void WMSetBrowserDoubleAction(WMBrowser *bPtr, WMAction *action, void *clientData);
WMListItem *WMGetBrowserSelectedItemInColumn(WMBrowser *bPtr, int column);
int WMGetBrowserFirstVisibleColumn(WMBrowser *bPtr);
int WMGetBrowserSelectedColumn(WMBrowser *bPtr);
int WMGetBrowserSelectedRowInColumn(WMBrowser *bPtr, int column);
int WMGetBrowserNumberOfColumns(WMBrowser *bPtr);
int WMGetBrowserMaxVisibleColumns(WMBrowser *bPtr);
WMList *WMGetBrowserListInColumn(WMBrowser *bPtr, int column);
void WMSetBrowserDelegate(WMBrowser *bPtr, WMBrowserDelegate *delegate);
Bool WMBrowserAllowsMultipleSelection(WMBrowser *bPtr);
Bool WMBrowserAllowsEmptySelection(WMBrowser *bPtr);
void WMSetBrowserHasScroller(WMBrowser *bPtr, int hasScroller);
void WMScrollBrowserToColumn(WMBrowser *bPtr, int column, Bool updateScroller);

/* ------------------------------------------------------------------ */
/* Menu items and pop up button                                       */
/* ------------------------------------------------------------------ */

WMMenuItem *WMCreateMenuItem(void);
void WMDestroyMenuItem(WMMenuItem *item);
Bool WMMenuItemIsSeparator(WMMenuItem *item);
WMMenuItem *WMCreateMenuItemSeparator(void);
Bool WMGetMenuItemEnabled(WMMenuItem *item);
void WMSetMenuItemEnabled(WMMenuItem *item, Bool flag);
char *WMGetMenuItemShortcut(WMMenuItem *item);
unsigned WMGetMenuItemShortcutModifierMask(WMMenuItem *item);
void WMSetMenuItemShortcut(WMMenuItem *item, const char *shortcut);
void WMSetMenuItemShortcutModifierMask(WMMenuItem *item, unsigned mask);
/* the letter of its title at byte index (-1: none): underlined, and with the
 * menu open that key chooses the entry, as a click does */
void WMSetMenuItemMnemonic(WMMenuItem *item, int index);
int WMGetMenuItemMnemonic(WMMenuItem *item);	/* -1: none (or past its title) */
void *WMGetMenuItemRepresentedObject(WMMenuItem *item);
void WMSetMenuItemRepresentedObject(WMMenuItem *item, void *object);
void WMSetMenuItemAction(WMMenuItem *item, WMAction *action, void *data);
WMAction *WMGetMenuItemAction(WMMenuItem *item);
void *WMGetMenuItemData(WMMenuItem *item);
void WMSetMenuItemTitle(WMMenuItem *item, const char *title);
char *WMGetMenuItemTitle(WMMenuItem *item);
void WMSetMenuItemState(WMMenuItem *item, int state);
int WMGetMenuItemState(WMMenuItem *item);
void WMSetMenuItemPixmap(WMMenuItem *item, WMPixmap *pixmap);
WMPixmap *WMGetMenuItemPixmap(WMMenuItem *item);
void WMSetMenuItemOnStatePixmap(WMMenuItem *item, WMPixmap *pixmap);
WMPixmap *WMGetMenuItemOnStatePixmap(WMMenuItem *item);
void WMSetMenuItemOffStatePixmap(WMMenuItem *item, WMPixmap *pixmap);
WMPixmap *WMGetMenuItemOffStatePixmap(WMMenuItem *item);
void WMSetMenuItemMixedStatePixmap(WMMenuItem *item, WMPixmap *pixmap);
WMPixmap *WMGetMenuItemMixedStatePixmap(WMMenuItem *item);
WMMenu *WMGetMenuItemSubmenu(WMMenuItem *item);
void WMSetMenuItemSubmenu(WMMenuItem *item, WMMenu *submenu);

/*
 * Menus in the look of Window Maker: a title bar, raised entries, icons at
 * the left, submenus to the right. Shown as popups; a click on an entry runs
 * its action and closes the menu with its submenus.
 */
WMMenu *WMCreateMenu(WMScreen *scr, const char *title);	/* title NULL: no title bar */
void WMDestroyMenu(WMMenu *menu);	/* with the submenus added by WMAddMenuSubmenu */
void WMSetMenuTitle(WMMenu *menu, const char *title);
const char *WMGetMenuTitle(WMMenu *menu);
WMScreen *WMGetMenuScreen(WMMenu *menu);
void WMSetMenuFonts(WMMenu *menu, WMFont *titleFont, WMFont *font);
/* the fonts of the menus made from now on on this screen (NULL: MenuTitleFont and MenuTextFont
 * of the style, as Waymaker's menus, else Sans bold and Sans at 15 pixels) */
void WMSetMenuDefaultFonts(WMScreen *scr, WMFont *titleFont, WMFont *font);
void WMSetMenuIconSize(WMMenu *menu, int size);	/* 16 by default */
WMMenuItem *WMAddMenuItem(WMMenu *menu, const char *title, WMAction *action, void *data);
WMMenuItem *WMAddMenuSubmenu(WMMenu *menu, const char *title, WMMenu *submenu);
void WMAddMenuSeparator(WMMenu *menu);
/*
 * Torn off menus kept over the window they belong to (a login screen, a
 * kiosk: one window on the whole screen): the program places them and
 * moves them as their title is dragged, the same on any compositor,
 * instead of windows of their own that the compositor places. A menu has
 * one copy torn off at most there: tearing it again keeps that one.
 */
void WMSetMenusTearOffInside(WMScreen *scr, Bool flag);
/*
 * A menu can be torn off again and again, each time another copy. The
 * action is told when a copy is torn off (torn True) and when the last one
 * is closed (False): the button that opens the menu, say, unusable
 * meanwhile.
 */
void WMSetMenuTearOffAction(WMMenu *menu, void (*action)(WMMenu *menu, Bool torn, void *data), void *data);
WMMenu *WMGetTornOffCopy(WMMenu *menu);	/* the first of them; NULL: none on the screen */
int WMGetMenuItemCount(WMMenu *menu);
WMMenuItem *WMGetMenuItemAt(WMMenu *menu, int index);
void WMRemoveMenuItemAt(WMMenu *menu, int index);	/* its submenu too, when the menu owns it */
void WMRemoveAllMenuItems(WMMenu *menu);
/* a column for the state of the entries (WMSetMenuItemState): 1 a check mark,
 * 2 a small square (a miniaturized window), or the item's state pixmaps */
void WMSetMenuShowsIndicators(WMMenu *menu, Bool flag);
/* Window Maker's Menu Preferences for every menu: submenus kept inside the screen, menus past its
 * edges scrolled at a speed (0 ultraslow ... 4 ultrafast), submenus level with their menu, h/j/k/l keys */
void WMSetMenuBehaviour(Bool wrapInside, Bool scrollable, int scrollSpeed, Bool alignSubmenus, Bool viKeys);
/* TouchscreenNaturalScrolling (WMGLOBAL, YES): the content follows the fingers, or goes the other way */
Bool WMTouchscreenNaturalScrolling(void);
/* the nearest view at x, y of a top level view that scrolls moves dx, dy (positive: what is further
 * right and down comes); True when one did (the wheel or two fingers on a menu taller than the screen) */
Bool WMScrollViewAt(WMView *top, int x, int y, int dx, int dy);
/* after changing its entries: laid out again if shown, its torn off copies updated */
void WMMenuChanged(WMMenu *menu);
/* an icon of the icon theme by name, or an image file, at the menu's icon size */
Bool WMSetMenuItemIconName(WMMenu *menu, WMMenuItem *item, const char *name);
/* x, y: screen coordinates of the top left corner */
void WMPopUpMenu(WMMenu *menu, WMWidget *owner, int x, int y);
void WMPopUpMenuFromView(WMMenu *menu, WMView *owner, int x, int y);
void WMCloseMenu(WMMenu *menu);
Bool WMIsMenuVisible(WMMenu *menu);
WMView *WMGetMenuView(WMMenu *menu);	/* its popup, NULL until first shown */
/* a copy of the menu that stays on the screen with a close button, as dragging its
 * title does (Window Maker's tear-off); x, y: screen position */
WMMenu *WMTearOffMenu(WMMenu *menu, int x, int y);
/* the torn off menus, as Window Maker saves them in WMState ('Menus'), and back */
WMPropList *WMGetTornOffMenusState(void);	/* new array */
void WMRestoreTornOffMenus(WMMenu *root, WMPropList *state);
/* opened from the keyboard: the first entry selected */
void WMPopUpMenuForKeyboard(WMMenu *menu, WMView *owner, int x, int y);
/* opened over x, y (screen coordinates): its bottom left corner there, its height
 * at the zoom of the owner's window (a status bar's menu) */
void WMPopUpMenuAbove(WMMenu *menu, WMView *owner, int x, int y);
/* opened by a click at x, y: centered under it, whole on the monitor of the click */
void WMPopUpMenuAtPoint(WMMenu *menu, WMView *owner, int x, int y);
/* its size on the screen, before it is shown */
WMSize WMGetMenuSize(WMMenu *menu);

/*
 * WMMenuBar: the titles of a window's menus in a row, each opening its
 * WMMenu under it. A click opens one (again: closes it); with one open, the
 * pointer moving onto another title opens that one. A title marks a letter
 * with '&' ("&File"): Alt and that letter opens its menu from the keyboard,
 * F10 the first, their first entry chosen; Left and Right go on to the
 * menus beside. The window gives its keys to WMMenuBarHandleKey first.
 */
typedef struct W_MenuBar WMMenuBar;
WMMenuBar *WMCreateMenuBar(WMWidget *parent);
/* the bar takes the menu's close and edge actions (WMSetMenuCloseAction, WMSetMenuEdgeAction) */
void WMAddMenuBarMenu(WMMenuBar *bar, const char *title, WMMenu *menu);
int WMGetMenuBarMenuCount(WMMenuBar *bar);
WMMenu *WMGetMenuBarMenuAt(WMMenuBar *bar, int index);
void WMSetMenuBarMenuEnabled(WMMenuBar *bar, int index, Bool flag);
void WMOpenMenuBarMenu(WMMenuBar *bar, int index, Bool keyboard);
int WMGetMenuBarOpenMenu(WMMenuBar *bar);	/* -1: none */
/* Alt and a title's letter, F10: its menu opened, True; any other key, False */
/* the window's KeyPress (True: taken), KeyRelease and FocusOut events: Alt
 * held shows the letters of the titles */
Bool WMMenuBarHandleKey(WMMenuBar *bar, WMEvent *event);

/*
 * WMTabBar: the tabs of the documents a window has open, in a row over
 * them: each its icon, its title (a detail after it, dimmer: what tells
 * two of one name apart) and a close button; a changed one shows a dot
 * there. A click selects a tab (the action is called), the close button
 * or the middle button asks to close it (the close action: the program
 * removes it, after asking to save if it must), a tab dragged moves in
 * the row (the move action). Too many for the width: the row scrolls
 * with the wheel, the selected tab kept in sight. Its height is the
 * font's and the icons' (WMGetWidgetPreferredSize).
 */
typedef struct W_TabBar WMTabBar;
typedef void WMTabBarAction(WMTabBar *bar, int index, void *data);
typedef void WMTabBarMoveAction(WMTabBar *bar, int from, int to, void *data);
WMTabBar *WMCreateTabBar(WMWidget *parent);
void WMSetTabBarFont(WMTabBar *bar, WMFont *font);	/* NULL: the system's */
int WMAddTabBarItem(WMTabBar *bar, const char *title);	/* its index */
int WMInsertTabBarItem(WMTabBar *bar, int index, const char *title);
void WMRemoveTabBarItem(WMTabBar *bar, int index);
void WMRemoveAllTabBarItems(WMTabBar *bar);
void WMMoveTabBarItem(WMTabBar *bar, int from, int to);
int WMGetTabBarItemCount(WMTabBar *bar);
void WMSetTabBarItemTitle(WMTabBar *bar, int index, const char *title);
const char *WMGetTabBarItemTitle(WMTabBar *bar, int index);
void WMSetTabBarItemDetail(WMTabBar *bar, int index, const char *detail);	/* NULL: none */
const char *WMGetTabBarItemDetail(WMTabBar *bar, int index);
/* shown in a balloon while the pointer rests on the tab (NULL: none) */
void WMSetTabBarItemToolTip(WMTabBar *bar, int index, const char *tip);
const char *WMGetTabBarItemToolTip(WMTabBar *bar, int index);
void WMSetTabBarItemImage(WMTabBar *bar, int index, WMPixmap *image);	/* retained; 16 points */
void WMSetTabBarItemModified(WMTabBar *bar, int index, Bool flag);
Bool WMGetTabBarItemModified(WMTabBar *bar, int index);
void WMSetTabBarItemData(WMTabBar *bar, int index, void *data);
void *WMGetTabBarItemData(WMTabBar *bar, int index);
int WMFindTabBarItemWithData(WMTabBar *bar, void *data);	/* -1: none */
void WMSelectTabBarItem(WMTabBar *bar, int index);	/* -1: none; scrolled into sight */
int WMGetTabBarSelectedItem(WMTabBar *bar);	/* -1: none */
WMRect WMGetTabBarItemRect(WMTabBar *bar, int index);	/* in the bar, as scrolled */
void WMSetTabBarAction(WMTabBar *bar, WMTabBarAction *action, void *data);	/* selected by the user */
void WMSetTabBarCloseAction(WMTabBar *bar, WMTabBarAction *action, void *data);
void WMSetTabBarMoveAction(WMTabBar *bar, WMTabBarMoveAction *action, void *data);	/* dragged */

/*
 * WMMenuEditor: menus edited where they are drawn, as Window Maker's
 * WPrefs.app edits its menu (editmenu.c): drawn as on the screen (the
 * theme's look), the open submenus cascaded to the right. A click chooses
 * an entry (index -1: the title) and opens its submenu; an entry dragged
 * goes to a gap of any menu shown, or into a submenu by its middle (resting
 * on it opens it). The program makes the menus (WMCreateMenu...) and makes
 * them again after a move; it sets the new root before destroying the old.
 */
typedef struct W_MenuEditor WMMenuEditor;
typedef void WMMenuEditorSelectProc(WMMenuEditor *editor, WMMenu *menu, int index, void *data);
/* at: the gap in to (0 .. its count), before the entry taken out of from */
typedef void WMMenuEditorMoveProc(WMMenuEditor *editor, WMMenu *from, int index, WMMenu *to, int at, void *data);
/* while an entry is dragged: whether the menu to takes it (else it shows dimmed, nothing dropped in it) */
typedef Bool WMMenuEditorAcceptProc(WMMenuEditor *editor, WMMenu *from, int index, WMMenu *to, void *data);

WMMenuEditor *WMCreateMenuEditor(WMWidget *parent);
void WMSetMenuEditorMenu(WMMenuEditor *editor, WMMenu *root);
void WMMenuEditorSelect(WMMenuEditor *editor, WMMenu *menu, int index);
WMMenu *WMGetMenuEditorSelectedMenu(WMMenuEditor *editor);
int WMGetMenuEditorSelectedIndex(WMMenuEditor *editor);
int WMGetMenuEditorOpenCount(WMMenuEditor *editor);
void WMSetMenuEditorSelectAction(WMMenuEditor *editor, WMMenuEditorSelectProc *proc, void *data);
void WMSetMenuEditorMoveAction(WMMenuEditor *editor, WMMenuEditorMoveProc *proc, void *data);
void WMSetMenuEditorAcceptAction(WMMenuEditor *editor, WMMenuEditorAcceptProc *proc, void *data);
void WMMenuEditorRefresh(WMMenuEditor *editor);
/* the icon a WMRootMenu entry shows: its ICON, its command's, its program's (wmenufile.c) */
Bool WMSetMenuItemIconForCommand(WMMenu *menu, WMMenuItem *item, const char *icon, const char *command,
				 const char *parameter);
/* the name of that icon (buf: room for a program's name), NULL: none */
const char *WMMenuEntryIconName(const char *icon, const char *command, const char *parameter, char *buf,
				size_t size);
/*
 * Window Maker's Icon Chooser: the icons of the icon theme by category, each
 * drawn, a preview, the name (or a file) to type. Modal. Returns the name
 * chosen (malloc'ed; "" when emptied: no icon of its own), NULL if cancelled.
 */
char *WMRunIconChooserPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *icon);
Bool WMIsMenuTornOff(WMMenu *menu);
void WMSetMenuCloseAction(WMMenu *menu, void (*action)(WMMenu *menu, void *data), void *data);
/*
 * Left on the menu opened first (no submenu of another), or Right on an
 * entry with no submenu: the keys go past the menu's edges, and action is
 * told (direction -1 or 1), as a menu bar opens the menu beside.
 */
void WMSetMenuEdgeAction(WMMenu *menu, void (*action)(WMMenu *menu, int direction, void *data), void *data);
/* run before the menu shows each time: to make its entries then */
void WMSetMenuFillAction(WMMenu *menu, void (*action)(WMMenu *menu, void *data), void *data);
/*
 * The modifiers (ShiftMask, ControlMask, Mod1Mask) held while the menu is
 * open: set as it opens (those of the click), followed after as they are
 * pressed and let go. With refill, a change makes its entries again by its
 * fill action, as they are shown (an entry that Shift turns into another).
 */
void WMSetMenuModifiers(WMMenu *menu, unsigned modifiers);
unsigned WMGetMenuModifiers(WMMenu *menu);
void WMSetMenuRefillsOnModifiers(WMMenu *menu, Bool flag);

/*
 * Menus described as Window Maker's WMRootMenu (a property list):
 *   ("Title", ("Entry", EXEC, "command"), ("Submenu", ...entries...), ...)
 * with SHORTCUT "key" and ICON "name" (an addition) before the command,
 * OPEN_MENU (a property list file, a directory: its programs, or with
 * "WITH command" its files; "| command" reads the menu a command writes,
 * once, "|| command" each time it opens), OPEN_PLMENU (the same, a
 * property list), APPLICATIONS_MENU (WMCreateApplicationsMenu, an
 * addition) and "SEPARATOR" as an element. Every other command (EXEC,
 * SHEXEC, EXIT...) goes to commands->run when its entry is picked;
 * commands->submenu provides menus the program keeps (WORKSPACE_MENU,
 * WINDOWS_MENU: shared, not destroyed with the menu).
 */
typedef struct WMMenuCommands {
	void (*run)(const char *command, const char *parameter, void *data);
	WMMenu *(*submenu)(const char *command, void *data);
	void *data;
} WMMenuCommands;	/* kept by the menu: static, or living as long */

WMMenu *WMCreateMenuFromPropList(WMScreen *scr, WMPropList *definition, const WMMenuCommands *commands);
/* a property list file; NULL when it is not one */
WMMenu *WMCreateMenuFromFile(WMScreen *scr, const char *path, const WMMenuCommands *commands);
/* the property list of a menu file, of either format (for an editor) */
WMPropList *WMReadMenuDescription(const char *path);
/* the entries of a menu, down its submenus (not the ones made when shown), for each its
 * shortcut: Window Maker binds them as global keys */
void WMForEachMenuShortcut(WMMenu *menu, void (*proc)(WMMenuItem *item, const char *shortcut, void *data),
			   void *data);
/* the action of an entry, as if picked */
void WMPerformMenuItem(WMMenuItem *item);

/* the applications of the system (.desktop files) by category, with their icons;
 * an entry launches its application */
WMMenu *WMCreateApplicationsMenu(WMScreen *scr, const char *title);
/* an icon of the icon theme (or a file) as a pixmap of size x size, SVG included: the theme's,
 * else hicolor's, else the Waymaker icons' (what the others lack: the session's, the questions
 * of the panels...), the exact name before a shorter one */
WMPixmap *WMCreatePixmapFromIconName(WMScreen *scr, const char *name, int size);
WMPixmap *WMCreatePixmapFromIconNameInColors(WMScreen *scr, const char *name, int size, WMColor *ink, WMColor *back);
/* the same, made again where it is painted: at the device's resolution (the output scale times the
 * window's zoom), sharp at any scale and with large text */
WMPixmap *WMCreateScalableIconPixmap(WMScreen *scr, const char *name, int size);
/* a symbolic icon (its shape alone) in the ink of the text of the palette at the moment it is
 * painted: light on a dark theme, dark on a light one, again when the theme changes; dimmed in
 * the ink of disabled text on a button disabled; at the device's resolution; found as
 * WMCreatePixmapFromIconName finds it */
WMPixmap *WMCreateSymbolicIconPixmap(WMScreen *scr, const char *name, int size);

/* Window Maker's textures (solid, gradients, multi and interwoven gradients, images) */
RImage *WMRenderTexture(WMPropList *texture, unsigned width, unsigned height);	/* new image */
/* the image a texture shows ((fpixmap, "file", c), (thgradient, "file", ...)): its name as written; NULL: none */
const char *WMTextureImageName(WMPropList *texture);
/* where an image of a texture is (~ and $VAR, PixmapPath, the themes' folders): new string, NULL: nowhere */
char *WMFindTextureImage(const char *name);
/* the texture or the color of a key of the application's defaults (a style) */
RImage *WMRenderDefaultsTexture(const char *key, unsigned width, unsigned height);
WMColor *WMCreateDefaultsColor(WMScreen *scr, const char *key, WMColor *fallback);
/* the color of a texture of the defaults ((solid, c), the first of a gradient...) */
WMColor *WMCreateDefaultsTextureColor(WMScreen *scr, const char *key, WMColor *fallback);
/*
 * A text's color as it reads on what is under it (a style's colors may not
 * read on its own gradients): ink where it reads on the mean of what is under
 * it, else moved toward white or black as little as it takes; on the part
 * (x, y, w, h) of back, or on a color
 */
WMColor *WMCreateReadableColor(WMScreen *scr, WMColor *ink, RImage *back, int x, int y, int w, int h);
WMColor *WMCreateReadableColorOn(WMScreen *scr, WMColor *ink, WMColor *back);
Bool WMGetMenuItemHasSubmenu(WMMenuItem *item);

WMPopUpButton *WMCreatePopUpButton(WMWidget *parent);
void WMSetPopUpButtonAction(WMPopUpButton *sPtr, WMAction *action, void *clientData);
void WMAddPopUpButtonItems(WMPopUpButton *bPtr, const char *const *titles, int count);
void WMSetPopUpButtonPullsDown(WMPopUpButton *bPtr, Bool flag);
WMMenuItem *WMAddPopUpButtonItem(WMPopUpButton *bPtr, const char *title);
WMMenuItem *WMInsertPopUpButtonItem(WMPopUpButton *bPtr, int index, const char *title);
void WMRemovePopUpButtonItem(WMPopUpButton *bPtr, int index);
void WMSetPopUpButtonItemEnabled(WMPopUpButton *bPtr, int index, Bool flag);
Bool WMGetPopUpButtonItemEnabled(WMPopUpButton *bPtr, int index);
void WMSetPopUpButtonSelectedItem(WMPopUpButton *bPtr, int index);
int WMGetPopUpButtonSelectedItem(WMPopUpButton *bPtr);
void WMSetPopUpButtonText(WMPopUpButton *bPtr, const char *text);
char *WMGetPopUpButtonItem(WMPopUpButton *bPtr, int index);
WMMenuItem *WMGetPopUpButtonMenuItem(WMPopUpButton *bPtr, int index);
int WMGetPopUpButtonNumberOfItems(WMPopUpButton *bPtr);
void WMSetPopUpButtonEnabled(WMPopUpButton *bPtr, Bool flag);
Bool WMGetPopUpButtonEnabled(WMPopUpButton *bPtr);
int WMSelectPopUpButtonPreviousItem(WMPopUpButton *bPtr);
int WMSelectPopUpButtonNextItem(WMPopUpButton *bPtr);
Bool WMIsPopUpButtonMenuVisible(WMPopUpButton *bPtr);

/* ------------------------------------------------------------------ */
/* Progress indicator, slider, color well                             */
/* ------------------------------------------------------------------ */

WMProgressIndicator *WMCreateProgressIndicator(WMWidget *parent);
void WMSetProgressIndicatorMinValue(WMProgressIndicator *progressindicator, int value);
void WMSetProgressIndicatorMaxValue(WMProgressIndicator *progressindicator, int value);
void WMSetProgressIndicatorValue(WMProgressIndicator *progressindicator, int value);
int WMGetProgressIndicatorMinValue(WMProgressIndicator *progressindicator);
int WMGetProgressIndicatorMaxValue(WMProgressIndicator *progressindicator);
int WMGetProgressIndicatorValue(WMProgressIndicator *progressindicator);

WMSlider *WMCreateSlider(WMWidget *parent);
int WMGetSliderMinValue(WMSlider *slider);
int WMGetSliderMaxValue(WMSlider *slider);
int WMGetSliderValue(WMSlider *slider);
void WMSetSliderMinValue(WMSlider *slider, int value);
void WMSetSliderMaxValue(WMSlider *slider, int value);
void WMSetSliderRange(WMSlider *slider, int minValue, int maxValue);
void WMSetSliderValue(WMSlider *slider, int value);
void WMSetSliderContinuous(WMSlider *slider, Bool flag);
void WMSetSliderAction(WMSlider *slider, WMAction *action, void *data);
void WMSetSliderKnobThickness(WMSlider *sPtr, int thickness);
void WMSetSliderImage(WMSlider *sPtr, WMPixmap *pixmap);
/*
 * Marks along the track, evenly from the least value to the most (count >= 2;
 * 0: none): a slider of a few values (min..max) shows each with count =
 * max - min + 1. With tick mark values only, the knob goes to the mark nearest
 * the pointer and the value is the one there; the arrow keys go mark to mark.
 */
#define WM_SLIDER_TICK_MARKS 1	/* these two are there (programs built with an older libwings) */
void WMSetSliderNumberOfTickMarks(WMSlider *sPtr, int count);
int WMGetSliderNumberOfTickMarks(WMSlider *sPtr);
void WMSetSliderAllowsTickMarkValuesOnly(WMSlider *sPtr, Bool flag);
/*
 * A value that stands out (the default one): a faint mark on the track, and a
 * knob dragged over it holds there for a few pixels before it goes on. Every
 * other value is still reached.
 */
#define WM_SLIDER_DETENT 1
void WMSetSliderDetent(WMSlider *sPtr, int value);
void WMRemoveSliderDetent(WMSlider *sPtr);

WMColorWell *WMCreateColorWell(WMWidget *parent);
void WMSetColorWellColor(WMColorWell *cPtr, WMColor *color);
WMColor *WMGetColorWellColor(WMColorWell *cPtr);
void WSetColorWellBordered(WMColorWell *cPtr, Bool flag);
void WMSetColorWellBordered(WMColorWell *cPtr, Bool flag);
void WMSetColorWellAction(WMColorWell *cPtr, WMAction *action, void *data);

/* ------------------------------------------------------------------ */
/* Split view, tab view, box                                          */
/* ------------------------------------------------------------------ */

WMSplitView *WMCreateSplitView(WMWidget *parent);
Bool WMGetSplitViewVertical(WMSplitView *sPtr);
void WMSetSplitViewVertical(WMSplitView *sPtr, Bool flag);
int WMGetSplitViewSubviewsCount(WMSplitView *sPtr);
WMView *WMGetSplitViewSubviewAt(WMSplitView *sPtr, int index);
void WMRemoveSplitViewSubview(WMSplitView *sPtr, WMView *view);
void WMRemoveSplitViewSubviewAt(WMSplitView *sPtr, int index);
void WMAddSplitViewSubview(WMSplitView *sPtr, WMView *subview);
void WMAdjustSplitViewSubviews(WMSplitView *sPtr);
/* the length of a subview (its width side by side), the others sharing the rest; a side
 * bar keeps its width as the window is resized by setting it again in a resize proc */
void WMSetSplitViewSubviewSize(WMSplitView *sPtr, int index, int size);
int WMGetSplitViewSubviewSize(WMSplitView *sPtr, int index);
void WMSetSplitViewConstrainProc(WMSplitView *sPtr, WMSplitViewConstrainProc *proc);
void WMSetSplitViewResizeSubviewsProc(WMSplitView *sPtr, WMSplitViewResizeSubviewsProc *proc);
int WMGetSplitViewDividerThickness(WMSplitView *sPtr);
/* the dividers a thin line in a narrow grip, no dimple (wmfiles' look); the pointer
 * over one shows the resize cursor either way */
void WMSetSplitViewThinDividers(WMSplitView *sPtr, Bool flag);

WMTabView *WMCreateTabView(WMWidget *parent);
/*
 * The kind of the tab views a program makes from now on, its own and those of
 * the panels of WINGs it opens (WNetPanel.h...): NeXT's trapezoids
 * (WTTopTabsBevelBorder, the default) or the names underlined
 * (WTTopTabsUnderline). One choice for the whole program, so its tabs agree;
 * WMSetTabViewType still changes one.
 */
void WMSetDefaultTabViewType(WMScreen *scr, WMTabViewType type);
void WMSetTabViewType(WMTabView *tPtr, WMTabViewType type);
void WMSetTabViewEnabled(WMTabView *tPtr, Bool flag);
/*
 * Underlined tabs (WTTopTabsUnderline): a thin line between two neighbouring
 * names, so that a row of them does not read as one text. Off by default;
 * the trapezoids have their own edges and ignore it.
 */
void WMSetTabViewSeparators(WMTabView *tPtr, Bool flag);
Bool WMGetTabViewSeparators(WMTabView *tPtr);
void WMSetTabViewFont(WMTabView *tPtr, WMFont *font);
/* the height of the row of tabs (0 without tabs); the pages start below it */
int WMGetTabViewTabHeight(WMTabView *tPtr);
/* the size of its pages: under the tabs, inside the border */
WMSize WMGetTabViewContentSize(WMTabView *tPtr);
void WMAddItemInTabView(WMTabView *tPtr, WMTabViewItem *item);
void WMInsertItemInTabView(WMTabView *tPtr, int index, WMTabViewItem *item);
void WMRemoveTabViewItem(WMTabView *tPtr, WMTabViewItem *item);
WMTabViewItem *WMAddTabViewItemWithView(WMTabView *tPtr, WMView *view, int identifier,
					const char *label);
/* a page whose content is a column (WMPanelMargin around it), returned: the tab view measures it */
WMBox *WMAddTabViewPage(WMTabView *tPtr, int identifier, const char *label);
WMTabViewItem *WMTabViewItemAtPoint(WMTabView *tPtr, int x, int y);
void WMSelectFirstTabViewItem(WMTabView *tPtr);
void WMSelectLastTabViewItem(WMTabView *tPtr);
void WMSelectNextTabViewItem(WMTabView *tPtr);
void WMSelectPreviousTabViewItem(WMTabView *tPtr);
WMTabViewItem *WMGetSelectedTabViewItem(WMTabView *tPtr);
void WMSelectTabViewItem(WMTabView *tPtr, WMTabViewItem *item);
void WMSelectTabViewItemAtIndex(WMTabView *tPtr, int index);
int WMGetTabViewItemCount(WMTabView *tPtr);
WMTabViewItem *WMGetTabViewItemAtIndex(WMTabView *tPtr, int index);
void WMSetTabViewDelegate(WMTabView *tPtr, WMTabViewDelegate *delegate);
WMTabViewItem *WMCreateTabViewItemWithIdentifier(int identifier);
WMTabViewItem *WMCreateTabViewItem(int identifier, const char *label);
void WMSetTabViewItemEnabled(WMTabViewItem *tPtr, Bool flag);
int WMGetTabViewItemIdentifier(WMTabViewItem *item);
void WMSetTabViewItemLabel(WMTabViewItem *item, const char *label);
char *WMGetTabViewItemLabel(WMTabViewItem *item);
void WMSetTabViewItemView(WMTabViewItem *item, WMView *view);
WMView *WMGetTabViewItemView(WMTabViewItem *item);
void WMDestroyTabViewItem(WMTabViewItem *item);

WMBox *WMCreateBox(WMWidget *parent);
void WMSetBoxBorderWidth(WMBox *box, unsigned width);
void WMSetBoxSpacing(WMBox *box, unsigned spacing);	/* between two subviews */
void WMAddBoxSubview(WMBox *bPtr, WMView *view, Bool expand, Bool fill, int minSize,
		     int maxSize, int space);
void WMAddBoxSubviewAtEnd(WMBox *bPtr, WMView *view, Bool expand, Bool fill, int minSize,
			  int maxSize, int space);
void WMRemoveBoxSubview(WMBox *bPtr, WMView *view);
/* a subview already in the box: expand or not, and its size along it (WMBoxNaturalSize: measured) */
void WMSetBoxSubviewSize(WMBox *bPtr, WMView *view, Bool expand, int size);
void WMSetBoxHorizontal(WMBox *box, Bool flag);	/* its widgets keep what they take along it and across it */

/*
 * Where a container puts a widget, kept by the widget, for its width and its
 * height. A box reads them along itself (the width in a row, the height in
 * a column) and across it:
 *
 *   size     along: what it takes before the room left is shared. Natural
 *            (WMLayoutNatural, the default): measured from what it shows at
 *            each layout; given (WMSetLayoutSize): that size. Across: its
 *            size when it does not fill.
 *   expand   along: it takes a share of the room left, up to its max; when
 *            there is less room than the sizes add up to, the ones that
 *            expand give it back in proportion to their size (the others
 *            keep theirs). Across: no effect in a box.
 *   max      along: the most an expanding widget grows to; 0 no limit.
 *   align    across: Fill takes the whole box; Start, Center, End its own
 *            size there; Default centered in a row, at the start of a column.
 *   space    room after it, along its box.
 *
 * WMAddBoxChild adds a widget with the parameters it has;
 * WMAddBoxWidget(box, w, expand, fill) sets them for that box first. A box
 * turned (WMSetBoxHorizontal) swaps them, so what was along stays along.
 */
typedef enum WMLayoutAlign {
	WMLayoutAlignDefault,	/* as its container puts it: across a row centered, across a column at its start */
	WMLayoutAlignFill,	/* the whole room */
	WMLayoutAlignStart,	/* its own size, at the left or the top */
	WMLayoutAlignCenter,
	WMLayoutAlignEnd
} WMLayoutAlign;

#define WMLayoutNatural (-1)	/* a size measured from what the widget shows */

void WMSetLayoutExpand(WMWidget *w, Bool horizontal, Bool vertical);
void WMSetLayoutAlign(WMWidget *w, WMLayoutAlign horizontal, WMLayoutAlign vertical);
void WMSetLayoutSize(WMWidget *w, int width, int height);	/* WMLayoutNatural: measured */
void WMSetLayoutMaxSize(WMWidget *w, int width, int height);	/* 0: no limit */
void WMSetLayoutSpaceAfter(WMWidget *w, int space);
/*
 * The widget as wide as `as` and the ones joined to it: each as wide as the
 * widest of them, wherever they are (a column of names across frames), and
 * again when one of them changes. NULL: on its own again. The group lasts
 * while one of them does; one destroyed leaves it.
 */
void WMSetLayoutSameWidth(WMWidget *w, WMWidget *as);
/* the widget at the end of the box, with the parameters it has (made elsewhere: moved into it) */
void WMAddBoxChild(WMBox *box, WMWidget *widget);
void WMAddBoxChildAtEnd(WMBox *box, WMWidget *widget);	/* packed from the far end */

/*
 * A grid box: its widgets in rows of `columns` cells, each in the next free
 * one or in the one given (WMSetLayoutCell), spanning columns and rows. A
 * column as wide as its widest widget, a row as tall as its tallest; the
 * room left to the columns and rows of the widgets that expand that way
 * (WMSetLayoutExpand); WMSetBoxHomogeneous: every cell alike. In its cell a
 * widget fills it or takes its own size (WMSetLayoutAlign; by default at the
 * left, centered up and down). WMAddBoxWidget(grid, w, expand, fill): both
 * ways.
 */
WMBox *WMCreateGridBox(WMWidget *parent, int columns);	/* WMDefaultSpacing between cells */
void WMSetLayoutCell(WMWidget *w, int column, int row, int columnSpan, int rowSpan);

/*
 * A row box that wraps: a widget that does not fit in the line goes on in
 * the next one, as the words of a text, again at each width it gets (the
 * pictures of a gallery, buttons whose texts are translated). Each line is a
 * row, as tall as its tallest, WMSetBoxSpacing between two widgets and two
 * lines. WMSetBoxHomogeneous: every widget as large as the largest, in
 * columns, as many as fit; when they expand, sharing the whole width. A line
 * with room left is in the middle, or at the right, when its first widget
 * asks (WMSetLayoutAlign, WMLayoutAlignCenter). Added to its column with
 * fill, the column gives it the height it needs at its width.
 */
WMBox *WMCreateWrapBox(WMWidget *parent);	/* WMDefaultSpacing */

/*
 * What no box lays out, over the others in its parent (a mark in the corner
 * of a picture, a panel in the middle of a window): where it goes in the
 * room the offsets leave, at its own size, again when it or its parent gets
 * another size. WMSetViewExpandsToParent, for one that takes the whole room.
 */
void WMSetViewAlignsInParent(WMView *view, WMLayoutAlign horizontal, WMLayoutAlign vertical, int topOffs,
			     int leftOffs, int rightOffs, int bottomOffs);

/*
 * Responsive windows. Every widget knows the size it needs for what it
 * shows (its text in its font, its image, its items); boxes add theirs up.
 * A window made of boxes follows its size, and never gets smaller than its
 * content needs: a longer text, another language or a larger font move
 * the widgets instead of cutting them. The way to start a window:
 *
 *   WMWindow *win = WMCreateWindow(scr, "app");
 *   WMBox *content = WMCreateWindowBox(win);    (a column, margins, spacing)
 *   WMBox *row = WMCreateRowBox(content);
 *   WMAddBoxWidget(content, row, False, True);
 *   WMAddBoxWidget(row, label, False, False);  WMAddBoxWidget(row, field, True, True);
 *   WMAddBoxSpace(row, 0, True);                (a spring: what follows goes right)
 *
 * No coordinates, no fixed sizes. WMRelayoutWindow after changing texts.
 */
#define WMBoxNaturalSize (-1)	/* minSize of WMAddBoxSubview: measured from the widget */

/* the width of so many letters of the font (an 'n' each): a measure for texts, fields, lists */
int WMLettersWidth(WMFont *font, int letters);

/*
 * The metrics of libwings' layouts, by name: the spaces between widgets,
 * the room a control gives its line of text, the measures texts are
 * wrapped at. Windows made of boxes use these, not numbers of their own.
 */
#define WMTightSpacing 2	/* a title over what it names */
#define WMSmallSpacing 4	/* the buttons of a toolbar, the rows of a list of fields */
#define WMCompactSpacing 6	/* the parts of a crowded panel (fonts, colors) */
#define WMDefaultSpacing 8	/* between the widgets of a row or a column */
#define WMLargeSpacing 12	/* between groups: a list and its buttons, two frames */
#define WMDefaultMargin 14	/* around the content of a window */
#define WMPanelMargin 10	/* around a frame's rows, inside it */
#define WMControlPadding 10	/* a button or a pop-up button: its line of text and this much (half above) */
#define WMFieldPadding 8	/* a text field: its line of text and this much */
#define WMButtonTextMargin 12	/* a push button: its text clear of each side by this */
#define WMMinButtonWidth 80	/* the buttons of a panel: at least this wide, all alike */
#define WMWrapMeasureLetters 50	/* a text that wraps asks for about this many letters a line */
#define WMFieldLetters 20	/* a text field asks for about this many letters */
#define WMListLetters 20	/* a list asks for its longest item, up to about this many letters */
/* the lists of the connection panels (networks, wired devices, VPNs, Bluetooth devices) inside
 * another program's page: all as tall, whatever is under them or the page's height */
#define WMConnectionListHeight 210
#define WMListVisibleRows 5	/* a list asks for this many rows */
#define WMSliderLength 140	/* a slider asks for this much along it */
#define WMSliderThickness 18	/* and this much across */
#define WMProgressLength 140	/* a progress indicator asks for this much along it */
#define WMProgressThickness 16	/* and this much across */
#define WMColorWellWidth 60	/* a color well asks for this much */
#define WMColorWellHeight 30
#define WMTextVisibleLines 6	/* a text view asks for room for this many lines, WMWrapMeasureLetters wide */
#define WMPanelIconSize 64	/* the icon of an alert or a generic panel */
#define WMPanelTitlePixels 24	/* the bold title of a panel */

WMSize WMGetWidgetPreferredSize(WMWidget *w);
/* how tall it needs to be at this width, its texts wrapped there (a column, a row, a titled frame) */
unsigned WMGetWidgetHeightForWidth(WMWidget *w, unsigned width);
/* a box and the boxes in it laid out again at their sizes (after texts or preferred sizes changed) */
void WMRelayoutBox(WMBox *box);
/* a size of one's own (a drawing area); 0 for a side: measured */
void WMSetWidgetPreferredSize(WMWidget *w, unsigned width, unsigned height);
WMBox *WMCreateRowBox(WMWidget *parent);	/* horizontal, WMDefaultSpacing */
WMBox *WMCreateColumnBox(WMWidget *parent);	/* vertical, WMDefaultSpacing */
/* the widget at the size it needs (expand: takes the room left; fill: across the whole box) */
void WMAddBoxWidget(WMBox *box, WMWidget *widget, Bool expand, Bool fill);
void WMAddBoxWidgetAtEnd(WMBox *box, WMWidget *widget, Bool expand, Bool fill);
/* an empty gap of size; expand: a spring that takes the room left */
void WMAddBoxSpace(WMBox *box, int size, Bool expand);
/* a view to draw in (WMSetViewPaintProc on WMWidgetView of it) that boxes lay out: its size by
 * WMSetWidgetPreferredSize */
WMWidget *WMCreateDrawingArea(WMWidget *parent);
/* every widget of the box as large as the largest, the room shared alike (the keys of a keypad) */
void WMSetBoxHomogeneous(WMBox *box, Bool flag);

/*
 * The parts most windows are made of, each one call: a row of a column, a
 * titled group, a row of a form, a grid, the buttons that close a dialog.
 * What they make are ordinary boxes, frames, labels and buttons.
 */
/* a row across the column; expand: it takes the height left */
WMBox *WMAddBoxRow(WMBox *column, Bool expand);
/* a column in the row, as tall as the row; expand: it takes the width left */
WMBox *WMAddBoxColumn(WMBox *row, Bool expand);
/* a frame with this title across the box (expand: it takes the room left) and the column inside it,
 * returned (WMPanelMargin around it) */
WMBox *WMAddBoxFrame(WMBox *box, const char *title, Bool expand);
/* a row of a form: the label, at the right of its room and as wide as the widest label of the
 * column's form rows, and the widget (expand: it takes the width left). The row, for more after it */
WMBox *WMAddFormRow(WMBox *column, const char *label, WMWidget *widget, Bool expand);
/* the widgets in rows of `columns`, all of the same size, sharing the room the grid gets (expand:
 * the room left). The grid: a column of rows */
WMBox *WMAddBoxGrid(WMBox *box, WMWidget **widgets, int count, int columns, Bool expand);
/* the buttons that close a dialog at the bottom right, as wide as each other: cancel (Escape) and ok
 * (Return, the look of the default button), either one NULL for none. The row */
WMBox *WMAddDialogButtons(WMBox *column, const char *cancel, WMAction *cancelAction, const char *ok,
			  WMAction *okAction, void *clientData);

/* ------------------------------------------------------------------ */
/* Ruler and text                                                     */
/* ------------------------------------------------------------------ */

WMRuler *WMCreateRuler(WMWidget *parent);
WMRulerMargins *WMGetRulerMargins(WMRuler *rPtr);	/* new copy, free with WMFreeRulerMargins */
void WMFreeRulerMargins(WMRulerMargins *margins);
void WMSetRulerMargins(WMRuler *rPtr, WMRulerMargins margins);
Bool WMIsMarginEqualToMargin(WMRulerMargins *aMargin, WMRulerMargins *anotherMargin);
int WMGetGrabbedRulerMargin(WMRuler *rPtr);
int WMGetReleasedRulerMargin(WMRuler *rPtr);
int WMGetRulerOffset(WMRuler *rPtr);
void WMSetRulerOffset(WMRuler *rPtr, int pixels);
void WMSetRulerMoveAction(WMRuler *rPtr, WMAction *action, void *clientData);
void WMSetRulerReleaseAction(WMRuler *rPtr, WMAction *action, void *clientData);
void WMSetRulerUnits(WMRuler *rPtr, int pixelsPerUnit);

/* ruler margins (WMGetGrabbedRulerMargin) */
enum {
	WRulerNone = 0,
	WRulerLeft = 1,
	WRulerRight = 2,
	WRulerFirst = 3,
	WRulerBody = 4,
	WRulerTab = 5,
	WRulerFirstAndBody = 6
};

#define WMCreateText(parent) WMCreateTextForDocumentType((parent), NULL, NULL)
WMText *WMCreateTextForDocumentType(WMWidget *parent, WMAction *parser, WMAction *writer);
void WMSetTextDelegate(WMText *tPtr, WMTextDelegate *delegate);
void WMFreezeText(WMText *tPtr);
void WMThawText(WMText *tPtr);
int WMScrollText(WMText *tPtr, int amount);
int WMPageText(WMText *tPtr, Bool direction);
void WMSetTextHasHorizontalScroller(WMText *tPtr, Bool shouldhave);
void WMSetTextHasVerticalScroller(WMText *tPtr, Bool shouldhave);
void WMSetTextHasRuler(WMText *tPtr, Bool shouldhave);
void WMShowTextRuler(WMText *tPtr, Bool show);
int WMGetTextRulerShown(WMText *tPtr);
void WMSetTextEditable(WMText *tPtr, Bool editable);
int WMGetTextEditable(WMText *tPtr);
void WMSetTextUsesMonoFont(WMText *tPtr, Bool mono);
int WMGetTextUsesMonoFont(WMText *tPtr);
void WMSetTextIndentNewLines(WMText *tPtr, Bool indent);
void WMSetTextIgnoresNewline(WMText *tPtr, Bool ignore);
int WMGetTextIgnoresNewline(WMText *tPtr);
void WMSetTextDefaultFont(WMText *tPtr, WMFont *font);
WMFont *WMGetTextDefaultFont(WMText *tPtr);
void WMSetTextDefaultColor(WMText *tPtr, WMColor *color);
WMColor *WMGetTextDefaultColor(WMText *tPtr);
void WMSetTextRelief(WMText *tPtr, WMReliefType relief);
void WMSetTextForegroundColor(WMText *tPtr, WMColor *color);
void WMSetTextBackgroundColor(WMText *tPtr, WMColor *color);
void WMSetTextBackgroundPixmap(WMText *tPtr, WMPixmap *pixmap);
void WMPrependTextStream(WMText *tPtr, const char *text);
void WMAppendTextStream(WMText *tPtr, const char *text);
#define WMClearText(tPtr) WMAppendTextStream((tPtr), NULL)
char *WMGetTextStream(WMText *tPtr);	/* new string */
char *WMGetTextSelectedStream(WMText *tPtr);	/* new string */
WMArray *WMGetTextObjects(WMText *tPtr);
WMArray *WMGetTextSelectedObjects(WMText *tPtr);
void WMSetTextSelectionColor(WMText *tPtr, WMColor *color);
WMColor *WMGetTextSelectionColor(WMText *tPtr);
void WMSetTextSelectionFont(WMText *tPtr, WMFont *font);
WMFont *WMGetTextSelectionFont(WMText *tPtr);
void WMSetTextSelectionUnderlined(WMText *tPtr, int underlined);
int WMGetTextSelectionUnderlined(WMText *tPtr);
void WMSetTextAlignment(WMText *tPtr, WMAlignment alignment);
Bool WMFindInTextStream(WMText *tPtr, const char *needle, Bool direction, Bool caseSensitive);
Bool WMReplaceTextSelection(WMText *tPtr, char *replacement);
void WMSelectTextRange(WMText *tPtr, WMRange range);	/* byte offsets in the stream */
WMRange WMGetTextSelectedRange(WMText *tPtr);
unsigned WMGetTextInsertionPoint(WMText *tPtr);
void WMSetTextInsertionPoint(WMText *tPtr, unsigned position);

void *WMCreateTextBlockWithObject(WMText *tPtr, WMWidget *w, const char *description,
				  WMColor *color, unsigned short first, unsigned short kanji);
void *WMCreateTextBlockWithPixmap(WMText *tPtr, WMPixmap *p, const char *description,
				  WMColor *color, unsigned short first, unsigned short kanji);
void *WMCreateTextBlockWithText(WMText *tPtr, const char *text, WMFont *font, WMColor *color,
				unsigned short first, unsigned short length);
void WMSetTextBlockProperties(WMText *tPtr, void *vtb, unsigned int first, unsigned int kanji,
			      unsigned int underlined, int script, WMRulerMargins *margins);
void WMGetTextBlockProperties(WMText *tPtr, void *vtb, unsigned int *first,
			      unsigned int *kanji, unsigned int *underlined, int *script,
			      WMRulerMargins *margins);
void WMPrependTextBlock(WMText *tPtr, void *vtb);
void WMAppendTextBlock(WMText *tPtr, void *vtb);
void *WMRemoveTextBlock(WMText *tPtr);
void WMDestroyTextBlock(WMText *tPtr, void *vtb);

/* ------------------------------------------------------------------ */
/* Panels                                                             */
/* ------------------------------------------------------------------ */

typedef struct WMAlertPanel {
	WMWindow *win;	/* window */
	WMBox *vbox;
	WMBox *hbox;
	WMButton *defBtn;	/* default button */
	WMButton *altBtn;	/* alternative button */
	WMButton *othBtn;	/* other button */
	WMLabel *iLbl;	/* icon label */
	WMLabel *tLbl;	/* title label */
	WMLabel *mLbl;	/* message label */
	WMFrame *line;	/* separator */
	short result;	/* button that was pushed */
	void (*done)(struct WMAlertPanel *panel, int result, void *data);	/* WMShowAlertPanel */
	void *doneData;
	WMButton *swBtn;	/* its switch over the buttons (WMAddAlertPanelSwitch); NULL: none */
} WMAlertPanel;

typedef struct WMInputPanel {
	WMWindow *win;
	WMButton *defBtn;
	WMButton *altBtn;
	WMLabel *tLbl;
	WMLabel *mLbl;
	WMTextField *text;
	short result;
	void (*done)(struct WMInputPanel *panel, const char *text, void *data);	/* WMShowInputPanel */
	void *doneData;
	WMLabel *iLbl;	/* its icon, at the left of the title */
	Bool secret;	/* WMSetInputPanelSecret: a password, the eye at the end of the field */
	Bool revealed;	/* that eye open: the password shown as typed */
} WMInputPanel;

typedef struct WMGenericPanel {
	WMWindow *win;
	WMBox *vbox;
	WMLabel *iLbl;
	WMLabel *tLbl;
	WMFrame *line;
	WMFrame *content;
	WMBox *buttonBox;
	WMButton *defBtn;
	WMButton *altBtn;
	short result;
} WMGenericPanel;

int WMRunAlertPanel(WMScreen *app, WMWindow *owner, const char *title, const char *msg,
		    const char *defaultButton, const char *alternateButton,
		    const char *otherButton);
/* WMRunAlertPanel with the picture of what it asks or says (as WMSetAlertPanelIconName) */
int WMRunAlertPanelWithIconName(WMScreen *app, WMWindow *owner, const char *iconName, const char *title,
				const char *msg, const char *defaultButton, const char *alternateButton,
				const char *otherButton);
/* the text typed: new string, NULL if cancelled */
char *WMRunInputPanel(WMScreen *app, WMWindow *owner, const char *title, const char *msg,
		      const char *defaultText, const char *okButton, const char *cancelButton);
WMAlertPanel *WMCreateAlertPanel(WMScreen *app, WMWindow *owner, const char *title,
				 const char *msg, const char *defaultButton,
				 const char *alternateButton, const char *otherButton);
WMInputPanel *WMCreateInputPanel(WMScreen *app, WMWindow *owner, const char *title,
				 const char *msg, const char *defaultText, const char *okButton,
				 const char *cancelButton);
WMGenericPanel *WMCreateGenericPanel(WMScreen *scr, WMWindow *owner, const char *title,
				     const char *defaultButton, const char *alternateButton);
WMAlertPanel *WMCreateScaledAlertPanel(WMScreen *app, WMWindow *owner, const char *title,
				       const char *msg, const char *defaultButton,
				       const char *alternateButton, const char *otherButton);
WMInputPanel *WMCreateScaledInputPanel(WMScreen *app, WMWindow *owner, const char *title,
				       const char *msg, const char *defaultText,
				       const char *okButton, const char *cancelButton);
void WMDestroyAlertPanel(WMAlertPanel *panel);
/* the picture of what it asks, by its name (system-shutdown, network-wireless-forget...): the
 * theme's, else the Waymaker icons' (as WMCreatePixmapFromIconName finds it), drawn as shapes
 * where it is painted (WMCreateScalableIconPixmap): sharp at any scale; the application's icon
 * stays when there is none (False) */
Bool WMSetAlertPanelIconName(WMAlertPanel *panel, const char *name);
/* a switch (a check box) between the message and the buttons, checked or not: what it is when a
 * button is pushed read in done (WMGetButtonSelected(panel->swBtn)); shown already or not, the
 * panel as tall as it needs then. One per panel: again, the same switch */
WMButton *WMAddAlertPanelSwitch(WMAlertPanel *panel, const char *text, Bool selected);
/* the same for an input panel: the icon at the left of its title (the application's, until set) */
Bool WMSetInputPanelIconName(WMInputPanel *panel, const char *name);
/* a password asked: the field shows discs, and the eye at its end shows what is typed
 * (a click on it again hides it); False: a plain field, without the eye */
void WMSetInputPanelSecret(WMInputPanel *panel, Bool flag);
/* without a modal loop (a compositor cannot stop for it): shown, and when a button is
 * pushed (Return the default one, Escape the other, else the alternate) done gets the
 * result (WAPR*) and the panel is destroyed after it. Cancel goes where Escape is: the
 * other button of a panel with three (Save, Don't Save, Cancel), the alternate of one with two */
WMAlertPanel *WMShowAlertPanel(WMScreen *app, WMWindow *owner, const char *title, const char *msg,
			       const char *defaultButton, const char *alternateButton, const char *otherButton,
			       void (*done)(WMAlertPanel *panel, int result, void *data), void *data);
void WMDestroyInputPanel(WMInputPanel *panel);
/* without a modal loop, as WMShowAlertPanel: done gets the text (NULL when cancelled) */
WMInputPanel *WMShowInputPanel(WMScreen *app, WMWindow *owner, const char *title, const char *msg,
			       const char *defaultText, const char *okButton, const char *cancelButton,
			       void (*done)(WMInputPanel *panel, const char *text, void *data), void *data);
void WMDestroyGenericPanel(WMGenericPanel *panel);

WMOpenPanel *WMGetOpenPanel(WMScreen *scr);
WMSavePanel *WMGetSavePanel(WMScreen *scr);
void WMSetFilePanelCanChooseDirectories(WMFilePanel *panel, Bool flag);
void WMSetFilePanelCanChooseFiles(WMFilePanel *panel, Bool flag);
void WMSetFilePanelAutoCompletion(WMFilePanel *panel, Bool flag);
void WMSetFilePanelDirectory(WMFilePanel *panel, const char *path);
char *WMGetFilePanelFileName(WMFilePanel *panel);	/* new string */
/* an open panel: several files of a folder chosen at once (Shift, Control clicks) */
void WMSetFilePanelAllowsMultipleSelection(WMFilePanel *panel, Bool flag);
WMArray *WMGetFilePanelFileNames(WMFilePanel *panel);	/* new array of new strings: the chosen ones */
void WMFreeFilePanel(WMFilePanel *panel);
int WMRunModalFilePanelForDirectory(WMFilePanel *panel, WMWindow *owner, const char *path,
				    const char *name, char **fileTypes);
void WMSetFilePanelAccessoryView(WMFilePanel *panel, WMView *view);
WMView *WMGetFilePanelAccessoryView(WMFilePanel *panel);
WMWindow *WMGetFilePanelWindow(WMFilePanel *panel);
/* programmatic operation (also used by keyboard handling) */
void WMSetFilePanelFileName(WMFilePanel *panel, const char *name);
void WMFilePanelConfirm(WMFilePanel *panel);	/* acts as the OK button */
void WMFilePanelCancel(WMFilePanel *panel);
void WMSetFilePanelOKButtonText(WMFilePanel *panel, const char *text);	/* NULL: OK again */
/* the entries as a list of rows with columns (name, size, type, date; the default), as a
 * grid of large icons, or as the columns of a browser (a folder each, the others scrolled to);
 * at first as FilePanelView says (List, Grid, Columns) in the defaults (WMGLOBAL) */
typedef enum { WFPListView, WFPGridView, WFPColumnView } WMFilePanelView;
void WMSetFilePanelView(WMFilePanel *panel, WMFilePanelView view);
WMFilePanelView WMGetFilePanelView(WMFilePanel *panel);
/*
 * A reader of the program's for the thumbnails of files (the file panel's,
 * a file manager's): reads says whether it draws the file, by its MIME
 * type or its name, without reading it; draw draws it as large as fits in
 * pixels x pixels (NULL when it cannot). Asked in the order added, after
 * the images libwings reads itself and before the installed thumbnailers
 * (.thumbnailer files). The reader is the program's and outlives it.
 */
typedef struct {
	Bool (*reads)(const char *path, const char *type);
	RImage *(*draw)(const char *path, int pixels);
} WMThumbnailReader;
void WMAddThumbnailReader(const WMThumbnailReader *reader);
void WMSetFilePanelGridView(WMFilePanel *panel, Bool flag);	/* True: the grid, False: the list */
Bool WMGetFilePanelGridView(WMFilePanel *panel);
/* the folders the column view shows side by side (FilePanelColumns, 2 by default) */
void WMSetFilePanelVisibleColumns(WMFilePanel *panel, int count);
/* the location bar made editable (as a click on it, or Control+L): Return goes there */
void WMFilePanelEditLocation(WMFilePanel *panel);
/* the files whose names start with a dot shown (Control+H) */
void WMSetFilePanelShowsHiddenFiles(WMFilePanel *panel, Bool flag);
Bool WMGetFilePanelShowsHiddenFiles(WMFilePanel *panel);
/*
 * A file manager's window instead of a dialog (wmfiles): no name field, no
 * OK nor Cancel, not modal. A folder opened is gone into; files opened
 * (double click, Return, the menu's Open) are given to open, the paths in a
 * new array the panel frees after the call. Each call makes a panel of its
 * own; WMShowFilePanelDirectory shows it at a folder. Its title is the
 * folder's name.
 */
typedef void WMFilePanelOpenProc(WMFilePanel *panel, WMArray *paths, void *data);
WMFilePanel *WMCreateFileManagerPanel(WMScreen *scr, WMFilePanelOpenProc *open, void *data);
void WMShowFilePanelDirectory(WMFilePanel *panel, const char *path);
/*
 * First in a file manager's main: the program answers what ssh asks of the
 * servers it connects to (ssh runs it again: answered, it exits); False
 * when it was not run by ssh.
 */
Bool WMRunServerAskpass(int argc, char **argv);
/* the window in two panes side by side (F3, the Split button), or one again; files dragged between them
 * are moved or copied (a menu at the drop asks) */
void WMSetFilePanelSplit(WMFilePanel *panel, Bool split);
Bool WMGetFilePanelSplit(WMFilePanel *panel);
/* the folder viewed (new string) */
char *WMGetFilePanelDirectory(WMFilePanel *panel);
/* the entries of paths that are in the folder viewed chosen, the first one in sight (the column view: the first only) */
void WMSelectFilePanelPaths(WMFilePanel *panel, WMArray *paths);
/* the Properties of the file or folder at path, over the panel */
void WMShowFilePanelProperties(WMFilePanel *panel, const char *path);
/* the recent files (recently-used.xbel), those still there, in the list; Escape or Back: the folder before */
void WMShowFilePanelRecentFiles(WMFilePanel *panel);

/*
 * Open With: the programs of the type of the files at paths (char*), the
 * default first, or every program; the one chosen started with them, and
 * made the default of the type when asked. Modal, over owner (NULL: a
 * window of its own). True when a program was started.
 */
Bool WMRunOpenWithPanel(WMScreen *scr, WMWindow *owner, WMArray *paths);
/*
 * The files at paths (char*) opened as a file manager opens them: by the
 * default program of their type (those of one program given to it at
 * once), Open With when the type has none; a launcher (.desktop) run, or
 * its link opened, and an executable run (a script: or displayed) when
 * the person says so. Alerts and panels over owner.
 */
void WMOpenFiles(WMScreen *scr, WMWindow *owner, WMArray *paths);
/*
 * An address opened as the desktop opens it: a file of this computer
 * (file:) as WMOpenFiles does, another by the program of its scheme
 * (x-scheme-handler/https... in mimeapps.list). Said in an alert over
 * owner when nothing opens it; False then.
 */
Bool WMOpenURI(WMScreen *scr, WMWindow *owner, const char *uri);
/* the icon of a program's .desktop file (a name of the theme, or a file fitted in size x size): new, NULL when none */
struct W_DesktopEntry;
WMPixmap *WMCreatePixmapForApplication(WMScreen *scr, struct W_DesktopEntry *entry, int size);
/*
 * A list of programs, each with its icon at its left. What its rows keep is
 * in an array of the caller's (WMFreeArray, once the list is cleared or
 * gone), by row; title NULL: the program's name.
 */
WMArray *WMCreateApplicationRows(void);
void WMSetListShowsApplications(WMList *list);
void WMAddListApplication(WMList *list, WMArray *rows, struct W_DesktopEntry *entry, const char *title);
/* the desktop file ID of a row, NULL when there is none such */
const char *WMApplicationRowID(WMArray *rows, int row);
/* the icon of a window's program by its app_id: its .desktop file's, else the theme's of the app_id: new, NULL when none */
WMPixmap *WMCreatePixmapForAppId(WMScreen *scr, const char *appId, int size);

WMFontPanel *WMGetFontPanel(WMScreen *scr);
void WMShowFontPanel(WMFontPanel *panel);
void WMHideFontPanel(WMFontPanel *panel);
void WMFreeFontPanel(WMFontPanel *panel);
void WMSetFontPanelAction(WMFontPanel *panel, WMAction2 *action, void *data);
void WMSetFontPanelFont(WMFontPanel *panel, const char *fontName);
WMFont *WMGetFontPanelFont(WMFontPanel *panel);	/* retained, release it */
char *WMGetFontPanelFontName(WMFontPanel *panel);	/* new string */
WMWindow *WMGetFontPanelWindow(WMFontPanel *panel);

WMColorPanel *WMGetColorPanel(WMScreen *scr);
void WMFreeColorPanel(WMColorPanel *panel);
void WMShowColorPanel(WMColorPanel *panel);
void WMCloseColorPanel(WMColorPanel *panel);
void WMSetColorPanelColor(WMColorPanel *panel, WMColor *color);
WMColor *WMGetColorPanelColor(WMColorPanel *panel);
void WMSetColorPanelPickerMode(WMColorPanel *panel, WMColorPanelMode mode);
WMColorPanelMode WMGetColorPanelPickerMode(WMColorPanel *panel);
void WMSetColorPanelAction(WMColorPanel *panel, WMAction2 *action, void *data);
WMWindow *WMGetColorPanelWindow(WMColorPanel *panel);

/* ------------------------------------------------------------------ */
/* Configuration                                                      */
/* ------------------------------------------------------------------ */

unsigned W_getconf_mouseWheelUp(void);
unsigned W_getconf_mouseWheelDown(void);
void W_setconf_doubleClickDelay(int value);

/* ------------------------------------------------------------------ */
/* Power of the computer (sessionpower.c)                             */
/* ------------------------------------------------------------------ */

typedef enum { WMPowerOff, WMPowerReboot, WMPowerSuspend, WMPowerHibernate } WMPowerAction;

/* what this system can do and how (systemctl, loginctl, shutdown -p, zzz, ZZZ...) */
Bool WMPowerActionAvailable(WMPowerAction action);
/* the shell command, NULL when not available */
const char *WMPowerActionCommand(WMPowerAction action);

/* ------------------------------------------------------------------ */
/* D-Bus, the session and the system bus (dbus.c), nothing linked     */
/* ------------------------------------------------------------------ */

/* a signal to the programs of the session, its arguments int32s; False without a bus */
Bool WMEmitSessionSignal(const char *path, const char *interface, const char *member, const int *args, int nargs);

/*
 * A service on the session bus: its own connection (WMDBusFD in the
 * program's poll; WMDBusRead when it is readable, or while WMDBusQueued
 * says calls were already read off it), a name owned, the calls
 * answered; calls of its own sent (WMDBusCall), their replies and the
 * signals it asked for (AddMatch) read as the calls are. Arguments come as an array of property lists, replies are
 * written from one by their signature: strings for strings and numbers
 * ("YES"/"NO" booleans), data for bytes (ay), arrays for arrays and
 * structures, dictionaries for a{..}; a variant written back holds 's',
 * 'ay', 'as' or 'a{sv}' by the kind of its property list.
 */
typedef struct W_DBus WMDBus;
typedef struct W_DBusMessage WMDBusMessage;

WMDBus *WMDBusOpenSession(void);	/* NULL without a session bus */
WMDBus *WMDBusOpenSystem(void);	/* NULL without a system bus */
void WMDBusClose(WMDBus *bus);
int WMDBusFD(WMDBus *bus);
int WMDBusQueued(WMDBus *bus);	/* calls already read, for WMDBusRead without waiting on the fd */
Bool WMDBusRequestName(WMDBus *bus, const char *name);	/* True: ours */
/* why the last WMDBusRequestName failed: the bus' error (AccessDenied: no policy lets this user
 * own the name); NULL when the bus answered and another connection owns the name */
const char *WMDBusRequestNameError(WMDBus *bus);
WMDBusMessage *WMDBusRead(WMDBus *bus);	/* the next message, waited for however long; NULL: the bus is gone */
void WMDBusFreeMessage(WMDBusMessage *msg);
Bool WMDBusMessageIsCall(WMDBusMessage *msg);
const char *WMDBusMessagePath(WMDBusMessage *msg);
const char *WMDBusMessageInterface(WMDBusMessage *msg);
const char *WMDBusMessageMember(WMDBusMessage *msg);
const char *WMDBusMessageSender(WMDBusMessage *msg);
const char *WMDBusMessageSignature(WMDBusMessage *msg);
Bool WMDBusMessageIsSignal(WMDBusMessage *msg);
Bool WMDBusMessageIsError(WMDBusMessage *msg);
const char *WMDBusMessageErrorName(WMDBusMessage *msg);	/* org.freedesktop.DBus.Error.NoReply...; NULL: no error */
Bool WMDBusMessageAllowsInteraction(WMDBusMessage *msg);	/* the caller lets the service ask the person first (polkit) */
unsigned WMDBusMessageReplySerial(WMDBusMessage *msg);	/* the call a return or an error answers; 0: none */
WMPropList *WMDBusMessageArguments(WMDBusMessage *msg);	/* new array; NULL when malformed */
Bool WMDBusReply(WMDBus *bus, WMDBusMessage *call, const char *signature, WMPropList *args);
Bool WMDBusReplyError(WMDBus *bus, WMDBusMessage *call, const char *name, const char *text);
/* a call to another service, or to the bus (AddMatch), not waited for: its serial, 0 when not sent */
unsigned WMDBusCall(WMDBus *bus, const char *destination, const char *path, const char *interface,
		    const char *member, const char *signature, WMPropList *args);
/* the same, the service allowed to ask the person first (polkit's administrator password through the agent) */
unsigned WMDBusCallInteractive(WMDBus *bus, const char *destination, const char *path, const char *interface,
			       const char *member, const char *signature, WMPropList *args);
/* a signal of the service (NotificationClosed...), sent from the connection that owns its name */
Bool WMDBusSignal(WMDBus *bus, const char *path, const char *interface, const char *member,
		  const char *signature, WMPropList *args);
/* a variant of the type said ("u", "a(ss)"...) for a reply: new */
WMPropList *WMDBusVariant(const char *signature, WMPropList *value);

/*
 * The power profiles of the system: power-profiles-daemon's interface on the
 * system bus (Waymaker's wmpowerd, or another service of that interface), on
 * any Unix that runs one. WMReadPowerProfiles: False when no
 * service answers; else the profiles offered (bits 1 << WMPowerProfile) and
 * the one in use. WMSetPowerProfile: False when the service refused it.
 */
typedef enum {
	WMPowerProfilePerformance,
	WMPowerProfileBalanced,
	WMPowerProfileSaver,
	WMPowerProfileCount
} WMPowerProfile;

Bool WMReadPowerProfiles(unsigned *offered, WMPowerProfile *active);
Bool WMSetPowerProfile(WMPowerProfile profile);
const char *WMPowerProfileName(WMPowerProfile profile);	/* "performance", "balanced", "power-saver" */

/*
 * A lock of logind (systemd's or elogind's) on the system bus: Inhibit's
 * what ("handle-power-key", "handle-lid-switch", "sleep"... joined by ':'),
 * who, why and mode ("block", "delay"). The descriptor that holds it, open
 * until closed (closing it lets the lock go; not inherited by programs
 * started after); -1 without logind or when refused.
 */
int WMInhibitLogind(const char *what, const char *who, const char *why, const char *mode);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif /* _WINGS_H_ */
