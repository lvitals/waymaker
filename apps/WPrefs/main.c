/*
 * WPrefs -- the preferences of Waymaker (Window Maker's WPrefs.app)
 *
 * The window: a search over a sidebar of the pages in groups (how it looks,
 * the desktop, the windows, the devices, the system), the page at the right
 * with its title and the command that opens it (WPrefs mouse), Default Page
 * (its defaults, saved with Save), Revert Page,
 * Revert All, Save and Close at the bottom. Every page has an
 * id that opens it from a terminal, a key shortcut, a menu or the Dock; About
 * tells who made Waymaker and what it runs on. It edits $XDG_CONFIG_HOME/waymaker/
 * Waymaker, the domain of Waymaker, with Window Maker's keys and values;
 * the compositor reads it again when it is saved, nothing to restart.
 *
 * Every option is a row of the table below: its section, its key, its
 * kind (a switch, a choice, a number, a key binding) and its default,
 * which must be the compositor's (src/defaults.c). A section is laid out
 * from its rows; Keyboard Shortcuts lists the bindings, with Capture
 * (the next key pressed) and Clear.
 *
 * The section icons (icons/, SVG) are square tiles as the Dock's, in the
 * colors of the theme, with a plain sign in color on each.
 *
 *   WPrefs                 on Wayland
 *   WPrefs [PAGE]          on PAGE (WPrefs mouse; WPrefs --list names them);
 *                          an open WPrefs is handed PAGE instead
 *   WPrefs dockapps PROGRAM  Dockapps, the look of PROGRAM opened (the Dock's menu)
 *   WPrefs --find WORDS    the pages the search finds
 *   WPrefs -snapshot FILE [PAGE [WxH [WORDS]]]   renders a page to a PNG (tests)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _DEFAULT_SOURCE	/* syscall: the pidfd of a dockapp, its end told (Linux) */
#define __BSD_VISIBLE 1	/* _SC_NPROCESSORS_ONLN: the BSDs hide it from POSIX programs */
#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WAudio.h>
#include <WINGs/WCmdRun.h>
#include <WINGs/WDock.h>
#include <WINGs/WDockApps.h>
#include <WINGs/WDockLook.h>
#include <WINGs/WNetPanel.h>
#include <WINGs/WBtPanel.h>
#include <WINGs/WPowerSupply.h>
#include <WINGs/WBacklight.h>
#include <WINGs/WAccounts.h>
#include <WINGs/WAccessibility.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <pwd.h>
#include <stdint.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef WPREFS_DATADIR
#define WPREFS_DATADIR "/usr/local/share/WPrefs"
#endif

#define WIN_W 880	/* at first; it can be resized */
#define WIN_H 580
#define MIN_W 640
#define MIN_H 420
#define SIDEBAR_W 220	/* at first: 180 to 260 with the window */
#define COLUMN_W 1120	/* the widest a page gets (the menu editor's menus cascade to the right), centered beyond */
#define HEADER_H (wp.headerH > 0 ? wp.headerH : 56)	/* the title and its description, as many lines as it takes */
#define SEARCH_Y 10	/* the search over the sidebar */
#define SEARCH_H 30
#define SIDEBAR_Y (SEARCH_Y + SEARCH_H + 8)
static int barHeight;	/* relayout: the buttons at the bottom, as tall as their font needs */

/*
 * The window in boxes: the sidebar (the search over the pages' list), a
 * line, then the title over its description and its tabs, the page that
 * scrolls, the buttons; the title and the buttons as wide as the page,
 * centered. What is hidden (the tabs of a single page, the command, the
 * pages not shown) takes no room.
 */
static struct {
	WMBox *box;	/* fills the window */
	WMBox *side;	/* the search and the list of pages */
	WMBox *main;
	WMBox *head;	/* the title, the description, the tabs: as wide as the page */
	WMBox *bar;	/* the buttons: as wide as the page, in one row or two */
	WMBox *barTop;	/* the page's buttons (and Save, Close when they fit beside them) */
	WMBox *barLow;	/* Save and Close under them, when the page is too narrow for one row */
	Bool twoRows;
	WMLabel *searchGap;	/* the search's margins, as the sidebar is wide */
} chrome;

#define BAR_H (barHeight > 0 ? barHeight : 52)	/* measured by relayout */
#define BACK_WELL_W 56	/* the color of the background, beside its title */
#define FRAME_W (wp.pw)	/* the page, as large as the window lets it be */
#define SLIDER_VALUE_W 64	/* the value of a slider, at the end of the column of the choices */
#define FRAME_H (wp.ph)
#define MAX_FRAMES 16
#define MAX_KEY_ROWS 192	/* the built-in shortcuts and the custom ones */

enum kind { SWITCH, NOT_SWITCH, CHOICE, NUMBER, TEXT, KEY, PLIST, FONT, SLIDER, CUSTOM, COUNTER };	/* COUNTER: WorkspaceCount, how many with New and Destroy Last */	/* CUSTOM: a string edited by its page's own widgets */	/* SLIDER: a number on a slider, its value beside it (sliderSpecs) */	/* FONT: a button showing it, the font panel to choose */	/* NOT_SWITCH: checked is NO; PLIST: a property list (its description) */

typedef struct {
	int section;
	const char *key, *label, *fallback;
	enum kind kind;
	const char *const *choices;	/* CHOICE: the values written, NULL ended */
	const char *const *titles;	/* CHOICE: what the popup shows */
	const char *frame;	/* the titled frame it goes in */
	char *value;	/* what it is now (owned) */
	char *saved;	/* as read from the file: Revert */
	WMWidget *widget;
	WMWidget *labelWidget;	/* the label before it (choices, texts, numbers) */
	int frameIndex;	/* the index of its frame in its section */
} Option;


/* a text less important than the rest (a version, a hint): between the text and the page, on any theme */
/* the Default buttons of the FONT options, beside them */
static struct {
	const void *option;
	WMWidget *button;
} fontDefaults[16];
static int nfontDefaults;

static WMWidget *fontDefaultButton(const void *o)
{
	int i;

	for (i = 0; i < nfontDefaults; i++)
		if (fontDefaults[i].option == o)
			return fontDefaults[i].button;
	return NULL;
}

/* the screenshots (wmshot's domain, WMShot): the keys of its options are WMShot.<key> */
static const char *const shotFormats[] = { "png", "jpeg", "ppm", NULL };
static const char *const shotFormatTitles[] = { N_("PNG"), N_("JPEG"), N_("PPM"), NULL };
static const char *const shotTools[] = { "brush", "text", "rectangle", "ellipse", "arrow", "line", "blur", "crop",
					 "highlighter", "step", "pixelate", NULL };
static const char *const shotToolTitles[] = { N_("Brush"), N_("Text"), N_("Rectangle"), N_("Ellipse"), N_("Arrow"),
					      N_("Line"), N_("Blur"), N_("Crop"), N_("Highlighter"), N_("Numbered step"),
					      N_("Pixelate"), NULL };

/* the caret of the texts typed in wmshot's editor (CaretShape) */
static const char *const shotCarets[] = { "bar", "underline", "block", NULL };
static const char *const shotCaretTitles[] = { N_("A bar between the letters"), N_("A line under the letter"),
					       N_("A block over the letter"), NULL };

static const char *const positions[] = { "none", "center", "top", "bottom", "topleft", "topright", "bottomleft",
					 "bottomright", NULL };
static const char *const positionTitles[] = { N_("Disabled"), N_("Center"), N_("Top"), N_("Bottom"), N_("Top/Left"), N_("Top/Right"),
					      N_("Bottom/Left"), N_("Bottom/Right"), NULL };
/* TitleBarDoubleClick; not set, Window Maker's DbClickFullScreen YES is FullScreen (loadValues) */
static const char *const titleDoubleClicks[] = { "Maximize", "Shade", "FullScreen", "None", NULL };
static const char *const titleDoubleClickTitles[] = { N_("Maximizes the window"),
	N_("Shades it: only the title bar left"), N_("Makes it full screen"), N_("Does nothing"), NULL };
/* TitleJustify: where the title stands in its bar */
static const char *const titleJustifies[] = { "left", "center", "right", NULL };
static const char *const titleJustifyTitles[] = { N_("Left"), N_("Center"), N_("Right"), NULL };
static const char *const shadeStyles[] = { "Roll", "Blind", NULL };
static const char *const shadeStyleTitles[] = { N_("Rolls it up under the title bar"),
	N_("Pulls it up from the bottom, as a blind"), NULL };
static const char *const speeds[] = { "ultraslow", "slow", "medium", "fast", "ultrafast", NULL };
static const char *const speedTitles[] = { N_("Ultra slow"), N_("Slow"), N_("Medium"), N_("Fast"), N_("Ultra fast"), NULL };
/* UndockAnimation: how a docked icon removed flies apart (libwings WMKaboomStyle) */
static const char *const undockStyles[] = { "Explode", "Spread", "Bounce", "Dissolve", "Zoom", "Fall", "Fade", "Twist", NULL };
static const char *const undockStyleTitles[] = { N_("Explode (the pieces fall)"), N_("Spread (the pieces flee in four directions)"),
	N_("Bounce (the pieces bounce off the bottom)"), N_("Dissolve (the pieces fade out one by one)"),
	N_("Zoom (the icon shrinks to its middle)"), N_("Fall (the icon falls off the screen)"), N_("Fade (the icon fades out)"),
	N_("Twist (the icon turns half a turn as it shrinks)"), NULL };
/* DockMonitor, ClipMonitor: the primary monitor (Displays), all of them, or one by its hardware identity (the monitors
 * Waymaker shows now are added by fillMonitorChoices) */
/* Users: the sessions one may log in to, for the one chosen to start with (the login screen's) */
#define MAX_SESSION_CHOICES 64
static const char *userSessions[MAX_SESSION_CHOICES + 1] = { "", NULL };
static const char *userSessionTitles[MAX_SESSION_CHOICES + 1] = { N_("The last one used"), NULL };
/* LoginMonitor of the login screen (the system's WDM) */
static const char *loginMonitors[] = { "Primary", "Pointer", NULL };
static const char *loginMonitorTitles[] = { N_("The primary one"), N_("The one the pointer goes to"), NULL };

#ifndef WDM_CONFIG_PROGRAM
#define WDM_CONFIG_PROGRAM "/usr/local/libexec/wdm-config"
#endif
#define WDMUSER_PREFIX "WDMUser."	/* the person's settings of the login screen: the domain WDMUser */
#define AUTOLOGIN_KEY "WDMUser.AutomaticLogin"	/* the system's, changed through pkexec wdm-config */
#define LOGINMONITOR_KEY "WDMUser.LoginMonitor"	/* the system's too: the monitor of the login screen's bar and login */

#define MAX_MONITOR_CHOICES 16
static const char *monitorChoices[MAX_MONITOR_CHOICES + 1] = { "", "All", NULL };
static const char *monitorTitles[MAX_MONITOR_CHOICES + 1] = { N_("The primary one"), N_("All (goes where the pointer rests)"), NULL };
/* DockMonitor: those, and Every (the Dock on each monitor at once) */
static const char *dockMonitorChoices[MAX_MONITOR_CHOICES + 1] = { "", "All", "Every", NULL };
static const char *dockMonitorTitles[MAX_MONITOR_CHOICES + 1] = { N_("The primary one"), N_("All (goes where the pointer rests)"),
	N_("Every one (shown on each)"), NULL };
/* IconSizeMonitor (the page's own): the monitor whose size is shown, one of those there are */
static const char *iconMonitorChoices[MAX_MONITOR_CHOICES + 1] = { NULL };
static const char *iconMonitorTitles[MAX_MONITOR_CHOICES + 1] = { NULL };
/* NewWindowMonitor: where new windows open; an application of the Dock may have its own (its tile's menu) */
static const char *windowMonitorChoices[MAX_MONITOR_CHOICES + 1] = { "Pointer", "Primary", NULL };
static const char *windowMonitorTitles[MAX_MONITOR_CHOICES + 1] = { N_("Where the pointer is"), N_("The primary one"), NULL };
/* DockScrollMarks: the marks of the docks' icons out of sight (more than the screen holds, they scroll) */
static const char *const scrollMarks[] = { "Hover", "Always", NULL };
static const char *const scrollMarkTitles[] = { N_("Only with the pointer over the dock"), N_("Always"), NULL };
/* DockScrollMarkEffect: how those arrows come in and go out (libwings' WMMarkEffect) */
static const char *const markEffects[] = { "Slide", "Fade", "Pulse", "Nudge", "None", NULL };
static const char *const markEffectTitles[] = { N_("Slide in and out"), N_("Fade in and out"), N_("Fade in and pulse"),
	N_("Fade in and nudge"), N_("None"), NULL };
static const char *const behaviors[] = { "OnTop", "AutoRaiseLower", "AutoHide", "DodgeWindows", "FloatOnTop", NULL };
static const char *const behaviorTitles[] = { N_("Always on top"), N_("Raised under the pointer"), N_("Hidden until the pointer rests at the edge"),
	N_("Hidden when a window covers it"), N_("Floating on top (windows may go under it)"), NULL };
static const char *const rootActions[] = { "None", "OpenApplicationsMenu", "OpenWindowListMenu", "SelectWindows",
	"MoveToPrevWorkspace", "MoveToNextWorkspace", "MoveToPrevWindow", "MoveToNextWindow", NULL };
static const char *const rootActionTitles[] = { N_("None"), N_("Applications menu"), N_("Window list menu"), N_("Select windows"),
	N_("Previous workspace"), N_("Next workspace"), N_("Previous window"), N_("Next window"), NULL };
/* the libinput settings of mice and touchpads (input.c) */
static const char *const accelProfiles[] = { "Adaptive", "Flat", NULL };
static const char *const accelProfileTitles[] = { N_("Faster when moved faster (adaptive)"), N_("Always the same (flat)"), NULL };
static const char *const scrollMethods[] = { "TwoFingers", "Edge", "None", NULL };
static const char *const scrollMethodTitles[] = { N_("Two fingers"), N_("One finger along the right or bottom edge"), N_("No scrolling"),
	NULL };
static const char *const clickMethods[] = { "Areas", "Fingers", NULL };
static const char *const clickMethodTitles[] = { N_("The bottom right of the pad"), N_("Two fingers (three: the middle)"),
	NULL };
/* what the gestures of a touchpad do (touch.c); None: the program under the pointer gets them */
static const char *const gestureActions[] = { "None", "SwitchWorkspaces", "SwitchWindows", "WorkspaceMap",
	"ApplicationsMenu", "WindowList", NULL };
static const char *const gestureActionTitles[] = { N_("Nothing (the program gets it)"), N_("Switch workspaces"),
	N_("Switch windows"), N_("Show the workspace map"), N_("Open the applications menu"), N_("Open the window list"), NULL };
/* the virtual keyboard (osk.c) */
static const char *const oskModes[] = { "Touch", "Always", "Never", NULL };
static const char *const oskModeTitles[] = { N_("When the screen is touched"), N_("Whenever text is typed"), N_("Never"),
	NULL };
static const char *const oskPositions[] = { "Smart", "Bottom", "Top", "Center", NULL };
static const char *const oskPositionTitles[] = { N_("Clear of the text typed"), N_("At the bottom"), N_("At the top"),
	N_("In the middle"), NULL };
static const char *const oskAnimations[] = { "Auto", "SlideUp", "SlideDown", "Fade", "None", NULL };
static const char *const oskAnimationTitles[] = { N_("From where it is"), N_("Sliding up"), N_("Sliding down"),
	N_("Fading in and out"), N_("At once"), NULL };
static const char *const oskLayouts[] = { "Auto", "us", "br", NULL };
static const char *const oskLayoutTitles[] = { N_("As the keyboard's layout"), N_("English (US)"), N_("Portuguese (Brazil, with \u00e7)"),
	NULL };
static const char *const wheelActions[] = { "None", "SwitchWorkspaces", "SwitchWindows", NULL };
static const char *const wheelActionTitles[] = { N_("None"), N_("Switch workspaces"), N_("Switch windows"), NULL };
/* ModifierKey: Alt when not set */
static const char *const modifierKeys[] = { "Mod1", "Mod4", "Control", NULL };
static const char *const modifierKeyTitles[] = { N_("Alt"), N_("Super"), N_("Control"), NULL };
/* MouseModifierKey: empty is Mod of the shortcuts (ModifierKey) */
static const char *const mouseModifierKeys[] = { "", "Mod1", "Mod4", "Control", NULL };
static const char *const mouseModifierKeyTitles[] = { N_("Mod of the shortcuts"), N_("Alt"),
	N_("Super"), N_("Control"), NULL };
static const char *const iconPositions[] = { "tlv", "lc", "blv", "trv", "rc", "brv", "tlh", "tc", "trh", "blh", "bc",
	"brh", NULL };
static const char *const iconPositionTitles[] = { N_("Left side: top"), N_("Left side: center"), N_("Left side: bottom"),
	N_("Right side: top"), N_("Right side: center"), N_("Right side: bottom"), N_("Top: left"), N_("Top: center"), N_("Top: right"),
	N_("Bottom: left"), N_("Bottom: center"), N_("Bottom: right"), NULL };
static const char *const placements[] = { "auto", "cascade", "smart", "center", "random", "manual", NULL };
static const char *const placementTitles[] = { N_("Automatic (smart, else cascade)"), N_("Cascade"), N_("Smart (where it covers nothing)"),
	N_("Center"), N_("Random"), N_("Manual (it follows the pointer)"), NULL };
static const char *const geomDisplays[] = { "none", "center", "corner", "floating", "line", NULL };
static const char *const geomDisplayTitles[] = { N_("None"), N_("Center of the screen"), N_("Top left corner"), N_("Middle of the window"),
	N_("Middle of the window (lines)"), NULL };
static const char *const resistances[] = { "0", "10", "20", "30", "40", "60", NULL };
static const char *const resistanceTitles[] = { N_("Off"), N_("10 pixels"), N_("20 pixels"), N_("30 pixels"), N_("40 pixels"), N_("60 pixels"), NULL };
/* GroupAttraction: how near the selected windows dragged together are pulled to an edge */
static const char *const groupAttractions[] = { "0", "8", "12", "16", "20", "30", "40", NULL };
static const char *const groupAttractionTitles[] = { N_("Off"), N_("8 pixels"), N_("12 pixels"), N_("16 pixels"), N_("20 pixels"),
	N_("30 pixels"), N_("40 pixels"), NULL };
static const char *const increments[] = { "0", "1", "4", "8", "16", "32", NULL };
static const char *const incrementTitles[] = { N_("Off"), N_("1 pixel"), N_("4 pixels"), N_("8 pixels"), N_("16 pixels"), N_("32 pixels"), NULL };
static const char *const dragMaximized[] = { "RestoreGeometry", "Move", "Unmaximize", "NoMove", NULL };
static const char *const dragMaximizedTitles[] = { N_("...restores its unmaximized geometry"), N_("...changes its position"),
	N_("...considers the window now unmaximized"), N_("...does not move the window"), NULL };
static const char *const snapGaps[] = { "0", "2", "4", "6", "8", "12", "16", NULL };
static const char *const snapGapTitles[] = { N_("None"), N_("2 pixels"), N_("4 pixels"), N_("6 pixels"), N_("8 pixels"), N_("12 pixels"),
	N_("16 pixels"), NULL };
/* ArrangeAnimationTime: the milliseconds a turned group slides, 0 at once */
static const char *const arrangeTimes[] = { "0", "60", "100", "150", "250", NULL };
static const char *const arrangeTimeTitles[] = { N_("Off"), N_("60 ms"), N_("100 ms"), N_("150 ms"), N_("250 ms"), NULL };
static const char *const listEntries[] = { "Name", "Title", "NameAndTitle", NULL };
static const char *const listEntryTitles[] = { N_("Application name"), N_("Window title"), N_("Name and title"), NULL };
static const char *const iconifyStyles[] = { "Zoom", "Twist", "Flip", "random", "None", NULL };
static const char *const iconifyStyleTitles[] = { N_("Zoom (a trail of outlines)"), N_("Twist (turning)"), N_("Flip (tilting over)"),
	N_("Random"), N_("None"), NULL };
static const char *const cornerDelays[] = { "100", "250", "500", "750", "1000", NULL };
static const char *const cornerDelayTitles[] = { N_("100 ms"), N_("250 ms"), N_("500 ms"), N_("750 ms"), N_("1 second"), NULL };
static const char *const cornerEdges[] = { "1", "2", "5", "10", "20", NULL };
static const char *const cornerEdgeTitles[] = { N_("1 pixel"), N_("2 pixels"), N_("5 pixels"), N_("10 pixels"), N_("20 pixels"), NULL };
static const char *const cornerMonitors[] = { "Every", "Primary", "Desktop", NULL };
static const char *const cornerMonitorTitles[] = { N_("Every monitor"), N_("The primary monitor only"),
	N_("The outer corners of the whole desktop"), NULL };
static const char *const clipDelays[] = { "0", "250", "600", "1000", "1500", "2000", NULL };
static const char *const clipDelayTitles[] = { N_("At once"), N_("250 ms"), N_("600 ms"), N_("1 second"), N_("1.5 seconds"), N_("2 seconds"), NULL };
static const char *const borders[] = { "None", "LeftRight", "TopBottom", "AllDirections", NULL };
static const char *const borderTitles[] = { N_("None"), N_("Left and right"), N_("Top and bottom"), N_("All sides"), NULL };
static const char *const borderSizes[] = { "0", "1", "2", "5", "10", "20", NULL };
static const char *const borderSizeTitles[] = { "0", N_("1 pixel"), N_("2 pixels"), N_("5 pixels"), N_("10 pixels"), N_("20 pixels"), NULL };
static const char *const snapEdges[] = { "1", "2", "5", "10", "20", NULL };
static const char *const snapEdgeTitles[] = { N_("1 pixel"), N_("2 pixels"), N_("5 pixels"), N_("10 pixels"), N_("20 pixels"), NULL };
static const char *const snapCorners[] = { "0", "10", "20", "48", "100", NULL };
static const char *const snapCornerTitles[] = { N_("An eighth of the screen"), N_("10 pixels"), N_("20 pixels"), N_("48 pixels"),
	N_("100 pixels"), NULL };
static const char *const activeMarks[] = { "Line", "Outline", "Dot", NULL };
static const char *const activeMarkTitles[] = { N_("Line (under the icon)"), N_("Outline (around the icon)"),
	N_("Dot (bottom left)"), NULL };
static const char *const focusModes[] = { "manual", "sloppy", NULL };
static const char *const focusModeTitles[] = { N_("Manual: click to focus"),
	N_("Auto: focus follows the pointer"), NULL };
static const char *const raiseDelays[] = { "0", "10", "100", "350", "800", NULL };
static const char *const raiseDelayTitles[] = { N_("Off"), N_("10 ms"), N_("100 ms"), N_("350 ms"), N_("800 ms"), NULL };
/* WorkspaceCount: at most the compositor's MAX_WORKSPACES */
#define MAX_WORKSPACE_COUNT 32
/* the workspaces whose Workspaces Dock behavior is shown (ClipBehaviors): "0", "1"... and their names (WMState) */
static const char *clipWorkspaces[MAX_WORKSPACE_COUNT + 1] = { "0", NULL };
static const char *clipWorkspaceTitles[MAX_WORKSPACE_COUNT + 1] = { NULL };
static const char *const clipIcons[] = { "Classic", "Grid", NULL };
static const char *const clipIconTitles[] = { N_("Classic (Window Maker's paper clip)"), N_("Grid (the workspaces as squares)"), NULL };

/* TouchscreenNaturalScrolling (WMGLOBAL): one finger dragging, two scrolling, in every program and the compositor */
static const char *const touchScrolls[] = { "YES", "NO", NULL };
static const char *const touchScrollTitles[] = { N_("Natural: the content follows the fingers"),
	N_("Traditional: the other way, as a mouse wheel"), NULL };

/* DockTouchHoldDelay: a finger held this long on a dock (or its icons) before dragging moves it */
static const char *const touchHolds[] = { "0", "150", "250", "500", "750", "1000", "1500", NULL };
static const char *const touchHoldTitles[] = { N_("At once (no hold)"), N_("150 ms"), N_("250 ms"), N_("500 ms"), N_("750 ms"),
	N_("1 second"), N_("1.5 seconds"), NULL };

/* Language (WMGLOBAL): every program's texts; Auto: the locale's (LANG). Each language in its own name */
static const char *const languages[] = { "", "en", "pt_BR", "es", "fr", "de", "ja", "he", NULL };
static const char *const languageTitles[] = { N_("As the system (LANG)"), "English", "Portugu\u00eas (Brasil)",
	"Espa\u00f1ol", "Fran\u00e7ais", "Deutsch", "\u65e5\u672c\u8a9e", "\u05e2\u05d1\u05e8\u05d9\u05ea", NULL };

/* ScreenBlankDelay, AutoSuspendOn...: seconds */
static const char *const blankChoices[] = { "60", "120", "180", "240", "300", "480", "600", "720", "900", "0", NULL };
static const char *const blankTitles[] = { N_("1 minute"), N_("2 minutes"), N_("3 minutes"), N_("4 minutes"),
					   N_("5 minutes"), N_("8 minutes"), N_("10 minutes"), N_("12 minutes"),
					   N_("15 minutes"), N_("Never"), NULL };
static const char *const suspendChoices[] = { "900", "1200", "1500", "1800", "2700", "3600", "5400", "7200", "0", NULL };
static const char *const suspendTitles[] = { N_("15 minutes"), N_("20 minutes"), N_("25 minutes"), N_("30 minutes"),
					     N_("45 minutes"), N_("1 hour"), N_("90 minutes"), N_("2 hours"), N_("Never"),
					     NULL };

/* PowerButtonAction: what this system can do (suspend and hibernate only where they work) */
static const char *powerChoices[7] = { "Interactive", "PowerOff", "Nothing", "System", NULL };
static const char *powerTitles[7] = { N_("Ask: power off or reboot"), N_("Power off"), N_("Nothing"),
				      N_("What the system is set to do"), NULL };

static void findPowerChoices(void)
{
	static const char *const values[] = { "Interactive", "Suspend", "Hibernate", "PowerOff", "Nothing", "System" };
	static const char *const titles[] = { N_("Ask: power off or reboot"), N_("Suspend"), N_("Hibernate"),
					      N_("Power off"), N_("Nothing"), N_("What the system is set to do") };
	int i, n = 0;

	for (i = 0; i < 6; i++) {
		if ((i == 1 && !WMPowerActionAvailable(WMPowerSuspend)) ||
		    (i == 2 && !WMPowerActionAvailable(WMPowerHibernate)))
			continue;
		powerChoices[n] = values[i];
		powerTitles[n++] = titles[i];
	}
	powerChoices[n] = powerTitles[n] = NULL;
}

/* LidCloseAction: suspending only where it works */
static const char *lidChoices[4] = { "System", "ScreenOff", NULL };
static const char *lidTitles[4] = { N_("What the system is set to do"), N_("Turn the screen off"), NULL };

static void findLidChoices(void)
{
	int n = 0;

	lidChoices[n] = "System";
	lidTitles[n++] = N_("What the system is set to do");
	if (WMPowerActionAvailable(WMPowerSuspend)) {
		lidChoices[n] = "Suspend";
		lidTitles[n++] = N_("Suspend");
	}
	lidChoices[n] = "ScreenOff";
	lidTitles[n++] = N_("Turn the screen off");
	lidChoices[n] = lidTitles[n] = NULL;
}

/* SoundTheme: the sound themes installed (sounds/NAME/index.theme in the data directories) */
#define MAX_SOUND_THEMES 24
static const char *soundChoices[MAX_SOUND_THEMES + 1] = { "freedesktop", NULL };
static const char *soundTitles[MAX_SOUND_THEMES + 1] = { N_("freedesktop"), NULL };

static void addSoundThemes(const char *base)
{
	DIR *d = opendir(base);
	struct dirent *de;
	int n = 0;

	while (soundChoices[n])
		n++;
	while (d && (de = readdir(d)) != NULL && n < MAX_SOUND_THEMES) {
		char path[1024], line[256], *title = NULL;
		FILE *f;
		int k;
		Bool have = False;

		if (de->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s/index.theme", base, de->d_name);
		if ((f = fopen(path, "r")) == NULL)
			continue;
		while (fgets(line, sizeof(line), f))
			if (strncmp(line, "Name=", 5) == 0 && title == NULL) {
				line[strcspn(line, "\n")] = 0;
				title = wstrdup(line + 5);
			}
		fclose(f);
		for (k = 0; k < n; k++)
			have = have || strcmp(soundChoices[k], de->d_name) == 0;
		if (have) {
			wfree(title);
			continue;
		}
		soundChoices[n] = wstrdup(de->d_name);
		soundTitles[n] = title ? title : wstrdup(de->d_name);
		n++;
		soundChoices[n] = soundTitles[n] = NULL;
	}
	if (d)
		closedir(d);
}

static void findSoundThemes(void)
{
	const char *home = getenv("HOME"), *dataHome = getenv("XDG_DATA_HOME"), *dirs = getenv("XDG_DATA_DIRS");
	char path[1024], *copy, *dir, *save = NULL;

	if (dataHome && *dataHome)
		snprintf(path, sizeof(path), "%s/sounds", dataHome);
	else
		snprintf(path, sizeof(path), "%s/.local/share/sounds", home ? home : "");
	addSoundThemes(path);
	copy = wstrdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	for (dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof(path), "%s/sounds", dir);
		addSoundThemes(path);
	}
	wfree(copy);
}

/*
 * CursorTheme: the cursor themes installed (icons/NAME/cursors where
 * libXcursor looks: $XDG_DATA_HOME/icons, ~/.icons, $XDG_DATA_DIRS/icons),
 * by the Name of their index.theme; the first, empty: Waymaker's own, light
 * or dark as the look is (the system's default when they are not installed).
 */
#define MAX_CURSOR_THEMES 64
static const char *cursorChoices[MAX_CURSOR_THEMES + 1] = { "", NULL };
static const char *cursorTitles[MAX_CURSOR_THEMES + 1] = { N_("Waymaker, light or dark with the look"), NULL };

static void addCursorThemes(const char *base)
{
	DIR *d = opendir(base);
	struct dirent *de;
	int n = 0;

	while (cursorChoices[n])
		n++;
	while (d && (de = readdir(d)) != NULL && n < MAX_CURSOR_THEMES) {
		char *cursors, *index;
		WMKeyFile *kf;
		const char *name;
		struct stat st;
		int k;
		Bool have = False;

		if (de->d_name[0] == '.')
			continue;
		cursors = wstrprintf("%s/%s/cursors", base, de->d_name);
		have = stat(cursors, &st) != 0 || !S_ISDIR(st.st_mode);
		wfree(cursors);
		for (k = 0; k < n && !have; k++)
			have = strcmp(cursorChoices[k], de->d_name) == 0;
		if (have)
			continue;
		index = wstrprintf("%s/%s/index.theme", base, de->d_name);
		kf = WMReadKeyFile(index);
		wfree(index);
		name = kf ? WMKeyFileString(kf, "Icon Theme", "Name") : NULL;
		cursorChoices[n] = wstrdup(de->d_name);
		cursorTitles[n] = wstrdup(name && *name ? name : de->d_name);
		if (kf)
			WMFreeKeyFile(kf);
		n++;
		cursorChoices[n] = cursorTitles[n] = NULL;
	}
	if (d)
		closedir(d);
}

static void findCursorThemes(void)
{
	WMArray *dirs = wxdgsearchpath(WXDGData, "icons");	/* the data home first */
	char *own = wstrprintf("%s/.icons", wgethomedir());
	int i;

	for (i = 0; i < WMGetArrayItemCount(dirs); i++) {
		addCursorThemes(WMGetFromArray(dirs, i));
		if (i == 0)
			addCursorThemes(own);	/* after the data home, before the system's: as libXcursor */
	}
	wfree(own);
	WMFreeArray(dirs);
}

/* CursorSize: the sizes the cursor themes are drawn at */
static const char *const cursorSizes[] = { "24", "32", "48", "64", "96", NULL };
static const char *const cursorSizeTitles[] = { N_("Usual (24)"), N_("Large (32)"), N_("Larger (48)"),
						N_("Very large (64)"), N_("Largest (96)"), NULL };

/* WindowPlaceOrigin: where placing starts, from the free space's top left (around the Clip) */
static const char *const origins[] = { "(0, 0)", "(64, 0)", "(0, 64)", "(64, 64)", "(128, 0)", "(0, 128)", NULL };
static const char *const originTitles[] = { N_("The top left corner"), N_("Right of the Clip"), N_("Under the Clip"),
	N_("Diagonal from the Clip"), N_("Two tiles to the right"), N_("Two tiles down"), NULL };

/* TitleBarStyle: the buttons of the title bars */
static const char *const titleStyles[] = { "classic", "modern", NULL };
static const char *const titleStyleTitles[] = { N_("Classic (square buttons)"), N_("Modern (round colored buttons)"), NULL };
/* TitleBarButtonSize: the round buttons of the modern style */
static const char *const titleButtonSizes[] = { "12", "14", "16", "18", "20", NULL };
static const char *const titleButtonSizeTitles[] = { N_("Small (12 pixels)"), N_("Medium (14 pixels)"),
	N_("Large (16 pixels)"), N_("Larger, for touch (18 pixels)"), N_("Largest, for touch (20 pixels)"), NULL };

/* InterfaceStyle, InterfaceCornerScale (WMGLOBAL): the look of every program; the style sets the title bars and the scroll bars too */
static const char *const interfaceStyles[] = { "classic", "modern", NULL };
static const char *const interfaceStyleTitles[] = { N_("Classic (square, raised edges)"),
	N_("Modern (rounded corners, soft borders)"), NULL };
static const char *const cornerScales[] = { "0.75", "1", "1.25", "1.5", NULL };
static const char *const cornerScaleTitles[] = { N_("Smaller"), N_("Usual"), N_("Larger"), N_("Largest"), NULL };
/* WindowShadow (the soft look) and TranslucentMenus: how much; NO, none */
static const char *const shadowLevels[] = { "NO", "Light", "Medium", "Strong", NULL };
static const char *const shadowLevelTitles[] = { N_("Off"), N_("Light"), N_("Medium"), N_("Strong"), NULL };
static const char *const menuLevels[] = { "NO", "Light", "Medium", "Strong", NULL };
static const char *const menuLevelTitles[] = { N_("Off"), N_("Light"), N_("Medium"), N_("Strong"), NULL };

/* ScrollerStyle, ScrollerPosition, ScrollerVisibility (WMGLOBAL): the scroll bars of every program */
static const char *const scrollerStyles[] = { "classic", "modern", NULL };
static const char *const scrollerStyleTitles[] = { N_("Classic (arrows, a raised knob)"), N_("Modern (no arrows, a round knob)"),
	NULL };
static const char *const scrollerPositions[] = { "right", "left", NULL };
static const char *const scrollerPositionTitles[] = { N_("At the right"), N_("At the left"), NULL };
static const char *const scrollerVisibilities[] = { "automatic", "always", NULL };
static const char *const scrollerVisibilityTitles[] = { N_("When scrolling (over the content)"),
	N_("Always (in their own column)"), NULL };

enum { S_WINDOWS, S_FOCUS, S_WORKSPACE, S_HOTCORNERS, S_MENU, S_MENUEDIT, S_DOCK, S_ICONS, S_DISPLAYS, S_APPEARANCE,
       S_TEXTURES, S_THEMES, S_FONTS, S_MOUSE, S_TOUCHPAD, S_TOUCH, S_KEYBOARD, S_CONFIG, S_KEYS, S_PATHS, S_SWITCHING,
       S_LANGUAGE, S_SOUND, S_SESSION, S_ABOUT, S_NETWORK, S_BLUETOOTH, S_POWER, S_DOCKAPPS, S_WIRED, S_VPN,
       S_SCREENSHOTS, S_USERS, S_DEFAULTAPPS, S_NOTIFICATIONS, S_COUNT };

/*
 * A page: its id opens it from anywhere (WPrefs mouse, a key shortcut, a
 * menu entry, the main tile of the Dock: WPrefs about), its title in the
 * sidebar, its heading over the page, its icon (a file of icons/) and the words the search finds it by besides the
 * texts of its options (translated, so they are found in the language shown;
 * the English ones too).
 */
static const struct {
	const char *id, *title, *name, *icon, *description, *keywords;
} sections[S_COUNT] = {
	{ "windows", N_("Window Handling"), N_("Window Handling Preferences"), "windows.svg",
	  N_("Maximizing, snapping and moving windows, and their scroll bars."),
	  N_("maximize snap tile placement move resize drag edge resistance attraction title bar buttons close "
	     "minimize modern scroll bar scrollbar scroller classic") },
	{ "focus", N_("Window Focus"), N_("Window Focus Preferences"), "focus.svg",
	  N_("How windows get the keyboard focus."),
	  N_("click to focus sloppy follow pointer raise active window") },
	{ "workspaces", N_("Workspaces"), N_("Workspace Preferences"), "workspaces.svg",
	  N_("How many workspaces and how to switch between them."),
	  N_("virtual desktops workspace map border name number count how many add remove dynamic") },
	{ "hot-corners", N_("Hot Corners"), N_("Hot Corner Shortcut Preferences"), "hot-corners.svg",
	  N_("Actions when the pointer rests in a corner."),
	  N_("corner edge pointer action screen") },
	{ "menu", N_("Menus"), N_("Menu Preferences"), "menu.svg",
	  N_("The window list, submenus and scrolling of menus."),
	  N_("window list submenu scroll vi keys root menu") },
	{ "applications-menu", N_("Applications Menu"), N_("Applications Menu Definition"), "applications-menu.svg",
	  N_("The entries of the applications menu: add, edit, move."),
	  N_("edit menu entries launcher items applications root menu editor") },
	{ "dock", N_("Dock"), N_("Dock Preferences"), "dock.svg",
	  N_("The Dock and the Clip, and how they show."),
	  N_("clip autohide launcher running indicator monitor icon logo command shortcut waymaker") },
	{ "icons", N_("Icons"), N_("Icon Preferences"), "icons.svg",
	  N_("Size and place of the icons of open programs."),
	  N_("appicon icon yard size position single click launch") },
	{ "display", N_("Displays"), N_("Displays"), "display.svg",
	  N_("Arrange the monitors, their resolution and scale."),
	  N_("monitor screen resolution refresh rate scale orientation rotate primary arrange hidpi") },
	{ "appearance", N_("Appearance"), N_("Appearance Preferences"), "appearance.svg",
	  N_("The desktop background: a picture or a color."),
	  N_("background wallpaper picture color fill zoom stretch center tile") },
	{ "textures", N_("Textures and Colors"), N_("Textures and Colors"), "textures.svg",
	  N_("Textures and colors of title bars, menus and icons."),
	  N_("title bar gradient texture color menu icon background frame border justify") },
	{ "themes", N_("Themes"), N_("Themes"), "themes.svg",
	  N_("Light or dark style, the look of the interface and the themes."),
	  N_("style dark light theme gtk kde colors look accent interface rounded corners shadow menu translucency") },
	{ "fonts", N_("Fonts"), N_("Font Preferences"), "fonts.svg",
	  N_("The fonts of titles, menus and the rest."),
	  N_("font text size typeface monospace bold title") },
	{ "mouse", N_("Mouse"), N_("Mouse Preferences"), "mouse.svg",
	  N_("Pointer speed, buttons and the wheel."),
	  N_("pointer speed acceleration double click left handed wheel scroll buttons move resize modifier shake find cursor bigger") },
	{ "touchpad", N_("Touchpad"), N_("Touchpad and Gestures"), "touchpad.svg",
	  N_("Tapping, scrolling and gestures."),
	  N_("trackpad tap click gesture swipe pinch fingers scroll natural") },
	{ "touchscreen", N_("Touchscreen"), N_("Touchscreen Preferences"), "touchscreen.svg",
	  N_("Scrolling and the on-screen keyboard."),
	  N_("touch tablet fingers on-screen virtual keyboard osk tap hold") },
	{ "keyboard", N_("Keyboard"), N_("Keyboard Preferences"), "keyboard.svg",
	  N_("Layouts, switching between them and key repeat."),
	  N_("layout input source xkb compose key repeat delay rate variant model") },
	{ "effects", N_("Effects"), N_("Effects Preferences"), "effects.svg",
	  N_("Animations, balloons and bouncing icons."),
	  N_("animation zoom shade superfluous balloon tooltip bounce urgent speed") },
	{ "shortcuts", N_("Keyboard Shortcuts"), N_("Keyboard Shortcut Preferences"), "shortcuts.svg",
	  N_("Keys for the actions and your own commands."),
	  N_("keys hotkeys bindings accelerators custom command capture mod modifier super alt") },
	{ "paths", N_("Search Paths"), N_("Search Path Preferences"), "paths.svg",
	  N_("Extra folders for icons and pictures."),
	  N_("directories folders icon pixmap path") },
	{ "switching", N_("Switching Windows"), N_("Switching Windows"), "switching.svg",
	  N_("Alt+Tab: which windows and how they show."),
	  N_("alt tab cycle switch panel minimized monitor expert advanced") },
	{ "region", N_("Region and Language"), N_("Region and Language"), "region.svg",
	  N_("The language of the session's programs."),
	  N_("language locale translation country idiom") },
	{ "sound", N_("Sound"), N_("Sound Preferences"), "sound.svg",
	  N_("Volume, devices and the sounds of the session."),
	  N_("audio sound theme events beep mute volume output input speakers headphones microphone device balance "
	     "level profile configuration test over-amplification applications programs") },
	{ "session", N_("Session"), N_("Session Preferences"), "session.svg",
	  N_("What happens when the session ends."),
	  N_("session save quit logout exit kill confirm restore applications system") },
	{ "about", N_("About"), N_("About Waymaker"), "about.svg", "",
	  N_("version system information credits license authors computer memory processor") },
	{ "network", N_("Wi-Fi"), N_("Wi-Fi Settings"), "network.svg",
	  N_("The Wi-Fi radio and the networks in reach."),
	  N_("network wifi wireless internet hidden password connect forget rescan networkmanager") },
	{ "bluetooth", N_("Bluetooth"), N_("Bluetooth Settings"), "bluetooth.svg",
	  N_("Bluetooth and the paired devices."),
	  N_("bluetooth wireless headset headphones mouse keyboard speaker pair device search visible") },
	{ "power", N_("Power"), N_("Power Settings"), "power.svg",
	  N_("Brightness, battery, suspend and the power button."),
	  N_("power energy battery charge saving saver performance balanced mode suspend sleep hibernate "
	     "screen blank dim idle inactive button shutdown brightness backlight keyboard light lid laptop") },
	{ "dockapps", N_("Dockapps"), N_("Dockapps"), "dockapps.svg",
	  N_("The small programs of the Dock."),
	  N_("dockapp dock applet clock calendar battery cpu memory network sound bluetooth eyes matrix start stop "
	     "running installed") },
	{ "wired", N_("Ethernet"), N_("Ethernet Settings"), "wired.svg",
	  N_("The Ethernet connections and their addresses."),
	  N_("network wired ethernet cable internet address connect networkmanager") },
	{ "vpn", N_("VPN"), N_("VPN Settings"), "vpn.svg",
	  N_("Connect, import and remove VPNs."),
	  N_("network vpn wireguard openvpn tunnel import connect networkmanager") },
	{ "screenshots", N_("Screenshots"), N_("Screenshot Preferences"), "screenshots.svg",
	  N_("Where and how wmshot saves, edits and shares."),
	  N_("screenshot capture print screen wmshot picture save folder format jpeg png editor draw annotate share "
	     "upload ocr text record") },
	{ "users", N_("Users"), N_("Users"), "users.svg",
	  N_("Your account and the other accounts of this computer."),
	  N_("user account picture avatar photo face name password login screen session automatic sign in add new "
	     "remove delete administrator people") },
	{ "default-apps", N_("Default Applications"), N_("Default Applications"), "default-apps.svg",
	  N_("The applications that open links, files and folders."),
	  N_("default applications programs web browser mail music video photos terminal files screenshot open with "
	     "mime type association category") },
	{ "notifications", N_("Notifications"), N_("Notification Preferences"), "notifications.svg",
	  N_("Do not disturb, the applications that notify and the events of the system."),
	  N_("notifications notify banner popup message alert do not disturb quiet mute silence sound content "
	     "applications system events network wifi wired ethernet vpn bluetooth battery charger power low disk "
	     "monitor connected disconnected") },
};

/*
 * The sidebar: the pages in groups, as people look for them (how it looks,
 * the desktop, the windows, the devices, the system), a line between groups.
 */
static int sidebarOrder[] = {
	S_APPEARANCE, S_THEMES, S_TEXTURES, S_FONTS, S_CONFIG,
	S_WORKSPACE, S_DOCK, S_ICONS, S_HOTCORNERS, S_DOCKAPPS, S_MENU, S_MENUEDIT,
	S_WINDOWS, S_FOCUS, S_SWITCHING, S_KEYS, S_DEFAULTAPPS, S_NOTIFICATIONS,
	S_DISPLAYS, S_MOUSE, S_TOUCHPAD, S_TOUCH, S_KEYBOARD, S_NETWORK, S_WIRED, S_VPN, S_BLUETOOTH,
	S_LANGUAGE, S_SOUND, S_POWER, S_SESSION, S_USERS, S_SCREENSHOTS, S_PATHS, S_ABOUT,
};
static int nsidebar = (int)(sizeof(sidebarOrder) / sizeof(sidebarOrder[0]));	/* without the pages this computer has not */
#define NSIDEBAR nsidebar

/*
 * Pages grouped: one entry in the sidebar, the pages in tabs under its
 * title (each still opened by its id: WPrefs fonts opens the Fonts tab of
 * Appearance). The sidebar's entry is the first tab's page, with the
 * group's title and icon: its own (icons/), else its iconSection's.
 */
#define MAX_TABS 7

static struct {
	const char *title;	/* in the sidebar and over the pages */
	int iconSection;	/* the icon in the sidebar: that page's */
	const char *icon;	/* its own instead (icons/): NULL, iconSection's */
	int ntabs;
	int tabs[MAX_TABS];
	const char *tabTitles[MAX_TABS];
} pageGroups[] = {
	{ N_("Appearance"), S_APPEARANCE, NULL, 5, { S_APPEARANCE, S_THEMES, S_TEXTURES, S_FONTS, S_CONFIG },
	  { N_("Wallpaper"), N_("Style and Themes"), N_("Textures and Colors"), N_("Fonts"), N_("Effects") } },
	{ N_("Desktop"), S_WORKSPACE, NULL, 5, { S_WORKSPACE, S_DOCK, S_ICONS, S_HOTCORNERS, S_DOCKAPPS },
	  { N_("Behavior"), N_("Dock"), N_("Icons"), N_("Hot Corners"), N_("Dockapps") } },
	{ N_("Menus"), S_MENU, NULL, 2, { S_MENU, S_MENUEDIT }, { N_("Behavior"), N_("Applications Menu") } },
	{ N_("Windows"), S_WINDOWS, NULL, 3, { S_WINDOWS, S_FOCUS, S_SWITCHING },
	  { N_("Behavior"), N_("Focus"), N_("Switching Windows") } },
	{ N_("Devices"), S_DISPLAYS, NULL, 5, { S_DISPLAYS, S_MOUSE, S_TOUCHPAD, S_TOUCH, S_KEYBOARD },
	  { N_("Displays"), N_("Mouse"), N_("Touchpad"), N_("Touchscreen"), N_("Keyboard") } },
	{ N_("Network"), S_NETWORK, NULL, 4, { S_NETWORK, S_WIRED, S_VPN, S_BLUETOOTH },
	  { N_("Wi-Fi"), N_("Ethernet"), N_("VPN"), N_("Bluetooth") } },
	{ N_("System"), S_SESSION, "system.svg", 7, { S_LANGUAGE, S_SOUND, S_POWER, S_SESSION, S_USERS, S_SCREENSHOTS, S_PATHS },
	  { N_("Region and Language"), N_("Sound"), N_("Power"), N_("Session"), N_("Users"), N_("Screenshots"),
	    N_("Search Paths") } },
};
#define NGROUPS ((int)(sizeof(pageGroups) / sizeof(pageGroups[0])))

/*
 * The pages of what this computer has: Network with NetworkManager's nmcli,
 * Bluetooth with an adapter (and bluetoothctl). The others are taken out of
 * the sidebar, the tabs and the search; their ids open nothing.
 */
static Bool sectionHidden[S_COUNT];

static void pruneSections(Bool askSystem)
{
	int g, i, n, k;

	sectionHidden[S_NETWORK] = sectionHidden[S_WIRED] = sectionHidden[S_VPN] = !WMHasNetworkSettings();
	/* the network tabs of the adapters there are (a snapshot asks nothing: all of them) */
	if (!sectionHidden[S_NETWORK] && askSystem) {
		sectionHidden[S_NETWORK] = !netpanel_has(NETPANEL_WIFI);
		sectionHidden[S_WIRED] = !netpanel_has(NETPANEL_WIRED);
		sectionHidden[S_VPN] = !netpanel_has(NETPANEL_VPN);
	}
	sectionHidden[S_BLUETOOTH] = !WMHasBluetooth();
	for (k = n = 0; k < nsidebar; k++)
		if (!sectionHidden[sidebarOrder[k]])
			sidebarOrder[n++] = sidebarOrder[k];
	nsidebar = n;
	for (g = 0; g < NGROUPS; g++) {
		for (i = n = 0; i < pageGroups[g].ntabs; i++)
			if (!sectionHidden[pageGroups[g].tabs[i]]) {
				pageGroups[g].tabs[n] = pageGroups[g].tabs[i];
				pageGroups[g].tabTitles[n++] = pageGroups[g].tabTitles[i];
			}
		pageGroups[g].ntabs = n;
		if (n > 0 && sectionHidden[pageGroups[g].iconSection])
			pageGroups[g].iconSection = pageGroups[g].tabs[0];
	}
}

/* the group a page is in, -1: a page of its own */
static int groupOf(int section)
{
	int g, i;

	for (g = 0; g < NGROUPS; g++)
		for (i = 0; i < pageGroups[g].ntabs; i++)
			if (pageGroups[g].tabs[i] == section)
				return g;
	return -1;
}

/* the tab a page is in, -1: a page of its own */
static int tabOf(int section)
{
	int g = groupOf(section), i;

	for (i = 0; g >= 0 && i < pageGroups[g].ntabs; i++)
		if (pageGroups[g].tabs[i] == section)
			return i;
	return -1;
}

/* the first page of each group, a line over it */
static Bool startsGroup(int section)
{
	return section == S_DOCK || section == S_DISPLAYS || section == S_LANGUAGE;
}

static Option options[] = {
	{ S_LANGUAGE, "Language", N_("Language (every program shows it when saved)"), "", CHOICE, languages, languageTitles,
	  N_("Language"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "NoWindowOverDock", N_("...do not cover the dock"), "YES", SWITCH, NULL, NULL,
	  N_("When maximizing"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "NoWindowOverIcons", N_("...do not cover the icons"), "NO", SWITCH, NULL, NULL, N_("When maximizing"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "WindowSnapping", N_("Snap to the edges: halves, corners: quarters, top: maximized"), "YES", SWITCH,
	  NULL, NULL, N_("When dragging"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "WindowSnapGap", N_("Space between snapped windows"), "4", CHOICE, snapGaps, snapGapTitles,
	  N_("When dragging"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "WindowArrangeGap", N_("Space between arranged windows"), "2", CHOICE, snapGaps, snapGapTitles,
	  N_("Arranging windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "GroupSelectionColors", N_("A selection color for each group of selected windows"), "NO", SWITCH,
	  NULL, NULL, N_("Arranging windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ArrangeAnimationTime", N_("Windows slide to their new places when switched"), "100", CHOICE, arrangeTimes,
	  arrangeTimeTitles, N_("Arranging windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "WindowPlacement", N_("Place new windows"), "cascade", CHOICE, placements, placementTitles,
	  N_("New windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "WindowPlaceOrigin", N_("Placing starts at"), "(0, 0)", CHOICE, origins, originTitles, N_("New windows"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "NewWindowMonitor", N_("Open them on the monitor"), "Pointer", CHOICE, windowMonitorChoices,
	  windowMonitorTitles, N_("New windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "TitleJustify", N_("Window titles"), "center", CHOICE, titleJustifies, titleJustifyTitles,
	  N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "TitleBarStyle", N_("Buttons"), "modern", CHOICE, titleStyles, titleStyleTitles,
	  N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "TitleBarButtonSize", N_("Size of the round buttons (modern)"), "14", CHOICE, titleButtonSizes,
	  titleButtonSizeTitles, N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "TitleBarButtons", N_("Drag the buttons to place them at the left or at the right of the title."),
	  "close:minimize,maximize", CUSTOM, NULL, NULL, N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ScrollerStyle", N_("Style"), "modern", CHOICE, scrollerStyles, scrollerStyleTitles,
	  N_("Scroll bars"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ScrollerPosition", N_("Position"), "right", CHOICE, scrollerPositions, scrollerPositionTitles,
	  N_("Scroll bars"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ScrollerVisibility", N_("Show them"), "automatic", CHOICE, scrollerVisibilities,
	  scrollerVisibilityTitles, N_("Scroll bars"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "DynamicWorkspaces", N_("Dynamic workspaces (made and removed as needed)"), "NO", SWITCH, NULL, NULL,
	  N_("Number of workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "FixedWorkspaces", N_("Fixed number of workspaces (the keys make no new ones)"), "YES", SWITCH,
	  NULL, NULL, N_("Number of workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "WorkspaceCount", N_("Workspaces (without dynamic ones)"), "3", COUNTER, NULL,
	  NULL, N_("Number of workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "WorkspaceNameDisplayPosition", N_("Position of the workspace name"), "center", CHOICE,
	  positions, positionTitles, N_("Workspace Name Display"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "WindowListEntries", N_("The window list shows"), "Name", CHOICE, listEntries, listEntryTitles,
	  N_("Window List"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "WindowListEntryLength", N_("Longest entry"), "40", SLIDER, NULL, NULL, N_("Window List"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockRunningIndicator", N_("Mark the docked applications that run"), "YES", SWITCH, NULL, NULL,
	  N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockWheelCyclesWindows", N_("The mouse wheel over a running application switches between its windows"),
	  "NO", SWITCH, NULL, NULL, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockScrollMarks", N_("Show the arrows of icons out of sight"), "Hover", CHOICE, scrollMarks,
	  scrollMarkTitles, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockScrollMarkEffect", N_("How the arrows show"), "Slide", CHOICE, markEffects,
	  markEffectTitles, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "DisableAnimations", N_("Animations (windows to their icons, icons sliding, pieces flying)"), "NO", NOT_SWITCH, NULL,
	  NULL, N_("Animations"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "Superfluous", N_("Superfluous (an icon removed from the dock explodes)"), "YES", SWITCH, NULL,
	  NULL, N_("Animations"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "UndockAnimation", N_("An icon removed from the dock (with Superfluous)"), "Explode", CHOICE, undockStyles,
	  undockStyleTitles, N_("Animations"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "IconSlideSpeed", N_("Icon speed (sliding, docks in and out, windows to icons)"), "fast", CHOICE, speeds, speedTitles, N_("Animations"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "ShadeSpeed", N_("Shade speed (a window rolled up)"), "fast", CHOICE, speeds, speedTitles, N_("Animations"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "CycleWorkspaces", N_("Wrap to the first workspace after the last one"), "NO", SWITCH, NULL,
	  NULL, N_("Switching workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "AdvanceToNewWorkspace", N_("Make a new workspace past the last one"), "NO", SWITCH, NULL,
	  NULL, N_("Number of workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "DontLinkWorkspaces", N_("Do not change workspace dragging windows to the edge"), "NO",
	  SWITCH, NULL, NULL, N_("Switching workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "RestoreLastWorkspace", N_("Start on the workspace last left (otherwise on the first)"), "NO",
	  SWITCH, NULL, NULL, N_("Switching workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockBehavior", N_("Applications dock"), "OnTop", CHOICE, behaviors, behaviorTitles, N_("Showing"),
	  NULL, NULL, NULL, NULL, 0 },
	/*
	 * The Workspaces Dock: its own behavior on each workspace (ClipBehaviors,
	 * one per workspace; not said: AutoRaiseLower). Two rows: the workspace, and
	 * how it shows there; ClipBehaviors itself has no row (no frame).
	 */
	{ S_DOCK, "ClipBehaviorWorkspace", N_("Workspaces dock (the Clip): workspace"), "0", CHOICE, clipWorkspaces,
	  clipWorkspaceTitles, N_("Showing"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipBehaviorShown", N_("Workspaces dock on that workspace"), "AutoRaiseLower", CHOICE, behaviors, behaviorTitles,
	  N_("Showing"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipBehaviors", N_("Workspaces dock on each workspace"), "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL,
	  NULL, 0 },
	/* the main tile: its icon, what its click does, its command (the page's own frame, Main Tile) */
	{ S_DOCK, "DockMainIcon", N_("The icon of the main tile"), "", CUSTOM, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockMainAction", N_("A click on the main tile"), "Command", CUSTOM, NULL, NULL, NULL, NULL, NULL, NULL,
	  NULL, 0 },
	{ S_DOCK, "DockMainCommand", N_("The command of the main tile"), "", CUSTOM, NULL, NULL, NULL, NULL, NULL, NULL,
	  NULL, 0 },
	{ S_DOCK, "DockRevealDelay", N_("A hidden dock shows after"), "400", SLIDER, NULL, NULL,
	  N_("Showing"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockHideDelay", N_("and hides again after"), "600", SLIDER, NULL, NULL, N_("Showing"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockMonitor", N_("Applications dock on the monitor"), "", CHOICE, dockMonitorChoices, dockMonitorTitles,
	  N_("Monitor"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipMonitor", N_("Workspaces dock on the monitor"), "", CHOICE, monitorChoices, monitorTitles,
	  N_("Monitor"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DisableClip", N_("No workspaces dock (the Clip)"), "NO", SWITCH, NULL, NULL,
	  N_("Workspaces dock"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "IconOutline", N_("A dark line around the application icons (light themes)"), "YES", SWITCH, NULL,
	  NULL, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DoNotMakeAppIconsBounce", N_("An icon bounces when its application starts"), "NO", NOT_SWITCH, NULL,
	  NULL, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipIcon", N_("Its icon"), "Grid", CHOICE, clipIcons, clipIconTitles, N_("Workspaces dock"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_DOCK, "ShowClipTitle", N_("Show the workspace name on it"), "NO", SWITCH, NULL, NULL, N_("Workspaces dock"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "IconificationStyle", N_("Miniaturizing: a window goes to its icon as"), "Zoom", CHOICE, iconifyStyles,
	  iconifyStyleTitles, N_("Animations"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "WindowBirthZoom", N_("New windows grow from their middle"), "NO", SWITCH, NULL, NULL, N_("Animations"),
	  NULL, NULL, NULL, NULL, 0 },
	/*
	 * The size of the docks' icons on each monitor (MonitorIconSizes, by the
	 * monitor's identity): the monitor, and what it has. On the mark of its
	 * slider it is the default, IconSize, which the monitors without one of
	 * their own have. MonitorIconSizes and IconSize have no row (no frame).
	 */
	{ S_ICONS, "IconSize", N_("Size of the icons"), "64", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_ICONS, "IconSizeMonitor", N_("On the monitor"), "", CHOICE, iconMonitorChoices, iconMonitorTitles,
	  N_("Size of the icons"), NULL, NULL, NULL, NULL, 0 },
	{ S_ICONS, "MonitorIconSizeShown", N_("Size of the docks on this monitor"), "64", SLIDER, NULL, NULL,
	  N_("Size of the icons"), NULL, NULL, NULL, NULL, 0 },
	{ S_ICONS, "MonitorIconSizes", N_("Size of the icons on each monitor"), "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL,
	  NULL, 0 },
	{ S_SOUND, "DisableSound", N_("No sounds"), "YES", SWITCH, NULL, NULL, N_("Sounds"), NULL, NULL, NULL, NULL, 0 },
	{ S_SOUND, "SoundTheme", N_("Sound theme"), "freedesktop", CHOICE, soundChoices, soundTitles, N_("Sounds"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_SOUND, "AllowVolumeAbove100", N_("Over-amplification: the volume up to 150% (the sound may distort)"), "NO",
	  SWITCH, NULL, NULL, N_("Sounds"), NULL, NULL, NULL, NULL, 0 },
	{ S_ICONS, "IconPosition", N_("Open programs (not in a dock) line up from the"), "blh", CHOICE, iconPositions, iconPositionTitles,
	  N_("Icon yard"), NULL, NULL, NULL, NULL, 0 },
	{ S_THEMES, "InterfaceStyle", N_("Style of everything (programs, title bars, scroll bars)"), "modern", CHOICE,
	  interfaceStyles, interfaceStyleTitles, N_("Interface"), NULL, NULL, NULL, NULL, 0 },
	{ S_THEMES, "InterfaceCornerScale", N_("Rounded corners"), "1", CHOICE, cornerScales, cornerScaleTitles,
	  N_("Interface"), NULL, NULL, NULL, NULL, 0 },
	{ S_THEMES, "WindowShadow", N_("Window shadow"), "Light", CHOICE, shadowLevels, shadowLevelTitles,
	  N_("Interface"), NULL, NULL, NULL, NULL, 0 },
	{ S_THEMES, "TranslucentMenus", N_("Menu translucency"), "NO", CHOICE, menuLevels, menuLevelTitles,
	  N_("Interface"), NULL, NULL, NULL, NULL, 0 },
	{ S_APPEARANCE, "WorkspaceBack", N_("Workspace background"), "(solid, \"rgb:50/50/75\")", PLIST, NULL, NULL,
	  NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "SystemFont", N_("Interface (every program)"), "", FONT, NULL, NULL, N_("System fonts"), NULL, NULL, NULL,
	  NULL, 0 },
	{ S_FONTS, "BoldSystemFont", N_("Interface, bold (titles of panels)"), "", FONT, NULL, NULL, N_("System fonts"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_FONTS, "MonospaceFont", N_("Monospace (terminals)"), "", FONT, NULL, NULL, N_("System fonts"), NULL, NULL, NULL,
	  NULL, 0 },
	{ S_FONTS, "WindowTitleFont", N_("Window titles"), "", FONT, NULL, NULL, N_("Fonts"), NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "RootMenuTitleFont", N_("Main menu titles"), "", FONT, NULL, NULL, N_("Fonts"), NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "RootMenuTextFont", N_("Main menu entries"), "", FONT, NULL, NULL, N_("Fonts"), NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "MenuTitleFont", N_("Other menu titles (docks, windows)"), "", FONT, NULL, NULL, N_("Fonts"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_FONTS, "MenuTextFont", N_("Other menu entries (docks, windows)"), "", FONT, NULL, NULL, N_("Fonts"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_FONTS, "LargeDisplayFont", N_("Workspace name (when it changes)"), "", FONT, NULL, NULL, N_("Other elements"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "SwitchPanelFont", N_("Window switcher (Alt+Tab) title"), "", FONT, NULL, NULL, N_("Other elements"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "WorkspaceMapFont", N_("Workspace map names"), "", FONT, NULL, NULL, N_("Other elements"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_FONTS, "GeometryDisplayFont", N_("Position and size while moving"), "", FONT, NULL, NULL, N_("Other elements"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_FONTS, "ClipTitleFont", N_("Workspaces dock (the Clip)"), "", FONT, NULL, NULL, N_("Other elements"), NULL,
	  NULL, NULL, NULL, 0 },
	/* Mouse: the pointer, moving windows, the desktop's buttons and wheel */
	{ S_MOUSE, "MouseSpeed", N_("Speed (2 the usual)"), "2.0", SLIDER, NULL, NULL, N_("Pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseAccelProfile", N_("Acceleration"), "Adaptive", CHOICE, accelProfiles, accelProfileTitles,
	  N_("Pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "DoubleClickTime", N_("Double click"), "250", SLIDER, NULL, NULL, N_("Pointer"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_MOUSE, "CursorTheme", N_("Cursor theme"), "", CHOICE, cursorChoices, cursorTitles, N_("Pointer"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_MOUSE, "CursorSize", N_("Cursor size"), "24", CHOICE, cursorSizes, cursorSizeTitles, N_("Pointer"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_MOUSE, "MouseLeftHanded", N_("Left handed (the buttons swapped)"), "NO", SWITCH, NULL, NULL, N_("Pointer"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseNaturalScrolling", N_("Natural scrolling (the content follows the wheel)"), "NO", SWITCH, NULL,
	  NULL, N_("Pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseMiddleEmulation", N_("Both buttons together are the middle one"), "NO", SWITCH, NULL, NULL,
	  N_("Pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "ShakeCursor", N_("Shaking the mouse makes the pointer bigger, to find it"), "NO", SWITCH, NULL, NULL,
	  N_("Finding the pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "ShakeCursorSize", N_("Largest size (times its own)"), "3.0", SLIDER, NULL, NULL,
	  N_("Finding the pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "ShakeCursorStrokes", N_("Strokes in half a second (fewer: sooner)"), "2.5", SLIDER, NULL, NULL,
	  N_("Finding the pointer"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseModifierKey", N_("Key held to move and resize windows with the mouse"), "", CHOICE,
	  mouseModifierKeys, mouseModifierKeyTitles, N_("Moving windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseLeftButtonAction", N_("Left button"), "SelectWindows", CHOICE, rootActions, rootActionTitles,
	  N_("Buttons on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseMiddleButtonAction", N_("Middle button"), "OpenWindowListMenu", CHOICE, rootActions,
	  rootActionTitles, N_("Buttons on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseRightButtonAction", N_("Right button"), "OpenApplicationsMenu", CHOICE, rootActions,
	  rootActionTitles, N_("Buttons on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseBackwardButtonAction", N_("Backward button"), "None", CHOICE, rootActions, rootActionTitles,
	  N_("Buttons on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseForwardButtonAction", N_("Forward button"), "None", CHOICE, rootActions, rootActionTitles,
	  N_("Buttons on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "DisableWSMouseActions", N_("The buttons and the wheel do nothing on the desktop"), "NO", SWITCH, NULL,
	  NULL, N_("Buttons on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseWheelAction", N_("Wheel"), "None", CHOICE, wheelActions, wheelActionTitles,
	  N_("Wheel on the desktop"), NULL, NULL, NULL, NULL, 0 },
	{ S_MOUSE, "MouseWheelTiltAction", N_("Wheel tilted"), "None", CHOICE, wheelActions, wheelActionTitles,
	  N_("Wheel on the desktop"), NULL, NULL, NULL, NULL, 0 },

	/* Touchpad and gestures */
	{ S_TOUCHPAD, "TouchpadSpeed", N_("Speed (2 the usual)"), "2.0", SLIDER, NULL, NULL, N_("Touchpad"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadTapToClick", N_("Tap to click (two fingers: right, three: middle)"), "YES", SWITCH, NULL,
	  NULL, N_("Touchpad"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadTapAndDrag", N_("Tap, then touch again and move to drag"), "YES", SWITCH, NULL, NULL,
	  N_("Touchpad"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadDragLock", N_("Lifting the finger while dragging does not drop"), "NO", SWITCH, NULL,
	  NULL, N_("Touchpad"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadDisableWhileTyping", N_("Off while typing"), "YES", SWITCH, NULL, NULL, N_("Touchpad"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadLeftHanded", N_("Left handed (the buttons swapped)"), "NO", SWITCH, NULL, NULL, N_("Touchpad"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadNaturalScrolling", N_("Natural scrolling (the content follows the fingers)"), "YES", SWITCH,
	  NULL, NULL, N_("Scrolling and clicking"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadScrollMethod", N_("Scroll with"), "TwoFingers", CHOICE, scrollMethods, scrollMethodTitles,
	  N_("Scrolling and clicking"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadClickMethod", N_("Right click by pressing"), "Areas", CHOICE, clickMethods,
	  clickMethodTitles, N_("Scrolling and clicking"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadMiddleEmulation", N_("Both buttons together are the middle one"), "NO", SWITCH, NULL,
	  NULL, N_("Scrolling and clicking"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadSwipe3Horizontal", N_("Three fingers sideways"), "SwitchWorkspaces", CHOICE,
	  gestureActions, gestureActionTitles, N_("Gestures"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadSwipe3Up", N_("Three fingers up"), "WorkspaceMap", CHOICE, gestureActions,
	  gestureActionTitles, N_("Gestures"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadSwipe3Down", N_("Three fingers down"), "None", CHOICE, gestureActions, gestureActionTitles,
	  N_("Gestures"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadSwipe4Horizontal", N_("Four fingers sideways"), "SwitchWindows", CHOICE, gestureActions,
	  gestureActionTitles, N_("Gestures"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadPinchIn", N_("Pinch in"), "None", CHOICE, gestureActions, gestureActionTitles, N_("Gestures"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCHPAD, "TouchpadPinchOut", N_("Pinch out"), "None", CHOICE, gestureActions, gestureActionTitles, N_("Gestures"),
	  NULL, NULL, NULL, NULL, 0 },

	/* Touchscreen and the virtual keyboard */
	{ S_TOUCH, "TouchscreenNaturalScrolling", N_("Dragging and two fingers scroll"), "YES", CHOICE,
	  touchScrolls, touchScrollTitles, N_("Scrolling"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCH, "DockTouchHoldDelay", N_("Hold a dock or its icons before they move"), "250", CHOICE, touchHolds,
	  touchHoldTitles, N_("Docks"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCH, "VirtualKeyboard", N_("Show the virtual keyboard"), "Touch", CHOICE, oskModes, oskModeTitles,
	  N_("Virtual keyboard"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCH, "VirtualKeyboardPosition", N_("Where it shows"), "Smart", CHOICE, oskPositions, oskPositionTitles,
	  N_("Virtual keyboard"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCH, "VirtualKeyboardAnimation", N_("How it comes and goes"), "Auto", CHOICE, oskAnimations,
	  oskAnimationTitles, N_("Virtual keyboard"), NULL, NULL, NULL, NULL, 0 },
	{ S_TOUCH, "VirtualKeyboardLayout", N_("Its keys"), "Auto", CHOICE, oskLayouts, oskLayoutTitles,
	  N_("Virtual keyboard"), NULL, NULL, NULL, NULL, 0 },
	{ S_KEYBOARD, "KeyboardLayout", N_("Layouts"), "", CUSTOM, NULL, NULL, N_("Layout"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_KEYBOARD, "KeyboardVariant", N_("Variants"), "", CUSTOM, NULL, NULL, N_("Layout"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_KEYBOARD, "KeyboardModel", N_("Model"), "", CUSTOM, NULL, NULL, N_("Layout"), NULL, NULL, NULL, NULL, 0 },
	{ S_KEYBOARD, "KeyboardOptions", N_("Options"), "", CUSTOM, NULL, NULL, N_("Layout"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYBOARD, "KeyboardRepeatDelay", N_("Delay before repeating"), "600", SLIDER, NULL, NULL,
	  N_("Key repeat"), NULL, NULL, NULL, NULL, 0 },
	{ S_KEYBOARD, "KeyboardRepeatRate", N_("Repeats a second"), "25", SLIDER, NULL, NULL, N_("Key repeat"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_SESSION, "DontConfirmKill", N_("Do not confirm killing applications"), "NO", SWITCH, NULL, NULL,
	  N_("Session"), NULL, NULL, NULL, NULL, 0 },
	/* Power: when nobody uses the computer (the compositor's idle.c), the button */
	{ S_POWER, "IdleDimScreen", N_("Dim the screen when inactive"), "YES", SWITCH, NULL, NULL, N_("Power Saving"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_POWER, "ScreenBlankDelay", N_("Turn the screen off when inactive for"), "300", CHOICE, blankChoices,
	  blankTitles, N_("Power Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_POWER, "AutoSuspendOnBattery", N_("Suspend when inactive on battery for"), "900", CHOICE, suspendChoices,
	  suspendTitles, N_("Power Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_POWER, "AutoSuspendOnAC", N_("Suspend when inactive plugged in for"), "0", CHOICE, suspendChoices,
	  suspendTitles, N_("Power Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_POWER, "PowerSaverOnLowBattery", N_("Power saver mode when the battery is low (20%)"), "YES", SWITCH, NULL,
	  NULL, N_("Power Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_POWER, "PowerButtonAction", N_("When the power button is pressed"), "Interactive", CHOICE, powerChoices,
	  powerTitles, N_("Power button"), NULL, NULL, NULL, NULL, 0 },
	{ S_POWER, "LidCloseAction", N_("When the lid is closed"), "System", CHOICE, lidChoices, lidTitles, N_("Lid"),
	  NULL, NULL, NULL, NULL, 0 },
	/* the notifications (src/notify.c): what shows, of the applications and of the system */
	{ S_NOTIFICATIONS, "DoNotDisturb", N_("Do not disturb: only the urgent notifications show"), "NO", SWITCH,
	  NULL, NULL, N_("Notifications"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotificationSound", N_("A sound with each notification (when the sounds are on, in Sound)"),
	  "YES", SWITCH, NULL, NULL, N_("Notifications"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotificationTimeout", N_("Each notification shows for"), "6000", SLIDER, NULL, NULL,
	  N_("Notifications"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "DisableNotifications", N_("Show the notifications of the applications"), "NO", NOT_SWITCH,
	  NULL, NULL, N_("Applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotificationShowContent", N_("Show the message, not only its title"), "YES", SWITCH, NULL,
	  NULL, N_("Applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotificationApps",
	  N_("The applications that asked to notify (each one asks the first time it does)"), "", PLIST, NULL, NULL, N_("Applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "DisableSystemNotifications", N_("Show the notifications of the system"), "NO", NOT_SWITCH,
	  NULL, NULL, N_("System"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotifyNetwork", N_("Network"), "YES",
	  SWITCH, NULL, NULL, N_("System"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotifyBluetooth", N_("Bluetooth"), "YES", SWITCH, NULL,
	  NULL, N_("System"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotifyPower", N_("Battery and charger"), "YES", SWITCH,
	  NULL, NULL, N_("System"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotifyMonitors", N_("Monitors"), "YES", SWITCH, NULL, NULL,
	  N_("System"), NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "NotifyDisks", N_("Disks"), "YES", SWITCH, NULL, NULL, N_("System"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "BatteryLowLevel", N_("The battery is low at"), "10", SLIDER, NULL, NULL, N_("Battery"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_NOTIFICATIONS, "BatteryCriticalLevel", N_("The battery is critically low at"), "5", SLIDER, NULL, NULL,
	  N_("Battery"), NULL, NULL, NULL, NULL, 0 },
	/* Mod of the shortcuts: a popup over the list (createKeys) */
	{ S_KEYS, "ModifierKey", N_("Mod"), "Mod1", CHOICE, modifierKeys, modifierKeyTitles, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "RootMenuKey", N_("Open applications menu"), "F12", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowListKey", N_("Open window list menu"), "F11", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowMenuKey", N_("Open window commands menu"), "Control+Escape", KEY, NULL, NULL, NULL, NULL, NULL,
	  NULL, NULL, 0 },
	{ S_KEYS, "MiniaturizeKey", N_("Miniaturize active window"), "Mod+M", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "HideKey", N_("Hide active application"), "Mod+H", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MaximizeKey", N_("Maximize active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ShadeKey", N_("Shade active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "CloseWindowKey", N_("Close active window"), "Mod+Shift+Q", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveResizeKey", N_("Move/Resize active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "SelectKey", N_("Select active window"), "Mod+Shift+S", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WorkspaceMapKey", N_("Open the workspace map"), "Mod+W", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "NextWorkspaceKey", N_("Switch to next workspace"), "Mod+Control+Right", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "PrevWorkspaceKey", N_("Switch to previous workspace"), "Mod+Control+Left", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToNextWorkspaceKey", N_("Move window to next workspace"), "Mod+Control+Shift+Right", KEY, NULL,
	  NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToPrevWorkspaceKey", N_("Move window to previous workspace"), "Mod+Control+Shift+Left", KEY, NULL,
	  NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace1Key", N_("Switch to workspace 1"), "Mod+1", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace2Key", N_("Switch to workspace 2"), "Mod+2", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace3Key", N_("Switch to workspace 3"), "Mod+3", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace4Key", N_("Switch to workspace 4"), "Mod+4", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace5Key", N_("Switch to workspace 5"), "Mod+5", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace6Key", N_("Switch to workspace 6"), "Mod+6", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace7Key", N_("Switch to workspace 7"), "Mod+7", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace8Key", N_("Switch to workspace 8"), "Mod+8", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace9Key", N_("Switch to workspace 9"), "Mod+9", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "Workspace10Key", N_("Switch to workspace 10"), "Mod+0", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace1Key", N_("Move window to workspace 1"), "Mod+Shift+1", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace2Key", N_("Move window to workspace 2"), "Mod+Shift+2", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace3Key", N_("Move window to workspace 3"), "Mod+Shift+3", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace4Key", N_("Move window to workspace 4"), "Mod+Shift+4", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace5Key", N_("Move window to workspace 5"), "Mod+Shift+5", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace6Key", N_("Move window to workspace 6"), "Mod+Shift+6", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace7Key", N_("Move window to workspace 7"), "Mod+Shift+7", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace8Key", N_("Move window to workspace 8"), "Mod+Shift+8", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace9Key", N_("Move window to workspace 9"), "Mod+Shift+9", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToWorkspace10Key", N_("Move window to workspace 10"), "Mod+Shift+0", KEY, NULL, NULL, NULL, NULL,
	  NULL, NULL, NULL, 0 },
	{ S_ICONS, "IconYardBehavior", N_("The icon yard"), "OnTop", CHOICE, behaviors, behaviorTitles, N_("Icon yard"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "WorkspaceMapPreviews", N_("The workspace map shows what the windows show"), "YES", SWITCH, NULL,
	  NULL, N_("Switching workspaces"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ServerSideDecorations", N_("Frame every window, even those that draw their own title bar"), "NO",
	  SWITCH, NULL, NULL, N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "RaiseKey", N_("Raise active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "LowerKey", N_("Lower active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "RaiseLowerKey", N_("Raise/Lower active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "KeepOnTopKey", N_("Keep active window on top"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "KeepAtBottomKey", N_("Keep active window at bottom"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "OmnipresentKey", N_("Make active window omnipresent"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FocusNextKey", N_("Focus next window"), "Mod+Shift+Right", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FocusPrevKey", N_("Focus previous window"), "Mod+Shift+Left", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FocusWindowLeftKey", N_("Focus the window to the left"), "Mod+Left", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FocusWindowRightKey", N_("Focus the window to the right"), "Mod+Right", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FocusWindowUpKey", N_("Focus the window above"), "Mod+Up", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FocusWindowDownKey", N_("Focus the window below"), "Mod+Down", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "HMaximizeKey", N_("Maximize active window horizontally"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "VMaximizeKey", N_("Maximize active window vertically"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "LHMaximizeKey", N_("Maximize active window left half"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "RHMaximizeKey", N_("Maximize active window right half"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "THMaximizeKey", N_("Maximize active window top half"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "BHMaximizeKey", N_("Maximize active window bottom half"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "TLCMaximizeKey", N_("Maximize active window top left corner"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "TRCMaximizeKey", N_("Maximize active window top right corner"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "BLCMaximizeKey", N_("Maximize active window bottom left corner"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "BRCMaximizeKey", N_("Maximize active window bottom right corner"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MaximusKey", N_("Maximus: tiled maximization"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "CenterKey", N_("Center active window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeCascadeKey", N_("Arrange windows in a cascade"), "Mod+Shift+C", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeGridKey", N_("Arrange windows in a grid"), "Mod+Shift+G", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeSideBySideKey", N_("Arrange windows side by side"), "Mod+Shift+V", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeStackedKey", N_("Arrange windows stacked"), "Mod+Shift+H", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "SelectAllKey", N_("Select all windows of the screen"), "Mod+Shift+A", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeNextKey", N_("Next arranged window (the one behind comes to the front of the cascade)"), "Mod+Shift+Right", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangePrevKey", N_("Previous arranged window (the one at the back comes to the front of the cascade)"), "Mod+Shift+Left", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeMoveLeftKey", N_("Move the window of the grid to the place on the left"), "Mod+Shift+Left", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeMoveRightKey", N_("Move the window of the grid to the place on the right"), "Mod+Shift+Right", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeMoveUpKey", N_("Move the window of the grid to the place above"), "Mod+Shift+Up", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeMoveDownKey", N_("Move the window of the grid to the place below"), "Mod+Shift+Down", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeGrowKey", N_("Enlarge the window of the grid, or every window of the cascade"), "Mod+Shift+plus", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeShrinkKey", N_("Shrink the window of the grid, or every window of the cascade"), "Mod+Shift+minus", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ArrangeGridSideKey", N_("The larger windows of the grid to the next side (bottom, left, top, right)"), "Mod+Shift+R", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ShuffleGroupColorsKey", N_("Another selection color for the group of the focused window"), "Mod+Shift+K", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "HideOthersKey", N_("Hide other applications"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MinimizeAllKey", N_("Miniaturize all windows"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowRelaunchKey", N_("Launch new instance of application"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "LastWorkspaceKey", N_("Switch to last used workspace"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WorkspaceTidyUpKey", N_("Tidy up the workspaces (the unused ones go)"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveToLastWorkspaceKey", N_("Move window to last used workspace"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveTo12to6HeadKey", N_("Move window to the next monitor"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MoveTo6to12HeadKey", N_("Move window to the previous monitor"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ScreenSwitchKey", N_("Switch to the next monitor"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "DockRaiseLowerKey", N_("Raise/Lower the Dock"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ClipRaiseLowerKey", N_("Raise/Lower the Clip"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut1Key", N_("Shortcut for window 1"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut2Key", N_("Shortcut for window 2"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut3Key", N_("Shortcut for window 3"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut4Key", N_("Shortcut for window 4"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut5Key", N_("Shortcut for window 5"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut6Key", N_("Shortcut for window 6"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut7Key", N_("Shortcut for window 7"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut8Key", N_("Shortcut for window 8"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut9Key", N_("Shortcut for window 9"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowShortcut10Key", N_("Shortcut for window 10"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MarkSetKey", N_("Mark the window (then its key)"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MarkUnsetKey", N_("Unmark the window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MarkJumpKey", N_("Jump to a marked window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MarkBringKey", N_("Bring a marked window here"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "MarkSwapKey", N_("Swap with a marked window"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "RunKey", N_("Run a command"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ExitKey", N_("Exit Waymaker"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ToggleKbdModeKey", N_("Switch to the next keyboard layout"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ScreenCaptureKey", N_("Capture the screen"), "Mod4+Print", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowCaptureKey", N_("Capture the active window"), "Mod1+Print", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "PartialCaptureKey", N_("Capture a part of the screen"), "Shift+Print", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FullScreenCaptureKey", N_("Capture every monitor"), "Control+Print", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "PickWindowCaptureKey", N_("Capture a window chosen with a click"), "Control+Mod1+Print", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ScreenshotPanelKey", N_("Open the screenshot panel"), "Print", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ScreenRecordKey", N_("Start or stop recording the screen"), "None", KEY, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_FOCUS, "FocusMode", N_("Input focus"), "manual", CHOICE, focusModes, focusModeTitles, N_("Input Focus Mode"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_FOCUS, "RaiseDelay", N_("Raise the window the pointer focused after"), "0", CHOICE, raiseDelays, raiseDelayTitles,
	  N_("Automatic Window Raise Delay"), NULL, NULL, NULL, NULL, 0 },
	{ S_FOCUS, "IgnoreFocusClick", N_("Do not let applications receive the click used to focus windows"), "NO", SWITCH,
	  NULL, NULL, N_("Focus"), NULL, NULL, NULL, NULL, 0 },
	{ S_FOCUS, "AutoFocus", N_("Automatically focus new windows"), "YES", SWITCH, NULL, NULL, N_("Focus"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_FOCUS, "CirculateRaise", N_("Raise window when switching focus with keyboard"), "NO", SWITCH, NULL, NULL,
	  N_("Focus"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "OpaqueMove", N_("Move the window itself (else an outline)"), "YES", SWITCH, NULL, NULL,
	  N_("Opaque Move/Resize"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "OpaqueResize", N_("Resize the window itself (else an outline)"), "YES", SWITCH, NULL, NULL,
	  N_("Opaque Move/Resize"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "OpaqueMoveResizeKeyboard", N_("...also by keyboard"), "YES", SWITCH, NULL, NULL,
	  N_("Opaque Move/Resize"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "MoveDisplay", N_("Position shown while moving"), "floating", CHOICE, geomDisplays, geomDisplayTitles,
	  N_("Opaque Move/Resize"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ResizeDisplay", N_("Size shown while resizing"), "center", CHOICE, geomDisplays, geomDisplayTitles,
	  N_("Opaque Move/Resize"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "EdgeResistance", N_("Edge resistance"), "30", CHOICE, resistances, resistanceTitles,
	  N_("Edge Resistance"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "Attraction", N_("Attract to the edges instead of resisting"), "NO", SWITCH, NULL, NULL,
	  N_("Edge Resistance"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "GroupAttraction", N_("Pull the selected windows dragged together to the edges"), "16", CHOICE,
	  groupAttractions, groupAttractionTitles, N_("Edge Resistance"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ResizeIncrement", N_("Mod+Wheel resizes the window by"), "0", CHOICE, increments, incrementTitles,
	  N_("Mod+Wheel"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "DragMaximizedWindow", N_("Dragging a maximized window"), "RestoreGeometry", CHOICE, dragMaximized,
	  dragMaximizedTitles, N_("Dragging a maximized window"), NULL, NULL, NULL, NULL, 0 },
	{ S_HOTCORNERS, "HotCorners", N_("Enable Hot Corners"), "YES", SWITCH, NULL, NULL, N_("Hot Corners"), NULL, NULL, NULL,
	  NULL, 0 },
	{ S_HOTCORNERS, "HotCornerDelay", N_("The pointer rests in the corner"), "100", CHOICE, cornerDelays, cornerDelayTitles,
	  N_("Hot Corners"), NULL, NULL, NULL, NULL, 0 },
	{ S_HOTCORNERS, "HotCornerEdge", N_("The corner is"), "2", CHOICE, cornerEdges, cornerEdgeTitles, N_("Hot Corners"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_HOTCORNERS, "HotCornerMonitors", N_("The corners of"), "Every", CHOICE, cornerMonitors, cornerMonitorTitles,
	  N_("Hot Corners"), NULL, NULL, NULL, NULL, 0 },
	{ S_HOTCORNERS, "HotCornerActions", N_("Actions"), "(WORKSPACE_MAP, None, ROOT_MENU, None)", PLIST, NULL, NULL, N_("Hot Corner Actions"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DisableDock", N_("No applications dock"), "NO", SWITCH, NULL, NULL, N_("Docked applications"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_DOCK, "ClipAutocollapseDelay", N_("Autocollapse: its icons hide after the pointer left"), "1000", CHOICE,
	  clipDelays, clipDelayTitles, N_("Workspaces dock delays"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipAutoexpandDelay", N_("Autocollapse: they show after the pointer rests"), "600", CHOICE, clipDelays,
	  clipDelayTitles, N_("Workspaces dock delays"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipAutoraiseDelay", N_("Raised under the pointer: after"), "600", CHOICE, clipDelays, clipDelayTitles,
	  N_("Workspaces dock delays"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ClipAutolowerDelay", N_("Lowered after the pointer left"), "1000", CHOICE, clipDelays, clipDelayTitles,
	  N_("Workspaces dock delays"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "MenuScrollSpeed", N_("Speed"), "fast", CHOICE, speeds, speedTitles, N_("Menu Scrolling"), NULL, NULL, NULL,
	  NULL, 0 },
	{ S_MENU, "ScrollableMenus", N_("Scroll off-screen menus when the pointer is moved over them"), "YES", SWITCH, NULL,
	  NULL, N_("Menu Scrolling"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "WrapMenus", N_("Always open submenus inside the screen, instead of scrolling"), "YES", SWITCH, NULL, NULL,
	  N_("Menu Scrolling"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "AlignSubmenus", N_("Line up a submenu with the top of its menu (else with its entry)"), "NO", SWITCH,
	  NULL, NULL, N_("Submenu Alignment"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "ViKeyMenus", N_("Use h/j/k/l keys to select menu options"), "NO", SWITCH, NULL, NULL, N_("Keyboard and mouse"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "CloseRootMenuByLeftOrRightMouseClick", N_("A left or right click on the workspace closes the root menu"),
	  "NO", SWITCH, NULL, NULL, N_("Keyboard and mouse"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "SingleClickLaunch", N_("A single click starts a docked application (else a double click)"), "YES", SWITCH,
	  NULL, NULL, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "WindowTitleBalloons", N_("Show a balloon with the whole title of a narrow title bar"), "NO", SWITCH,
	  NULL, NULL, N_("Balloons"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "AppIconBalloons", N_("Show a balloon with the name of an application over its icon"), "NO", SWITCH,
	  NULL, NULL, N_("Balloons"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "HelpBalloons", N_("Show balloons with help over the Dock and the Clip"), "NO", SWITCH, NULL, NULL,
	  N_("Balloons"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "BounceAppIconsWhenUrgent", N_("Bounce the icon of an application asking for attention"), "YES",
	  SWITCH, NULL, NULL, N_("Icon bouncing"), NULL, NULL, NULL, NULL, 0 },
	{ S_CONFIG, "RaiseAppIconsWhenBouncing", N_("Raise a lowered Dock while its icons bounce"), "NO", SWITCH, NULL,
	  NULL, N_("Icon bouncing"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "WorkspaceBorder", N_("Keep free a border along"), "None", CHOICE, borders, borderTitles,
	  N_("Workspace border"), NULL, NULL, NULL, NULL, 0 },
	{ S_WORKSPACE, "WorkspaceBorderSize", N_("Its width"), "0", CHOICE, borderSizes, borderSizeTitles, N_("Workspace border"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_SWITCHING, "CycleAllWorkspaces", N_("Cycle all windows from all workspaces"), "NO", SWITCH, NULL, NULL,
	  N_("Switching windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_SWITCHING, "CycleIgnoreMinimized", N_("Ignore minimized windows when cycling"), "NO", SWITCH, NULL, NULL,
	  N_("Switching windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_SWITCHING, "CycleActiveHeadOnly", N_("Cycle windows only on the monitor under the pointer"), "NO", SWITCH, NULL,
	  NULL, N_("Switching windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_SWITCHING, "SwitchPanelImages", N_("Show the switch panel when cycling windows"), "YES", SWITCH, NULL, NULL,
	  N_("Switching windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_FOCUS, "MouseWheelFocus", N_("The wheel over a window gives it the focus"), "NO", SWITCH, NULL, NULL,
	  N_("Focus"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "SnapEdgeDetect", N_("Distance from an edge to begin window snap"), "2", CHOICE, snapEdges,
	  snapEdgeTitles, N_("When dragging"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "SnapCornerDetect", N_("Distance from a corner to begin window snap"), "0", CHOICE, snapCorners,
	  snapCornerTitles, N_("When dragging"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "SnapToTopMaximizesFullscreen", N_("Snapping to the top makes the window full screen"), "NO", SWITCH,
	  NULL, NULL, N_("When dragging"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "MoveHalfMaximizedWindowsBetweenScreens", N_("Move half-maximized windows between monitors"),
	  "NO", SWITCH, NULL, NULL, N_("Half-maximized windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "AlternativeHalfMaximized", N_("The opposite half key restores the window"), "NO", SWITCH, NULL,
	  NULL, N_("Half-maximized windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "PointerWithHalfMaxWindows", N_("Move the pointer with half-maximized windows"), "NO", SWITCH,
	  NULL, NULL, N_("Half-maximized windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "TitleBarDoubleClick", N_("A double click on the title bar"), "Maximize", CHOICE, titleDoubleClicks,
	  titleDoubleClickTitles, N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "ShadeStyle", N_("Shading a window"), "Roll", CHOICE, shadeStyles, shadeStyleTitles,
	  N_("Title bar and frame"), NULL, NULL, NULL, NULL, 0 },
	{ S_WINDOWS, "OpenTransientOnOwnerWorkspace", N_("Open dialogs in the workspace of their window"), "NO",
	  SWITCH, NULL, NULL, N_("New windows"), NULL, NULL, NULL, NULL, 0 },
	{ S_MENU, "WindowListAppIcons", N_("Show the applications' icons in the window list"), "YES", SWITCH,
	  NULL, NULL, N_("Window List"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "ActiveAppHighlight", N_("The marks of the applications"), "Dot", CHOICE, activeMarks,
	  activeMarkTitles, N_("Running applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_DOCK, "DockMarkGlow", N_("Glow (0: off)"), "40", SLIDER, NULL, NULL,
	  N_("Running applications"), NULL, NULL, NULL, NULL, 0 },
	/* moved where some icons would be off the screen, a dock's icons turn to show them all */
	{ S_DOCK, "ArrangeDockIcons", N_("Arrange the docks' icons to stay on the screen as the docks move"), "YES",
	  SWITCH, NULL, NULL, N_("Docked applications"), NULL, NULL, NULL, NULL, 0 },
	{ S_SESSION, "SaveSessionOnExit", N_("Save the session (the running applications) when quitting"), "NO",
	  SWITCH, NULL, NULL, N_("Session"), NULL, NULL, NULL, NULL, 0 },
	/* what the capture keys run: edited in Keyboard Shortcuts, beside their key (keyCommand) */
	{ S_KEYS, "ScreenCaptureCommand", N_("Capture the screen"), "wmshot --monitor", CUSTOM, NULL, NULL, NULL,
	  NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "FullScreenCaptureCommand", N_("Capture every monitor"), "wmshot --screen", CUSTOM, NULL, NULL,
	  NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "WindowCaptureCommand", N_("Capture the active window"), "wmshot --active", CUSTOM, NULL, NULL,
	  NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "PickWindowCaptureCommand", N_("Capture a window chosen with a click"), "wmshot --window", CUSTOM,
	  NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "PartialCaptureCommand", N_("Capture a part of the screen"), "wmshot --area", CUSTOM, NULL, NULL,
	  NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ScreenshotPanelCommand", N_("Open the screenshot panel"), "wmshot --panel", CUSTOM, NULL, NULL,
	  NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "ScreenRecordCommand", N_("Record the screen (the file comes last)"), "wmshot --area --record",
	  CUSTOM, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.SaveDirectory", N_("Folder"), "", TEXT, NULL, NULL, N_("Saving"), NULL, NULL, NULL,
	  NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.FileNameFormat", N_("File name (strftime)"), "Screenshot from %Y-%m-%d %H-%M-%S.png",
	  TEXT, NULL, NULL, N_("Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.ImageFormat", N_("Format"), "png", CHOICE, shotFormats, shotFormatTitles, N_("Saving"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.JpegQuality", N_("JPEG quality"), "90", SLIDER, NULL, NULL, N_("Saving"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.Notify", N_("Say so when a picture is saved (with Open, Edit, Show in Folder)"), "YES",
	  SWITCH, NULL, NULL, N_("Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.AutoSave", N_("Save when the editor is closed"), "NO", SWITCH, NULL, NULL, N_("Saving"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.EarlyExit", N_("Close the editor once saved or copied"), "NO", SWITCH, NULL, NULL,
	  N_("Saving"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.CaptureCursor", N_("The pointer in the picture"), "NO", SWITCH, NULL, NULL,
	  N_("Capturing"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "AdjustCaptureArea", N_("A part dragged keeps its handles until Return takes it"), "YES", SWITCH,
	  NULL, NULL, N_("Capturing"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.PaintMode", N_("The tool at first"), "brush", CHOICE, shotTools, shotToolTitles,
	  N_("The editor"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.LineSize", N_("Line"), "5", SLIDER, NULL, NULL, N_("The editor"), NULL, NULL, NULL, NULL,
	  0 },
	{ S_SCREENSHOTS, "WMShot.TextSize", N_("Text"), "20", SLIDER, NULL, NULL, N_("The editor"), NULL, NULL, NULL, NULL,
	  0 },
	{ S_SCREENSHOTS, "WMShot.TextFont", N_("The font of the texts"), "", FONT, NULL, NULL, N_("The editor"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.TextOutline", N_("Texts edged in a contrasting color"), "YES", SWITCH, NULL, NULL,
	  N_("The editor"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.CaretBlink", N_("The caret of a text being typed blinks"), "YES", SWITCH, NULL, NULL,
	  N_("The editor"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.CaretBlinkTime", N_("Caret on, then off, for"), "530", SLIDER, NULL, NULL, N_("The editor"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.CaretShape", N_("The caret of the texts"), "bar", CHOICE, shotCarets, shotCaretTitles,
	  N_("The editor"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.FillShape", N_("Filled rectangles and ellipses"), "NO", SWITCH, NULL, NULL,
	  N_("The editor"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.Transparent", N_("Translucent paints"), "NO", SWITCH, NULL, NULL, N_("The editor"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.Transparency", N_("How see-through"), "50", SLIDER, NULL, NULL, N_("The editor"), NULL,
	  NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.CustomColor", N_("Your color"), "#c17d11", CUSTOM, NULL, NULL, N_("The editor"),
	  NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.ShowPanel", N_("The rows of buttons (Ctrl+B)"), "YES", SWITCH, NULL, NULL,
	  N_("The editor"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.ShareCommand", N_("Share with (%f: the file)"), "", TEXT, NULL, NULL,
	  N_("Sharing and text"), NULL, NULL, NULL, NULL, 0 },
	{ S_SCREENSHOTS, "WMShot.OcrLanguages", N_("Languages of the text read: check one or more (none checked: English)"), "", CUSTOM, NULL,
	  NULL, N_("Sharing and text"), NULL, NULL, NULL, NULL, 0 },
	{ S_PATHS, "IconPath", N_("Icon search paths"), "()", PLIST, NULL, NULL, N_("Icon Search Paths"), NULL, NULL, NULL,
	  NULL, 0 },
	{ S_PATHS, "PixmapPath", N_("Pixmap search paths"), "()", PLIST, NULL, NULL, N_("Pixmap Search Paths"), NULL, NULL,
	  NULL, NULL, 0 },
	{ S_TEXTURES, "FTitleBack", "FTitleBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "UTitleBack", "UTitleBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "PTitleBack", "PTitleBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "ResizebarBack", "ResizebarBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "MenuTitleBack", "MenuTitleBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "MenuTextBack", "MenuTextBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "IconBack", "IconBack", "", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "FTitleColor", "FTitleColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "UTitleColor", "UTitleColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "PTitleColor", "PTitleColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "MenuTitleColor", "MenuTitleColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "MenuTextColor", "MenuTextColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "MenuDisabledColor", "MenuDisabledColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "HighlightColor", "HighlightColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "HighlightTextColor", "HighlightTextColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "FrameBorderColor", "FrameBorderColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "FrameFocusedBorderColor", "FrameFocusedBorderColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "FrameSelectedBorderColor", "FrameSelectedBorderColor", "", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	{ S_TEXTURES, "MenuStyle", "MenuStyle", "normal", TEXT, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
	/* Users: the person's own for the login screen (WDMUser), and their automatic login (the system's) */
	{ S_USERS, "WDMUser.Session", N_("Session at login"), "", CHOICE, userSessions, userSessionTitles,
	  N_("Signing In"), NULL, NULL, NULL, NULL, 0 },
	{ S_USERS, AUTOLOGIN_KEY, N_("Sign in as you when the computer starts, without a password (asks an administrator)"),
	  "NO", SWITCH, NULL, NULL, N_("Signing In"), NULL, NULL, NULL, NULL, 0 },
	{ S_USERS, LOGINMONITOR_KEY, N_("Monitor of the login screen, for everyone (asks an administrator)"),
	  "Primary", CHOICE, loginMonitors, loginMonitorTitles, N_("Signing In"), NULL, NULL, NULL, NULL, 0 },
	{ S_KEYS, "CustomShortcuts", N_("Custom shortcuts"), "()", PLIST, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0 },
};

#define NOPTIONS ((int)(sizeof(options) / sizeof(options[0])))

static struct {
	WMScreen *scr;
	WMUserDefaults *db;
	WMUserDefaults *global;	/* WMGLOBAL: what every libwings program reads (the system fonts) */
	WMUserDefaults *shot;	/* WMShot: wmshot's (the Screenshots page) */
	WMUserDefaults *user;	/* WDMUser: the person's settings of the login screen (Users) */
	WMWindow *win;
	WMList *sidebar;
	WMPixmap *icons[S_COUNT];	/* 32 pixels, for the sidebar */
	WMPixmap *groupIcons[NGROUPS];	/* the groups' own, NULL: none */
	WMFrame *pages[S_COUNT];	/* the scroll views' content, as wide as they are */
	WMFrame *panels[S_COUNT];	/* the column of a page, centered in it */
	WMScrollView *scrolls[S_COUNT];	/* each page scrolls when the window is small */
	int heights[S_COUNT];	/* the height a page of options needs */
	WMFrame *frames[S_COUNT][MAX_FRAMES];
	int nframes[S_COUNT];
	WMLabel *header, *description;
	WMLabel *command;	/* WPrefs <id>: how to open the page shown from anywhere */
	WMTextField *search;	/* over the sidebar: the pages narrowed to what is typed */
	int rowSection[S_COUNT + 1];	/* a row of the sidebar -> its page (-1: "No results") */
	int nrows;
	Bool filtering;	/* the sidebar shows what the search found, no groups */
	WMFrame *sideLine;
	WMTabView *tabs;	/* the tabs of a group (Appearance...), under its title; no pages of its own */
	int tabsGroup;	/* the group whose tabs it holds, -1: none yet */
	int lastTab[16];	/* of each group, the tab shown last: its entry in the sidebar opens it */
	int headerH;	/* the title and the page's description over the page */
	WMButton *defaultPageBtn, *revertPageBtn, *revertAllBtn, *closeBtn;
	int pw, ph;	/* the size of the pages now */
	Bool headless;	/* -snapshot: nothing made, nothing started */
	Bool rebuilding;	/* another language: the contents made again, what is being edited kept */
	int current;
	/* Keyboard Shortcuts */
	WMList *keyList;
	WMTextField *keyField;
	WMButton *captureBtn, *clearBtn, *defaultBtn;
	WMFrame *keyFrame;
	int keyRows[MAX_KEY_ROWS];	/* list row -> option, or -(custom + 1) */
	int nkeyRows;
	Bool capturing;
	WMButton *saveBtn;
	char programDir[512];	/* where WPrefs is: its icons are beside it in the build tree */
} wp = { .current = -1 };

/* the height of the row of tabs: the pages of a group start below it */
static int tabsHeight(void)
{
	return wp.tabs ? WMGetTabViewTabHeight(wp.tabs) : 0;
}

static void syncTabs(void);

/* --- the values ------------------------------------------------------------------- */

/* the system fonts, the scroll bars and the touchscreen's scrolling are every program's (WMGLOBAL); the rest is Waymaker's */
static Bool isGlobalKey(const char *key)
{
	return strcmp(key, "SystemFont") == 0 || strcmp(key, "BoldSystemFont") == 0 || strcmp(key, "MonospaceFont") == 0 ||
		strcmp(key, "TouchscreenNaturalScrolling") == 0 ||	/* libwings' and the compositor's touch scrolling */
		strcmp(key, "Language") == 0 ||	/* the language of every program */
		/* the scroll bars of every program */
		strcmp(key, "ScrollerStyle") == 0 || strcmp(key, "ScrollerPosition") == 0 ||
		strcmp(key, "ScrollerVisibility") == 0 ||
		/* the look of every program */
		strcmp(key, "InterfaceStyle") == 0 || strcmp(key, "InterfaceCornerScale") == 0 ||
		/* the title bars: the compositor's and those programs draw themselves */
		strcmp(key, "TitleBarStyle") == 0 || strcmp(key, "TitleBarButtons") == 0 ||
		strcmp(key, "TitleBarButtonSize") == 0;
}

/* wmshot's settings: WMShot.<key> in the table, <key> in its own domain (WMShot) */
static Bool isShotKey(const char *key)
{
	return strncmp(key, "WMShot.", 7) == 0;
}

/* the person's settings of the login screen: WDMUser.<key> in the table, <key> in their domain WDMUser */
static Bool isUserKey(const char *key)
{
	return strncmp(key, WDMUSER_PREFIX, strlen(WDMUSER_PREFIX)) == 0;
}

static const char *udKey(const char *key)
{
	return isShotKey(key) ? key + 7 : isUserKey(key) ? key + strlen(WDMUSER_PREFIX) : key;
}

static WMUserDefaults *dbFor(const char *key)
{
	return isShotKey(key) ? wp.shot : isUserKey(key) ? wp.user : isGlobalKey(key) ? wp.global : wp.db;
}

/* the options of the system's WDM: read from its file, written by an administrator only (pkexec wdm-config) */
static Bool isSystemLoginKey(const char *key)
{
	return strcmp(key, AUTOLOGIN_KEY) == 0 || strcmp(key, LOGINMONITOR_KEY) == 0;
}

/* LoginMonitor of the system's WDM: the bar and the login of the login screen */
static const char *systemLoginMonitor(void)
{
	char *path = wglobaldefaultspathfordomain("WDM");
	WMPropList *pl = path ? WMReadPropListFromFile(path) : NULL, *key, *v;
	Bool pointer = False;

	wfree(path);
	if (pl && WMIsPLDictionary(pl)) {
		key = WMCreatePLString("LoginMonitor");
		v = WMGetFromPLDictionary(pl, key);
		WMReleasePropList(key);
		pointer = v && WMIsPLString(v) && strcasecmp(WMGetFromPLString(v), "Pointer") == 0;
	}
	if (pl)
		WMReleasePropList(pl);
	return pointer ? "Pointer" : "Primary";
}

/* the login screen's settings (the system's WDM) sign this person in when the computer starts */
static Bool automaticLoginIsMine(void)
{
	char *path = wglobaldefaultspathfordomain("WDM");
	WMPropList *pl = path ? WMReadPropListFromFile(path) : NULL, *key, *on, *who;
	struct passwd *me = getpwuid(getuid());
	Bool mine = False;

	wfree(path);
	if (pl && WMIsPLDictionary(pl) && me) {
		key = WMCreatePLString("AutomaticLoginEnable");
		on = WMGetFromPLDictionary(pl, key);
		WMReleasePropList(key);
		key = WMCreatePLString("AutomaticLogin");
		who = WMGetFromPLDictionary(pl, key);
		WMReleasePropList(key);
		mine = on && WMIsPLString(on) && strcasecmp(WMGetFromPLString(on), "YES") == 0 && who && WMIsPLString(who) &&
		       strcmp(WMGetFromPLString(who), me->pw_name) == 0;
	}
	if (pl)
		WMReleasePropList(pl);
	return mine;
}

/* the sessions installed, after "the last one used" */
static void fillUserSessions(void)
{
	WMArray *sessions = WMReadDesktopSessions(True, True);
	int i, n = 1;

	for (i = 0; i < WMGetArrayItemCount(sessions) && n < MAX_SESSION_CHOICES; i++) {
		WMDesktopSession *s = WMGetFromArray(sessions, i);

		userSessions[n] = strdup(s->id);
		userSessionTitles[n++] = strdup(s->name);
	}
	userSessions[n] = userSessionTitles[n] = NULL;
	WMFreeDesktopSessions(sessions);
}

static const char *stored(const char *key)
{
	WMPropList *v = dbFor(key) ? WMGetUDObjectForKey(dbFor(key), udKey(key)) : NULL;
	static char *described;

	if (v && WMIsPLString(v))
		return WMGetFromPLString(v);
	if (v == NULL)
		return NULL;
	/* WorkspaceBack and the like: the text of the property list */
	wfree(described);
	described = WMGetPropListDescription(v, False);
	return described;
}

static void setValue(Option *o, const char *value)
{
	free(o->value);
	o->value = strdup(value);
}

static void showFont(Option *o);
static void showDockMain(void);
static void readDefaults(void);
static void saveOne(Option *o);
static void tryOptionChanged(const Option *o);
static void soundOptionChanged(void);
static Option *optionByKey(const char *key);
static int workspacesNow(void);
static Bool isYes(const char *s);

static void loadValues(void)
{
	int i;

	for (i = 0; i < NOPTIONS; i++) {
		const char *v = stored(options[i].key);

		setValue(&options[i], v ? v : options[i].fallback);
		free(options[i].saved);
		options[i].saved = strdup(options[i].value);
	}
	/* the automatic login is the system's: on when it names this person */
	{
		Option *o = optionByKey(AUTOLOGIN_KEY);

		if (o) {
			setValue(o, automaticLoginIsMine() ? "YES" : "NO");
			free(o->saved);
			o->saved = strdup(o->value);
		}
		if ((o = optionByKey(LOGINMONITOR_KEY)) != NULL) {
			setValue(o, systemLoginMonitor());
			free(o->saved);
			o->saved = strdup(o->value);
		}
	}
	/* Window Maker's DbClickFullScreen, while TitleBarDoubleClick is not set */
	if (stored("TitleBarDoubleClick") == NULL && isYes(stored("DbClickFullScreen"))) {
		Option *o = optionByKey("TitleBarDoubleClick");

		if (o) {
			setValue(o, "FullScreen");
			free(o->saved);
			o->saved = strdup(o->value);
		}
	}
	/* not written yet (no compositor since): how many there are */
	if (stored("WorkspaceCount") == NULL && workspacesNow() > 0) {
		Option *o = optionByKey("WorkspaceCount");
		char n[16];

		snprintf(n, sizeof(n), "%d", workspacesNow());
		if (o) {
			setValue(o, n);
			free(o->saved);
			o->saved = strdup(n);
		}
	}
	/* the title bars' and the scroll bars' style not set: they follow InterfaceStyle (modern when unset) */
	{
		static const char *const followers[] = { "TitleBarStyle", "ScrollerStyle", NULL };
		Option *look = optionByKey("InterfaceStyle");
		int k;

		for (k = 0; look && followers[k]; k++) {
			Option *o = optionByKey(followers[k]);

			if (o && stored(followers[k]) == NULL) {
				setValue(o, look->value);
				free(o->saved);
				o->saved = strdup(o->value);
			}
		}
	}
}

static Bool isYes(const char *s)
{
	return s && (strcasecmp(s, "YES") == 0 || strcasecmp(s, "Y") == 0 || strcasecmp(s, "TRUE") == 0 ||
		     strcmp(s, "1") == 0);
}

static int choiceIndex(Option *o)
{
	int i;

	for (i = 0; o->choices[i]; i++)
		if (strcasecmp(o->choices[i], o->value) == 0)
			return i;
	return 0;
}

/* the widgets show the values */
static void refreshKeyList(void);
static void showHotCorners(void);
static void showSliderValue(Option *o);
static void showPaths(void);
static void showKeyboard(void);
static void showTextures(void);
static WMButton *smallButton(WMWidget *parent, const char *text, WMAction *action);
static Option *optionByKey(const char *key);
static void showBack(void);
static void showDisplays(void);
static void fillMonitorChoices(void);
static void showWorkspaceCount(void);
static void showClipBehaviors(void);
static void showIconSizes(void);
static void showSliderValue(Option *o);
static void hotCornersRedraw(void);
static void relayoutHotCorners(void);

static void showOcrLanguages(void);
static void showNotifyApps(void);
static void showNotifyDepends(void);
static void reloadNotifyKindIcons(void);
static void notifyPageGone(void);
static void showShotColor(void);
static void showTitleButtons(void);

static void defaultAppsShown(void);

static void showLookCards(void);

static void showValues(int section)
{
	int i;

	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];

		if (o->section != section || o->widget == NULL)
			continue;
		switch (o->kind) {
		case SWITCH:
			WMSetButtonSelected((WMButton *)o->widget, isYes(o->value));
			break;
		case NOT_SWITCH:
			WMSetButtonSelected((WMButton *)o->widget, !isYes(o->value));
			break;
		case CHOICE:
			WMSetPopUpButtonSelectedItem((WMPopUpButton *)o->widget, choiceIndex(o));
			break;
		case TEXT:
		case NUMBER:
			WMSetTextFieldText((WMTextField *)o->widget, o->value);
			break;
		case FONT:
			showFont(o);
			break;
		case SLIDER:
			showSliderValue(o);
			break;
		default:
			break;
		}
	}
	if (section == S_KEYS)
		refreshKeyList();
	if (section == S_WINDOWS)
		showTitleButtons();
	if (section == S_SCREENSHOTS) {
		showOcrLanguages();
		showShotColor();
	}
	if (section == S_HOTCORNERS)
		showHotCorners();
	if (section == S_PATHS)
		showPaths();
	if (section == S_KEYBOARD)
		showKeyboard();
	if (section == S_TEXTURES)
		showTextures();
	if (section == S_APPEARANCE)
		showBack();
	if (section == S_DISPLAYS)
		showDisplays();
	if (section == S_WORKSPACE)
		showWorkspaceCount();
	if (section == S_DOCK) {
		showClipBehaviors();
		showDockMain();
	}
	if (section == S_ICONS)
		showIconSizes();
	if (section == S_THEMES)
		showLookCards();
	if (section == S_DEFAULTAPPS)
		defaultAppsShown();
	if (section == S_NOTIFICATIONS) {
		showNotifyApps();
		showNotifyDepends();
	}
}

/* when a file was written, in nanoseconds: two writes in the same second both seen */
static long long fileStamp(const struct stat *st)
{
	return (long long)st->st_mtim.tv_sec * 1000000000LL + st->st_mtim.tv_nsec;
}

/*
 * --- the number of workspaces: changed at once ------------------------------------------
 * DynamicWorkspaces and WorkspaceCount are saved as soon as they change (as
 * the Clip's menu does), the compositor applies them at once: the empty
 * workspaces at the end go, workspaces are added or removed. The compositor
 * writes WorkspaceCount when the workspaces change otherwise (its menu, a
 * key): the page follows (watchLiveKeys), and Save leaves both alone.
 */
static Bool liveKey(const char *key)
{
	return strcmp(key, "DynamicWorkspaces") == 0 || strcmp(key, "FixedWorkspaces") == 0 ||
		strcmp(key, "WorkspaceCount") == 0 ||
		/* seen on the screen as they are chosen */
		strcmp(key, "WindowShadow") == 0 || strcmp(key, "TranslucentMenus") == 0;
}

/* how many workspaces the compositor keeps now (WMState), 0 when it does not say */
static int workspacesNow(void)
{
	char *path = wdefaultspathfordomain("WMState");
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *k, *list;
	int n = 0;

	wfree(path);
	if (state && WMIsPLDictionary(state)) {
		k = WMCreatePLString("Workspaces");
		list = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		n = list && WMIsPLArray(list) ? WMGetPropListItemCount(list) : 0;
	}
	if (state)
		WMReleasePropList(state);
	return n;
}

/*
 * WorkspaceCount's row: the workspaces drawn, one square each, the current
 * one filled (libwings' WMCreateWorkspaceGridPixmap); under them Destroy
 * Last, how many, New Workspace, as the workspaces menu has them. Added
 * or removed only without dynamic workspaces (they make and remove them as
 * needed); the compositor removes the last one only when it is empty (as
 * the menu's Destroy Last), the count it writes back shows.
 */
#define COUNT_TILE 64	/* the squares of the workspaces */
#define COUNT_W 40	/* the number between the buttons */

static struct {
	WMLabel *tile;
	WMButton *destroy, *add;
	WMTextField *count;	/* the number: typed in when it is fixed (clicked) */
	Bool editing, hover;
	long long stateSeen;	/* WMState when the drawing was made: the current workspace, the dynamic ones */
	int asked;	/* Destroy Last pushed: the count asked for, to tell when the compositor kept more */
	int pending;	/* the count asked for, shown until WMState has it */
	time_t pendingAt;
	int shown;	/* the count drawn: what the buttons add to or take from */
	time_t askedAt;	/* when: only an answer of the next moments is one */
} wcnt;

/* the current workspace and how many there are, as the compositor keeps them (WMState) */
static void workspaceState(int *current, int *count)
{
	char *path = wdefaultspathfordomain("WMState");
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *k, *v;
	struct stat st;

	*current = 0;
	*count = 0;
	wcnt.stateSeen = path && stat(path, &st) == 0 ? fileStamp(&st) : 0;
	wfree(path);
	if (state && WMIsPLDictionary(state)) {
		k = WMCreatePLString("Workspaces");
		v = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		*count = v && WMIsPLArray(v) ? WMGetPropListItemCount(v) : 0;
		k = WMCreatePLString("Workspace");
		v = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		*current = v && WMIsPLString(v) ? atoi(WMGetFromPLString(v)) : 0;
	}
	if (state)
		WMReleasePropList(state);
}

/* the workspaces drawn alone (libwings: as the Clip's grid draws them), in the color of the page's text */
static void drawWorkspaceTile(int current, int count)
{
	WMColor *c = WMTextColor(wp.scr);
	RColor rc = { 255, 255, 255, 255 };
	WMPixmap *pix;

	if (c) {
		rc.red = (unsigned char)(WMRedComponentOfColor(c) >> 8);
		rc.green = (unsigned char)(WMGreenComponentOfColor(c) >> 8);
		rc.blue = (unsigned char)(WMBlueComponentOfColor(c) >> 8);
		WMReleaseColor(c);
	}
	pix = WMCreateWorkspaceGridPixmap(wp.scr, COUNT_TILE, current >= 0 && current < count ? current : 0, count, &rc);
	if (pix) {
		WMSetLabelImage(wcnt.tile, pix);
		WMReleasePixmap(pix);
	}
}

/*
 * --- the Workspaces Dock on each workspace (ClipBehaviors) ---------------------------------
 * ClipBehaviors = (OnTop, DodgeWindows, ...): the first workspace's first.
 * One not in it (or unknown): AutoRaiseLower, as the compositor does (clip.c). The page
 * shows one workspace at a time (ClipBehaviorWorkspace, the current one at
 * first) and how the Workspaces Dock shows there (ClipBehaviorShown); both
 * are only the page's, never saved.
 */
static Bool pageOnlyKey(const char *key)
{
	return strcmp(key, "ClipBehaviorWorkspace") == 0 || strcmp(key, "ClipBehaviorShown") == 0 ||
		strcmp(key, "IconSizeMonitor") == 0 || strcmp(key, "MonitorIconSizeShown") == 0;
}

/* a value of the page's own: nothing to save or revert */
static void setPageValue(Option *o, const char *value)
{
	setValue(o, value);
	free(o->saved);
	o->saved = strdup(o->value);
}

/*
 * --- the size of the docks' icons on each monitor (MonitorIconSizes) ----------------------
 * MonitorIconSizes = { "Dell U2720Q 123" = 96; }, for every dock on it: by the
 * monitor's identity, as the compositor reads it (dock.c); a monitor not in
 * it has IconSize. The page shows one monitor at a time (IconSizeMonitor)
 * and its size; those rows are only the page's, never saved.
 */
static WMPropList *monitorIconSizes(void)
{
	Option *o = optionByKey("MonitorIconSizes");
	WMPropList *all = o && *o->value ? WMCreatePropListFromDescription(o->value) : NULL;

	if (all && !WMIsPLDictionary(all)) {
		WMReleasePropList(all);
		all = NULL;
	}
	return all;
}

/* the size an entry says, 0: nothing (once it had one for each dock, { Dock = 96; Clip = 64; }: read as dock.c does) */
static int iconSizeIn(WMPropList *entry)
{
	static const char *const docks[2] = { "Dock", "Clip" };
	WMPropList *k, *v = entry;
	int size, i;

	if (entry && WMIsPLDictionary(entry))
		for (i = 0, v = NULL; i < 2 && v == NULL; i++) {
			k = WMCreatePLString(docks[i]);
			v = WMGetFromPLDictionary(entry, k);
			WMReleasePropList(k);
		}
	size = v && WMIsPLString(v) ? atoi(WMGetFromPLString(v)) : 0;
	return size <= 0 ? 0 : size < 24 ? 24 : size > 256 ? 256 : size;
}

/* the size of the monitors without one of their own: the mark on the slider */
static int defaultIconSize(void)
{
	int size = atoi(optionByKey("IconSize")->value);

	return size < 24 ? 24 : size > 256 ? 256 : size;	/* as the compositor reads it */
}

/* the row of the monitor chosen: the size it has, or the default */
static void showIconSizes(void)
{
	Option *mon = optionByKey("IconSizeMonitor"), *shown = optionByKey("MonitorIconSizeShown");
	WMPropList *all, *k;
	int size = 0;
	char text[16];

	if (mon == NULL || shown == NULL)
		return;
	all = monitorIconSizes();
	if (all && *mon->value) {
		k = WMCreatePLString(mon->value);
		size = iconSizeIn(WMGetFromPLDictionary(all, k));
		WMReleasePropList(k);
	}
	if (all)
		WMReleasePropList(all);
	snprintf(text, sizeof(text), "%d", size ? size : defaultIconSize());
	setPageValue(shown, text);
	if (shown->widget) {
		if (*mon->value)
			WMSetSliderDetent((WMSlider *)shown->widget, defaultIconSize());
		else
			WMRemoveSliderDetent((WMSlider *)shown->widget);	/* it is the default that it sets */
	}
	showSliderValue(shown);
}

/*
 * The slider moved: MonitorIconSizes with this monitor's size, or without it
 * on the default. No monitor known (no Waymaker running): the default itself.
 */
static void setIconSize(void)
{
	Option *o = optionByKey("MonitorIconSizes"), *mon = optionByKey("IconSizeMonitor");
	const char *size = optionByKey("MonitorIconSizeShown")->value;
	WMPropList *all, *k, *v;
	char *d;

	if (*mon->value == 0) {
		setValue(optionByKey("IconSize"), size);
		return;
	}
	all = monitorIconSizes();
	if (all == NULL)
		all = WMCreatePLDictionary(NULL, NULL);
	k = WMCreatePLString(mon->value);
	if (atoi(size) != defaultIconSize()) {
		v = WMCreatePLString(size);
		WMPutInPLDictionary(all, k, v);
		WMReleasePropList(v);
	} else {
		WMRemoveFromPLDictionary(all, k);
	}
	WMReleasePropList(k);
	d = WMGetPropListDescription(all, False);
	setValue(o, d);
	wfree(d);
	WMReleasePropList(all);
	showIconSizes();
}

/* ClipBehaviors as the page has it now (saved or not), NULL when not set; released by the caller */
static WMPropList *clipBehaviorList(void)
{
	Option *o = optionByKey("ClipBehaviors");
	WMPropList *list = o && *o->value ? WMCreatePropListFromDescription(o->value) : NULL;

	if (list && !WMIsPLArray(list)) {
		WMReleasePropList(list);
		list = NULL;
	}
	return list;
}

/* how the Workspaces Dock shows on a workspace: one of behaviors[] */
static const char *clipBehaviorOf(int workspace)
{
	WMPropList *list = clipBehaviorList(), *v;
	const char *found = "AutoRaiseLower";
	int i;

	if (list && workspace >= 0 && workspace < WMGetPropListItemCount(list) &&
	    (v = WMGetFromPLArray(list, workspace)) != NULL && WMIsPLString(v))
		for (i = 0; behaviors[i]; i++)
			if (strcasecmp(behaviors[i], WMGetFromPLString(v)) == 0)
				found = behaviors[i];
	if (list)
		WMReleasePropList(list);
	return found;
}

/* chosen for a workspace: ClipBehaviors with it, the ones before it as they show now, the ones after kept */
static void setClipBehaviorOf(int workspace, const char *behavior)
{
	Option *o = optionByKey("ClipBehaviors");
	WMPropList *old = clipBehaviorList(), *list = WMCreatePLArray(NULL), *v;
	char *d;
	int i;

	if (o == NULL || workspace < 0) {
		if (old)
			WMReleasePropList(old);
		WMReleasePropList(list);
		return;
	}
	for (i = 0; i <= workspace; i++) {
		v = WMCreatePLString(i == workspace ? behavior : clipBehaviorOf(i));
		WMAddToPLArray(list, v);
		WMReleasePropList(v);
	}
	for (; old && i < WMGetPropListItemCount(old); i++)
		WMAddToPLArray(list, WMGetFromPLArray(old, i));
	d = WMGetPropListDescription(list, False);
	setValue(o, d);
	wfree(d);
	WMReleasePropList(list);
	if (old)
		WMReleasePropList(old);
}

extern const WMCatalog WPrefsCatalogs[];

/*
 * The name of workspace i as given by default in English or in a language
 * of the catalogs: WMState may keep one written in another language (or by
 * an older Waymaker); it is no name the user gave, so it shows translated.
 */
static Bool isDefaultWorkspaceName(const char *name, int i)
{
	const WMCatalog *c;
	char buf[160];
	int j;

	snprintf(buf, sizeof(buf), "Workspace %d", i + 1);
	if (strcmp(name, buf) == 0)
		return True;
	for (c = WPrefsCatalogs; c->language; c++)
		for (j = 0; j < c->count; j++)
			if (strcmp(c->strings[2 * j], "Workspace %d") == 0) {
				snprintf(buf, sizeof(buf), c->strings[2 * j + 1], i + 1);
				if (strcmp(name, buf) == 0)
					return True;
				break;
			}
	return False;
}

/* the workspaces as WMState has them now: their names in the popup, the current one the first chosen */
static void fillClipWorkspaces(void)
{
	static Bool chosen;	/* the current workspace chosen once, when the page is first shown */
	char *path = wdefaultspathfordomain("WMState");
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL, *list = NULL, *k, *v;
	Option *o = optionByKey("ClipBehaviorWorkspace");
	int i, n = 0, current = 0;

	wfree(path);
	if (state && WMIsPLDictionary(state)) {
		k = WMCreatePLString("Workspaces");
		list = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		n = list && WMIsPLArray(list) ? WMGetPropListItemCount(list) : 0;
		k = WMCreatePLString("Workspace");
		v = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		current = v && WMIsPLString(v) ? atoi(WMGetFromPLString(v)) : 0;
	}
	if (n < 1)
		n = 1;
	if (n > MAX_WORKSPACE_COUNT)
		n = MAX_WORKSPACE_COUNT;
	for (i = 0; clipWorkspaceTitles[i]; i++) {
		free((char *)clipWorkspaceTitles[i]);
		if (i > 0)
			free((char *)clipWorkspaces[i]);
		clipWorkspaceTitles[i] = NULL;
	}
	for (i = 0; i < n; i++) {
		WMPropList *d = list && WMIsPLArray(list) && i < WMGetPropListItemCount(list) ? WMGetFromPLArray(list, i) : NULL;
		const char *name = NULL;
		char title[160], num[16];

		if (d && WMIsPLDictionary(d)) {
			k = WMCreatePLString("Name");
			v = WMGetFromPLDictionary(d, k);
			WMReleasePropList(k);
			name = v && WMIsPLString(v) && *WMGetFromPLString(v) ? WMGetFromPLString(v) : NULL;
		}
		if (name && !isDefaultWorkspaceName(name, i))
			snprintf(title, sizeof(title), "%d: %.140s", i + 1, name);
		else {
			char def[120];

			snprintf(def, sizeof(def), _("Workspace %d"), i + 1);
			snprintf(title, sizeof(title), "%d: %s", i + 1, def);
		}
		snprintf(num, sizeof(num), "%d", i);
		clipWorkspaces[i] = i == 0 ? "0" : strdup(num);
		clipWorkspaceTitles[i] = strdup(title);
	}
	clipWorkspaces[n] = clipWorkspaceTitles[n] = NULL;
	if (state)
		WMReleasePropList(state);
	if (o && (!chosen || atoi(o->value) >= n)) {
		char num[16];

		snprintf(num, sizeof(num), "%d", !chosen && current >= 0 && current < n ? current : 0);
		setValue(o, num);
		free(o->saved);
		o->saved = strdup(num);
		chosen = True;
	}
}

/* the two rows: the workspaces listed again, how the dock shows on the one chosen */
static void showClipBehaviors(void)
{
	Option *ws = optionByKey("ClipBehaviorWorkspace"), *shown = optionByKey("ClipBehaviorShown");
	WMPopUpButton *p;
	int k;

	if (ws == NULL || shown == NULL)
		return;
	fillClipWorkspaces();
	setValue(shown, clipBehaviorOf(atoi(ws->value)));
	free(shown->saved);
	shown->saved = strdup(shown->value);
	if ((p = (WMPopUpButton *)ws->widget) != NULL) {
		while (WMGetPopUpButtonNumberOfItems(p) > 0)
			WMRemovePopUpButtonItem(p, 0);
		for (k = 0; clipWorkspaceTitles[k]; k++)
			WMAddPopUpButtonItem(p, clipWorkspaceTitles[k]);	/* names: not translated */
		WMSetPopUpButtonSelectedItem(p, choiceIndex(ws));
	}
	if (shown->widget)
		WMSetPopUpButtonSelectedItem((WMPopUpButton *)shown->widget, choiceIndex(shown));
}

static Bool countEditable(void);
static void countLook(void);

static void showWorkspaceCount(void)
{
	Option *dyn = optionByKey("DynamicWorkspaces"), *count = optionByKey("WorkspaceCount");
	Option *fixed = optionByKey("FixedWorkspaces");
	int n, now, current;
	char text[16];

	if (dyn == NULL || count == NULL || count->widget == NULL || wcnt.count == NULL)
		return;
	workspaceState(&current, &now);
	/*
	 * As many as the compositor has (WMState), dynamic or not: what the
	 * session shows, no step back to an older count when an option changes.
	 * Only a count just asked for (New Workspace, Destroy Last) shows before
	 * the compositor has it, for the moments it takes to answer.
	 */
	if (wcnt.pending > 0 && (now == wcnt.pending || time(NULL) - wcnt.pendingAt > 3))
		wcnt.pending = 0;
	n = wcnt.pending > 0 ? wcnt.pending : now > 0 ? now : atoi(count->value);
	if (n < 1)
		n = 1;
	wcnt.shown = n;
	snprintf(text, sizeof(text), "%d", n);
	if (!wcnt.editing)
		WMSetTextFieldText(wcnt.count, text);
	countLook();
	drawWorkspaceTile(current, n);
	if (fixed && fixed->widget)	/* dynamic ones are never fixed */
		WMSetButtonEnabled((WMButton *)fixed->widget, !isYes(dyn->value));
	WMSetButtonEnabled(wcnt.destroy, !isYes(dyn->value) && n > 1);
	WMSetButtonEnabled(wcnt.add, !isYes(dyn->value) && n < MAX_WORKSPACE_COUNT);
}

/* WMState written again (another workspace shown, dynamic ones made or gone): drawn again */
static void watchWorkspaceTile(void)
{
	char *path;
	struct stat st;

	if (wcnt.tile == NULL || wp.headless)
		return;
	path = wdefaultspathfordomain("WMState");
	if (path && stat(path, &st) == 0 && fileStamp(&st) != wcnt.stateSeen)
		showWorkspaceCount();
	wfree(path);
}

/* WMState written again (a workspace made, gone, renamed): the Workspaces Dock's list of them follows */
static void watchClipWorkspaces(void)
{
	static long long seen;
	char *path;
	struct stat st;

	if (wp.headless || optionByKey("ClipBehaviorWorkspace")->widget == NULL)
		return;
	path = wdefaultspathfordomain("WMState");
	if (path && stat(path, &st) == 0 && fileStamp(&st) != seen) {
		seen = fileStamp(&st);
		showClipBehaviors();
	}
	wfree(path);
}

/* the compositor answers a change in a moment (the empty dynamic ones gone): drawn then, not 2 s later */
static void workspaceTileSoon(void *data)
{
	(void)data;
	watchWorkspaceTile();
}

static void watchWorkspaceTileSoon(void)
{
	WMAddTimerHandler(400, workspaceTileSoon, NULL);
	WMAddTimerHandler(1200, workspaceTileSoon, NULL);
}

static void saveLive(Option *o);

/* WorkspaceCount asked to be n: saved at once, the compositor adds or removes workspaces */
static void askWorkspaceCount(int n)
{
	Option *o = optionByKey("WorkspaceCount");
	char text[16];

	if (o == NULL || n < 1 || n > MAX_WORKSPACE_COUNT)
		return;
	wcnt.pending = n;
	wcnt.pendingAt = time(NULL);
	wcnt.asked = wcnt.shown > n ? n : 0;	/* fewer: told when the compositor keeps more */
	wcnt.askedAt = time(NULL);
	snprintf(text, sizeof(text), "%d", n);
	setValue(o, text);
	saveLive(o);
	showWorkspaceCount();
	watchWorkspaceTileSoon();
}

static void workspaceCountClicked(WMWidget *w, void *data)
{
	Option *o = optionByKey("WorkspaceCount");

	(void)w;
	askWorkspaceCount((wcnt.shown > 0 ? wcnt.shown : o ? atoi(o->value) : 0) + (int)(intptr_t)data);
}

/*
 * The number between the buttons: without dynamic workspaces, as the
 * buttons, one click on it types a new one in (all of it selected), Return
 * or a click elsewhere sets it, Escape leaves it as it was; either way the
 * field gives the keyboard back. Else it only shows how many there are.
 */
static Bool countEditable(void)
{
	Option *dyn = optionByKey("DynamicWorkspaces");

	return dyn && !isYes(dyn->value);
}

/* on the page's own color; an edge around it under the pointer (it can be typed in), a field while it is */
static void countLook(void)
{
	Bool can = countEditable();
	WMColor *back = wcnt.editing ? WMBaseColor(wp.scr) : WMGrayColor(wp.scr);

	WMSetWidgetBackgroundColor(wcnt.count, back);
	WMReleaseColor(back);
	WMSetTextFieldEditable(wcnt.count, can || wcnt.editing);
	WMSetTextFieldBordered(wcnt.count, wcnt.editing || (wcnt.hover && can));
}

static void countCrossing(WMEvent *event, void *data)
{
	(void)data;
	wcnt.hover = event->type == EnterNotify;
	countLook();
}

/* the field takes the keyboard only while it is being edited (countClicked) */
static Bool countShouldEdit(WMTextFieldDelegate *self, WMTextField *t)
{
	(void)self;
	(void)t;
	return wcnt.editing;
}

/* the keyboard came to it: clicked (countClicked), or reached with Tab */
static void countBeganEditing(WMTextFieldDelegate *self, WMNotification *n)
{
	(void)self;
	(void)n;
	if (!countEditable())
		return;
	wcnt.editing = True;
	countLook();
}

static void countClicked(WMEvent *event, void *data)
{
	char *text;

	(void)data;
	if (event->type != ButtonPress || event->button != Button1 || wcnt.editing || !countEditable())
		return;
	WMSetFocusToWidget(wcnt.count);
	text = WMGetTextFieldText(wcnt.count);
	WMSelectTextFieldRange(wcnt.count, wmkrange(0, text ? (int)strlen(text) : 0));	/* typed over */
	wfree(text);
}

static void countEndedEditing(WMTextFieldDelegate *self, WMNotification *n)
{
	char *text;
	int want;

	(void)self;
	if (!wcnt.editing)
		return;
	wcnt.editing = False;	/* first: the focus given back below ends the editing again, ignored */
	text = WMGetTextFieldText(wcnt.count);
	want = text ? atoi(text) : 0;
	wfree(text);
	if ((intptr_t)WMGetNotificationClientData(n) != WMEscapeTextMovement && want != wcnt.shown)
		askWorkspaceCount(want);	/* out of 1 to the most: as it was */
	WMSetFocusToWidget(wp.win);	/* no cursor left in it: not being edited */
	showWorkspaceCount();
}

static WMTextFieldDelegate countDelegate = {
	NULL, countBeganEditing, NULL, countEndedEditing, countShouldEdit, NULL
};

/* the row's widgets in a box: the drawing over the buttons, the count between them */
/*
 * A column of boxes in a frame: the squares centered, then Destroy Last,
 * how many and New Workspace, the two buttons as wide as the wider text.
 */
static WMWidget *createWorkspaceCount(WMWidget *parent)
{
	WMFrame *frame = WMCreateFrame(parent);
	WMBox *box, *row;
	unsigned bw;

	WMSetFrameRelief(frame, WRFlat);
	box = WMCreateColumnBox(frame);
	WMSetViewExpandsToParent(WMWidgetView(box), 0, 0, 0, 0);
	WMMapWidget(box);
	row = WMCreateRowBox(box);
	WMAddBoxSpace(row, 0, True);
	wcnt.tile = WMCreateLabel(row);
	WMSetLabelImagePosition(wcnt.tile, WIPImageOnly);
	WMSetWidgetPreferredSize(wcnt.tile, COUNT_TILE, COUNT_TILE);	/* the drawing's size */
	WMSetBalloonTextForView(_("The workspaces: one square each, the current one filled."),
				WMWidgetView(wcnt.tile));
	WMAddBoxWidget(row, wcnt.tile, False, False);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(box, row, False, True);

	row = WMCreateRowBox(box);
	wcnt.destroy = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(wcnt.destroy, _("Destroy Last"));
	WMSetButtonAction(wcnt.destroy, workspaceCountClicked, (void *)(intptr_t)-1);
	WMSetBalloonTextForView(_("Removes the last workspace; its windows go to the one before it."),
				WMWidgetView(wcnt.destroy));
	wcnt.count = WMCreateTextField(row);
	WMSetTextFieldAlignment(wcnt.count, WACenter);
	wcnt.editing = wcnt.hover = False;
	countLook();
	WMSetTextFieldDelegate(wcnt.count, &countDelegate);
	WMCreateEventHandler(WMWidgetView(wcnt.count), ButtonPressMask, countClicked, NULL);
	WMCreateEventHandler(WMWidgetView(wcnt.count), EnterWindowMask | LeaveWindowMask, countCrossing, NULL);
	WMSetBalloonTextForView(_("How many workspaces there are; without dynamic ones, click to type another."),
				WMWidgetView(wcnt.count));
	WMSetWidgetPreferredSize(wcnt.count, COUNT_W, 0);
	wcnt.add = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(wcnt.add, _("New Workspace"));
	WMSetButtonAction(wcnt.add, workspaceCountClicked, (void *)(intptr_t)1);
	bw = WMAX(WMGetWidgetPreferredSize(wcnt.destroy).width, WMGetWidgetPreferredSize(wcnt.add).width);
	WMSetWidgetPreferredSize(wcnt.destroy, bw, 0);
	WMSetWidgetPreferredSize(wcnt.add, bw, 0);
	WMAddBoxWidget(row, wcnt.destroy, False, False);
	WMAddBoxWidget(row, wcnt.count, False, False);
	WMAddBoxWidget(row, wcnt.add, False, False);
	WMAddBoxWidget(box, row, False, True);
	return (WMWidget *)frame;
}

static void saveLive(Option *o)
{
	WMPropList *v;

	if (wp.headless || wp.db == NULL)
		return;
	WMSynchronizeUserDefaults(wp.db);	/* what the compositor wrote since */
	v = WMCreatePLString(o->value);
	WMSetUDObjectForKey(wp.db, v, o->key);
	WMReleasePropList(v);
	WMSaveUserDefaults(wp.db);
	free(o->saved);
	o->saved = strdup(o->value);
}

static RImage *sectionImage(const char *file, int size);

/* a picture of what a dialog does (icons/: the page's sign and the action on it), in the colors of the theme */
static WMPixmap *actionPixmap(const char *file)
{
	RImage *img = sectionImage(file, WMPanelIconSize);
	WMPixmap *pix = img ? WMCreatePixmapFromRImage(wp.scr, img, 0) : NULL;

	WMSetPixmapOutlined(pix, True);

	if (img)
		RReleaseImage(img);
	return pix;
}

static WMAlertPanel *actionIcon(WMAlertPanel *panel, const char *file)
{
	WMPixmap *pix = panel ? actionPixmap(file) : NULL;

	if (pix) {
		WMSetLabelImage(panel->iLbl, pix);
		WMReleasePixmap(pix);
	}
	return panel;
}

static void keptDone(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)result;
	(void)data;
}

/*
 * Destroy Last pushed and the compositor kept the workspace: icons stuck to
 * the Workspaces Dock are on it (their places on its grid are its own).
 * Said, rather than the count going back without a word.
 */
static void workspaceCountKept(void)
{
	Option *o = optionByKey("WorkspaceCount");

	if (wcnt.asked <= 0 || o == NULL || strcmp(o->value, o->saved) != 0)
		return;
	if (workspacesNow() == wcnt.asked || time(NULL) - wcnt.askedAt > 5) {
		wcnt.asked = 0;	/* done as asked, or too long ago to be the answer */
		return;
	}
	if (atoi(o->value) > wcnt.asked)
		actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("The workspace stays"),
				 _("The last workspace has icons stuck to the Workspaces Dock. Move them to another workspace or "
				   "take them off, then destroy it."), _("OK"), NULL, NULL, keptDone, NULL), "workspaces-alert.svg");
	if (atoi(o->value) != wcnt.asked)
		wcnt.asked = 0;
}

/*
 * The preferences changed on the disk (the Clip's menu, the Dock's, the
 * compositor): what is not being edited here shows as it is now.
 */
static void defaultsChanged(void *observer, WMNotification *n)
{
	Bool changed[S_COUNT] = { False };
	int i;

	(void)observer;
	(void)n;
	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];
		const char *v;

		if (liveKey(o->key) || pageOnlyKey(o->key) || isSystemLoginKey(o->key) ||
		    strcmp(o->value, o->saved) != 0 || (v = stored(o->key)) == NULL || strcmp(v, o->value) == 0)
			continue;
		setValue(o, v);
		free(o->saved);
		o->saved = strdup(v);
		changed[o->section] = True;
	}
	for (i = 0; i < S_COUNT; i++)
		if (changed[i] && wp.panels[i])
			showValues(i);
}

static void readDefaults(void);
static void dockAppsStateChanged(const char *name);

static void defaultsFolderChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)what;
	(void)data;
	readDefaults();
	dockAppsStateChanged(name);	/* the docks written: Dockapps shows what they keep */
}

static char *defaultsPath(void);

static void watchDefaults(void)
{
	char *path = defaultsPath(), *slash = path ? strrchr(path, '/') : NULL;

	WMAddNotificationObserver(defaultsChanged, NULL, WMUserDefaultsDidChangeNotification, NULL);
	if (slash) {
		*slash = 0;
		WMWatchFolder(path, defaultsFolderChanged, NULL);
	}
	free(path);
}

/* the compositor changed them (its menus, the Clip's Dynamic Workspaces): shown, unless being edited here */
static void watchLiveKeys(void)
{
	int i;
	Bool changed = False;

	if (wp.headless || wp.db == NULL)
		return;
	WMSynchronizeUserDefaults(wp.db);
	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];
		const char *v;

		if (!liveKey(o->key) || (v = stored(o->key)) == NULL || strcmp(v, o->value) == 0 ||
		    strcmp(o->value, o->saved) != 0)
			continue;
		setValue(o, v);
		free(o->saved);
		o->saved = strdup(v);
		changed = True;
	}
	if (changed)
		showValues(S_WORKSPACE);
	workspaceCountKept();
}

/* --- the sections --------------------------------------------------------------- */

static void switchChanged(WMWidget *w, void *data)
{
	Option *o = data;

	Bool on = WMGetButtonSelected((WMButton *)w) != 0;

	setValue(o, (o->kind == NOT_SWITCH ? !on : on) ? "YES" : "NO");
	tryOptionChanged(o);
	if (strcmp(o->key, "DynamicWorkspaces") == 0 && !isYes(o->value) && workspacesNow() > 0) {
		/* no more dynamic ones: the count is what there is now, not the one chosen before */
		Option *count = optionByKey("WorkspaceCount");
		char n[16];

		snprintf(n, sizeof(n), "%d", workspacesNow());
		if (count) {
			setValue(count, n);
			free(count->saved);
			count->saved = strdup(n);
		}
	}
	if (liveKey(o->key)) {
		saveLive(o);
		showWorkspaceCount();
		watchWorkspaceTileSoon();
	}
	if (o->section == S_HOTCORNERS)
		hotCornersRedraw();	/* on or off: the corners drawn so */
	if (o->section == S_SOUND)
		soundOptionChanged();	/* over-amplification: how far the sliders go */
	if (o->section == S_NOTIFICATIONS)
		showNotifyDepends();
}

static void markConflicts(void);
static void showConflict(void);

static void choiceChanged(WMWidget *w, void *data)
{
	Option *o = data;
	int i = WMGetPopUpButtonSelectedItem((WMPopUpButton *)w);

	if (i >= 0)
		setValue(o, o->choices[i]);
	if (strcmp(o->key, "ClipBehaviorShown") == 0)
		setClipBehaviorOf(atoi(optionByKey("ClipBehaviorWorkspace")->value), o->value);
	if (pageOnlyKey(o->key)) {
		free(o->saved);
		o->saved = strdup(o->value);	/* the page's own: nothing to save or revert */
	}
	if (strcmp(o->key, "ClipBehaviorWorkspace") == 0)
		showClipBehaviors();
	if (strcmp(o->key, "IconSizeMonitor") == 0)
		showIconSizes();
	if (strcmp(o->key, "TitleBarStyle") == 0 || strcmp(o->key, "TitleBarButtonSize") == 0 ||
	    strcmp(o->key, "TitleJustify") == 0)
		showTitleButtons();
	if (strcmp(o->key, "ModifierKey") == 0) {
		markConflicts();	/* Mod+1 and Super+1 are one key, or two */
		showConflict();
	}
	tryOptionChanged(o);
	if (liveKey(o->key))
		saveLive(o);
}

/* --- fonts: a button showing the font in itself, the font panel to choose another --- */

/* what the compositor uses when the key is empty (the window titles: the theme's) */
static const char *fontDefault(const char *key)
{
	if (strcmp(key, "SystemFont") == 0)
		return "Waymaker Sans:pixelsize=12";
	if (strcmp(key, "WMShot.TextFont") == 0)
		return "Sans:bold:pixelsize=20";	/* wmshot's texts: the bold system font */
	if (strcmp(key, "BoldSystemFont") == 0)
		return "Waymaker Sans:bold:pixelsize=12";
	if (strcmp(key, "MonospaceFont") == 0)
		return "Waymaker Mono:pixelsize=15";
	if (strcmp(key, "MenuTitleFont") == 0 || strcmp(key, "RootMenuTitleFont") == 0)
		return "Sans:bold:pixelsize=15";
	if (strcmp(key, "MenuTextFont") == 0 || strcmp(key, "RootMenuTextFont") == 0)
		return "Sans:pixelsize=15";
	if (strcmp(key, "LargeDisplayFont") == 0)
		return "Sans:bold:pixelsize=28";
	if (strcmp(key, "SwitchPanelFont") == 0)
		return "Sans:bold:pixelsize=15";
	if (strcmp(key, "WorkspaceMapFont") == 0)
		return "Sans:bold:pixelsize=13";
	if (strcmp(key, "GeometryDisplayFont") == 0)
		return "Sans:bold:pixelsize=14";
	if (strcmp(key, "ClipTitleFont") == 0)
		return "Sans:bold:pixelsize=10";
	return NULL;
}

/* "Sans:bold:pixelsize=15" as people say it: "Sans Bold 15" */
static void fontTitle(const char *name, char *out, size_t size)
{
	const char *colon = strchr(name, ':'), *p;
	size_t n = colon ? (size_t)(colon - name) : strlen(name);
	char style[64] = "", px[16] = "";

	for (p = colon; p && *p; p = strchr(p + 1, ':')) {
		const char *f = p + 1, *end = strchr(f, ':');
		size_t len = end ? (size_t)(end - f) : strlen(f);

		if (len > 10 && strncasecmp(f, "pixelsize=", 10) == 0)
			snprintf(px, sizeof(px), " %.*s", (int)(len - 10), f + 10);
		else if (len > 5 && strncasecmp(f, "size=", 5) == 0)
			snprintf(px, sizeof(px), " %.*spt", (int)(len - 5), f + 5);
		else if (len > 6 && strncasecmp(f, "style=", 6) == 0)
			snprintf(style + strlen(style), sizeof(style) - strlen(style), " %.*s", (int)(len - 6), f + 6);
		else if (len > 0 && len < 20 && memchr(f, '=', len) == NULL) {
			size_t at = strlen(style);

			snprintf(style + at, sizeof(style) - at, " %.*s", (int)len, f);
			if (style[at + 1] >= 'a' && style[at + 1] <= 'z')
				style[at + 1] = (char)(style[at + 1] - 'a' + 'A');	/* bold: Bold */
		}
	}
	snprintf(out, size, "%.*s%s%s", (int)n, name, style, px);
}

/* the button says the font, written in it */
static void showFont(Option *o)
{
	const char *name = o->value && *o->value ? o->value : fontDefault(o->key);
	char title[160];
	WMFont *font = NULL;
	int cap = 18;

	if (o->widget == NULL)
		return;
	if (name) {
		fontTitle(name, title, sizeof(title));
		font = WMCreateFont(wp.scr, name);
	} else {
		snprintf(title, sizeof(title), "%s", _("Theme font"));
	}
	WMSetButtonText((WMButton *)o->widget, title);
	/* a large font written smaller: the button stays as tall, its text says the size; on
	 * Screenshots as tall as the other controls (the system font's size) */
	if (o->section == S_SCREENSHOTS) {
		WMFont *sys = WMDefaultSystemFont(wp.scr);

		cap = sys ? (int)WMFontPixelSize(sys) : cap;
		if (sys)
			WMReleaseFont(sys);
	}
	if (font && (int)WMFontPixelSize(font) > cap) {
		WMFont *small = WMCopyFontWithSize(wp.scr, font, (unsigned)cap);

		if (small) {
			WMReleaseFont(font);
			font = small;
		}
	}
	if (font == NULL)
		font = WMDefaultSystemFont(wp.scr);
	WMSetButtonFont((WMButton *)o->widget, font);
	WMReleaseFont(font);
}

/* Set (or a double click in its lists) takes the font and closes the panel */
static WMFontPanel *fontPanel;

static void fontChosen(void *self, void *data)
{
	Option *o = data;
	char *name = WMGetFontPanelFontName(fontPanel);

	(void)self;
	if (name && *name) {
		setValue(o, name);
		showFont(o);
	}
	free(name);
	WMHideFontPanel(fontPanel);	/* chosen: the panel goes */
}

static void fontClicked(WMWidget *self, void *data)
{
	Option *o = data;
	const char *name = o->value && *o->value ? o->value : fontDefault(o->key);

	(void)self;
	if (fontPanel == NULL)
		fontPanel = WMGetFontPanel(wp.scr);
	if (fontPanel == NULL)
		return;
	WMSetFontPanelFont(fontPanel, name ? name : "Sans:bold:pixelsize=13");
	WMSetFontPanelAction(fontPanel, fontChosen, o);	/* Set in the panel: this option */
	WMShowFontPanel(fontPanel);
}

static void fontDefaultClicked(WMWidget *self, void *data)
{
	Option *o = data;

	(void)self;
	setValue(o, "");
	showFont(o);
}

static void textChanged(void *observer, WMNotification *n)
{
	Option *o = observer;
	char *text = WMGetTextFieldText((WMTextField *)WMGetNotificationObject(n));

	setValue(o, text ? text : "");
	free(text);
}

/* --- sliders: the numbers of the preferences, their value shown beside ------------------------ */

static const struct {
	const char *key;
	int min, max, step;
	int scale;	/* the value written is the slider's divided by it (MouseSpeed: 0.0 to 4.0) */
	const char *unit;
} sliderSpecs[] = {
	{ "WMShot.JpegQuality", 1, 100, 1, 1, "" },
	{ "WMShot.LineSize", 1, 50, 1, 1, "px" },
	{ "WMShot.TextSize", 10, 50, 1, 1, "px" },
	{ "WMShot.Transparency", 5, 95, 5, 1, "%" },
	{ "WMShot.CaretBlinkTime", 200, 1500, 10, 1, "ms" },
	{ "WindowListEntryLength", 10, 120, 5, 1, N_("characters") },
	{ "DockRevealDelay", 0, 2000, 50, 1, "ms" },
	{ "DockHideDelay", 0, 2000, 50, 1, "ms" },
	{ "DockMarkGlow", 0, 100, 5, 1, "%" },
	{ "MonitorIconSizeShown", 24, 256, 8, 1, N_("pixels") },
	{ "DoubleClickTime", 100, 1000, 25, 1, "ms" },
	{ "MouseSpeed", 0, 40, 1, 10, "" },
	{ "ShakeCursorSize", 15, 60, 5, 10, "" },
	{ "ShakeCursorStrokes", 25, 80, 5, 10, "" },
	{ "TouchpadSpeed", 0, 40, 1, 10, "" },
	{ "KeyboardRepeatDelay", 100, 1500, 25, 1, "ms" },
	{ "KeyboardRepeatRate", 5, 80, 1, 1, N_("a second") },
	{ "NotificationTimeout", 2000, 30000, 500, 1, "ms" },
	{ "BatteryLowLevel", 5, 30, 1, 1, "%" },
	{ "BatteryCriticalLevel", 2, 15, 1, 1, "%" },
};

/* the labels of the sliders' values, beside them */
static struct {
	const void *option;
	WMLabel *label;
} sliderValues[32];
static int nsliderValues;

static WMLabel *sliderValueLabel(const void *o)
{
	int i;

	for (i = 0; i < nsliderValues; i++)
		if (sliderValues[i].option == o)
			return sliderValues[i].label;
	return NULL;
}

static int sliderSpec(const char *key)
{
	int i;

	for (i = 0; i < (int)(sizeof(sliderSpecs) / sizeof(sliderSpecs[0])); i++)
		if (strcmp(sliderSpecs[i].key, key) == 0)
			return i;
	return -1;
}

/* the value as the slider shows it, and as it is written */
static void showSliderValue(Option *o)
{
	int s = sliderSpec(o->key), v;
	char text[48];

	if (s < 0 || o->widget == NULL)
		return;
	v = (int)(atof(o->value) * sliderSpecs[s].scale + 0.5);
	/* DockMarkGlow's names before it was a slider, as the compositor reads them */
	if (strcmp(o->key, "DockMarkGlow") == 0 && (o->value[0] < '0' || o->value[0] > '9'))
		v = strcasecmp(o->value, "None") == 0 ? 0 : strcasecmp(o->value, "Soft") == 0 ? 25 :
		    strcasecmp(o->value, "Strong") == 0 ? 75 : 50;
	WMSetSliderValue((WMSlider *)o->widget, v);
	if (sliderSpecs[s].scale > 1)
		snprintf(text, sizeof(text), "%.1f", (double)v / sliderSpecs[s].scale);
	else
		snprintf(text, sizeof(text), "%d %s", v, _(sliderSpecs[s].unit));
	if (sliderValueLabel(o))
		WMSetLabelText(sliderValueLabel(o), text);
}

static void sliderChanged(WMWidget *w, void *data)
{
	Option *o = data;
	int s = sliderSpec(o->key), v = WMGetSliderValue((WMSlider *)w);
	char text[32];

	if (s < 0)
		return;
	/* on its steps (the default size may be between two) */
	if (strcmp(o->key, "MonitorIconSizeShown") != 0 || v != defaultIconSize())
		v = sliderSpecs[s].min + ((v - sliderSpecs[s].min + sliderSpecs[s].step / 2) / sliderSpecs[s].step) *
			sliderSpecs[s].step;
	if (sliderSpecs[s].scale > 1)
		snprintf(text, sizeof(text), "%.1f", (double)v / sliderSpecs[s].scale);
	else
		snprintf(text, sizeof(text), "%d", v);
	setValue(o, text);
	showSliderValue(o);
	if (strcmp(o->key, "MonitorIconSizeShown") == 0)
		setIconSize();
}

static void numberChanged(void *observer, WMNotification *n)
{
	Option *o = observer;
	char *text = WMGetTextFieldText((WMTextField *)WMGetNotificationObject(n));

	if (text && atoi(text) > 0) {
		char buf[16];

		snprintf(buf, sizeof(buf), "%d", atoi(text));
		setValue(o, buf);
	}
	free(text);
}

/*
 * An option for what this computer has not: over-amplification without a
 * sound server's pactl, suspending on battery without a battery, the power
 * saver without a power profiles service, the lid without one.
 */
static WMPropList *readDisplaysState(int *connectors);

static Bool optionHidden(const Option *o)
{
	static int battery = -1, profiles = -1, pactl = -1, lid = -1, disk = -1, connectors = -2;

	if (battery < 0) {
		battery = WMHasBattery();
		lid = WMHasLid();
		profiles = WMHasPowerProfiles();
		pactl = WMHasSoundServerClient();
		disk = WMHasWritableDisk();
	}
	if (strcmp(o->key, "AllowVolumeAbove100") == 0)
		return !pactl;
	if (strcmp(o->key, "BatteryLowLevel") == 0 || strcmp(o->key, "BatteryCriticalLevel") == 0 ||
	    strcmp(o->key, "NotifyPower") == 0)
		return !battery;
	/* the notifications of what this computer has: its network (NetworkManager's), Bluetooth, room for
	 * another monitor (more than one display connector, as the compositor counts them), a disk to fill */
	if (strcmp(o->key, "NotifyMonitors") == 0) {
		if (connectors == -2) {
			WMPropList *monitors = readDisplaysState(&connectors);

			if (monitors)
				WMReleasePropList(monitors);
		}
		return connectors >= 0 && connectors <= 1;
	}
	if (strcmp(o->key, "NotifyDisks") == 0)
		return !disk;
	if (strcmp(o->key, "NotifyNetwork") == 0)
		return sectionHidden[S_NETWORK] && sectionHidden[S_WIRED] && sectionHidden[S_VPN];
	if (strcmp(o->key, "NotifyBluetooth") == 0)
		return sectionHidden[S_BLUETOOTH];
	if (strcmp(o->key, "AutoSuspendOnBattery") == 0)
		return !battery;
	if (strcmp(o->key, "PowerSaverOnLowBattery") == 0)
		return !battery || !profiles;
	if (strcmp(o->key, "LidCloseAction") == 0)
		return !lid;
	return False;
}

/* --- the screenshots: the folder chosen in the file panel, the languages read checked in a list --- */

static WMButton *shotFolderButton;	/* Choose... beside WMShot.SaveDirectory */

static void chooseShotFolder(WMWidget *w, void *data)
{
	Option *o = data;
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);
	char *start = NULL;

	(void)w;
	if (panel == NULL)
		return;
	if (*o->value)
		start = o->value[0] == '~' ? wstrprintf("%s%s", getenv("HOME") ? getenv("HOME") : "", o->value + 1) :
					     wstrdup(o->value);
	WMSetFilePanelCanChooseDirectories(panel, True);
	WMSetFilePanelCanChooseFiles(panel, False);
	WMSetFilePanelOKButtonText(panel, _("Select"));
	if (WMRunModalFilePanelForDirectory(panel, wp.win, start ? start : getenv("HOME"), _("Screenshots Folder"),
					    NULL)) {
		char *f = WMGetFilePanelFileName(panel);

		if (f && *f) {
			setValue(o, f);
			WMSetTextFieldText((WMTextField *)o->widget, f);
		}
		free(f);
	}
	/* the panel is shared: as the other pages expect it */
	WMSetFilePanelCanChooseDirectories(panel, False);
	WMSetFilePanelCanChooseFiles(panel, True);
	WMSetFilePanelOKButtonText(panel, NULL);
	wfree(start);
}

/* the editor's own color (CustomColor: #rrggbb) in a color well: a click opens the color panel */
static WMColorWell *shotColorWell;
static WMBox *shotColorBox;	/* the well at the left of the page's column, a spring after it */
static Option *shotColorOption;

static void showShotColor(void)
{
	WMColor *c;

	if (shotColorWell == NULL || shotColorOption == NULL)
		return;
	c = WMCreateNamedColor(wp.scr, *shotColorOption->value ? shotColorOption->value : shotColorOption->fallback,
			       True);
	if (c == NULL)
		c = WMCreateNamedColor(wp.scr, shotColorOption->fallback, True);
	if (c) {
		WMSetColorWellColor(shotColorWell, c);
		WMReleaseColor(c);
	}
}

static void shotColorChanged(WMWidget *w, void *data)
{
	char *color;

	(void)w;
	(void)data;
	if (shotColorOption == NULL || WMGetColorWellColor(shotColorWell) == NULL)
		return;
	color = WMGetColorRGBDescription(WMGetColorWellColor(shotColorWell));
	if (color && *color)
		setValue(shotColorOption, color);
	wfree(color);
}

/*
 * The buttons of the title bar (TitleBarButtons: "close:minimize,maximize",
 * those at the left of the colon, then those at the right): a title bar
 * drawn as the windows have it, in the style chosen (TitleBarStyle); a
 * button held and dragged goes where the pointer is, at the left of the
 * title or at its right, among the others.
 */
#define TB_MARGIN 10	/* around the window drawn */
#define TB_BODY 22	/* the window under its title bar */

static struct {
	WMWidget *area;
	Option *option;
	int dragging;	/* the WMDecoButton* held, WMDecoButtonNone */
	int hover;	/* the one under the pointer: its symbol shows (modern), as on the windows */
} tb;

static const char *tbName(int kind)
{
	return kind == WMDecoButtonClose ? "close" : kind == WMDecoButtonMiniaturize ? "minimize" : "maximize";
}

/* the buttons of a value, each side left to right */
static void tbParse(const char *spec, int left[3], int *nl, int right[3], int *nr)
{
	int side = 0, k;
	const char *s = spec;

	*nl = *nr = 0;
	while (*s) {
		size_t len = strcspn(s, ",:");

		k = len == 5 && strncmp(s, "close", 5) == 0 ? WMDecoButtonClose :
			(len == 8 && strncmp(s, "minimize", 8) == 0) || (len == 11 && strncmp(s, "miniaturize", 11) == 0) ?
			WMDecoButtonMiniaturize :
			(len == 8 && strncmp(s, "maximize", 8) == 0) || (len == 4 && strncmp(s, "zoom", 4) == 0) ?
			WMDecoButtonMaximize : WMDecoButtonNone;
		if (k != WMDecoButtonNone) {
			int i, dup = 0;

			for (i = 0; i < *nl; i++)
				dup |= left[i] == k;
			for (i = 0; i < *nr; i++)
				dup |= right[i] == k;
			if (!dup && side == 0 && *nl < 3)
				left[(*nl)++] = k;
			else if (!dup && side == 1 && *nr < 3)
				right[(*nr)++] = k;
		}
		s += len;
		if (*s == ':')
			side = 1;
		if (*s)
			s++;
	}
}

static void tbFormat(char *buf, size_t size, const int left[3], int nl, const int right[3], int nr)
{
	int i;

	buf[0] = 0;
	for (i = 0; i < nl; i++)
		snprintf(buf + strlen(buf), size - strlen(buf), "%s%s", i ? "," : "", tbName(left[i]));
	snprintf(buf + strlen(buf), size - strlen(buf), ":");
	for (i = 0; i < nr; i++)
		snprintf(buf + strlen(buf), size - strlen(buf), "%s%s", i ? "," : "", tbName(right[i]));
}

static const char *tbStyle(void)
{
	Option *o = optionByKey("TitleBarStyle");

	return o ? o->value : "classic";
}

static int tbSize(void)
{
	Option *o = optionByKey("TitleBarButtonSize");

	return o ? atoi(o->value) : 0;
}

static const char *tbJustify(void)
{
	Option *o = optionByKey("TitleJustify");

	return o ? o->value : NULL;
}

/* the title bar drawn: where it is in the area, and how it is */
static void tbDecoration(WMDecoration *d, int *bx, int *by)
{
	WMSize size = WMGetViewSize(WMWidgetView(tb.area));

	memset(d, 0, sizeof(*d));
	d->title = _("Window Title");
	d->width = (unsigned)WMAX(60, (int)size.width - 2 * TB_MARGIN);
	d->focused = True;
	d->hoverButton = tb.dragging != WMDecoButtonNone ? tb.dragging : tb.hover;
	d->hover = d->hoverButton != WMDecoButtonNone;
	d->pressed = tb.dragging;
	*bx = TB_MARGIN;
	*by = TB_MARGIN;
}

static int tbHeight(void)
{
	return 2 * TB_MARGIN + WMDecorationTitleHeight(wp.scr) + TB_BODY;
}

static void paintTitleButtons(WMView *view, WMPainter *p, void *data)
{
	WMDecoration d;
	int bx, by, th = WMDecorationTitleHeight(wp.scr);
	/* the soft look rounds the corners of the bar: the window and its line follow them */
	int r = WMIN(WMInterfaceCornerRadius(wp.scr, WICWindow), th);
	WMColor *body, *line;

	(void)view;
	(void)data;
	if (tb.option == NULL)
		return;
	tbDecoration(&d, &bx, &by);
	/* the window under it, with a line around */
	body = WMBaseColor(wp.scr);
	line = WMSeparatorColor(wp.scr);
	if (r > 0) {
		WMPainterPushClip(p, bx, by + th, d.width, TB_BODY);
		WMPaintRoundRect(p, body, bx, by, d.width, th + TB_BODY, r);
		WMPainterPopClip(p);
		WMPaintRoundRectOutline(p, line, bx - 1, by - 1, d.width + 2, th + TB_BODY + 2, r + 1, 1);
	} else {
		WMPaintFillRect(p, body, bx, by + th, d.width, TB_BODY);
		WMPaintRect(p, line, bx - 1, by - 1, d.width + 2, (unsigned)(th + TB_BODY + 2));
	}
	WMReleaseColor(body);
	WMReleaseColor(line);
	WMPaintDecorationTitlePreview(wp.scr, p, bx, by, &d, tbStyle(), tb.option->value, tbSize(), tbJustify());
}

/* the button dragged to where the pointer is: at the left half of the bar among those at the left, else at the right */
static void tbDragTo(int px)
{
	WMDecoration d;
	int bx, by, left[3], right[3], nl, nr, i, j, at, w;
	double size, gap, pad, step, start;
	char value[64];

	tbDecoration(&d, &bx, &by);
	w = (int)d.width;
	px -= bx;
	tbParse(tb.option->value, left, &nl, right, &nr);
	for (i = j = 0; i < nl; i++)
		if (left[i] != tb.dragging)
			left[j++] = left[i];
	nl = j;
	for (i = j = 0; i < nr; i++)
		if (right[i] != tb.dragging)
			right[j++] = right[i];
	nr = j;
	WMDecorationButtonMetrics(wp.scr, tbStyle(), tbSize(), &size, &gap, &pad);
	step = size + gap;
	if (px < w / 2) {
		start = pad;
		at = (int)floor((px - start - size / 2) / step + 0.5);
		at = at < 0 ? 0 : at > nl ? nl : at;
		memmove(left + at + 1, left + at, sizeof(int) * (size_t)(nl - at));
		left[at] = tb.dragging;
		nl++;
	} else {
		start = w - pad - (nr + 1) * size - nr * gap;	/* where the row starts with it in */
		at = (int)floor((px - start - size / 2) / step + 0.5);
		at = at < 0 ? 0 : at > nr ? nr : at;
		memmove(right + at + 1, right + at, sizeof(int) * (size_t)(nr - at));
		right[at] = tb.dragging;
		nr++;
	}
	tbFormat(value, sizeof(value), left, nl, right, nr);
	if (strcmp(value, tb.option->value) != 0) {
		setValue(tb.option, value);
		WMRedisplayWidget(tb.area);
	}
}

static void titleButtonsEvent(WMEvent *event, void *data)
{
	WMDecoration d;
	int bx, by;

	(void)data;
	if (tb.option == NULL)
		return;
	switch (event->type) {
	case ButtonPress:
		if (event->button != 1)
			return;
		tbDecoration(&d, &bx, &by);
		d.pressed = WMDecoButtonNone;
		tb.dragging = WMDecorationButtonAtPreview(wp.scr, &d, tbStyle(), tb.option->value, tbSize(),
							  event->x - bx, event->y - by);
		if (tb.dragging != WMDecoButtonNone)
			WMRedisplayWidget(tb.area);
		break;
	case MotionNotify:
		if (tb.dragging != WMDecoButtonNone) {
			tbDragTo(event->x);
			break;
		}
		tbDecoration(&d, &bx, &by);
		d.hoverButton = WMDecorationButtonAtPreview(wp.scr, &d, tbStyle(), tb.option->value, tbSize(),
							    event->x - bx, event->y - by);
		if (d.hoverButton != tb.hover) {
			tb.hover = d.hoverButton;
			WMRedisplayWidget(tb.area);
		}
		break;
	case LeaveNotify:
		if (tb.hover != WMDecoButtonNone && tb.dragging == WMDecoButtonNone) {
			tb.hover = WMDecoButtonNone;
			WMRedisplayWidget(tb.area);
		}
		break;
	case ButtonRelease:
		if (event->button != 1 || tb.dragging == WMDecoButtonNone)
			return;
		tb.dragging = WMDecoButtonNone;
		WMRedisplayWidget(tb.area);
		break;
	default:
		break;
	}
}

static void relayout(void);
static Bool titleSizeShown(void);

static void showTitleButtons(void)
{
	if (tb.area)
		WMRedisplayWidget(tb.area);
	if (wp.pw > 0 && !titleSizeShown())
		relayout();	/* the size of the round buttons shown or hidden with the style */
}

/*
 * tesseract's languages (OcrLanguages: eng+por...): those installed (its
 * tessdata), else the common ones, and those already chosen; a click checks
 * or unchecks one. Written in the list's order, joined by '+'.
 */
static const struct {
	const char *code, *name;
} ocrNames[] = {
	{ "eng", N_("English") }, { "por", N_("Portuguese") }, { "spa", N_("Spanish") }, { "fra", N_("French") },
	{ "deu", N_("German") }, { "ita", N_("Italian") }, { "nld", N_("Dutch") }, { "pol", N_("Polish") },
	{ "rus", N_("Russian") }, { "ukr", N_("Ukrainian") }, { "tur", N_("Turkish") }, { "ell", N_("Greek") },
	{ "heb", N_("Hebrew") }, { "ara", N_("Arabic") }, { "hin", N_("Hindi") }, { "jpn", N_("Japanese") },
	{ "kor", N_("Korean") }, { "chi_sim", N_("Chinese (simplified)") }, { "chi_tra", N_("Chinese (traditional)") },
	{ "osd", N_("Orientation and script") }, { "equ", N_("Math equations") },
};

#define OCR_MAX 160

static struct {
	WMList *list;
	char *codes[OCR_MAX];
	Bool checked[OCR_MAX];
	int n;
	Option *option;
} ocr;

static const char *ocrName(const char *code)
{
	size_t i;

	for (i = 0; i < sizeof(ocrNames) / sizeof(ocrNames[0]); i++)
		if (strcmp(ocrNames[i].code, code) == 0)
			return _(ocrNames[i].name);
	return NULL;
}

static int ocrIndex(const char *code)
{
	int i;

	for (i = 0; i < ocr.n; i++)
		if (strcmp(ocr.codes[i], code) == 0)
			return i;
	return -1;
}

static void ocrAdd(const char *code)
{
	if (*code && ocrIndex(code) < 0 && ocr.n < OCR_MAX)
		ocr.codes[ocr.n++] = wstrdup(code);
}

static int ocrCompare(const void *a, const void *b)
{
	const char *ca = *(char *const *)a, *cb = *(char *const *)b;
	const char *na = ocrName(ca), *nb = ocrName(cb);

	return strcoll(na ? na : ca, nb ? nb : cb);
}

/* the .traineddata files of the folders tesseract looks in */
static void ocrInstalled(void)
{
	const char *dirs[] = { getenv("TESSDATA_PREFIX"), "/usr/share/tessdata", "/usr/local/share/tessdata",
			       "/usr/share/tesseract-ocr/5/tessdata", "/usr/share/tesseract-ocr/4.00/tessdata", NULL };
	int d;

	for (d = 0; d < (int)(sizeof(dirs) / sizeof(dirs[0])); d++) {
		DIR *dir;
		struct dirent *e;

		if (dirs[d] == NULL || (dir = opendir(dirs[d])) == NULL)
			continue;
		while ((e = readdir(dir)) != NULL) {
			size_t n = strlen(e->d_name), ext = strlen(".traineddata");
			char code[64];

			if (n <= ext || n - ext >= sizeof(code) || strcmp(e->d_name + n - ext, ".traineddata") != 0)
				continue;
			snprintf(code, sizeof(code), "%.*s", (int)(n - ext), e->d_name);
			ocrAdd(code);
		}
		closedir(dir);
	}
}

static void ocrRowText(int i)
{
	WMListItem *item = WMGetListItem(ocr.list, i);
	const char *name = ocrName(ocr.codes[i]);

	if (item == NULL)
		return;
	wfree(item->text);
	item->text = name ? wstrprintf("%s (%s)", name, ocr.codes[i]) : wstrdup(ocr.codes[i]);
}

/* a row: a check box (as a WBTSwitch draws it; several chosen in a list: not switches), checked or not, and the language */
static void drawOcrRow(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(list);
	WMPixmap *box = WMGetSystemPixmap(scr, index >= 0 && index < ocr.n && ocr.checked[index] ? WSISwitchOn :
								    WSISwitchOff);
	WMColor *ink = WMListItemTextColor(scr, state & (WLDSSelected | WLDSDisabled));
	WMFont *font = WMDefaultSystemFont(scr);
	int x = rect->pos.x + 6, h = (int)rect->size.height;

	if (box) {
		WMSize bs = WMGetPixmapSize(box);

		WMPaintPixmap(p, box, x, rect->pos.y + (h - (int)bs.height) / 2);
		x += (int)bs.width + 6;
		WMReleasePixmap(box);
	}
	if (font) {
		WMPaintString(p, font, ink, x, rect->pos.y + (h - (int)WMFontHeight(font)) / 2, text ? text : "", -1);
		WMReleaseFont(font);
	}
	WMReleaseColor(ink);
}

/* the rows as tall as the check box or the text, whichever is taller */
static unsigned ocrRowHeight(void)
{
	WMPixmap *box = WMGetSystemPixmap(wp.scr, WSISwitchOff);
	WMFont *font = WMDefaultSystemFont(wp.scr);
	unsigned h = 18;

	if (box) {
		h = WMAX(h, WMGetPixmapSize(box).height + 6);
		WMReleasePixmap(box);
	}
	if (font) {
		h = WMAX(h, WMFontHeight(font) + 6);
		WMReleaseFont(font);
	}
	return h;
}

/* the list as the option's value says: the installed ones, those chosen, checked */
static void showOcrLanguages(void)
{
	char *v, *part, *save = NULL;
	size_t i;
	int k;

	if (ocr.list == NULL || ocr.option == NULL)
		return;
	for (k = 0; k < ocr.n; k++)
		wfree(ocr.codes[k]);
	ocr.n = 0;
	ocrInstalled();
	if (ocr.n == 0)	/* none installed (or not found): the common ones */
		for (i = 0; i < sizeof(ocrNames) / sizeof(ocrNames[0]); i++)
			ocrAdd(ocrNames[i].code);
	v = wstrdup(ocr.option->value);
	for (part = strtok_r(v, "+ ,", &save); part; part = strtok_r(NULL, "+ ,", &save))
		ocrAdd(part);
	qsort(ocr.codes, (size_t)ocr.n, sizeof(ocr.codes[0]), ocrCompare);
	memset(ocr.checked, 0, sizeof(ocr.checked));
	wfree(v);
	v = wstrdup(ocr.option->value);
	for (part = strtok_r(v, "+ ,", &save); part; part = strtok_r(NULL, "+ ,", &save))
		if ((k = ocrIndex(part)) >= 0)
			ocr.checked[k] = True;
	wfree(v);
	WMClearList(ocr.list);
	for (k = 0; k < ocr.n; k++) {
		WMAddListItem(ocr.list, "");
		ocrRowText(k);
	}
	WMRedisplayWidget(ocr.list);
}

/* a click: the language checked or unchecked, the value written again */
static void ocrClicked(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(ocr.list), k;
	char value[1024] = "";

	(void)w;
	(void)data;
	if (row < 0 || row >= ocr.n)
		return;
	ocr.checked[row] = !ocr.checked[row];
	ocrRowText(row);
	for (k = 0; k < ocr.n; k++)
		if (ocr.checked[k] && strlen(value) + strlen(ocr.codes[k]) + 2 < sizeof(value)) {
			if (*value)
				strcat(value, "+");
			strcat(value, ocr.codes[k]);
		}
	setValue(ocr.option, value);
	WMUnselectAllListItems(ocr.list);
	WMRedisplayWidget(ocr.list);
}

/*
 * The applications that asked to notify (NotificationApps: a dictionary of
 * their desktop-entry id, or their name, and YES or NO): asked by the
 * compositor the first time each one notifies, its answer kept there. A row
 * each, by name, with its icon and whether it may; Allow, Don't Allow and
 * Remove (asked again the next time it notifies) for the row selected.
 */
#define NOTIFY_APP_ICON 24

static struct {
	WMList *list;
	WMButton *allow, *deny, *remove;
	WMBox *buttons;	/* under the list */
	int n;
	char **keys;	/* by row */
	Bool *allowed;
	WMPixmap **icons;	/* made when first painted; NULL: not yet or none */
	Bool *iconTried;
	Option *option;
} na;

static int naCompare(const void *a, const void *b)
{
	const char *ka = *(char *const *)a, *kb = *(char *const *)b;
	WMDesktopEntry *ea = WMFindApplication(ka), *eb = WMFindApplication(kb);
	int r = strcoll(ea ? WMDesktopEntryName(ea) : ka, eb ? WMDesktopEntryName(eb) : kb);

	return r ? r : strcmp(ka, kb);
}

static void naFree(void)
{
	int i;

	for (i = 0; i < na.n; i++) {
		if (na.icons[i])
			WMReleasePixmap(na.icons[i]);
		wfree(na.keys[i]);
	}
	wfree(na.keys);
	wfree(na.allowed);
	wfree(na.icons);
	wfree(na.iconTried);
	na.keys = NULL;
	na.allowed = na.iconTried = NULL;
	na.icons = NULL;
	na.n = 0;
}

/* a row: the application's icon, its name, and whether it may at the right */
static void drawNotifyAppRow(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(list);
	Bool in = index >= 0 && index < na.n, selected = (state & WLDSSelected) != 0;
	WMColor *ink = WMListItemTextColor(scr, state & (WLDSSelected | WLDSDisabled));
	WMColor *dim = selected ? NULL : WMDisabledTextColor(scr);
	WMFont *font = WMDefaultSystemFont(scr);
	int x = rect->pos.x + 6, h = (int)rect->size.height, right = rect->pos.x + (int)rect->size.width - 8;

	if (in && !na.iconTried[index]) {
		WMDesktopEntry *e = WMFindApplication(na.keys[index]);
		const char *icon = e ? WMDesktopEntryIcon(e) : NULL;

		na.iconTried[index] = True;
		na.icons[index] = WMCreateScalableIconPixmap(scr, icon && *icon ? icon : "application-x-executable",
							     NOTIFY_APP_ICON);
	}
	if (in && na.icons[index])
		WMPaintPixmap(p, na.icons[index], x, rect->pos.y + (h - NOTIFY_APP_ICON) / 2);
	x += NOTIFY_APP_ICON + 10;
	if (font) {
		int y = rect->pos.y + (h - (int)WMFontHeight(font)) / 2;

		if (in) {
			const char *s = na.allowed[index] ? _("Allowed") : _("Not allowed");

			right -= WMWidthOfString(font, s, (int)strlen(s));
			WMPaintString(p, font, dim ? dim : ink, right, y, s, -1);
		}
		WMPaintString(p, font, ink, x, y, text ? text : "", -1);
		WMReleaseFont(font);
	}
	if (dim)
		WMReleaseColor(dim);
	WMReleaseColor(ink);
}

static unsigned notifyAppRowHeight(void)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	unsigned h = NOTIFY_APP_ICON + 8;

	if (font) {
		h = WMAX(h, WMFontHeight(font) + 8);
		WMReleaseFont(font);
	}
	return h;
}

static void notifyAppSelected(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(na.list);

	(void)w;
	(void)data;
	WMSetButtonEnabled(na.allow, row >= 0 && row < na.n && !na.allowed[row]);
	WMSetButtonEnabled(na.deny, row >= 0 && row < na.n && na.allowed[row]);
	WMSetButtonEnabled(na.remove, row >= 0 && row < na.n);
}

/* the list as the value says, the program chosen kept (known by its id) */
static void showNotifyApps(void)
{
	WMPropList *apps, *keys;
	int i;

	if (na.list == NULL || na.option == NULL)
		return;
	naFree();
	apps = WMCreatePropListFromDescription(*na.option->value ? na.option->value : "{}");
	keys = apps && WMIsPLDictionary(apps) ? WMGetPLDictionaryKeys(apps) : NULL;
	na.n = keys ? WMGetPropListItemCount(keys) : 0;
	na.keys = wmalloc(sizeof(char *) * (size_t)(na.n + 1));
	na.allowed = wmalloc(sizeof(Bool) * (size_t)(na.n + 1));
	na.icons = wmalloc(sizeof(WMPixmap *) * (size_t)(na.n + 1));
	na.iconTried = wmalloc(sizeof(Bool) * (size_t)(na.n + 1));
	for (i = 0; i < na.n; i++)
		na.keys[i] = wstrdup(WMGetFromPLString(WMGetFromPLArray(keys, i)));
	qsort(na.keys, (size_t)na.n, sizeof(na.keys[0]), naCompare);
	WMBeginListUpdate(na.list);
	WMClearList(na.list);
	for (i = 0; i < na.n; i++) {
		WMPropList *k = WMCreatePLString(na.keys[i]), *v = WMGetFromPLDictionary(apps, k);
		WMDesktopEntry *e = WMFindApplication(na.keys[i]);

		na.allowed[i] = v && WMIsPLString(v) && strcasecmp(WMGetFromPLString(v), "YES") == 0;
		WMSetListItemKey(WMAddListItem(na.list, e ? WMDesktopEntryName(e) : na.keys[i]), na.keys[i]);
		WMReleasePropList(k);
	}
	WMEndListUpdate(na.list);
	if (keys)
		WMReleasePropList(keys);
	if (apps)
		WMReleasePropList(apps);
	notifyAppSelected(NULL, NULL);
	WMRedisplayWidget(na.list);
}

/* the row selected allowed (1), not allowed (0) or forgotten (-1): the value written again */
static void notifyAppDecide(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(na.list), what = (int)(intptr_t)data;
	WMPropList *apps, *k;
	char *desc;

	(void)w;
	if (row < 0 || row >= na.n)
		return;
	apps = WMCreatePropListFromDescription(*na.option->value ? na.option->value : "{}");
	if (apps == NULL || !WMIsPLDictionary(apps)) {
		if (apps)
			WMReleasePropList(apps);
		apps = WMCreatePLDictionary(NULL, NULL);
	}
	k = WMCreatePLString(na.keys[row]);
	if (what < 0) {
		WMRemoveFromPLDictionary(apps, k);
	} else {
		WMPropList *v = WMCreatePLString(what ? "YES" : "NO");

		WMPutInPLDictionary(apps, k, v);
		WMReleasePropList(v);
	}
	desc = WMGetPropListDescription(apps, False);
	setValue(na.option, WMGetPropListItemCount(apps) ? desc : "");
	wfree(desc);
	WMReleasePropList(k);
	WMReleasePropList(apps);
	showNotifyApps();
}

/* Allow, Don't Allow, Remove: in a row under the list, at its right */
static void createNotifyAppButtons(WMWidget *parent)
{
	static const char *const titles[] = { N_("Allow"), N_("Don't Allow"), N_("Remove") };
	static const int what[] = { 1, 0, -1 };
	WMButton **b[] = { &na.allow, &na.deny, &na.remove };
	int i;

	na.buttons = WMCreateRowBox(parent);
	WMSetBoxSpacing(na.buttons, 8);
	WMAddBoxSpace(na.buttons, 0, True);
	for (i = 0; i < 3; i++) {
		*b[i] = WMCreateButton(na.buttons, WBTMomentaryPush);
		WMSetButtonText(*b[i], _(titles[i]));
		WMSetButtonAction(*b[i], notifyAppDecide, (void *)(intptr_t)what[i]);
		WMSetButtonEnabled(*b[i], False);
		WMAddBoxWidget(na.buttons, *b[i], False, False);
	}
	WMMapSubwidgets(na.buttons);
}

/*
 * The kinds of the system's events (NotifyNetwork...): a card each in a
 * thin line, its switch first, then the picture of what it is about (the
 * pages' own icons), its name over what it tells in the dimmer ink. The
 * switches dimmed while the system's notifications are off, as the
 * applications' own while theirs are.
 */
static const struct {
	const char *key, *icon, *detail;
} notifyKinds[] = {
	{ "NotifyNetwork", "network.svg", N_("Wi-Fi, Ethernet and VPN connected, disconnected or failed") },
	{ "NotifyBluetooth", "bluetooth.svg", N_("Devices connected and disconnected") },
	{ "NotifyPower", "power.svg", N_("The battery low or charged, the charger plugged in or out") },
	{ "NotifyMonitors", "display.svg", N_("Monitors connected and disconnected") },
	{ "NotifyDisks", "disks.svg", N_("Little room left on the system disk or in the home folder") },
};
#define NNOTIFY_KINDS ((int)(sizeof(notifyKinds) / sizeof(notifyKinds[0])))

static struct {
	WMFrame *card;
	WMBox *row;
	WMLabel *icon, *title, *detail;
} notifyKindRows[NNOTIFY_KINDS];

static WMPixmap *sectionIcon32(const char *file);

static int notifyKind(const char *key)
{
	int k;

	for (k = 0; k < NNOTIFY_KINDS; k++)
		if (strcmp(notifyKinds[k].key, key) == 0)
			return k;
	return -1;
}

/* the icons again, in the colors of a theme just applied */
static void reloadNotifyKindIcons(void)
{
	int k;

	for (k = 0; k < NNOTIFY_KINDS; k++)
		if (notifyKindRows[k].icon) {
			WMPixmap *pix = sectionIcon32(notifyKinds[k].icon);

			WMSetLabelImage(notifyKindRows[k].icon, pix);
			if (pix)
				WMReleasePixmap(pix);
		}
}

/* the card of a kind, in a thin line: its switch, its icon, its name over what it tells */
#define NOTIFY_CARD_PAD 8	/* inside the card's line, over and under */

static void addNotifyKindRow(WMBox *into, Option *o, int k)
{
	WMFrame *card = WMCreateFrame(into);
	WMBox *row = WMCreateRowBox(card), *col;
	WMLabel *icon, *title, *detail;
	WMFont *bold = WMDefaultBoldSystemFont(wp.scr);
	WMPixmap *pix;

	WMSetViewExpandsToParent(WMWidgetView(row), NOTIFY_CARD_PAD, 12, 12, NOTIFY_CARD_PAD);
	WMSetBoxSpacing(row, 12);
	/* the switch alone, as wide as it measures itself: its name is the title beside the icon */
	WMReparentWidget(o->widget, row, 0, 0);
	WMSetButtonText((WMButton *)o->widget, "");
	WMSetButtonImagePosition((WMButton *)o->widget, WIPImageOnly);
	WMAddBoxWidget(row, o->widget, False, True);
	icon = WMCreateLabel(row);
	WMSetLabelImagePosition(icon, WIPImageOnly);
	WMSetWidgetPreferredSize(icon, 34, 34);
	pix = sectionIcon32(notifyKinds[k].icon);
	WMSetLabelImage(icon, pix);
	if (pix)
		WMReleasePixmap(pix);
	WMAddBoxWidget(row, icon, False, True);
	col = WMCreateColumnBox(row);
	WMSetBoxSpacing(col, 2);
	title = WMCreateLabel(col);
	WMSetLabelText(title, _(o->label));
	if (bold)
		WMSetLabelFont(title, bold);
	WMSetLabelTextAlignment(title, WALeft);
	WMSetLabelWraps(title, True);
	WMSetWidgetPreferredSize(title, 120, 0);	/* it wraps in the room left */
	WMAddBoxWidget(col, title, False, True);
	detail = WMCreateLabel(col);
	WMSetLabelText(detail, _(notifyKinds[k].detail));
	WMSetLabelTextAlignment(detail, WALeft);
	WMSetLabelWraps(detail, True);
	WMSetWidgetPreferredSize(detail, 120, 0);
	WMAddBoxWidget(col, detail, False, True);
	WMMapSubwidgets(col);
	WMAddBoxWidget(row, col, True, True);
	WMMapSubwidgets(row);
	WMMapWidget(row);
	WMAddBoxWidget(into, card, False, True);
	notifyKindRows[k].card = card;
	notifyKindRows[k].row = row;
	notifyKindRows[k].icon = icon;
	notifyKindRows[k].title = title;
	notifyKindRows[k].detail = detail;
	if (bold)
		WMReleaseFont(bold);
}

/* the cards as tall as their texts take at the frame's width */
static void layoutNotifyKindRows(int fw)
{
	int k;

	for (k = 0; k < NNOTIFY_KINDS; k++)
		if (notifyKindRows[k].card) {
			unsigned h = WMGetWidgetHeightForWidth(notifyKindRows[k].row, (unsigned)(fw - 30 - 24));

			WMSetWidgetPreferredSize(notifyKindRows[k].card, (unsigned)(fw - 30), h + 2 * NOTIFY_CARD_PAD);
		}
}

/* the page's widgets destroyed (made again in another language): what pointed at them forgotten */
static void notifyPageGone(void)
{
	naFree();
	memset(&na, 0, sizeof(na));
	memset(notifyKindRows, 0, sizeof(notifyKindRows));
}

/* what depends on a switch of the page dimmed while it is off */
static void showNotifyDepends(void)
{
	static const char *const appKeys[] = { "NotificationShowContent", NULL };
	Option *apps = optionByKey("DisableNotifications"), *sys = optionByKey("DisableSystemNotifications");
	Bool appsOn = apps == NULL || !isYes(apps->value), sysOn = sys == NULL || !isYes(sys->value);
	WMColor *dim = WMDisabledTextColor(wp.scr);
	int k;

	for (k = 0; appKeys[k]; k++) {
		Option *o = optionByKey(appKeys[k]);

		if (o && o->widget)
			WMSetButtonEnabled((WMButton *)o->widget, appsOn);
	}
	for (k = 0; k < NNOTIFY_KINDS; k++) {
		Option *o = optionByKey(notifyKinds[k].key);

		if (o && o->widget)
			WMSetButtonEnabled((WMButton *)o->widget, sysOn);
		if (notifyKindRows[k].title)
			WMSetLabelTextColor(notifyKindRows[k].title, sysOn ? NULL : dim);
		if (notifyKindRows[k].detail)
			WMSetLabelTextColor(notifyKindRows[k].detail, dim);
	}
	WMReleaseColor(dim);
}

/* the rows of a section in titled frames, one after another (Window Maker's look) */
static void layoutSection(int section)
{
	WMFrame *panel = wp.panels[section];
	WMFrame *frame = NULL;
	const char *frameTitle = NULL;
	int i, j, k, y = 0, fy = 8, rows = 0, order[NOPTIONS], n = 0;

	/* the rows of a frame together, the frames in the order their first row comes in the table */
	for (i = 0; i < NOPTIONS; i++) {
		const char *t = options[i].frame;
		Bool seen = False;

		if (options[i].section != section || t == NULL || optionHidden(&options[i]))
			continue;
		for (k = 0; k < n && !seen; k++)
			seen = options[order[k]].frame && strcmp(options[order[k]].frame, t) == 0;
		if (seen)
			continue;
		for (j = i; j < NOPTIONS; j++)
			if (options[j].section == section && options[j].frame && strcmp(options[j].frame, t) == 0 &&
			    !optionHidden(&options[j]))
				order[n++] = j;
	}
	for (k = 0; k < n; k++) {
		Option *o = &options[order[k]];

		if (frame == NULL || strcmp(frameTitle, o->frame) != 0) {
			if (frame)
				WMMapSubwidgets(frame);
			fy += frame ? y + 22 : 0;
			if (wp.nframes[section] >= MAX_FRAMES)
				break;
			frame = WMCreateFrame(panel);
			wp.frames[section][wp.nframes[section]++] = frame;
			WMSetFrameTitle(frame, _(o->frame));
			frameTitle = o->frame;
			y = 20;
		}
		switch (o->kind) {
		case SWITCH:
		case NOT_SWITCH: {
			WMButton *b = WMCreateButton(frame, WBTSlideSwitch);

			WMSetButtonText(b, _(o->label));
			WMSetButtonAction(b, switchChanged, o);
			o->widget = b;
			o->frameIndex = wp.nframes[section] - 1;
			y += 26;
			break;
		}
		case CHOICE: {
			WMLabel *l = WMCreateLabel(frame);
			WMPopUpButton *p = WMCreatePopUpButton(frame);
			int k;

			WMSetLabelText(l, _(o->label));
			for (k = 0; o->titles[k]; k++)
				WMAddPopUpButtonItem(p, _(o->titles[k]));
			WMSetPopUpButtonAction(p, choiceChanged, o);
			o->widget = p;
			o->labelWidget = l;
			o->frameIndex = wp.nframes[section] - 1;
			y += 28;
			break;
		}
		case FONT: {
			WMLabel *l = WMCreateLabel(frame);
			WMButton *b = WMCreateButton(frame, WBTMomentaryPush), *d = WMCreateButton(frame, WBTMomentaryPush);

			WMSetLabelText(l, _(o->label));
			WMSetButtonAction(b, fontClicked, o);
			WMSetButtonText(d, _("Default"));
			WMSetButtonAction(d, fontDefaultClicked, o);
			o->widget = b;
			if (nfontDefaults < (int)(sizeof(fontDefaults) / sizeof(fontDefaults[0]))) {
				fontDefaults[nfontDefaults].option = o;
				fontDefaults[nfontDefaults++].button = d;
			}
			o->labelWidget = l;
			o->frameIndex = wp.nframes[section] - 1;
			showFont(o);
			y += 34;
			break;
		}
		case SLIDER: {
			WMLabel *l = WMCreateLabel(frame), *v = WMCreateLabel(frame);
			WMSlider *s = WMCreateSlider(frame);
			int spec = sliderSpec(o->key);

			WMSetLabelText(l, _(o->label));
			if (spec >= 0) {
				WMSetSliderMinValue(s, sliderSpecs[spec].min);
				WMSetSliderMaxValue(s, sliderSpecs[spec].max);
			}
			WMSetSliderContinuous(s, True);
			WMSetSliderAction(s, sliderChanged, o);
			o->widget = s;
			o->labelWidget = l;
			if (nsliderValues < (int)(sizeof(sliderValues) / sizeof(sliderValues[0]))) {
				sliderValues[nsliderValues].option = o;
				sliderValues[nsliderValues++].label = v;
			}
			o->frameIndex = wp.nframes[section] - 1;
			y += 28;
			break;
		}
		case TEXT:
		case NUMBER: {
			WMLabel *l = WMCreateLabel(frame);
			WMTextField *t = WMCreateTextField(frame);

			WMSetLabelText(l, _(o->label));
			WMAddNotificationObserver(o->kind == TEXT ? textChanged : numberChanged, o,
						  WMTextDidChangeNotification, t);
			o->widget = t;
			o->labelWidget = l;
			o->frameIndex = wp.nframes[section] - 1;
			if (strcmp(o->key, "WMShot.SaveDirectory") == 0) {
				shotFolderButton = WMCreateButton(frame, WBTMomentaryPush);
				WMSetButtonText(shotFolderButton, _("Choose..."));
				WMSetButtonAction(shotFolderButton, chooseShotFolder, o);
			}
			y += 28;
			break;
		}
		case PLIST:	/* those with a widget of their page's own; the others have no row */
		case CUSTOM:
			if (strcmp(o->key, "TitleBarButtons") == 0) {
				WMLabel *l = WMCreateLabel(frame);

				WMSetLabelText(l, _(o->label));
				tb.area = WMCreateDrawingArea((WMWidget *)frame);
				WMSetViewPaintProc(WMWidgetView(tb.area), paintTitleButtons, NULL);
				WMCreateEventHandler(WMWidgetView(tb.area),
						     ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask,
						     titleButtonsEvent,
						     NULL);
				tb.option = o;
				o->widget = tb.area;
				o->labelWidget = l;
				o->frameIndex = wp.nframes[section] - 1;
				y += 80;
			}
			if (strcmp(o->key, "WMShot.CustomColor") == 0) {
				WMLabel *l = WMCreateLabel(frame);

				WMSetLabelText(l, _(o->label));
				shotColorWell = WMCreateColorWell(frame);
				WMSetColorWellAction(shotColorWell, shotColorChanged, NULL);
				WMSetBalloonTextForView(_("Click to choose the color in the color panel."),
							WMWidgetView(shotColorWell));
				shotColorOption = o;
				o->widget = shotColorWell;
				o->labelWidget = l;
				o->frameIndex = wp.nframes[section] - 1;
				y += 36;
			}
			if (strcmp(o->key, "WMShot.OcrLanguages") == 0) {
				WMLabel *l = WMCreateLabel(frame);

				WMSetLabelText(l, _(o->label));
				ocr.list = WMCreateList(frame);
				WMSetListAllowEmptySelection(ocr.list, True);
				WMSetListUserDrawProc(ocr.list, drawOcrRow);
				WMSetListUserDrawItemHeight(ocr.list, (unsigned short)ocrRowHeight());
				WMSetListAction(ocr.list, ocrClicked, NULL);
				ocr.option = o;
				o->widget = ocr.list;
				o->labelWidget = l;
				o->frameIndex = wp.nframes[section] - 1;
				y += 130;
			}
			if (strcmp(o->key, "NotificationApps") == 0) {
				WMLabel *l = WMCreateLabel(frame);

				WMSetLabelText(l, _(o->label));
				na.list = WMCreateList(frame);
				WMSetListAllowEmptySelection(na.list, True);
				WMSetListUserDrawProc(na.list, drawNotifyAppRow);
				WMSetListUserDrawItemHeight(na.list, (unsigned short)notifyAppRowHeight());
				WMSetListAction(na.list, notifyAppSelected, NULL);
				createNotifyAppButtons((WMWidget *)frame);
				na.option = o;
				o->widget = na.list;
				o->labelWidget = l;
				o->frameIndex = wp.nframes[section] - 1;
				y += 260;
			}
			break;
		case COUNTER:
			/* no label: the drawing and its buttons say it, centered in the frame */
			o->widget = createWorkspaceCount((WMWidget *)frame);
			o->frameIndex = wp.nframes[section] - 1;
			y += COUNT_TILE + 40;
			break;
		default:
			break;
		}
		rows++;
	}
	if (frame) {
		WMMapSubwidgets(frame);
		fy += y + 22;
	}
	wp.heights[section] = fy + 8;
	(void)rows;
}

/* frames whose rows are not only options (the hot corners, the paths): kept as they are made */
static Bool fixedFrame[S_COUNT][MAX_FRAMES];

/*
 * The page as wide as it is now, every text whole: the frames across it,
 * the choices and the fields in a column at its right edge, their labels
 * before them, in two lines beside them when one is not enough, over them
 * when two are not; a switch as tall as its text takes. The frames grow
 * with their rows and the ones under them follow.
 */
/*
 * The pages of their own are laid out as the options are: the inside of
 * each titled frame a column of boxes (frameBox), the frame as tall as that
 * column needs at the page's width (fitFrame); the page stacks its frames.
 */
static int frameTitleHeight(WMFont *font);

static WMBox *frameBox(WMFrame *frame, int spacing)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	WMBox *box = WMCreateColumnBox(frame);

	WMSetBoxSpacing(box, (unsigned)spacing);
	WMSetViewExpandsToParent(WMWidgetView(box), frameTitleHeight(font), 15, 15, 10);
	WMMapWidget(box);
	WMReleaseFont(font);
	return box;
}


/* the width of an option's control in a frame fw wide: its longest choice, a field's room... */
static int controlWidth(const Option *o, int fw, WMFont *font)
{
	int cw;

	if (o->kind == FONT)
		cw = fw - 380 > 380 ? 380 : fw - 380 < 160 ? 160 : fw - 380;
	else if (o->kind == NUMBER)
		cw = 90;
	else if (o->kind == TEXT)
		cw = fw - 300 > 380 ? 380 : fw - 300 < 160 ? 160 : fw - 300;
	else
		cw = fw / 2 - 20 < 240 ? (fw / 2 - 20 < 160 ? 160 : fw / 2 - 20) : 240;
	if (o->kind == CHOICE && o->titles) {
		/* as wide as its longest choice, leaving its label the room of a few words */
		int k, need = 0, most = fw - 30 - 10 - 150;
		/* the workspace of the Workspaces Dock: as wide as the behaviors under it too (the rows around it) */
		const char *const *also = strcmp(o->key, "ClipBehaviorWorkspace") == 0 ? behaviorTitles : NULL;

		for (k = 0; o->titles[k]; k++)
			need = WMAX(need, WMWidthOfString(font, _(o->titles[k]), -1) + 34);
		for (k = 0; also && also[k]; k++)
			need = WMAX(need, WMWidthOfString(font, _(also[k]), -1) + 34);
		if (need > cw)
			cw = need < most ? need : most;
	}
	return cw;
}

/*
 * A frame of options made of rows (libwings' boxes): a switch as tall as
 * its text wraps; a label taking the room its control leaves, wrapped in
 * it; the control at the right at its width; the frame as tall as its rows
 * need at its width, its title over them. Built once; measured again at
 * every size and language.
 */
/*
 * Each page: a column of boxes (pageBox) holding its frames in their order,
 * in its panel; the panel centered in the view that scrolls (pageCenter),
 * as wide as the page's column; the page as tall as its box needs at that
 * width, or the view when that is more.
 */
#define PAGE_MARGIN 8	/* over the first frame and under the last */
#define PAGE_GAP 12	/* between two frames */
static WMBox *pageBox[S_COUNT], *pageCenter[S_COUNT];

static WMBox *frameBoxes[S_COUNT][MAX_FRAMES];
static WMBox *optionRows[NOPTIONS];	/* the row of an option: its label beside its control, or over it */

static int frameTitleHeight(WMFont *font)
{
	return WMAX(20, (int)WMFontHeight(font) + 6);
}

/*
 * InterfaceStyle chosen as the Style is, above it: a card for each look, a
 * small window libwings draws in that look (its title bar, a field, two
 * buttons) over its name; the one in use pushed in. A click chooses it.
 */
#define LOOK_CARD_W 170
#define LOOK_CARD_H 120
#define LOOK_PICTURE_W 150
#define LOOK_PICTURE_H 84
#define LOOK_PICTURE_SCALE 0.6	/* the window drawn larger, then made small: a miniature */

static struct {
	WMButton *card[2];	/* classic, modern */
	Option *option;
} ip;

/* a premultiplied picture made smaller by the average of what each pixel covers: thin lines stay, lighter */
static void shrinkPixels(const uint32_t *src, int sw, int sh, uint32_t *dst, int dw, int dh)
{
	double fx = (double)sw / dw, fy = (double)sh / dh;
	int x, y, i, j, c;

	for (y = 0; y < dh; y++)
		for (x = 0; x < dw; x++) {
			double x0 = x * fx, x1 = x0 + fx, y0 = y * fy, y1 = y0 + fy, sum[4] = { 0, 0, 0, 0 }, area = 0;
			uint32_t px = 0;

			for (j = (int)y0; j < sh && j < y1; j++) {
				double wy = WMIN(y1, j + 1.0) - WMAX(y0, (double)j);

				for (i = (int)x0; i < sw && i < x1; i++) {
					double wgt = wy * (WMIN(x1, i + 1.0) - WMAX(x0, (double)i));
					uint32_t s = src[j * sw + i];

					for (c = 0; c < 4; c++)
						sum[c] += wgt * ((s >> (8 * c)) & 0xff);
					area += wgt;
				}
			}
			for (c = 0; area > 0 && c < 4; c++)
				px |= (uint32_t)(sum[c] / area + 0.5) << (8 * c);
			dst[y * dw + x] = px;
		}
}

static WMPixmap *lookPicture(WMInterfaceStyle style)
{
	/* the window drawn at its size, then made small: a miniature where no line falls between two pixels */
	int w = (int)(LOOK_PICTURE_W / LOOK_PICTURE_SCALE + 0.5), h = (int)(LOOK_PICTURE_H / LOOK_PICTURE_SCALE + 0.5);
	uint32_t *large = wmalloc(sizeof(uint32_t) * (size_t)w * (size_t)h);
	uint32_t *pixels = wmalloc(sizeof(uint32_t) * LOOK_PICTURE_W * LOOK_PICTURE_H);
	WMPainter *p = WMCreateImagePainter(wp.scr, large, (unsigned)w, (unsigned)h, (unsigned)w, 1.0);
	RImage *img;
	WMPixmap *pix = NULL;
	int i;

	/* the window fills the picture as the pictures of the styles above; around its rounded corners
	 * nothing: the card shows, raised or pushed in */
	memset(large, 0, sizeof(uint32_t) * (size_t)w * (size_t)h);
	WMPaintInterfacePreview(wp.scr, p, 0, 0, w, h, style);
	WMDestroyPainter(p);
	shrinkPixels(large, w, h, pixels, LOOK_PICTURE_W, LOOK_PICTURE_H);
	wfree(large);
	img = RCreateImage(LOOK_PICTURE_W, LOOK_PICTURE_H, True);
	for (i = 0; img && i < LOOK_PICTURE_W * LOOK_PICTURE_H; i++) {
		uint32_t px = pixels[i];
		unsigned al = px >> 24;
		unsigned char *d = img->data + (size_t)i * 4;

		/* the painter's pixels are premultiplied */
		d[0] = (unsigned char)(al ? ((px >> 16) & 0xff) * 255 / al : 0);
		d[1] = (unsigned char)(al ? ((px >> 8) & 0xff) * 255 / al : 0);
		d[2] = (unsigned char)(al ? (px & 0xff) * 255 / al : 0);
		d[3] = (unsigned char)al;
	}
	wfree(pixels);
	if (img) {
		pix = WMCreatePixmapFromRImage(wp.scr, img, 0);
		RReleaseImage(img);
	}
	return pix;
}

/* the card of the look in use pushed in; what only the soft look has, dimmed in the other */
static void showLookCards(void)
{
	static const char *const softOnly[] = { "InterfaceCornerScale", "WindowShadow", NULL };
	Bool soft;
	int i;

	if (ip.option == NULL)
		return;
	for (i = 0; i < 2; i++)
		if (ip.card[i])
			WMSetButtonSelected(ip.card[i], strcmp(ip.option->value, interfaceStyles[i]) == 0);
	soft = strcmp(ip.option->value, interfaceStyles[1]) == 0;
	for (i = 0; softOnly[i]; i++) {
		Option *o = optionByKey(softOnly[i]);

		if (o == NULL || o->widget == NULL)
			continue;
		if (o->kind == CHOICE)
			WMSetPopUpButtonEnabled((WMPopUpButton *)o->widget, soft);
		else if (o->kind == SWITCH || o->kind == NOT_SWITCH)
			WMSetButtonEnabled((WMButton *)o->widget, soft);
		if (o->labelWidget) {
			WMColor *dim = soft ? NULL : WMDisabledTextColor(wp.scr);

			WMSetLabelTextColor(o->labelWidget, dim);
			WMReleaseColor(dim);
		}
	}
}

static void lookClicked(WMWidget *w, void *data)
{
	int i = (int)(intptr_t)data;

	(void)w;
	if (ip.option == NULL || strcmp(ip.option->value, interfaceStyles[i]) == 0) {
		showLookCards();	/* clicked again: stays chosen */
		return;
	}
	setValue(ip.option, interfaceStyles[i]);
	showValues(S_THEMES);
	tryOptionChanged(ip.option);
}

/* the cards, first in the frame that holds InterfaceStyle, in place of its pop up, in the middle;
 * under them a column as wide as both, in the middle too, for the frame's other options: returned
 * (NULL: not this frame) */
#define LOOK_COLUMN_W (2 * LOOK_CARD_W + 16)
static WMBox *addLookCards(int section, int f, WMBox *box)
{
	static const char *const names[] = { N_("Classic"), N_("Modern") };
	Option *o = optionByKey("InterfaceStyle");
	WMBox *row, *col;
	int i;

	if (o == NULL || o->section != section || o->frameIndex != f)
		return NULL;
	ip.option = o;
	row = WMCreateRowBox(box);
	WMSetBoxSpacing(row, 0);	/* 16 between the cards only: none at the edges */
	WMAddBoxSpace(row, 0, True);
	for (i = 0; i < 2; i++) {
		WMButton *b = WMCreateButton(row, WBTOnOff);
		WMPixmap *pix = lookPicture(i ? WISSoft : WISClassic);

		if (pix) {
			WMSetButtonImage(b, pix);
			WMReleasePixmap(pix);
		}
		WMSetButtonText(b, _(names[i]));	/* the names of the looks */
		WMSetButtonImagePosition(b, WIPAbove);
		WMSetWidgetPreferredSize(b, LOOK_CARD_W, LOOK_CARD_H);
		WMSetButtonAction(b, lookClicked, (void *)(intptr_t)i);
		if (i > 0)
			WMAddBoxSpace(row, 16, False);
		WMAddBoxWidget(row, b, False, False);
		ip.card[i] = b;
	}
	WMGroupButtons(ip.card[0], ip.card[1]);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(box, row, False, True);
	WMMapWidget(row);
	row = WMCreateRowBox(box);
	WMAddBoxSpace(row, 0, True);
	col = WMCreateColumnBox(row);
	WMSetBoxSpacing(col, 6);
	WMSetWidgetPreferredSize(col, LOOK_COLUMN_W, 0);
	WMAddBoxWidget(row, col, False, True);
	WMMapWidget(col);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(box, row, False, True);
	WMMapWidget(row);
	showLookCards();
	return col;
}

static void buildOptionFrame(int section, int f, WMFont *font)
{
	WMBox *box = WMCreateColumnBox(wp.frames[section][f]), *row, *col, *into;
	int i;

	WMSetBoxSpacing(box, 6);
	WMSetViewExpandsToParent(WMWidgetView(box), frameTitleHeight(font), 15, 15, 8);
	WMMapWidget(box);
	col = addLookCards(section, f, box);
	into = col ? col : box;	/* under the look cards, in the middle; or the frame's width */
	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];

		if (o->section != section || o->widget == NULL || o->frameIndex != f)
			continue;
		if (o == ip.option) {
			/* chosen by the cards over the frame: its pop up kept, not shown */
			WMUnmapWidget(o->widget);
			if (o->labelWidget)
				WMUnmapWidget(o->labelWidget);
			continue;
		}
		if (o->kind == SWITCH || o->kind == NOT_SWITCH) {
			if (o->section == S_NOTIFICATIONS && notifyKind(o->key) >= 0) {
				addNotifyKindRow(into, o, notifyKind(o->key));
				continue;
			}
			WMAddBoxWidget(into, o->widget, False, True);
			continue;
		}
		row = WMCreateRowBox(into);
		WMSetBoxSpacing(row, 10);
		optionRows[i] = row;
		if (o->widget == (WMWidget *)ocr.list || o->widget == (WMWidget *)na.list || o->widget == tb.area) {
			/* a list (the languages read, the applications that notify): its label over it, as wide as the
			 * frame; the applications' buttons under it */
			WMSetBoxHorizontal(row, False);
			WMSetBoxSpacing(row, 4);
			if (o->labelWidget) {
				WMSetLabelWraps(o->labelWidget, True);
				WMSetLabelTextAlignment(o->labelWidget, WALeft);
				WMAddBoxWidget(row, o->labelWidget, False, True);
			}
			WMAddBoxWidget(row, o->widget, False, True);
			if (o->widget == (WMWidget *)na.list && na.buttons) {
				WMReparentWidget(na.buttons, row, 0, 0);
				WMAddBoxWidget(row, na.buttons, False, True);
			}
		} else if (o->kind == COUNTER) {
			/* no label: the drawing and its buttons, centered */
			WMAddBoxSpace(row, 0, True);
			WMAddBoxWidget(row, o->widget, False, False);
			WMAddBoxSpace(row, 0, True);
		} else {
			if (o->labelWidget) {
				WMSetLabelWraps(o->labelWidget, True);
				WMSetLabelTextAlignment(o->labelWidget, WALeft);
				WMAddBoxWidget(row, o->labelWidget, True, True);
			} else {
				WMAddBoxSpace(row, 0, True);
			}
			if (o->widget == (WMWidget *)shotColorWell) {
				/* the well its own size, at the left of the column the other controls start at */
				shotColorBox = WMCreateRowBox(row);
				WMReparentWidget(shotColorWell, shotColorBox, 0, 0);
				WMAddBoxWidget(shotColorBox, shotColorWell, False, False);
				WMAddBoxSpace(shotColorBox, 0, True);
				WMMapWidget(shotColorBox);
				WMAddBoxWidget(row, shotColorBox, False, False);
			} else {
				WMAddBoxWidget(row, o->widget, False, False);
			}
			if (o->kind == SLIDER && sliderValueLabel(o)) {
				/* right: a column of values; on Screenshots, next to its slider */
				WMSetLabelTextAlignment(sliderValueLabel(o), section == S_SCREENSHOTS ? WALeft : WARight);
				WMAddBoxWidget(row, sliderValueLabel(o), False, False);
			}
			if (o->kind == FONT && fontDefaultButton(o))
				WMAddBoxWidget(row, fontDefaultButton(o), False, False);
			if (shotFolderButton && strcmp(o->key, "WMShot.SaveDirectory") == 0)
				WMAddBoxWidget(row, shotFolderButton, False, False);
		}
		WMAddBoxWidget(into, row, False, True);
	}
	frameBoxes[section][f] = box;
}

/* the widths of the controls for this frame width; the frame's height for its rows */
static int layoutOptionFrame(int section, int f, int fw, WMFont *font)
{
	int i, besideW = 0;

	if (frameBoxes[section][f] == NULL)
		buildOptionFrame(section, f, font);
	if (section == S_NOTIFICATIONS)
		layoutNotifyKindRows(fw);
	if (section == S_SCREENSHOTS) {
		/* the buttons beside the controls (Choose..., Default) and the sliders' values as wide
		 * as the widest of the buttons: the controls end together */
		WMWidget *beside[NOPTIONS];
		int n = 0, k;

		for (k = 0; k < NOPTIONS; k++) {
			const Option *b = &options[k];
			WMWidget *x = b->section != S_SCREENSHOTS ? NULL : b->kind == FONT ? fontDefaultButton(b) :
				strcmp(b->key, "WMShot.SaveDirectory") == 0 ? (WMWidget *)shotFolderButton : NULL;

			if (x) {
				WMSetWidgetPreferredSize(x, 0, 0);	/* its own measure */
				besideW = WMAX(besideW, (int)WMGetWidgetPreferredSize(x).width);
				beside[n++] = x;
			}
		}
		for (k = 0; k < n; k++)
			WMSetWidgetPreferredSize(beside[k], (unsigned)besideW, 0);
	}
	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];
		int cw, ow = fw;	/* the room of its row: under the look cards, their width */

		if (o->section != section || o->widget == NULL || o->frameIndex != f ||
		    o->kind == SWITCH || o->kind == NOT_SWITCH)
			continue;
		if (ip.option && o->section == ip.option->section && o->frameIndex == ip.option->frameIndex)
			ow = LOOK_COLUMN_W + 30;
		cw = controlWidth(o, ow, font);
		if (o->kind == CHOICE && optionRows[i]) {
			/* the pop-up's own measure of its longest choice; when it leaves its label no room,
			 * the label goes over it and it takes the whole line */
			unsigned natural;
			Bool over;

			WMSetWidgetPreferredSize(o->widget, 0, 0);
			natural = WMGetWidgetPreferredSize(o->widget).width;
			over = (int)natural > ow - 30 - 10 - 150;
			WMSetBoxHorizontal(optionRows[i], !over);
			WMSetBoxSpacing(optionRows[i], over ? 2 : 10);
			cw = over ? WMIN((int)natural, ow - 30) : WMAX(cw, (int)natural);
		}
		if (section == S_SCREENSHOTS) {
			/* one column for every control of the page: the same left edge, up to the frame's
			 * right one; a button beside a control (Choose..., Default) inside that column */
			int col = WMIN(400, WMAX(240, fw - 30 - 260));
			WMWidget *beside = o->kind == FONT ? fontDefaultButton(o) :
				strcmp(o->key, "WMShot.SaveDirectory") == 0 ? (WMWidget *)shotFolderButton : NULL;

			if (o->kind == CHOICE && optionRows[i]) {
				WMSetBoxHorizontal(optionRows[i], True);
				WMSetBoxSpacing(optionRows[i], 10);
			}
			cw = beside ? col - besideW - 10 : col;
			if (o->kind == SLIDER)
				cw -= 2;	/* its value beside it, the row's spacing between them */
		}
		if (o->labelWidget)	/* it wraps in the room left: it asks for little of it */
			WMSetWidgetPreferredSize(o->labelWidget, 120, 0);
		if (o->kind == SLIDER) {
			/* the value as wide as its widest ("1500 ms", "80 a second") */
			int spec = sliderSpec(o->key), vw = SLIDER_VALUE_W;

			if (spec >= 0 && sliderSpecs[spec].scale == 1) {
				char widest[64];

				snprintf(widest, sizeof(widest), "%d %s", sliderSpecs[spec].max, _(sliderSpecs[spec].unit));
				vw = WMAX(vw, WMWidthOfString(font, widest, -1) + 8);
			}
			if (section == S_SCREENSHOTS) {
				/* the value next to the slider, as wide as the widest of the page's values:
				 * the sliders long, all of the same length */
				int k;

				vw = 0;
				for (k = 0; k < (int)(sizeof(sliderSpecs) / sizeof(sliderSpecs[0])); k++)
					if (strncmp(sliderSpecs[k].key, "WMShot.", 7) == 0) {
						char widest[64];

						snprintf(widest, sizeof(widest), "%d %s", sliderSpecs[k].max,
							 _(sliderSpecs[k].unit));
						vw = WMAX(vw, WMWidthOfString(font, widest, -1) + 4);
					}
			}
			if (vw > cw - 60)
				vw = cw - 60;
			WMSetWidgetPreferredSize(o->widget, (unsigned)(cw - vw - 8), 18);
			if (sliderValueLabel(o))
				WMSetWidgetPreferredSize(sliderValueLabel(o), (unsigned)vw, 0);
		} else if (o->kind == COUNTER) {
			/* its own measure: the squares over the buttons */
		} else if (o->kind == CUSTOM && o->widget == tb.area) {
			/* the title bar as wide as the frame */
			if (o->labelWidget)
				WMSetWidgetPreferredSize(o->labelWidget, (unsigned)(fw - 30), 0);
			WMSetWidgetPreferredSize(o->widget, (unsigned)(fw - 30), (unsigned)tbHeight());
		} else if (o->kind == CUSTOM && o->widget == (WMWidget *)shotColorWell) {
			WMSetWidgetPreferredSize(o->widget, 60, 28);	/* as the other color wells */
			if (shotColorBox)
				WMSetWidgetPreferredSize(shotColorBox, (unsigned)cw, 28);	/* the page's column */
		} else if (o->kind == CUSTOM || o->widget == (WMWidget *)na.list) {
			/* the frame's width, five rows at a time (the applications: seven) */
			if (o->labelWidget)
				WMSetWidgetPreferredSize(o->labelWidget, (unsigned)(fw - 30), 0);
			WMSetWidgetPreferredSize(o->widget, (unsigned)(fw - 30),
						 (unsigned)((o->widget == (WMWidget *)na.list ? 7 : 5) *
							    WMGetListItemHeight((WMList *)o->widget) + 4));
			if (o->widget == (WMWidget *)na.list && na.buttons)
				WMSetWidgetPreferredSize(na.buttons, (unsigned)(fw - 30), 0);
		} else {
			WMSetWidgetPreferredSize(o->widget, (unsigned)cw, 0);
		}
	}
	return frameTitleHeight(font) + (int)WMGetWidgetHeightForWidth(frameBoxes[section][f], (unsigned)(fw - 30)) + 8;
}


/*
 * The frames of a page one under the other: a frame of options in rows,
 * as tall as they need at the page's width; a frame of the page's own (the
 * hot corners' actions, the paths, Try it) sized by its page's relayout,
 * moved with the others. The page's height follows.
 */
/* the widths of a page's option rows for the page's width (its box stacks the frames and measures them) */
/*
 * The size of the round buttons only with the modern style: its row hidden
 * otherwise (the frame closes up). False when it was not as the style says.
 */
static Bool titleSizeShown(void)
{
	int i;

	for (i = 0; i < NOPTIONS; i++) {
		if (strcmp(options[i].key, "TitleBarButtonSize") == 0 && optionRows[i]) {
			Bool modern = strcasecmp(tbStyle(), "modern") == 0, mapped = WMWidgetIsMapped(optionRows[i]);

			if (modern == mapped)
				return True;
			if (modern)
				WMMapWidget(optionRows[i]);
			else
				WMUnmapWidget(optionRows[i]);
			return False;
		}
	}
	return True;
}

static void relayoutOptions(int section)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	int f;

	if (section == S_WINDOWS)
		titleSizeShown();

	for (f = 0; f < wp.nframes[section]; f++)
		if (frameBoxes[section][f])
			layoutOptionFrame(section, f, wp.pw, font);
	WMReleaseFont(font);
}


/* --- Try it: the mouse, the touchpad, the touchscreen, the virtual keyboard ------------------ */

/*
 * At the bottom of the Mouse, Touchpad and Touchscreen pages, "Try it":
 * each one the device it is about, drawn, answering as it is used.
 *
 *   Mouse: a mouse whose buttons light up while held (left, middle, right,
 *   and the back and forward ones on its side), its wheel turning with the
 *   wheel, an arrow the way it went (tilted too); a page beside it scrolls
 *   the way the content would; a target answers a double click (with the
 *   double click time on the page now, saved or not).
 *
 *   Touchpad: a touchpad with as many fingers on it as the tap was made
 *   with (one: left, two: right, three: middle), where the pointer is, two
 *   fingers sliding when it scrolls (one along the right or the bottom edge,
 *   the edges marked, as Scroll with says); its click areas as Right click says;
 *   beside it what the swipes and the pinches do now; a double tap target.
 *
 *   Touchscreen: a tablet that takes the fingers as they are (every one
 *   drawn with its trail), a ring where a tap touched, a ring closing
 *   around a finger held still (the right button), a page dragged by one
 *   finger or two the way the scrolling on the page says; a double tap
 *   target. Under it a field to type in brings the virtual keyboard and a
 *   button shows it or hides it (waymaker --keyboard).
 */
#define TRY_AREA_H 170
#define TRY_TOUCH_H 200	/* the tablet: room for two hands */
#define TRY_RINGS 8
#define TRY_FINGERS 10
#define TRY_TRAIL 24
#define TRY_TICK 30
#define TRY_LIT_MS 700	/* the target lit after a double click */
#define TRY_RING_MS 500
#define TRY_TAP_MS 700	/* the fingers of a tap on the touchpad, fading */
#define TRY_WHEEL_MS 400	/* the wheel's arrow */
#define TRY_HOLD_MS 500	/* a finger held still: the right button (libwings' long press) */
#define TRY_SLOP 10

typedef struct {
	int section;
	WMFrame *frame, *area;
	WMLabel *status;
	WMTextField *field;
	WMButton *show;
	unsigned held;	/* the buttons held: bit b for button b */
	long lastPress;	/* ms of the last left press, for the double click */
	long litAt;	/* the double click: when the target lit */
	int scrollX, scrollY;	/* how far the content went */
	long wheelAt;	/* the wheel turned (the mouse) or two fingers scrolled (the touchpad) */
	int wheelWay;	/* 0 up, 1 down, 2 left, 3 right */
	struct {
		int x, y, fingers;	/* fingers: the touchpad's tap */
		long at;
	} rings[TRY_RINGS];
	int nextRing;
	struct {
		Bool down, moved, heldDone;
		int id;
		int x, y, x0, y0;
		long at;
		int trail[TRY_TRAIL][2], ntrail;
	} fingers[TRY_FINGERS];
	long lastTap;	/* the touchscreen: the last tap, for the double tap */
	int lastTapX, lastTapY;
	WMHandlerID timer;
	WMBox *box;	/* the frame's inside: the area, what to try, the field and its button */
} TryArea;

static TryArea tryAreas[3];
static int ntryAreas;

static long tryNow(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int tryFingersDown(TryArea *t)
{
	int i, n = 0;

	for (i = 0; i < TRY_FINGERS; i++)
		n += t->fingers[i].down;
	return n;
}

static Bool tryAnimating(TryArea *t)
{
	long now = tryNow();
	int i;

	if (t->litAt && now - t->litAt < TRY_LIT_MS)
		return True;
	if (t->wheelAt && now - t->wheelAt < TRY_WHEEL_MS)
		return True;
	if (tryFingersDown(t) > 0)
		return True;	/* a finger held: its ring closing */
	for (i = 0; i < TRY_RINGS; i++)
		if (t->rings[i].at && now - t->rings[i].at < (t->rings[i].fingers ? TRY_TAP_MS : TRY_RING_MS))
			return True;
	return False;
}

static void tryTick(void *data)
{
	TryArea *t = data;

	t->timer = NULL;
	WMRedisplayWidget(t->area);
	if (tryAnimating(t))
		t->timer = WMAddTimerHandler(TRY_TICK, tryTick, t);
}

static void tryAnimate(TryArea *t)
{
	WMRedisplayWidget(t->area);
	if (t->timer == NULL)
		t->timer = WMAddTimerHandler(TRY_TICK, tryTick, t);
}

/* an option of the page changed: what the drawing shows of it (the gestures, the click areas) */
/*
 * The scroll bars are every program's (WMGLOBAL): written as they are
 * chosen, so the open windows (WPrefs' own, the terminals) show them at
 * once; Revert writes back what was saved.
 */
static void applyScrollers(void)
{
	static const char *const keys[] = { "ScrollerStyle", "ScrollerPosition", "ScrollerVisibility", NULL };
	Bool changed = False;
	int i;

	if (wp.headless || wp.global == NULL)
		return;
	for (i = 0; keys[i]; i++) {
		Option *o = optionByKey(keys[i]);
		const char *v = stored(keys[i]);

		if (o == NULL || strcmp(v ? v : o->fallback, o->value) == 0)
			continue;
		WMSetUDStringForKey(wp.global, o->value, keys[i]);
		changed = True;
	}
	if (!changed)
		return;
	WMSaveUserDefaults(wp.global);
	WMReloadWidgetPalette(wp.scr);
}

/*
 * The look of every program, applied as it is chosen: InterfaceStyle sets the
 * title bars and the scroll bars to the same style (each may be changed
 * after), all written to WMGLOBAL at once; the programs and the compositor
 * read it again and draw in it, this window first.
 */
static void applyInterface(const Option *o)
{
	static const char *const keys[] = { "InterfaceStyle", "InterfaceCornerScale", "TitleBarStyle", "ScrollerStyle", NULL };
	int i;

	if (strcmp(o->key, "InterfaceStyle") == 0) {
		setValue(optionByKey("TitleBarStyle"), o->value);
		setValue(optionByKey("ScrollerStyle"), o->value);
		showValues(S_WINDOWS);
		showTitleButtons();
	}
	showLookCards();	/* the card of the look chosen */
	if (wp.headless || wp.global == NULL)
		return;
	for (i = 0; keys[i]; i++) {
		Option *k = optionByKey(keys[i]);

		if (k == NULL)
			continue;
		WMSetUDStringForKey(wp.global, k->value, keys[i]);
		free(k->saved);
		k->saved = strdup(k->value);
	}
	WMSaveUserDefaults(wp.global);
	WMReloadWidgetPalette(wp.scr);
}

static void tryOptionChanged(const Option *o)
{
	int i;

	if (strncmp(o->key, "Interface", 9) == 0) {
		applyInterface(o);
		return;
	}
	if (strncmp(o->key, "Scroller", 8) == 0)
		applyScrollers();

	for (i = 0; i < ntryAreas; i++)
		if (tryAreas[i].section == o->section && tryAreas[i].area)
			WMRedisplayWidget(tryAreas[i].area);
}

/* --- drawing ---------------------------------------------------------------------------- */

/* a color between two: pct of the second */
static WMColor *tryMix(WMColor *a, WMColor *b, int pct)
{
	return WMCreateRGBColor(wp.scr,
				(unsigned short)((WMRedComponentOfColor(a) * (100u - pct) + WMRedComponentOfColor(b) * (unsigned)pct) / 100u),
				(unsigned short)((WMGreenComponentOfColor(a) * (100u - pct) + WMGreenComponentOfColor(b) * (unsigned)pct) / 100u),
				(unsigned short)((WMBlueComponentOfColor(a) * (100u - pct) + WMBlueComponentOfColor(b) * (unsigned)pct) / 100u),
				True);
}

static void tryRoundRect(WMPainter *p, WMColor *c, int x, int y, int w, int h, int r)
{
	if (r * 2 > w)
		r = w / 2;
	if (r * 2 > h)
		r = h / 2;
	WMPaintFillRect(p, c, x + r, y, (unsigned)(w - 2 * r), (unsigned)h);
	WMPaintFillRect(p, c, x, y + r, (unsigned)w, (unsigned)(h - 2 * r));
	WMPaintCapsule(p, c, x + r, y + r, x + r, y + r, r);
	WMPaintCapsule(p, c, x + w - r, y + r, x + w - r, y + r, r);
	WMPaintCapsule(p, c, x + r, y + h - r, x + r, y + h - r, r);
	WMPaintCapsule(p, c, x + w - r, y + h - r, x + w - r, y + h - r, r);
}

/* a ring, or the part of it from the top going round (fraction 0..1) */
static void tryRing(WMPainter *p, WMColor *c, double cx, double cy, double rad, double width, double fraction)
{
	int k, steps = 48;

	for (k = 0; k < steps && k < fraction * steps; k++) {
		double a0 = -1.5707963 + k * 6.2831853 / steps, a1 = -1.5707963 + (k + 1) * 6.2831853 / steps;

		WMPaintCapsule(p, c, cx + rad * cos(a0), cy + rad * sin(a0), cx + rad * cos(a1), cy + rad * sin(a1), width);
	}
}

/* a chevron pointing a way: 0 up, 1 down, 2 left, 3 right */
static void tryChevron(WMPainter *p, WMColor *c, double x, double y, int way, double size)
{
	double dx = way == 2 ? -1 : way == 3 ? 1 : 0, dy = way == 0 ? -1 : way == 1 ? 1 : 0;
	double px = -dy, py = dx;	/* across */

	WMPaintCapsule(p, c, x + dx * size / 2, y + dy * size / 2, x - dx * size / 2 + px * size, y - dy * size / 2 + py * size,
		       1.6);
	WMPaintCapsule(p, c, x + dx * size / 2, y + dy * size / 2, x - dx * size / 2 - px * size, y - dy * size / 2 - py * size,
		       1.6);
}

/* a text cut with an ellipsis to fit */
static void tryFitted(WMPainter *p, WMFont *font, WMColor *c, int x, int y, int room, const char *text)
{
	char buf[256];
	size_t n;

	snprintf(buf, sizeof(buf), "%s", text);
	n = strlen(buf);
	if (room <= 0)
		return;
	if (WMWidthOfString(font, buf, (int)n) > room) {
		while (n > 0) {
			n--;
			while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80)
				n--;
			if (n + 4 > sizeof(buf))
				continue;
			strcpy(buf + n, "\xe2\x80\xa6");
			if (WMWidthOfString(font, buf, -1) <= room)
				break;
		}
	}
	WMPaintString(p, font, c, x, y, buf, -1);
}

/* a page of text, its lines moved as the content scrolls */
static void tryPage(WMPainter *p, int x, int y, int w, int h, int scroll)
{
	static const int lengths[] = { 92, 70, 84, 48, 0, 88, 76, 94, 60, 0, 80, 66 };
	WMColor *base = WMBaseColor(wp.scr), *text = WMTextColor(wp.scr), *gray = WMGrayColor(wp.scr);
	WMColor *line = tryMix(base, text, 30), *edge = tryMix(gray, text, 35), *head = tryMix(base, text, 55);
	int k, n = 12, step = 12, period = n * step, off = ((scroll % period) + period) % period;
	int r = WMInterfaceCornerRadius(wp.scr, WICSmall);	/* a page of the interface: its corners, none in the classic look */

	tryRoundRect(p, edge, x - 1, y - 1, w + 2, h + 2, r ? r + 1 : 0);
	tryRoundRect(p, base, x, y, w, h, r);
	WMPainterPushClip(p, x + 1, y + 2, (unsigned)(w - 2), (unsigned)(h - 4));
	for (k = -1; k * step < h + period; k++) {
		int i = ((k % n) + n) % n, ly = y + 6 + k * step + off - period;

		if (lengths[i] == 0)
			continue;
		WMPaintFillRect(p, i == 0 ? head : line, x + 8, ly, (unsigned)((w - 16) * lengths[i] / 100), i == 0 ? 5 : 4);
	}
	WMPainterPopClip(p);
	WMReleaseColor(base);
	WMReleaseColor(text);
	WMReleaseColor(gray);
	WMReleaseColor(line);
	WMReleaseColor(edge);
	WMReleaseColor(head);
}

/* the double click target, lit by one and fading */
static void tryPaintTarget(WMPainter *p, TryArea *t, int cx, int cy, int r)
{
	WMColor *face = WMGrayColor(wp.scr), *text = WMTextColor(wp.scr), *accent = WMAccentColor(wp.scr);
	WMColor *white = WMWhiteColor(wp.scr), *edge = tryMix(face, text, 35);
	WMFont *bold = WMBoldSystemFontOfSize(wp.scr, 12);
	long now = tryNow();
	float lit = t->litAt && now - t->litAt < TRY_LIT_MS ? 1.0f - (float)(now - t->litAt) / TRY_LIT_MS : 0.0f;
	const char *label = t->section == S_MOUSE ? _("Double click") : _("Double tap");
	int tw = WMWidthOfString(bold, label, -1);

	WMPaintCapsule(p, edge, cx, cy, cx, cy, r + 1.5);
	WMPaintCapsule(p, face, cx, cy, cx, cy, r);
	tryRing(p, edge, cx, cy, r * 0.62, 1.0, 1.0);
	if (lit > 0.0f) {
		WMPainterSetOpacity(p, lit);
		WMPaintCapsule(p, accent, cx, cy, cx, cy, r);
		WMPainterSetOpacity(p, 1.0f);
	}
	if (tw > 2 * r - 8) {
		/* two words: one under the other */
		const char *space = strchr(label, ' ');

		if (space) {
			int w1 = WMWidthOfString(bold, label, (int)(space - label)), w2 = WMWidthOfString(bold, space + 1, -1);
			int fh = (int)WMFontHeight(bold);

			WMPaintString(p, bold, lit > 0.5f ? white : text, cx - w1 / 2, cy - fh, label, (int)(space - label));
			WMPaintString(p, bold, lit > 0.5f ? white : text, cx - w2 / 2, cy, space + 1, -1);
		}
	} else {
		WMPaintString(p, bold, lit > 0.5f ? white : text, cx - tw / 2, cy - (int)WMFontHeight(bold) / 2, label, -1);
	}
	WMReleaseFont(bold);
	WMReleaseColor(face);
	WMReleaseColor(text);
	WMReleaseColor(accent);
	WMReleaseColor(white);
	WMReleaseColor(edge);
}

/* where things go in an area: the page at the left, the target, the device at the right */
static void tryMouseLayout(TryArea *t, int *pageW, int *tx, int *mcx, int *mtop, int *mh)
{
	WMSize size = WMGetViewSize(WMWidgetView(t->area));
	int W = (int)size.width, H = (int)size.height;

	*pageW = W >= 480 ? 130 : 96;
	*mh = H - 28 > 150 ? 150 : H - 28;
	*mtop = (H - *mh) / 2;
	*mcx = W - 64;
	*tx = (12 + *pageW + (*mcx - 120)) / 2;
}

static void paintTryMouse(WMPainter *p, TryArea *t, int W, int H)
{
	WMColor *face = WMGrayColor(wp.scr), *text = WMTextColor(wp.scr), *accent = WMAccentColor(wp.scr);
	WMColor *base = WMBaseColor(wp.scr), *edge = tryMix(face, text, 55), *shell = tryMix(base, face, 45);
	WMColor *dim = tryMix(face, text, 60);
	WMFont *small = WMSystemFontOfSize(wp.scr, 10);
	long now = tryNow();
	int pageW, tx, cx, top, mh, R = 40, split, k;
	Bool wheelLit = t->wheelAt && now - t->wheelAt < TRY_WHEEL_MS;

	(void)W;
	tryMouseLayout(t, &pageW, &tx, &cx, &top, &mh);
	tryPage(p, 12, 12, pageW, H - 24, t->scrollY);
	tryPaintTarget(p, t, tx, H / 2, 44);

	/* the body: a long rounded shape, its outline darker */
	split = top + 56;
	WMPaintCapsule(p, edge, cx, top + R, cx, top + mh - R, R + 1.5);
	WMPaintCapsule(p, shell, cx, top + R, cx, top + mh - R, R);
	/* the left and the right buttons: the top of the body, each half lit while held */
	for (k = 0; k < 2; k++) {
		Bool on = (t->held & (1u << (k == 0 ? 1 : 3))) != 0;

		if (!on)
			continue;
		WMPainterPushClip(p, k == 0 ? cx - R - 2 : cx + 1, top - 2, (unsigned)(R + 1), (unsigned)(split - top + 1));
		WMPaintCapsule(p, accent, cx, top + R, cx, top + mh - R, R - 1);
		WMPainterPopClip(p);
	}
	WMPaintLine(p, edge, cx, top + 1, cx, split);
	WMPaintLine(p, edge, cx - R + 1, split, cx + R - 1, split);
	/* the wheel: lit while the middle button is held or as it turns, its ridges turning */
	{
		int wy0 = top + 14, wy1 = top + 40;
		Bool on = (t->held & (1u << 2)) != 0 || wheelLit;

		WMPaintCapsule(p, edge, cx, wy0, cx, wy1, 7.5);
		WMPaintCapsule(p, on ? accent : face, cx, wy0, cx, wy1, 6);
		WMPainterPushClip(p, cx - 6, wy0 - 6, 12, (unsigned)(wy1 - wy0 + 12));
		for (k = -1; k < 8; k++) {
			int ry = wy0 - 6 + ((k * 5 - t->scrollY) % 40 + 40) % 40;

			if (ry < wy1 + 6)
				WMPaintFillRect(p, edge, cx - 4, ry, 8, 1);
		}
		WMPainterPopClip(p);
		if (wheelLit) {
			float q = 1.0f - (float)(now - t->wheelAt) / TRY_WHEEL_MS;

			WMPainterSetOpacity(p, q);
			if (t->wheelWay == 0)
				tryChevron(p, accent, cx, wy0 - 14, 0, 6);
			else if (t->wheelWay == 1)
				tryChevron(p, accent, cx, wy1 + 14, 1, 6);
			else
				tryChevron(p, accent, t->wheelWay == 2 ? cx - 16 : cx + 16, (wy0 + wy1) / 2, t->wheelWay, 6);
			WMPainterSetOpacity(p, 1.0f);
		}
	}
	/* the side buttons, where the thumb is: forward over back */
	for (k = 0; k < 2; k++) {
		int by = split + 14 + k * 22, b = k == 0 ? 9 : 8;
		Bool on = (t->held & (1u << b)) != 0;
		const char *name = k == 0 ? _("Forward") : _("Back");
		int nw = WMWidthOfString(small, name, -1);

		WMPaintCapsule(p, edge, cx - R + 1, by, cx - R + 1, by + 12, 4.5);
		WMPaintCapsule(p, on ? accent : face, cx - R + 1, by, cx - R + 1, by + 12, 3.2);
		WMPaintLine(p, dim, cx - R - 8, by + 6, cx - R - 4, by + 6);
		WMPaintString(p, small, on ? accent : dim, cx - R - 12 - nw, by + 6 - (int)WMFontHeight(small) / 2, name, -1);
	}
	WMReleaseFont(small);
	WMReleaseColor(face);
	WMReleaseColor(text);
	WMReleaseColor(accent);
	WMReleaseColor(base);
	WMReleaseColor(edge);
	WMReleaseColor(shell);
	WMReleaseColor(dim);
}

/* the touchpad: its place, and the legend of the gestures beside it when there is room */
static void tryPadLayout(TryArea *t, WMRect *pad, int *tx, int *legendX)
{
	WMSize size = WMGetViewSize(WMWidgetView(t->area));
	int W = (int)size.width, H = (int)size.height;
	Bool legend = W >= 540;
	int pw = legend ? (W - 12 - 200 - 16 - 130 > 230 ? 230 : W - 12 - 200 - 16 - 130) : W - 150 > 260 ? 260 : W - 150;

	*legendX = legend ? W - 12 - 200 : -1;
	pad->size.width = (unsigned)pw;
	pad->size.height = (unsigned)(H - 24);
	pad->pos.x = legend ? *legendX - 16 - pw : W - 12 - pw;
	pad->pos.y = 12;
	*tx = (12 + pad->pos.x) / 2;
}

static const char *tryChoiceTitle(const char *key)
{
	Option *o = optionByKey(key);
	int i;

	if (o == NULL || o->titles == NULL)
		return "";
	i = choiceIndex(o);
	return _(o->titles[i >= 0 ? i : 0]);
}

/* n fingers in a row, centered at x, y */
static void tryFingerDots(WMPainter *p, WMColor *c, double x, double y, int n, double r)
{
	int k;

	for (k = 0; k < n; k++)
		WMPaintCapsule(p, c, x + (k - (n - 1) / 2.0) * (r * 2.4), y, x + (k - (n - 1) / 2.0) * (r * 2.4), y, r);
}

static void paintTryTouchpad(WMPainter *p, TryArea *t, int W, int H)
{
	WMColor *face = WMGrayColor(wp.scr), *text = WMTextColor(wp.scr), *accent = WMAccentColor(wp.scr);
	WMColor *base = WMBaseColor(wp.scr), *edge = tryMix(face, text, 50), *surface = tryMix(base, face, 70);
	WMColor *dim = tryMix(face, text, 65), *lineC = tryMix(surface, text, 22);
	WMFont *small = WMSystemFontOfSize(wp.scr, 11), *bold = WMBoldSystemFontOfSize(wp.scr, 11);
	long now = tryNow();
	WMRect pad;
	int tx, lx, i, px, py, pw, ph, areaH = 30;
	Option *method = optionByKey("TouchpadClickMethod"), *scroll = optionByKey("TouchpadScrollMethod");
	Bool areas = method == NULL || strcmp(method->value, "Areas") == 0;
	/* libinput's edge scrolling: the right edge scrolls up and down, the bottom one sideways */
	Bool edges = scroll && strcmp(scroll->value, "Edge") == 0, noScroll = scroll && strcmp(scroll->value, "None") == 0;
	int edgeW = 14;

	(void)W;
	tryPadLayout(t, &pad, &tx, &lx);
	tryPaintTarget(p, t, tx, H / 2, 44);
	px = pad.pos.x;
	py = pad.pos.y;
	pw = (int)pad.size.width;
	ph = (int)pad.size.height;
	/* the pad: a rounded glass, its click areas along the bottom as Right click says */
	tryRoundRect(p, edge, px - 2, py - 2, pw + 4, ph + 4, 14);
	tryRoundRect(p, surface, px, py, pw, ph, 12);
	for (i = 0; i < 2; i++) {
		Bool on = (t->held & (1u << (i == 0 ? 1 : 3))) != 0;

		if (!on)
			continue;
		WMPainterPushClip(p, i == 0 ? px : px + pw / 2 + 1, py + ph - areaH, (unsigned)(pw / 2), (unsigned)areaH);
		WMPainterSetOpacity(p, 0.55f);
		tryRoundRect(p, accent, px, py, pw, ph, 12);
		WMPainterSetOpacity(p, 1.0f);
		WMPainterPopClip(p);
	}
	if (areas) {
		WMPaintFillRect(p, lineC, px + 10, py + ph - areaH, (unsigned)(pw - 20), 1);
		WMPaintFillRect(p, lineC, px + pw / 2, py + ph - areaH + 6, 1, (unsigned)(areaH - 12));
	}
	/* the edges that scroll: a strip along the right edge and one along the bottom, their arrows */
	if (edges) {
		WMPaintFillRect(p, lineC, px + pw - edgeW, py + 10, 1, (unsigned)(ph - edgeW - 10));
		WMPaintFillRect(p, lineC, px + 10, py + ph - edgeW, (unsigned)(pw - edgeW - 10), 1);
		tryChevron(p, lineC, px + pw - edgeW / 2.0, py + 14, 0, 3);
		tryChevron(p, lineC, px + pw - edgeW / 2.0, py + ph - edgeW - 6, 1, 3);
		tryChevron(p, lineC, px + 14, py + ph - edgeW / 2.0, 2, 3);
		tryChevron(p, lineC, px + pw - edgeW - 6, py + ph - edgeW / 2.0, 3, 3);
	}
	/* the taps: as many fingers as made them, where the pointer was, fading */
	for (i = 0; i < TRY_RINGS; i++) {
		long age = now - t->rings[i].at;
		double q;

		if (t->rings[i].at == 0 || t->rings[i].fingers == 0 || age >= TRY_TAP_MS)
			continue;
		q = (double)age / TRY_TAP_MS;
		WMPainterSetOpacity(p, (float)(0.85 * (1.0 - q)));
		tryFingerDots(p, accent, t->rings[i].x, t->rings[i].y, t->rings[i].fingers, 8 + 4 * q);
		WMPainterSetOpacity(p, 1.0f);
	}
	/*
	 * scrolling, as Scroll with says: two fingers sliding the way they went, or one
	 * along the right edge (up and down) or the bottom one (sideways); none without it
	 */
	if (!noScroll && t->wheelAt && now - t->wheelAt < TRY_WHEEL_MS) {
		double q = (double)(now - t->wheelAt) / TRY_WHEEL_MS, d = (q - 0.5) * 36;
		double cx = px + pw / 2.0, cy = py + (ph - areaH) / 2.0;
		double dx = t->wheelWay == 2 ? -d : t->wheelWay == 3 ? d : 0, dy = t->wheelWay == 0 ? -d : t->wheelWay == 1 ? d : 0;

		if (edges && t->wheelWay <= 1) {
			cx = px + pw - edgeW / 2.0;
			cy = py + (ph - edgeW) / 2.0;
		} else if (edges) {
			cx = px + (pw - edgeW) / 2.0;
			cy = py + ph - edgeW / 2.0;
		}
		WMPainterSetOpacity(p, (float)(1.0 - q * 0.7));
		tryFingerDots(p, accent, cx + dx, cy + dy, edges ? 1 : 2, edges ? 6 : 8);
		WMPainterSetOpacity(p, 1.0f);
	}
	/* the gestures: what they do now */
	if (lx >= 0) {
		static const struct {
			const char *key;
			int fingers, way;	/* way: 0 up, 1 down, 4 sideways, 5 pinch in, 6 pinch out */
		} gestures[] = { { "TouchpadSwipe3Horizontal", 3, 4 }, { "TouchpadSwipe3Up", 3, 0 }, { "TouchpadSwipe3Down", 3, 1 },
				 { "TouchpadSwipe4Horizontal", 4, 4 }, { "TouchpadPinchIn", 2, 5 }, { "TouchpadPinchOut", 2, 6 } };
		int g, ly = 12, rowH = (H - 24 - 18) / 6;

		WMPaintString(p, bold, text, lx, ly, _("Gestures"), -1);
		ly += 18;
		for (g = 0; g < 6; g++, ly += rowH) {
			double cy = ly + rowH / 2.0, ix = lx + 22;
			int n = gestures[g].fingers;

			tryFingerDots(p, dim, ix, cy, n, 2.6);
			switch (gestures[g].way) {
			case 0:
			case 1:
				tryChevron(p, dim, ix, gestures[g].way == 0 ? cy - 7 : cy + 7, gestures[g].way, 3);
				break;
			case 4:
				tryChevron(p, dim, ix - 3 * n - 6, cy, 2, 3);
				tryChevron(p, dim, ix + 3 * n + 6, cy, 3, 3);
				break;
			default:
				tryChevron(p, dim, ix - 13, cy, gestures[g].way == 5 ? 3 : 2, 3);
				tryChevron(p, dim, ix + 13, cy, gestures[g].way == 5 ? 2 : 3, 3);
				break;
			}
			tryFitted(p, small, text, lx + 52, (int)cy - (int)WMFontHeight(small) / 2, 200 - 52,
				  tryChoiceTitle(gestures[g].key));
		}
	}
	WMReleaseFont(small);
	WMReleaseFont(bold);
	WMReleaseColor(face);
	WMReleaseColor(text);
	WMReleaseColor(accent);
	WMReleaseColor(base);
	WMReleaseColor(edge);
	WMReleaseColor(surface);
	WMReleaseColor(dim);
	WMReleaseColor(lineC);
}

/* the tablet: its screen, the target in it, the page at its right */
static void tryTabletLayout(TryArea *t, WMRect *screen, int *tx, WMRect *page)
{
	WMSize size = WMGetViewSize(WMWidgetView(t->area));
	int W = (int)size.width, H = (int)size.height;
	int pw;

	screen->pos.x = 12 + 16;
	screen->pos.y = 8 + 12;
	screen->size.width = (unsigned)(W - 24 - 32);
	screen->size.height = (unsigned)(H - 16 - 24);
	pw = W >= 480 ? 140 : 100;
	page->pos.x = screen->pos.x + (int)screen->size.width - pw - 12;
	page->pos.y = screen->pos.y + 10;
	page->size.width = (unsigned)pw;
	page->size.height = screen->size.height - 20;
	*tx = screen->pos.x + (page->pos.x - screen->pos.x) / 2;
}

static void paintTryTouch(WMPainter *p, TryArea *t, int W, int H)
{
	WMColor *face = WMGrayColor(wp.scr), *text = WMTextColor(wp.scr), *accent = WMAccentColor(wp.scr);
	/* the bezel dark in any theme, as tablets are; a line around it where the page is dark too */
	WMColor *base = WMBaseColor(wp.scr), *bezel = WMCreateRGBColor(wp.scr, 0x2400, 0x2400, 0x2800, True);
	WMColor *rim = tryMix(face, text, 40), *glass = tryMix(base, face, 30);
	WMColor *white = WMWhiteColor(wp.scr);
	WMFont *small = WMBoldSystemFontOfSize(wp.scr, 10);
	long now = tryNow();
	WMRect screen, page;
	int tx, i, k;

	tryTabletLayout(t, &screen, &tx, &page);
	/* the tablet: a dark bezel around its screen, the camera at the top */
	tryRoundRect(p, rim, 11, 7, W - 22, H - 14, 17);
	tryRoundRect(p, bezel, 12, 8, W - 24, H - 16, 16);
	WMPaintCapsule(p, glass, W / 2.0, 14, W / 2.0, 14, 2.2);
	tryRoundRect(p, glass, screen.pos.x, screen.pos.y, (int)screen.size.width, (int)screen.size.height, 4);
	WMPainterPushClip(p, screen.pos.x, screen.pos.y, screen.size.width, screen.size.height);
	tryPaintTarget(p, t, tx, screen.pos.y + (int)screen.size.height / 2, 40);
	tryPage(p, page.pos.x, page.pos.y, (int)page.size.width, (int)page.size.height, t->scrollY);
	/* the taps: rings growing where they touched */
	for (i = 0; i < TRY_RINGS; i++) {
		long age = now - t->rings[i].at;
		double q;

		if (t->rings[i].at == 0 || t->rings[i].fingers || age >= TRY_RING_MS)
			continue;
		q = (double)age / TRY_RING_MS;
		WMPainterSetOpacity(p, (float)(1.0 - q));
		tryRing(p, accent, t->rings[i].x, t->rings[i].y, 8 + 26 * q, 1.5, 1.0);
		WMPainterSetOpacity(p, 1.0f);
	}
	/* the fingers down: their trails, a disc under each, the ring of a hold closing */
	for (i = 0; i < TRY_FINGERS; i++) {
		char num[8];
		int nw;

		if (!t->fingers[i].down)
			continue;
		for (k = 1; k < t->fingers[i].ntrail; k++) {
			WMPainterSetOpacity(p, (float)k / (float)t->fingers[i].ntrail * 0.6f);
			WMPaintCapsule(p, accent, t->fingers[i].trail[k - 1][0], t->fingers[i].trail[k - 1][1], t->fingers[i].trail[k][0],
				       t->fingers[i].trail[k][1], 3);
		}
		WMPainterSetOpacity(p, 0.35f);
		WMPaintCapsule(p, accent, t->fingers[i].x, t->fingers[i].y, t->fingers[i].x, t->fingers[i].y, 18);
		WMPainterSetOpacity(p, 1.0f);
		WMPaintCapsule(p, accent, t->fingers[i].x, t->fingers[i].y, t->fingers[i].x, t->fingers[i].y, 9);
		snprintf(num, sizeof(num), "%d", i + 1);
		nw = WMWidthOfString(small, num, -1);
		WMPaintString(p, small, white, t->fingers[i].x - nw / 2, t->fingers[i].y - (int)WMFontHeight(small) / 2, num, -1);
		if (!t->fingers[i].moved) {
			double q = (double)(now - t->fingers[i].at) / TRY_HOLD_MS;

			if (q > 0.15)
				tryRing(p, accent, t->fingers[i].x, t->fingers[i].y, 22, 2, q > 1 ? 1 : q);
		}
	}
	WMPainterPopClip(p);
	WMReleaseFont(small);
	WMReleaseColor(face);
	WMReleaseColor(text);
	WMReleaseColor(accent);
	WMReleaseColor(base);
	WMReleaseColor(bezel);
	WMReleaseColor(rim);
	WMReleaseColor(glass);
	WMReleaseColor(white);
}

static void paintTry(WMView *view, WMPainter *p, void *data)
{
	TryArea *t = data;
	WMSize size = WMGetViewSize(view);
	WMColor *face = WMGrayColor(wp.scr);

	WMPaintFillRect(p, face, 0, 0, size.width, size.height);
	if (t->section == S_MOUSE)
		paintTryMouse(p, t, (int)size.width, (int)size.height);
	else if (t->section == S_TOUCHPAD)
		paintTryTouchpad(p, t, (int)size.width, (int)size.height);
	else
		paintTryTouch(p, t, (int)size.width, (int)size.height);
	WMReleaseColor(face);
}

/* --- what the device does ---------------------------------------------------------------- */

static const char *tryButtonName(unsigned b)
{
	switch (b) {
	case 1:
		return _("Left button pressed");
	case 2:
		return _("Middle button pressed");
	case 3:
		return _("Right button pressed");
	case 8:
		return _("Back button pressed");
	case 9:
		return _("Forward button pressed");
	default:
		return _("A button pressed");
	}
}

/* where the double click target of the area is */
static void tryTargetOf(TryArea *t, int *cx, int *cy, int *r)
{
	WMSize size = WMGetViewSize(WMWidgetView(t->area));

	if (t->section == S_MOUSE) {
		int pageW, mcx, mtop, mh;

		tryMouseLayout(t, &pageW, cx, &mcx, &mtop, &mh);
		*cy = (int)size.height / 2;
		*r = 44;
	} else if (t->section == S_TOUCHPAD) {
		WMRect pad;
		int lx;

		tryPadLayout(t, &pad, cx, &lx);
		*cy = (int)size.height / 2;
		*r = 44;
	} else {
		WMRect screen, page;

		tryTabletLayout(t, &screen, cx, &page);
		*cy = screen.pos.y + (int)screen.size.height / 2;
		*r = 40;
	}
}

static Bool tryOnTarget(TryArea *t, int x, int y)
{
	int cx, cy, r;

	tryTargetOf(t, &cx, &cy, &r);
	return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

static long tryDoubleClickTime(void)
{
	Option *dc = optionByKey("DoubleClickTime");

	return dc && dc->value ? atol(dc->value) : 250;
}

static Bool tryNaturalTouch(void)
{
	Option *o = optionByKey("TouchscreenNaturalScrolling");

	return o == NULL || isYes(o->value);
}

static void tryAddRing(TryArea *t, int x, int y, int fingers)
{
	t->rings[t->nextRing].x = x;
	t->rings[t->nextRing].y = y;
	t->rings[t->nextRing].fingers = fingers;
	t->rings[t->nextRing].at = tryNow();
	t->nextRing = (t->nextRing + 1) % TRY_RINGS;
}

/* the touchpad: where the pointer is in the area, on the pad */
static void tryOnPad(TryArea *t, int x, int y, int *px, int *py)
{
	WMSize size = WMGetViewSize(WMWidgetView(t->area));
	WMRect pad;
	int tx, lx;

	tryPadLayout(t, &pad, &tx, &lx);
	*px = pad.pos.x + 14 + (int)((long)x * ((int)pad.size.width - 28) / (long)(size.width > 0 ? size.width : 1));
	*py = pad.pos.y + 14 + (int)((long)y * ((int)pad.size.height - 48) / (long)(size.height > 0 ? size.height : 1));
}

/* a finger of the touchscreen as it is (TouchMask): drawn, its taps, holds and drags told */
static void tryTouch(TryArea *t, WMEvent *ev)
{
	long now = tryNow();
	int i, slot = -1, down;
	char line[128];

	for (i = 0; i < TRY_FINGERS; i++)
		if (t->fingers[i].down && t->fingers[i].id == ev->touchId)
			slot = i;
	if (ev->type == TouchBegin) {
		for (i = 0; i < TRY_FINGERS && slot < 0; i++)
			if (!t->fingers[i].down)
				slot = i;
		if (slot < 0)
			return;
		memset(&t->fingers[slot], 0, sizeof(t->fingers[slot]));
		t->fingers[slot].down = True;
		t->fingers[slot].id = ev->touchId;
		t->fingers[slot].x = t->fingers[slot].x0 = ev->x;
		t->fingers[slot].y = t->fingers[slot].y0 = ev->y;
		t->fingers[slot].at = now;
		t->fingers[slot].trail[0][0] = ev->x;
		t->fingers[slot].trail[0][1] = ev->y;
		t->fingers[slot].ntrail = 1;
		down = tryFingersDown(t);
		if (down > 1) {
			snprintf(line, sizeof(line), _("%d fingers on the screen"), down);
			WMSetLabelText(t->status, line);
		} else {
			WMSetLabelText(t->status, _("A finger on the screen"));
		}
		tryAnimate(t);
		return;
	}
	if (slot < 0)
		return;
	if (ev->type == TouchUpdate) {
		int dy = ev->y - t->fingers[slot].y, n = t->fingers[slot].ntrail;

		t->fingers[slot].x = ev->x;
		t->fingers[slot].y = ev->y;
		if (abs(ev->x - t->fingers[slot].x0) > TRY_SLOP || abs(ev->y - t->fingers[slot].y0) > TRY_SLOP)
			t->fingers[slot].moved = True;
		if (n == TRY_TRAIL) {
			memmove(t->fingers[slot].trail[0], t->fingers[slot].trail[1], sizeof(t->fingers[slot].trail[0]) * (TRY_TRAIL - 1));
			n--;
		}
		t->fingers[slot].trail[n][0] = ev->x;
		t->fingers[slot].trail[n][1] = ev->y;
		t->fingers[slot].ntrail = n + 1;
		if (t->fingers[slot].moved) {
			/* the content goes with the fingers, or the other way: as the page says */
			down = tryFingersDown(t);
			t->scrollY += (tryNaturalTouch() ? dy : -dy) / (down > 1 ? down : 1);
			WMSetLabelText(t->status, down > 1 ? _("Two fingers scrolling") : _("Dragging"));
		} else if (!t->fingers[slot].heldDone && now - t->fingers[slot].at >= TRY_HOLD_MS) {
			t->fingers[slot].heldDone = True;
			WMSetLabelText(t->status, _("Held: the right button (a menu)"));
		}
		WMRedisplayWidget(t->area);
		return;
	}
	/* TouchEnd, TouchCancel: a tap when it did not move nor stay */
	if (ev->type == TouchEnd && !t->fingers[slot].moved) {
		if (now - t->fingers[slot].at >= TRY_HOLD_MS) {
			WMSetLabelText(t->status, _("Held: the right button (a menu)"));
		} else {
			int x = t->fingers[slot].x, y = t->fingers[slot].y;
			long dct = tryDoubleClickTime();

			tryAddRing(t, x, y, 0);
			if (t->lastTap && now - t->lastTap <= dct && abs(x - t->lastTapX) < 40 && abs(y - t->lastTapY) < 40) {
				Bool on = tryOnTarget(t, x, y);

				if (on)
					t->litAt = now;
				snprintf(line, sizeof(line), on ? _("Double tap on the target (within %ld ms)") :
					 _("Double tap (within %ld ms)"), now - t->lastTap);
				WMSetLabelText(t->status, line);
				t->lastTap = 0;
			} else {
				t->lastTap = now;
				t->lastTapX = x;
				t->lastTapY = y;
				WMSetLabelText(t->status, _("Tap"));
			}
		}
	}
	t->fingers[slot].down = False;
	tryAnimate(t);
}

static void tryEvent(WMEvent *ev, void *data)
{
	TryArea *t = data;
	long dct = tryDoubleClickTime(), now = tryNow();
	char line[128];

	if (ev->type == TouchBegin || ev->type == TouchUpdate || ev->type == TouchEnd || ev->type == TouchCancel) {
		tryTouch(t, ev);
		return;
	}
	if (ev->type == ButtonPress && ev->button >= Button4 && ev->button <= Button7) {
		/* the wheel, the fingers: the content goes as it would */
		static const char *const wheelWays[] = { N_("Wheel up"), N_("Wheel down"), N_("Wheel tilted left"),
							 N_("Wheel tilted right") };
		static const char *const fingerWays[] = { N_("Scrolling up"), N_("Scrolling down"), N_("Scrolling left"),
							  N_("Scrolling right") };
		int step = 6;

		t->scrollY += ev->button == Button4 ? step : ev->button == Button5 ? -step : 0;
		t->scrollX += ev->button == Button6 ? step : ev->button == Button7 ? -step : 0;
		t->wheelWay = (int)(ev->button - Button4);
		t->wheelAt = now;
		snprintf(line, sizeof(line), "%s", _((t->section == S_MOUSE ? wheelWays : fingerWays)[ev->button - Button4]));
		WMSetLabelText(t->status, line);
		tryAnimate(t);
		return;
	}
	if (ev->type == ButtonPress) {
		if (ev->button < 32)
			t->held |= 1u << ev->button;
		if (t->section == S_TOUCH)
			tryAddRing(t, ev->x, ev->y, 0);
		if (t->section == S_TOUCHPAD && (ev->button == Button1 || ev->button == Button2 || ev->button == Button3)) {
			/* a tap of one finger is the left button, two the right one, three the middle one */
			int px, py;

			tryOnPad(t, ev->x, ev->y, &px, &py);
			tryAddRing(t, px, py, ev->button == Button1 ? 1 : ev->button == Button3 ? 2 : 3);
		}
		if (ev->button == Button1 && t->lastPress && now - t->lastPress <= dct) {
			Bool onTarget = tryOnTarget(t, ev->x, ev->y);

			if (onTarget)
				t->litAt = now;
			snprintf(line, sizeof(line),
				 t->section != S_MOUSE ? (onTarget ? _("Double tap on the target (within %ld ms)") :
							  _("Double tap (within %ld ms)")) :
				 (onTarget ? _("Double click on the target (within %ld ms)") : _("Double click (within %ld ms)")),
				 now - t->lastPress);
			t->lastPress = 0;
		} else {
			if (ev->button == Button1)
				t->lastPress = now;
			if (t->section == S_TOUCHPAD && ev->button == Button1)
				snprintf(line, sizeof(line), "%s", _("One finger: the left button"));
			else if (t->section == S_TOUCHPAD && ev->button == Button3)
				snprintf(line, sizeof(line), "%s", _("Two fingers: the right button"));
			else if (t->section == S_TOUCHPAD && ev->button == Button2)
				snprintf(line, sizeof(line), "%s", _("Three fingers: the middle button"));
			else
				snprintf(line, sizeof(line), "%s", t->section == S_TOUCH && ev->button == Button1 ? _("Tap") :
					 tryButtonName(ev->button));
		}
		WMSetLabelText(t->status, line);
		tryAnimate(t);
	} else if (ev->type == ButtonRelease) {
		if (ev->button < 32)
			t->held &= ~(1u << ev->button);
		WMRedisplayWidget(t->area);
	}
}

/* the virtual keyboard of the session shown or hidden: as waymaker --keyboard */
static void tryShowKeyboard(WMWidget *w, void *data)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	TryArea *t = data;
	char path[512];
	long pid = 0;
	FILE *f;

	(void)w;
	if (dir == NULL || display == NULL || strchr(display, '/'))
		return;
	snprintf(path, sizeof(path), "%s/waymaker-%s.pid", dir, display);
	if ((f = fopen(path, "r")) == NULL)
		return;
	if (fscanf(f, "%ld", &pid) != 1)
		pid = 0;
	fclose(f);
	if (pid > 1)
		kill((pid_t)pid, SIGRTMIN + 1);
	if (t && t->field)
		WMSetFocusToWidget(t->field);
}

static int tryAreaHeight(int section)
{
	return section == S_TOUCH ? TRY_TOUCH_H : TRY_AREA_H;
}

/* the "Try it" frame at the bottom of a page of options: the area, what to try (wrapped), the touchscreen's field */
static void createTry(int section)
{
	TryArea *t;
	WMFrame *panel = wp.panels[section];
	int ah = tryAreaHeight(section);
	WMBox *row;

	if (ntryAreas >= 3 || wp.nframes[section] >= MAX_FRAMES)
		return;
	t = &tryAreas[ntryAreas++];
	memset(t, 0, sizeof(*t));
	t->section = section;
	t->frame = WMCreateFrame(panel);
	WMSetFrameTitle(t->frame, _("Try it"));
	wp.frames[section][wp.nframes[section]++] = t->frame;
	t->box = frameBox(t->frame, 6);
	t->area = WMCreateFrame(t->box);
	WMSetFrameRelief(t->area, WRFlat);
	WMSetWidgetPreferredSize(t->area, 200, (unsigned)ah);	/* a drawing: its own height, the page's width */
	WMSetViewPaintProc(WMWidgetView(t->area), paintTry, t);
	WMCreateEventHandler(WMWidgetView(t->area),
			     ButtonPressMask | ButtonReleaseMask | (section == S_TOUCH ? TouchMask : 0), tryEvent, t);
	WMSetViewHandlesWheel(WMWidgetView(t->area), True);	/* the wheel in the box is the box's, not the page's */
	WMAddBoxWidget(t->box, t->area, False, True);
	t->status = WMCreateLabel(t->box);
	WMSetLabelWraps(t->status, True);
	WMSetLabelText(t->status, section == S_MOUSE ? _("Click the buttons, double click the target, turn the wheel.") :
		       section == S_TOUCHPAD ? _("Tap with one, two or three fingers, double tap the target, scroll with two.") :
		       _("Touch the tablet with your fingers: tap, double tap the target, hold, drag the page."));
	WMAddBoxWidget(t->box, t->status, False, True);
	if (section == S_TOUCH) {
		row = WMCreateRowBox(t->box);
		t->field = WMCreateTextField(row);
		WMSetTextFieldPlaceholder(t->field, _("Touch here to type"));
		WMSetWidgetPreferredSize(t->field, 120, 0);
		WMAddBoxWidget(row, t->field, True, True);
		t->show = WMCreateButton(row, WBTMomentaryPush);
		WMSetButtonText(t->show, _("Show the Keyboard"));
		WMSetButtonAction(t->show, tryShowKeyboard, t);
		WMAddBoxWidget(row, t->show, False, False);
		WMAddBoxWidget(t->box, row, False, True);
	}
}


/* --- Hot Corners: the action of each corner (HotCornerActions, an array of four) ---------- */

static const char *const cornerTitles[] = { N_("Top left corner"), N_("Top right corner"), N_("Bottom left corner"),
	N_("Bottom right corner") };
/* what a corner can do: Waymaker's own actions, or a command (the last one) */
static const char *const cornerActions[] = { "None", "WORKSPACE_MAP", "ROOT_MENU", "WINDOWS_MENU", "WORKSPACE_MENU",
	"NEXT_WORKSPACE", "PREV_WORKSPACE", "SHOW_ALL", "HIDE_OTHERS", "MINIATURIZE_ALL", NULL };
static const char *const cornerActionTitles[] = { N_("Nothing"), N_("Workspace map"), N_("Applications menu"), N_("Window list"),
	N_("Workspaces menu"), N_("Next workspace"), N_("Previous workspace"), N_("Show all windows"), N_("Hide the other applications"),
	N_("Miniaturize all windows"), N_("Run a command..."), NULL };
#define CORNER_COMMAND 10	/* the row of "Run a command..." */

static struct {
	WMPopUpButton *action[4];
	WMTextField *field[4];
	WMLabel *label[4];
	WMFrame *frame;
	WMFrame *screen;	/* the monitor drawn, its corners marked */
	Bool filling;
	WMBox *box;	/* the frame's inside */
	WMBox *outer;	/* the monitor and the corners, as wide or as narrow as the page is */
	WMBox *corner[4];	/* a corner's list and field, one over the other */
	int wide;	/* the outer box made for: 1 wide, 0 narrow, -1 none */
} hcw;


static void showHotCorners(void)
{
	Option *o = optionByKey("HotCornerActions");
	WMPropList *pl = o && o->value ? WMCreatePropListFromDescription(o->value) : NULL;
	int i, k;

	if (hcw.frame == NULL)
		return;
	hcw.filling = True;
	for (i = 0; i < 4; i++) {
		WMPropList *v = pl && WMIsPLArray(pl) && i < WMGetPropListItemCount(pl) ? WMGetFromPLArray(pl, i) : NULL;
		const char *s = v && WMIsPLString(v) ? WMGetFromPLString(v) : "None";
		int row = CORNER_COMMAND;

		for (k = 0; cornerActions[k]; k++)
			if (strcasecmp(s, cornerActions[k]) == 0)
				row = k;
		WMSetPopUpButtonSelectedItem(hcw.action[i], row);
		WMSetTextFieldText(hcw.field[i], row == CORNER_COMMAND ? s : "");
		if (row == CORNER_COMMAND)
			WMMapWidget(hcw.field[i]);
		else
			WMUnmapWidget(hcw.field[i]);
	}
	hcw.filling = False;
	if (pl)
		WMReleasePropList(pl);
	hotCornersRedraw();
}

/* the four corners into the option; an action chosen turns the hot corners on */
static void storeHotCorners(void)
{
	Option *o = optionByKey("HotCornerActions"), *on = optionByKey("HotCorners");
	WMPropList *pl;
	Bool any = False;
	char *d;
	int i;

	if (hcw.filling || o == NULL)
		return;
	pl = WMCreatePLArray(NULL);
	for (i = 0; i < 4; i++) {
		int row = WMGetPopUpButtonSelectedItem(hcw.action[i]);
		char *t = row == CORNER_COMMAND ? WMGetTextFieldText(hcw.field[i]) : NULL;
		const char *s = row == CORNER_COMMAND ? (t && *t ? t : "None") : row > 0 ? cornerActions[row] : "None";
		WMPropList *v = WMCreatePLString(s);

		any = any || strcmp(s, "None") != 0;
		WMAddToPLArray(pl, v);
		WMReleasePropList(v);
		free(t);
	}
	d = WMGetPropListDescription(pl, False);
	setValue(o, d);
	wfree(d);
	WMReleasePropList(pl);
	if (any && on && !isYes(on->value)) {
		setValue(on, "YES");
		if (on->widget)
			WMSetButtonSelected((WMButton *)on->widget, True);
	}
}

static void hotCornerChosen(WMWidget *w, void *data)
{
	int i = (int)(intptr_t)data, row = WMGetPopUpButtonSelectedItem(hcw.action[i]);

	(void)w;
	if (row == CORNER_COMMAND) {
		WMMapWidget(hcw.field[i]);
	} else {
		WMUnmapWidget(hcw.field[i]);
		WMSetTextFieldText(hcw.field[i], "");
	}
	storeHotCorners();
	hotCornersRedraw();
}

static void hotCornerTyped(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	storeHotCorners();
	hotCornersRedraw();
}

/*
 * The corners drawn: a monitor, its four corners marked on its screen (in
 * the accent color the ones that do something while the hot corners are
 * on), the action of each corner chosen beside it: the top ones level with
 * the top of the screen, the bottom ones with its bottom, a command's field
 * toward the middle. Too narrow for that: the monitor over the four rows.
 */
#define HC_POP_MAX 240	/* the widest an action's list gets */
#define HC_GAP 16	/* between a list and the monitor */
#define HC_STAND 18	/* the monitor's foot, under its screen */

static Bool hotCornerSet(int i)
{
	int row = hcw.action[i] ? WMGetPopUpButtonSelectedItem(hcw.action[i]) : 0;

	char *t;
	Bool set;

	if (row != CORNER_COMMAND)
		return row > 0;
	t = WMGetTextFieldText(hcw.field[i]);	/* a command: only once typed */
	set = t && *t;
	free(t);
	return set;
}

static void paintCornersScreen(WMView *view, WMPainter *p, void *data)
{
	WMScreen *scr = wp.scr;
	WMSize size = WMGetViewSize(view);
	Option *on = optionByKey("HotCorners");
	Bool enabled = on && isYes(on->value);
	WMColor *base = WMBaseColor(scr), *text = WMTextColor(scr), *face = WMGrayColor(scr), *accent = WMAccentColor(scr);
	WMColor *glass = tryMix(base, text, 8), *idle = tryMix(base, text, 38), *bezel = tryMix(face, text, 20);
	int w = (int)size.width, mh = (int)size.height - HC_STAND, inset = 7, i;
	int ix = inset, iy = inset, iw = w - 2 * inset, ih = mh - 2 * inset;
	int cs = (iw < ih ? iw : ih) / 4;

	(void)data;
	WMPaintFillRect(p, face, 0, 0, size.width, size.height);	/* as the frame around */
	/* the monitor: its frame, its screen, its foot */
	WMPaintFillRect(p, bezel, 0, 0, (unsigned)w, (unsigned)mh);
	WMPaintRelief(p, 0, 0, (unsigned)w, (unsigned)mh, WRRaised);
	WMPaintFillRect(p, glass, ix, iy, (unsigned)iw, (unsigned)ih);
	WMPaintRelief(p, ix - 1, iy - 1, (unsigned)(iw + 2), (unsigned)(ih + 2), WRSunken);
	WMPaintFillRect(p, bezel, w / 2 - w / 14, mh, (unsigned)(w / 7), HC_STAND - 6);
	WMPaintFillRect(p, bezel, w / 2 - w / 6, mh + HC_STAND - 6, (unsigned)(w / 3), 6);
	WMPaintRelief(p, w / 2 - w / 6, mh + HC_STAND - 6, (unsigned)(w / 3), 6, WRRaised);
	/* the corners: a triangle in each, its right angle in the corner, its long side smooth at a zoom */
	WMPainterPushClip(p, ix, iy, (unsigned)iw, (unsigned)ih);
	for (i = 0; i < 4; i++) {
		WMColor *c = enabled && hotCornerSet(i) ? accent : idle;
		double x = i == 0 || i == 2 ? ix : ix + iw, y = i < 2 ? iy : iy + ih;
		double dx = i == 0 || i == 2 ? cs : -cs, dy = i < 2 ? cs : -cs;

		WMPaintTriangle(p, c, x, y, x + dx, y, x, y + dy);
	}
	WMPainterPopClip(p);
	WMReleaseColor(base);
	WMReleaseColor(text);
	WMReleaseColor(face);
	WMReleaseColor(accent);
	WMReleaseColor(glass);
	WMReleaseColor(idle);
	WMReleaseColor(bezel);
}

static void hotCornersRedraw(void)
{
	if (hcw.screen)
		WMRedisplayWidget(hcw.screen);
}

/* in the frame layoutSection made for the option (the last of the section) */
static void createHotCorners(void)
{
	int i;

	if (wp.nframes[S_HOTCORNERS] == 0)
		return;
	hcw.frame = wp.frames[S_HOTCORNERS][wp.nframes[S_HOTCORNERS] - 1];
	fixedFrame[S_HOTCORNERS][wp.nframes[S_HOTCORNERS] - 1] = True;
	hcw.box = frameBox(hcw.frame, 6);
	hcw.wide = -1;
	hcw.screen = WMCreateFrame(hcw.frame);
	WMSetFrameRelief(hcw.screen, WRFlat);
	WMSetViewPaintProc(WMWidgetView(hcw.screen), paintCornersScreen, NULL);
	for (i = 0; i < 4; i++) {
		int k;

		hcw.label[i] = WMCreateLabel(hcw.frame);
		WMSetLabelText(hcw.label[i], _(cornerTitles[i]));
		hcw.corner[i] = WMCreateColumnBox(hcw.frame);
		WMSetBoxSpacing(hcw.corner[i], 6);
		hcw.action[i] = WMCreatePopUpButton(hcw.corner[i]);
		for (k = 0; cornerActionTitles[k]; k++)
			WMAddPopUpButtonItem(hcw.action[i], _(cornerActionTitles[k]));
		WMSetPopUpButtonAction(hcw.action[i], hotCornerChosen, (void *)(intptr_t)i);
		WMSetBalloonTextForView(_(cornerTitles[i]), WMWidgetView(hcw.action[i]));
		hcw.field[i] = WMCreateTextField(hcw.corner[i]);
		WMAddNotificationObserver(hotCornerTyped, NULL, WMTextDidChangeNotification, hcw.field[i]);
		/* the list, then the command it runs (shown for "Run a command..."): under it, or beside it */
		WMAddBoxWidget(hcw.corner[i], hcw.action[i], False, False);
		WMAddBoxWidget(hcw.corner[i], hcw.field[i], False, False);
	}
	relayoutHotCorners();
	showHotCorners();
}

/* the corners and the monitor out of the outer box, the box gone */
static void hcReleaseOuter(void)
{
	int i;

	if (hcw.outer == NULL)
		return;
	for (i = 0; i < 4; i++) {
		WMReparentWidget(hcw.corner[i], hcw.frame, 0, 0);
		WMReparentWidget(hcw.label[i], hcw.frame, 0, 0);
		WMUnmapWidget(hcw.label[i]);
	}
	WMReparentWidget(hcw.screen, hcw.frame, 0, 0);
	WMRemoveBoxSubview(hcw.box, WMWidgetView(hcw.outer));
	WMDestroyWidget(hcw.outer);
	hcw.outer = NULL;
}

/* wide: the monitor between two columns, a corner's list at each of its corners */
static void hcBuildWide(void)
{
	WMBox *col;
	int i, side;

	hcw.outer = WMCreateRowBox(hcw.box);
	WMSetBoxSpacing(hcw.outer, 0);
	WMAddBoxSpace(hcw.outer, 0, True);
	for (side = 0; side < 2; side++) {
		if (side == 1) {
			WMAddBoxSpace(hcw.outer, HC_GAP, False);
			WMAddBoxWidget(hcw.outer, hcw.screen, False, False);
			WMAddBoxSpace(hcw.outer, HC_GAP, False);
		}
		col = WMCreateColumnBox(hcw.outer);
		for (i = side; i < 4; i += 2) {
			if (i >= 2)
				WMAddBoxSpace(col, 0, True);
			WMAddBoxWidget(col, hcw.corner[i], False, True);
		}
		WMAddBoxWidget(hcw.outer, col, False, True);
	}
	WMAddBoxSpace(hcw.outer, 0, True);
	WMAddBoxWidget(hcw.box, hcw.outer, False, True);
}

/* narrow: the monitor on top, then a row for each corner, its name before it */
static void hcBuildNarrow(void)
{
	WMBox *row;
	int i;

	hcw.outer = WMCreateColumnBox(hcw.box);
	row = WMCreateRowBox(hcw.outer);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(row, hcw.screen, False, False);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(hcw.outer, row, False, True);
	for (i = 0; i < 4; i++) {
		row = WMCreateRowBox(hcw.outer);
		WMSetBoxSpacing(row, 10);
		WMSetLabelWraps(hcw.label[i], True);
		WMSetWidgetPreferredSize(hcw.label[i], 100, 0);	/* wrapped in the room the list leaves */
		WMAddBoxWidget(row, hcw.label[i], True, True);
		WMAddBoxWidget(row, hcw.corner[i], False, True);
		WMAddBoxWidget(hcw.outer, row, False, True);
	}
	WMAddBoxWidget(hcw.box, hcw.outer, False, True);
}

/* the monitor and the lists as the width allows; the frame (the last of the page) as tall as they take */
static void relayoutHotCorners(void)
{
	WMFont *font;
	int fw = wp.pw, popW = 0, side, i, k, wide;

	if (hcw.frame == NULL)
		return;
	font = WMDefaultSystemFont(wp.scr);
	for (k = 0; cornerActionTitles[k]; k++)
		popW = WMAX(popW, WMWidthOfString(font, _(cornerActionTitles[k]), -1) + 34);
	WMReleaseFont(font);
	/* the list's own measure of its longest action, within the page */
	WMSetWidgetPreferredSize(hcw.action[0], 0, 0);
	popW = WMAX(popW, (int)WMGetWidgetPreferredSize(hcw.action[0]).width);
	if (popW > WMAX(HC_POP_MAX, fw - 30 - 100 - 10 - 80 - 10))
		popW = WMAX(HC_POP_MAX, fw - 30 - 100 - 10 - 80 - 10);
	side = fw - 30 - 2 * (popW + HC_GAP);
	wide = side >= 160;
	(void)k;
	if (wide != hcw.wide) {
		hcReleaseOuter();
		if (wide)
			hcBuildWide();
		else
			hcBuildNarrow();
		hcw.wide = wide;
	}
	for (i = 0; i < 4; i++) {
		WMSetBoxHorizontal(hcw.corner[i], !wide);
		WMSetBoxSpacing(hcw.corner[i], wide ? 6 : 10);
		WMSetWidgetPreferredSize(hcw.action[i], (unsigned)popW, 0);
		WMSetWidgetPreferredSize(hcw.field[i], (unsigned)(wide ? popW : 80), 0);
	}
	if (wide) {
		/* the monitor as large as the room between the lists, at least as tall as a list and a field twice */
		int sw = side > 320 ? 320 : side, sh = sw * 10 / 16, need = 2 * (int)WMGetWidgetPreferredSize(hcw.corner[0]).height + 14;

		WMSetWidgetPreferredSize(hcw.screen, (unsigned)sw, (unsigned)(WMAX(sh, need) + HC_STAND));
	} else {
		int sw = fw - 30 > 240 ? 240 : fw - 30;

		WMSetWidgetPreferredSize(hcw.screen, (unsigned)sw, (unsigned)(sw * 10 / 16 + HC_STAND));
	}
	hotCornersRedraw();
}

/* --- Paths: where icons and images are looked for (IconPath, PixmapPath: arrays of directories) -- */

typedef struct {
	const char *key;
	WMFrame *frame;
	WMList *list;
	WMTextField *field;
	WMButton *add, *remove;
} PathEditor;

static PathEditor pathEditors[2] = { { "IconPath", NULL, NULL, NULL, NULL, NULL },
				     { "PixmapPath", NULL, NULL, NULL, NULL, NULL } };

static void showPaths(void)
{
	int k, i;

	for (k = 0; k < 2; k++) {
		PathEditor *pe = &pathEditors[k];
		Option *o = optionByKey(pe->key);
		WMPropList *pl = o && o->value ? WMCreatePropListFromDescription(o->value) : NULL;

		if (pe->list == NULL)
			continue;
		WMClearList(pe->list);
		for (i = 0; pl && WMIsPLArray(pl) && i < WMGetPropListItemCount(pl); i++) {
			WMPropList *v = WMGetFromPLArray(pl, i);

			if (WMIsPLString(v))
				WMAddListItem(pe->list, WMGetFromPLString(v));
		}
		if (pl)
			WMReleasePropList(pl);
	}
}

/* the list back into the option */
static void storePaths(PathEditor *pe)
{
	Option *o = optionByKey(pe->key);
	WMPropList *pl = WMCreatePLArray(NULL);
	char *d;
	int i;

	for (i = 0; i < WMGetListNumberOfRows(pe->list); i++) {
		WMPropList *v = WMCreatePLString(WMGetListItem(pe->list, i)->text);

		WMAddToPLArray(pl, v);
		WMReleasePropList(v);
	}
	d = WMGetPropListDescription(pl, False);
	if (o)
		setValue(o, d);
	wfree(d);
	WMReleasePropList(pl);
}

static void addPath(WMWidget *w, void *data)
{
	PathEditor *pe = data;
	char *t = WMGetTextFieldText(pe->field);

	(void)w;
	if (t && *t) {
		WMAddListItem(pe->list, t);
		WMSetTextFieldText(pe->field, "");
		storePaths(pe);
	}
	free(t);
}

static void removePath(WMWidget *w, void *data)
{
	PathEditor *pe = data;
	int row = WMGetListSelectedItemRow(pe->list);

	(void)w;
	if (row < 0)
		return;
	WMRemoveListItem(pe->list, row);
	storePaths(pe);
}

/* into the two frames layoutSection made for the options, one after the other */
static WMBox *pathBoxes[2];

/* each frame: the list taking the width, Remove beside it; the field under it, Add beside that */
static void createPaths(void)
{
	int k;

	for (k = 0; k < 2 && k < wp.nframes[S_PATHS]; k++) {
		PathEditor *pe = &pathEditors[k];
		WMBox *box, *row, *col;

		pe->frame = wp.frames[S_PATHS][k];
		fixedFrame[S_PATHS][k] = True;
		box = pathBoxes[k] = frameBox(pe->frame, 6);
		row = WMCreateRowBox(box);
		pe->list = WMCreateList(row);
		WMSetWidgetPreferredSize(pe->list, 160, 96);
		WMAddBoxWidget(row, pe->list, True, True);
		col = WMCreateColumnBox(row);
		pe->remove = smallButton((WMWidget *)col, _("Remove"), removePath);
		WMSetButtonAction(pe->remove, removePath, pe);
		WMSetWidgetPreferredSize(pe->remove, (unsigned)WMAX(70, (int)WMGetWidgetPreferredSize(pe->remove).width), 0);
		WMAddBoxWidget(col, pe->remove, False, True);
		WMAddBoxWidget(row, col, False, True);
		WMAddBoxWidget(box, row, True, True);
		row = WMCreateRowBox(box);
		pe->field = WMCreateTextField(row);
		WMSetWidgetPreferredSize(pe->field, 160, 0);
		WMAddBoxWidget(row, pe->field, True, True);
		pe->add = smallButton((WMWidget *)row, _("Add"), addPath);
		WMSetButtonAction(pe->add, addPath, pe);
		/* as wide as Remove, the column lined up */
		WMSetWidgetPreferredSize(pe->add, WMGetWidgetPreferredSize(pe->remove).width, 0);
		WMAddBoxWidget(row, pe->add, False, False);
		WMAddBoxWidget(box, row, False, True);
	}
	showPaths();
}


/* --- Textures and Colors: Window Maker's Appearance editor (TexturePanel.c) ---------------------- */

static const char *const textureKeys[] = { "FTitleBack", "UTitleBack", "PTitleBack", "ResizebarBack", "MenuTitleBack",
	"MenuTextBack", "IconBack", NULL };
static const char *const textureTitles[] = { N_("Title bar of the focused window"), N_("Title bar of the other windows"),
	N_("Title bar of the window of a focused dialog"), N_("Resize bar"), N_("Title of the menus"), N_("Entries of the menus"),
	N_("Icons (the Dock, the yard)"), NULL };
static const char *const textureTypes[] = { "", "solid", "hgradient", "vgradient", "dgradient", "spixmap", "tpixmap",
	NULL };
static const char *const textureTypeTitles[] = { N_("The theme's"), N_("Solid"), N_("Horizontal gradient"), N_("Vertical gradient"),
	N_("Diagonal gradient"), N_("Image, scaled"), N_("Image, tiled"), NULL };
static const char *const colorKeys[] = { "FTitleColor", "UTitleColor", "PTitleColor", "MenuTitleColor",
	"MenuTextColor", "MenuDisabledColor", "HighlightColor", "HighlightTextColor", "FrameBorderColor",
	"FrameFocusedBorderColor", "FrameSelectedBorderColor", NULL };
static const char *const colorTitles[] = { N_("Title of the focused window"), N_("Title of the other windows"),
	N_("Title of the window of a focused dialog"), N_("Title of the menus"), N_("Entries of the menus"),
	N_("Entries that cannot be chosen"), N_("The chosen entry"), N_("Text of the chosen entry"), N_("Line around the frames"),
	N_("...of the focused window"), N_("...of the selected windows"), NULL };

static struct {
	WMPopUpButton *element, *type, *colorElement, *menuStyle;
	WMColorWell *c1, *c2, *color;
	WMTextField *image;
	WMLabel *preview, *other;
	WMButton *themeColor;
	Bool filling;
} tx;

static Option *texOption(int i)
{
	return optionByKey(textureKeys[i]);
}

/* the texture of the element chosen into the controls */
static void showTexture(void)
{
	int e = WMGetPopUpButtonSelectedItem(tx.element), t = 0, k;
	Option *o = e >= 0 ? texOption(e) : NULL;
	WMPropList *pl = o && o->value && *o->value ? WMCreatePropListFromDescription(o->value) : NULL;
	const char *type = pl && WMIsPLArray(pl) && WMGetPropListItemCount(pl) > 0 &&
		WMIsPLString(WMGetFromPLArray(pl, 0)) ? WMGetFromPLString(WMGetFromPLArray(pl, 0)) : "";
	RImage *img = pl ? WMRenderTexture(pl, 240, 36) : NULL;
	WMPixmap *pix = NULL;

	tx.filling = True;
	for (k = 0; textureTypes[k]; k++)
		if (strcasecmp(textureTypes[k], type) == 0)
			t = k;
	/* another kind (a theme's multi gradient...): kept as it is until changed here */
	WMSetLabelText(tx.other, *type && t == 0 ? _("A texture of the theme of another kind: kept until changed") : "");
	WMSetPopUpButtonSelectedItem(tx.type, t);
	if (pl && WMIsPLArray(pl)) {
		int n = WMGetPropListItemCount(pl), c = t >= 5 ? 2 : 1;
		WMPropList *v1 = n > c ? WMGetFromPLArray(pl, c) : NULL, *v2 = n > 2 && t < 5 ? WMGetFromPLArray(pl, 2) : NULL;
		WMColor *col;

		if (v1 && WMIsPLString(v1) && (col = WMCreateNamedColor(wp.scr, WMGetFromPLString(v1), True))) {
			WMSetColorWellColor(tx.c1, col);
			WMReleaseColor(col);
		}
		if (v2 && WMIsPLString(v2) && (col = WMCreateNamedColor(wp.scr, WMGetFromPLString(v2), True))) {
			WMSetColorWellColor(tx.c2, col);
			WMReleaseColor(col);
		}
		WMSetTextFieldText(tx.image, t >= 5 && n > 1 && WMIsPLString(WMGetFromPLArray(pl, 1)) ?
				   WMGetFromPLString(WMGetFromPLArray(pl, 1)) : "");
	}
	if (img) {
		pix = WMCreatePixmapFromRImage(wp.scr, img, 0);
		RReleaseImage(img);
	}
	WMSetLabelImage(tx.preview, pix);
	WMSetLabelText(tx.preview, pix ? NULL : _("The theme's"));
	if (pix)
		WMReleasePixmap(pix);
	if (pl)
		WMReleasePropList(pl);
	tx.filling = False;
}

static char *wellColor(WMColorWell *w)
{
	return WMGetColorRGBDescription(WMGetColorWellColor(w));
}

/* the controls into the element's option */
static void textureEdited(WMWidget *w, void *data)
{
	int e = WMGetPopUpButtonSelectedItem(tx.element), t = WMGetPopUpButtonSelectedItem(tx.type);
	Option *o = e >= 0 ? texOption(e) : NULL;
	char *c1, *c2, *img, *v;

	(void)w;
	(void)data;
	if (tx.filling || o == NULL || t < 0)
		return;
	c1 = wellColor(tx.c1);
	c2 = wellColor(tx.c2);
	img = WMGetTextFieldText(tx.image);
	if (t == 0)
		v = wstrdup("");
	else if (t == 1)
		v = wstrprintf("(solid, \"%s\")", c1);
	else if (t <= 4)
		v = wstrprintf("(%s, \"%s\", \"%s\")", textureTypes[t], c1, c2);
	else
		v = wstrprintf("(%s, \"%s\", \"%s\")", textureTypes[t], img ? img : "", c1);
	setValue(o, v);
	wfree(v);
	wfree(c1);
	wfree(c2);
	free(img);
	showTexture();
}

static void textureImageEdited(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	if (WMGetPopUpButtonSelectedItem(tx.type) >= 5)
		textureEdited(NULL, NULL);
}

static void browseTextureImage(WMWidget *w, void *data)
{
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);

	(void)w;
	(void)data;
	if (panel && WMRunModalFilePanelForDirectory(panel, wp.win, NULL, _("Texture Image"), NULL)) {
		char *f = WMGetFilePanelFileName(panel);

		if (f) {
			WMSetTextFieldText(tx.image, f);
			if (WMGetPopUpButtonSelectedItem(tx.type) < 5)
				WMSetPopUpButtonSelectedItem(tx.type, 5);
			textureEdited(NULL, NULL);
		}
		free(f);
	}
}

static void showColor(void)
{
	int e = WMGetPopUpButtonSelectedItem(tx.colorElement);
	Option *o = e >= 0 ? optionByKey(colorKeys[e]) : NULL;
	WMColor *c = o && o->value && *o->value ? WMCreateNamedColor(wp.scr, o->value, True) : NULL;

	tx.filling = True;
	if (c == NULL)
		c = WMGrayColor(wp.scr);	/* retained: released below */
	WMSetColorWellColor(tx.color, c);
	WMSetButtonEnabled(tx.themeColor, o && o->value && *o->value);
	WMReleaseColor(c);
	tx.filling = False;
}

static void colorEdited(WMWidget *w, void *data)
{
	int e = WMGetPopUpButtonSelectedItem(tx.colorElement);
	Option *o = e >= 0 ? optionByKey(colorKeys[e]) : NULL;
	char *c;

	(void)w;
	(void)data;
	if (tx.filling || o == NULL)
		return;
	c = wellColor(tx.color);
	setValue(o, c);
	wfree(c);
	showColor();
}

static void colorToTheme(WMWidget *w, void *data)
{
	int e = WMGetPopUpButtonSelectedItem(tx.colorElement);
	Option *o = e >= 0 ? optionByKey(colorKeys[e]) : NULL;

	(void)w;
	(void)data;
	if (o)
		setValue(o, "");
	showColor();
}

static void chooserChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	showTexture();
	showColor();
}

static const char *const menuStyles[] = { "normal", "singletexture", "flat", NULL };

static void styleOptionChanged(WMWidget *w, void *data)
{
	Option *o = optionByKey(data);
	const char *const *values = menuStyles;
	int i = WMGetPopUpButtonSelectedItem((WMPopUpButton *)w);

	if (o && i >= 0)
		setValue(o, values[i]);
}

static void showTextures(void)
{
	Option *m = optionByKey("MenuStyle");
	int i;

	if (tx.element == NULL)
		return;
	for (i = 0; menuStyles[i]; i++)
		if (m && strcasecmp(m->value, menuStyles[i]) == 0)
			WMSetPopUpButtonSelectedItem(tx.menuStyle, i);
	showTexture();
	showColor();
}

/*
 * A column of widgets (names in rows, buttons): each as wide as the widest of
 * them, at least `least`, never past `most` (0: no limit), the page's rule
 * for a column that must leave room beside it. Returns that width.
 */
static unsigned columnWidth(WMWidget *const *w, int n, unsigned least, unsigned most)
{
	unsigned width = least;
	int i;

	for (i = 0; i < n; i++) {
		WMSetWidgetPreferredSize(w[i], 0, 0);	/* measured again: its text may be another */
		width = WMAX(width, WMGetWidgetPreferredSize(w[i]).width);
	}
	if (most > 0)
		width = WMIN(width, most);
	for (i = 0; i < n; i++)
		WMSetWidgetPreferredSize(w[i], width, 0);
	return width;
}

static WMLabel *texLabel(WMFrame *f, const char *text)
{
	WMLabel *l = WMCreateLabel(f);

	WMSetLabelText(l, text);
	return l;
}

static WMPopUpButton *texPopUp(WMFrame *f, const char *const *titles, int w, WMAction *action, void *data)
{
	WMPopUpButton *p = WMCreatePopUpButton(f);
	int i;

	for (i = 0; titles[i]; i++)
		WMAddPopUpButtonItem(p, _(titles[i]));
	/* at least w wide, wider when its longest choice needs it */
	WMSetWidgetPreferredSize(p, (unsigned)WMAX(w, (int)WMGetWidgetPreferredSize(p).width), 0);
	WMSetPopUpButtonAction(p, action, data);
	return p;
}

static WMColorWell *texWell(WMFrame *f, WMAction *action)
{
	WMColorWell *c = WMCreateColorWell(f);

	WMSetWidgetPreferredSize(c, 60, 32);
	WMSetColorWellAction(c, action, NULL);
	return c;
}

/*
 * Three frames of rows (libwings' boxes): a name in a column as wide as
 * the widest name, then its controls; the frames as wide as the page.
 */
#define TEX_LABELS 16
static WMLabel *texNames[TEX_LABELS];
static int ntexNames;
static WMBox *texBoxes[3];

/* a row of a frame: its name (or an empty one, to line it up), then the widgets given, NULL ended */
static WMBox *texRow(WMBox *box, WMFrame *f, const char *name, ...)
{
	WMBox *row = WMCreateRowBox(box);
	WMLabel *l = texLabel(f, name ? name : "");
	WMWidget *w;
	va_list ap;

	int n = 0;

	WMSetBoxSpacing(row, 8);
	if (ntexNames < TEX_LABELS)
		texNames[ntexNames++] = l;
	WMAddBoxWidget(row, l, False, False);
	va_start(ap, name);
	while ((w = va_arg(ap, WMWidget *)) != NULL) {
		WMAddBoxWidget(row, w, False, False);
		n++;
	}
	va_end(ap);
	if (n > 0)	/* the widgets at the left; a row given none gets what the caller adds */
		WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(box, row, False, True);
	return row;
}

static void relayoutTextures(void);

static void createTextures(void)
{
	WMFrame *panel = wp.panels[S_TEXTURES], *f;
	WMButton *browse;
	WMBox *row;

	ntexNames = 0;
	f = WMCreateFrame(panel);
	WMSetFrameTitle(f, _("Textures"));
	texBoxes[0] = frameBox(f, 8);
	tx.element = texPopUp(f, textureTitles, 300, chooserChanged, NULL);
	texRow(texBoxes[0], f, _("Element"), tx.element, NULL);
	tx.type = texPopUp(f, textureTypeTitles, 200, textureEdited, NULL);
	texRow(texBoxes[0], f, _("Texture"), tx.type, NULL);
	tx.c1 = texWell(f, textureEdited);
	tx.c2 = texWell(f, textureEdited);
	texRow(texBoxes[0], f, _("Colors"), tx.c1, tx.c2, NULL);
	tx.image = WMCreateTextField(f);
	WMSetWidgetPreferredSize(tx.image, 160, 0);
	WMAddNotificationObserver(textureImageEdited, NULL, WMTextDidEndEditingNotification, tx.image);
	browse = smallButton((WMWidget *)f, _("Browse..."), browseTextureImage);
	row = texRow(texBoxes[0], f, _("Image"), NULL);
	/* the field taking the room, Browse after it */
	WMAddBoxWidget(row, tx.image, True, True);
	WMAddBoxWidget(row, browse, False, False);
	tx.preview = WMCreateLabel(f);
	WMSetLabelRelief(tx.preview, WRSunken);
	WMSetLabelImagePosition(tx.preview, WIPImageOnly);
	WMSetWidgetPreferredSize(tx.preview, 244, 40);
	tx.other = texLabel(f, "");
	WMSetLabelWraps(tx.other, True);
	WMSetWidgetPreferredSize(tx.other, 120, 0);
	row = texRow(texBoxes[0], f, NULL, tx.preview, NULL);
	WMAddBoxWidget(row, tx.other, True, True);
	wp.frames[S_TEXTURES][wp.nframes[S_TEXTURES]++] = f;

	f = WMCreateFrame(panel);
	WMSetFrameTitle(f, _("Colors"));
	texBoxes[1] = frameBox(f, 8);
	tx.colorElement = texPopUp(f, colorTitles, 300, chooserChanged, NULL);
	texRow(texBoxes[1], f, _("Element"), tx.colorElement, NULL);
	tx.color = texWell(f, colorEdited);
	tx.themeColor = smallButton((WMWidget *)f, _("The theme's"), colorToTheme);
	texRow(texBoxes[1], f, NULL, tx.color, tx.themeColor, NULL);
	wp.frames[S_TEXTURES][wp.nframes[S_TEXTURES]++] = f;

	f = WMCreateFrame(panel);
	WMSetFrameTitle(f, _("Options"));
	texBoxes[2] = frameBox(f, 8);
	tx.menuStyle = texPopUp(f, (const char *const[]){ N_("Each entry its texture"), N_("One texture for all"),
							  N_("Flat"), NULL }, 160, styleOptionChanged, "MenuStyle");
	texRow(texBoxes[2], f, _("Menus"), tx.menuStyle, NULL);
	wp.frames[S_TEXTURES][wp.nframes[S_TEXTURES]++] = f;
	WMSetPopUpButtonSelectedItem(tx.element, 0);
	WMSetPopUpButtonSelectedItem(tx.colorElement, 0);
	relayoutTextures();
	showTextures();
}

/* the names lined up, the frames as wide as the page, one under the other */
static void relayoutTextures(void)
{
	unsigned lw;
	int i;

	if (wp.nframes[S_TEXTURES] < 3 || texBoxes[0] == NULL)
		return;
	lw = columnWidth((WMWidget *const *)texNames, ntexNames, 100, (unsigned)wp.pw / 3);
	{
		/* the lists as wide as their choices, never past the frame */
		WMPopUpButton *const pops[] = { tx.element, tx.type, tx.colorElement, tx.menuStyle };
		static const int made[] = { 300, 200, 300, 160 };
		int room = wp.pw - 30 - (int)lw - 8;

		for (i = 0; i < 4; i++) {
			int natural;

			WMSetWidgetPreferredSize(pops[i], 0, 0);
			natural = WMAX(made[i], (int)WMGetWidgetPreferredSize(pops[i]).width);
			WMSetWidgetPreferredSize(pops[i], (unsigned)WMIN(natural, room), 0);
		}
	}
}

/* --- Keyboard: layouts, variants, model and options from the system's XKB rules ------------------- */

typedef struct {
	char *name, *desc, *parent;	/* parent: a variant's layout */
} XkbItem;

#define MAX_LAYOUTS 4

static struct {
	XkbItem *models, *layouts, *variants, *options;
	int nmodels, nlayouts, nvariants, noptions;
	int *sorted;	/* the layouts by their description */
	char *chosen[MAX_LAYOUTS], *variant[MAX_LAYOUTS];	/* the user's layouts, in order */
	int nchosen;
	char *otherOptions;	/* KeyboardOptions besides grp: and compose: (kept) */
	WMList *mine, *all;
	WMPopUpButton *variantPop, *model, *switcher, *compose;
	WMButton *removeB, *upB, *addB;
	WMLabel *mineL, *variantL, *allL, *modelL, *switcherL, *composeL;
	int variantRows[128];	/* popup row -> variant index (-1: the layout's default) */
	Bool filling;
	WMBox *box;	/* the first frame's inside */
	WMBox *buttons;	/* Remove, Move Up, the variant: a column beside the layouts */
} kb;

static void addXkb(XkbItem **items, int *n, const char *name, const char *desc, const char *parent)
{
	*items = wrealloc(*items, sizeof(XkbItem) * (size_t)(*n + 1));
	(*items)[*n].name = wstrdup(name);
	(*items)[*n].desc = wstrdup(desc);
	(*items)[*n].parent = parent ? wstrdup(parent) : NULL;
	(*n)++;
}

/* XKB_ROOT/rules/evdev.lst (xkeyboard-config's, found by the Makefile): "! model", "! layout", "! variant", "! option" and "  name  description" */
static void loadXkb(void)
{
	const char *root = getenv("XKB_CONFIG_ROOT");
	char path[512], line[512];
	FILE *f;
	int section = -1;

	if (kb.layouts)
		return;
	snprintf(path, sizeof(path), "%s/rules/evdev.lst", root && *root ? root : XKB_ROOT);
	f = fopen(path, "r");
	while (f && fgets(line, sizeof(line), f)) {
		char *p = line, *name, *desc, *end;

		line[strcspn(line, "\n")] = 0;
		if (line[0] == '!') {
			section = strstr(line, "model") ? 0 : strstr(line, "variant") ? 2 : strstr(line, "layout") ? 1 :
				strstr(line, "option") ? 3 : -1;
			continue;
		}
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p == 0 || section < 0)
			continue;
		name = p;
		while (*p && *p != ' ' && *p != '\t')
			p++;
		if (*p)
			*p++ = 0;
		while (*p == ' ' || *p == '\t')
			p++;
		desc = p;
		if (section == 0)
			addXkb(&kb.models, &kb.nmodels, name, desc, NULL);
		else if (section == 1)
			addXkb(&kb.layouts, &kb.nlayouts, name, desc, NULL);
		else if (section == 2 && (end = strstr(desc, ": ")) != NULL) {
			*end = 0;	/* "us: English (US, intl.)": the layout, then the description */
			addXkb(&kb.variants, &kb.nvariants, name, end + 2, desc);
		} else if (section == 3 && strchr(name, ':'))
			addXkb(&kb.options, &kb.noptions, name, desc, NULL);
	}
	if (f)
		fclose(f);
}

static int byLayoutDesc(const void *a, const void *b)
{
	return strcasecmp(kb.layouts[*(const int *)a].desc, kb.layouts[*(const int *)b].desc);
}

static const char *layoutDesc(const char *name)
{
	int i;

	for (i = 0; i < kb.nlayouts; i++)
		if (strcmp(kb.layouts[i].name, name) == 0)
			return kb.layouts[i].desc;
	return name;
}

static const char *variantDesc(const char *layout, const char *name)
{
	int i;

	for (i = 0; i < kb.nvariants; i++)
		if (strcmp(kb.variants[i].parent, layout) == 0 && strcmp(kb.variants[i].name, name) == 0)
			return kb.variants[i].desc;
	return name;
}

/* "us,br" into its parts */
static int splitCommas(const char *s, char **out, int max)
{
	int n = 0;

	while (s && n < max) {
		const char *c = strchr(s, ',');
		size_t len = c ? (size_t)(c - s) : strlen(s);

		out[n++] = wstrndup(s, len);
		s = c ? c + 1 : NULL;
	}
	return n;
}

/* the parts back, commas between; NULL parts as empty */
static char *joinCommas(char **parts, int n)
{
	char *s = wstrdup("");
	int i;

	for (i = 0; i < n; i++) {
		char *t = wstrprintf("%s%s%s", s, i ? "," : "", parts[i] ? parts[i] : "");

		wfree(s);
		s = t;
	}
	return s;
}

static void storeLayouts(void)
{
	char *l = joinCommas(kb.chosen, kb.nchosen), *v = joinCommas(kb.variant, kb.nchosen);
	Bool anyVariant = False;
	int i;

	for (i = 0; i < kb.nchosen; i++)
		anyVariant = anyVariant || (kb.variant[i] && *kb.variant[i]);
	setValue(optionByKey("KeyboardLayout"), l);
	setValue(optionByKey("KeyboardVariant"), anyVariant ? v : "");
	wfree(l);
	wfree(v);
}

static void fillVariants(void)
{
	int row = WMGetListSelectedItemRow(kb.mine), i, n = 0, sel = 0;

	kb.filling = True;
	while (WMGetPopUpButtonNumberOfItems(kb.variantPop) > 0)
		WMRemovePopUpButtonItem(kb.variantPop, 0);
	WMAddPopUpButtonItem(kb.variantPop, _("Default"));
	kb.variantRows[n++] = -1;
	for (i = 0; row >= 0 && row < kb.nchosen && i < kb.nvariants && n < 128; i++)
		if (strcmp(kb.variants[i].parent, kb.chosen[row]) == 0) {
			if (kb.variant[row] && strcmp(kb.variants[i].name, kb.variant[row]) == 0)
				sel = n;
			WMAddPopUpButtonItem(kb.variantPop, kb.variants[i].desc);
			kb.variantRows[n++] = i;
		}
	WMSetPopUpButtonSelectedItem(kb.variantPop, sel);
	WMSetPopUpButtonEnabled(kb.variantPop, row >= 0);
	kb.filling = False;
}

static void listMine(int select)
{
	int i;

	WMClearList(kb.mine);
	for (i = 0; i < kb.nchosen; i++) {
		char *t = kb.variant[i] && *kb.variant[i] ? wstrdup(variantDesc(kb.chosen[i], kb.variant[i])) :
			wstrdup(layoutDesc(kb.chosen[i]));

		WMAddListItem(kb.mine, t);
		wfree(t);
	}
	if (select >= 0 && select < kb.nchosen)
		WMSelectListItem(kb.mine, select);
	fillVariants();
}

static void mineSelected(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	fillVariants();
}

static void variantChosen(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(kb.mine), v = WMGetPopUpButtonSelectedItem(kb.variantPop);

	(void)w;
	(void)data;
	if (kb.filling || row < 0 || row >= kb.nchosen || v < 0)
		return;
	wfree(kb.variant[row]);
	kb.variant[row] = kb.variantRows[v] < 0 ? NULL : wstrdup(kb.variants[kb.variantRows[v]].name);
	storeLayouts();
	listMine(row);
}

static void addLayout(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(kb.all);

	(void)w;
	(void)data;
	if (row < 0 || kb.nchosen >= MAX_LAYOUTS)
		return;
	kb.chosen[kb.nchosen] = wstrdup(kb.layouts[kb.sorted[row]].name);
	kb.variant[kb.nchosen++] = NULL;
	storeLayouts();
	listMine(kb.nchosen - 1);
}

static void removeLayout(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(kb.mine), i;

	(void)w;
	(void)data;
	if (row < 0 || row >= kb.nchosen)
		return;
	wfree(kb.chosen[row]);
	wfree(kb.variant[row]);
	for (i = row; i < kb.nchosen - 1; i++) {
		kb.chosen[i] = kb.chosen[i + 1];
		kb.variant[i] = kb.variant[i + 1];
	}
	kb.nchosen--;
	storeLayouts();
	listMine(row < kb.nchosen ? row : kb.nchosen - 1);
}

/* the first one is the layout at the start */
static void raiseLayout(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(kb.mine);
	char *t;

	(void)w;
	(void)data;
	if (row <= 0 || row >= kb.nchosen)
		return;
	t = kb.chosen[row];
	kb.chosen[row] = kb.chosen[row - 1];
	kb.chosen[row - 1] = t;
	t = kb.variant[row];
	kb.variant[row] = kb.variant[row - 1];
	kb.variant[row - 1] = t;
	storeLayouts();
	listMine(row - 1);
}

/* the option of a popup of options ("grp:", "compose:"): row 0 none */
static const char *optionOfRow(const char *prefix, int row)
{
	int i, n = 0;

	for (i = 0; i < kb.noptions; i++)
		if (strncmp(kb.options[i].name, prefix, strlen(prefix)) == 0 && ++n == row)
			return kb.options[i].name;
	return NULL;
}

static void storeOptions(void)
{
	const char *g = optionOfRow("grp:", WMGetPopUpButtonSelectedItem(kb.switcher));
	const char *c = optionOfRow("compose:", WMGetPopUpButtonSelectedItem(kb.compose));
	char *s = wstrprintf("%s%s%s%s%s", kb.otherOptions ? kb.otherOptions : "",
			     g && kb.otherOptions && *kb.otherOptions ? "," : "", g ? g : "",
			     c && ((kb.otherOptions && *kb.otherOptions) || g) ? "," : "", c ? c : "");

	setValue(optionByKey("KeyboardOptions"), s);
	wfree(s);
}

static void keyboardOptionChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (!kb.filling)
		storeOptions();
}

static void modelChosen(WMWidget *w, void *data)
{
	int row = WMGetPopUpButtonSelectedItem(kb.model);

	(void)w;
	(void)data;
	if (!kb.filling && row >= 0)
		setValue(optionByKey("KeyboardModel"), row == 0 ? "" : kb.models[row - 1].name);
}

static WMPopUpButton *optionPopUp(WMFrame *f, const char *prefix)
{
	WMPopUpButton *p = WMCreatePopUpButton(f);
	int i;

	WMAddPopUpButtonItem(p, _("None"));
	for (i = 0; i < kb.noptions; i++)
		if (strncmp(kb.options[i].name, prefix, strlen(prefix)) == 0)
			WMAddPopUpButtonItem(p, kb.options[i].desc);
	WMSetPopUpButtonAction(p, keyboardOptionChosen, NULL);
	return p;
}

/* the values of the four options into the page */
static void showKeyboard(void)
{
	Option *l = optionByKey("KeyboardLayout"), *v = optionByKey("KeyboardVariant");
	Option *m = optionByKey("KeyboardModel"), *o = optionByKey("KeyboardOptions");
	char *parts[16];
	int i, n, row;

	if (kb.mine == NULL)
		return;
	kb.filling = True;
	for (i = 0; i < kb.nchosen; i++) {
		wfree(kb.chosen[i]);
		wfree(kb.variant[i]);
	}
	kb.nchosen = l && *l->value ? splitCommas(l->value, kb.chosen, MAX_LAYOUTS) : 0;
	n = v && *v->value ? splitCommas(v->value, parts, MAX_LAYOUTS) : 0;
	for (i = 0; i < kb.nchosen; i++) {
		if (i < n && *parts[i]) {
			kb.variant[i] = parts[i];
		} else {
			kb.variant[i] = NULL;
			if (i < n)
				wfree(parts[i]);
		}
	}
	for (; i < n; i++)
		wfree(parts[i]);
	row = 0;
	for (i = 0; m && *m->value && i < kb.nmodels; i++)
		if (strcmp(kb.models[i].name, m->value) == 0)
			row = i + 1;
	WMSetPopUpButtonSelectedItem(kb.model, row);
	/* the options: one for switching, one for compose, the rest kept */
	WMSetPopUpButtonSelectedItem(kb.switcher, 0);
	WMSetPopUpButtonSelectedItem(kb.compose, 0);
	wfree(kb.otherOptions);
	kb.otherOptions = wstrdup("");
	n = o && *o->value ? splitCommas(o->value, parts, 16) : 0;
	for (i = 0; i < n; i++) {
		const char *prefix = strncmp(parts[i], "grp:", 4) == 0 ? "grp:" :
			strncmp(parts[i], "compose:", 8) == 0 ? "compose:" : NULL;
		int k;

		for (k = 1; prefix && optionOfRow(prefix, k); k++)
			if (strcmp(optionOfRow(prefix, k), parts[i]) == 0)
				WMSetPopUpButtonSelectedItem(*prefix == 'g' ? kb.switcher : kb.compose, k);
		if (prefix == NULL) {
			char *t = wstrprintf("%s%s%s", kb.otherOptions, *kb.otherOptions ? "," : "", parts[i]);

			wfree(kb.otherOptions);
			kb.otherOptions = t;
		}
		wfree(parts[i]);
	}
	kb.filling = False;
	listMine(kb.nchosen > 0 ? 0 : -1);
}

static WMLabel *kbLabel(WMFrame *f, const char *text)
{
	WMLabel *l = WMCreateLabel(f);

	WMSetLabelText(l, text);
	return l;
}

/* in the frame layoutSection made for the four options (the first of the page) */
static void relayoutKeyboard(void);

/* a label and its list on one line, the labels lined up (relayoutKeyboard) */
static WMBox *kbRow(WMBox *box, WMLabel *l, WMWidget *w)
{
	WMBox *row = WMCreateRowBox(box);

	WMSetBoxSpacing(row, 10);
	WMAddBoxWidget(row, l, False, False);
	WMSetWidgetPreferredSize(w, 160, 0);	/* it takes the room left */
	WMAddBoxWidget(row, w, True, False);
	WMAddBoxWidget(box, row, False, True);
	return row;
}

/*
 * The first frame of the page in boxes: your layouts with Remove, Move Up
 * and the variant beside them, the layouts to add with Add, then the
 * model, the switch and the compose key; the frames under it follow it.
 */
static void createKeyboard(void)
{
	WMFrame *f;
	WMBox *row, *col;
	int i;

	if (wp.nframes[S_KEYBOARD] == 0)
		return;
	loadXkb();
	f = wp.frames[S_KEYBOARD][0];
	kb.box = frameBox(f, 6);
	kb.mineL = kbLabel(f, _("Your layouts (the first one at the start)"));
	WMAddBoxWidget(kb.box, kb.mineL, False, True);
	row = WMCreateRowBox(kb.box);
	WMSetBoxSpacing(row, 10);
	kb.mine = WMCreateList(row);
	WMSetListAction(kb.mine, mineSelected, NULL);
	WMSetWidgetPreferredSize(kb.mine, 160, 96);
	WMAddBoxWidget(row, kb.mine, True, True);
	col = kb.buttons = WMCreateColumnBox(row);
	WMSetBoxSpacing(col, 4);
	kb.removeB = smallButton((WMWidget *)col, _("Remove"), removeLayout);
	WMAddBoxWidget(col, kb.removeB, False, True);
	kb.upB = smallButton((WMWidget *)col, _("Move Up"), raiseLayout);
	WMAddBoxWidget(col, kb.upB, False, True);
	kb.variantL = kbLabel(f, _("Variant"));
	WMAddBoxWidget(col, kb.variantL, False, True);
	kb.variantPop = WMCreatePopUpButton(col);
	WMSetPopUpButtonAction(kb.variantPop, variantChosen, NULL);
	WMAddBoxWidget(col, kb.variantPop, False, True);
	WMAddBoxWidget(row, col, False, True);
	WMAddBoxWidget(kb.box, row, False, True);

	kb.allL = kbLabel(f, _("Add a layout"));
	WMAddBoxWidget(kb.box, kb.allL, False, True);
	row = WMCreateRowBox(kb.box);
	WMSetBoxSpacing(row, 10);
	kb.all = WMCreateList(row);
	wfree(kb.sorted);	/* made again with the page (another language) */
	kb.sorted = wmalloc(sizeof(int) * (size_t)(kb.nlayouts > 0 ? kb.nlayouts : 1));
	for (i = 0; i < kb.nlayouts; i++)
		kb.sorted[i] = i;
	qsort(kb.sorted, (size_t)kb.nlayouts, sizeof(int), byLayoutDesc);
	for (i = 0; i < kb.nlayouts; i++)
		WMAddListItem(kb.all, kb.layouts[kb.sorted[i]].desc);
	WMSetWidgetPreferredSize(kb.all, 160, 120);
	WMAddBoxWidget(row, kb.all, True, True);
	col = WMCreateColumnBox(row);
	kb.addB = smallButton((WMWidget *)col, _("Add"), addLayout);
	WMAddBoxWidget(col, kb.addB, False, True);
	WMAddBoxWidget(row, col, False, True);
	WMAddBoxWidget(kb.box, row, False, True);

	WMAddBoxSpace(kb.box, 4, False);
	kb.modelL = kbLabel(f, _("Model"));
	kb.model = WMCreatePopUpButton(f);
	WMAddPopUpButtonItem(kb.model, _("The system's"));
	for (i = 0; i < kb.nmodels; i++)
		WMAddPopUpButtonItem(kb.model, kb.models[i].desc);
	WMSetPopUpButtonAction(kb.model, modelChosen, NULL);
	kbRow(kb.box, kb.modelL, (WMWidget *)kb.model);
	kb.switcherL = kbLabel(f, _("Switch layouts with"));
	kb.switcher = optionPopUp(f, "grp:");
	kbRow(kb.box, kb.switcherL, (WMWidget *)kb.switcher);
	kb.composeL = kbLabel(f, _("Compose key"));
	kb.compose = optionPopUp(f, "compose:");
	kbRow(kb.box, kb.composeL, (WMWidget *)kb.compose);
	relayoutKeyboard();
	showKeyboard();
}

/* --- Sound: the outputs, the inputs, the programs playing ------------------------- */

/*
 * Over the page's own options (the sounds of the session, over-amplification),
 * the sound of the system as it is now, changed at once (not with Save): the
 * output (its device, what its card is used as, the volume, the balance, a
 * test of each speaker), the input (its device and card, the volume, its
 * level live), and under them the volume of each program playing. Read and
 * changed through pactl (WAudio.h); pactl subscribe tells when another
 * program changed something. While the page is not shown nothing runs.
 */
#define SOUND_APPS 8
#define SOUND_SPEAKERS 12
#define SOUND_SPEAKER_ICON 32
#define SOUND_APP_ICON 24
#define SOUND_ROW 30
#define SOUND_TOUCHED_MS 700	/* a slider moved: what the server says waits that long */
#define SOUND_APPLY_MS 40	/* a slider moving: its value sent that often */
#define SOUND_POLL_MS 1000	/* nothing tells of changes (OSS): read again so often while shown */

typedef struct {
	WMFrame *frame;
	WMLabel *devL, *profileL, *volL, *balL, *levelL, *volV, *balLeft, *balRight;
	WMPopUpButton *dev, *profile;
	WMButton *mute, *test;
	WMSlider *vol, *bal;
	WMProgressIndicator *level;
	Bool pendingVol;
	int deviceRow[AUDIO_MAX_DEVICES];	/* the popup's rows: indexes into the devices */
	int profileRow[AUDIO_MAX_PROFILES];
	int ndevRows, nprofileRows;
	WMBox *box;	/* the frame's rows */
} SoundSide;

static struct {
	SoundSide out, in;
	WMFrame *apps;
	WMLabel *noApps, *noServer;
	struct {
		WMLabel *icon, *name, *value;
		WMSlider *vol;
		char title[160], detail[256];	/* the program and what it plays; detail elided to its room */
		char iconName[64];	/* the icon shown: made again only when it changes */
		WMButton *mute;
		int index;	/* the stream's */
		Bool pending;
		WMBox *row;	/* shown for a program playing, hidden (taking no room) for none */
	} app[SOUND_APPS];
	WMBox *appsBox;
	int napps;
	AudioState st;
	Bool created, shown, filling;
	Bool noPactl;	/* no pactl: only the sounds of the session, nothing of the system's */
	long touched;
	int subFd;
	WMHandlerID subHandler, meterHandler, refreshTimer, applyTimer;
	WMHandlerID pollTimer;	/* nothing tells of changes (OSS): read again now and then */
	char meterSource[160];
	AudioMeter meter;
} snd = { .subFd = -1 };

static Bool soundOverAmplified(void)
{
	Option *o = optionByKey("AllowVolumeAbove100");

	return o && isYes(o->value);
}

static int soundMax(void)
{
	return soundOverAmplified() ? 150 : 100;
}

static const AudioDevice *soundDevice(AudioKind kind)
{
	return audio_default(&snd.st, kind);
}

static void soundValueText(WMLabel *l, int v)
{
	char text[16];

	snprintf(text, sizeof(text), "%d %%", v);
	WMSetLabelText(l, text);
}

static void soundRefresh(void);

/*
 * What a device is called: what tells it from the others first ("Speaker",
 * "HDMI / DisplayPort 2 Output"), then its card, when the server puts the
 * card's name first ("Built-in Audio Speaker").
 */
static void soundDeviceTitle(const AudioDevice *d, char *out, size_t size)
{
	const AudioCard *c = audio_card_of(&snd.st, d);
	size_t n = c ? strlen(c->desc) : 0;

	if (n > 0 && strncmp(d->desc, c->desc, n) == 0 && d->desc[n] == ' ' && d->desc[n + 1])
		snprintf(out, size, "%s \xe2\x80\x93 %s", d->desc + n + 1, c->desc);
	else
		snprintf(out, size, "%s", d->desc);
}

/* the popup of the devices: their names, the default chosen */
static void soundFillDevices(SoundSide *side, AudioKind kind)
{
	const AudioDevice *d = kind == AUDIO_OUTPUT ? snd.st.sinks : snd.st.sources;
	int n = kind == AUDIO_OUTPUT ? snd.st.nsinks : snd.st.nsources, i, chosen = -1;

	while (WMGetPopUpButtonNumberOfItems(side->dev) > 0)
		WMRemovePopUpButtonItem(side->dev, 0);
	side->ndevRows = 0;
	for (i = 0; i < n; i++) {
		char title[340];

		soundDeviceTitle(&d[i], title, sizeof(title));
		WMAddPopUpButtonItem(side->dev, title);
		side->deviceRow[side->ndevRows++] = i;
		if (d[i].isDefault)
			chosen = side->ndevRows - 1;
	}
	if (n == 0)
		WMAddPopUpButtonItem(side->dev, kind == AUDIO_OUTPUT ? _("No output device") : _("No input device"));
	WMSetPopUpButtonSelectedItem(side->dev, chosen >= 0 ? chosen : 0);
	WMSetPopUpButtonEnabled(side->dev, n > 1);
}

/* what the card of the device is used as: the profiles that give that side, the one in use chosen */
static void soundFillProfiles(SoundSide *side, AudioKind kind)
{
	const AudioCard *c = audio_card_of(&snd.st, soundDevice(kind));
	int i, chosen = -1;

	while (WMGetPopUpButtonNumberOfItems(side->profile) > 0)
		WMRemovePopUpButtonItem(side->profile, 0);
	side->nprofileRows = 0;
	for (i = 0; c && i < c->nprofiles; i++) {
		const AudioProfile *p = &c->profiles[i];

		if (strcmp(p->name, c->active) != 0 &&
		    (!p->available || (kind == AUDIO_OUTPUT ? p->sinks : p->sources) == 0))
			continue;
		WMAddPopUpButtonItem(side->profile, p->desc);
		side->profileRow[side->nprofileRows++] = i;
		if (strcmp(p->name, c->active) == 0)
			chosen = side->nprofileRows - 1;
	}
	if (side->nprofileRows == 0)
		WMAddPopUpButtonItem(side->profile, _("Default"));
	WMSetPopUpButtonSelectedItem(side->profile, chosen >= 0 ? chosen : 0);
	WMSetPopUpButtonEnabled(side->profile, side->nprofileRows > 1);
}

static void soundFillSide(SoundSide *side, AudioKind kind)
{
	const AudioDevice *d = soundDevice(kind);
	Bool waiting = tryNow() - snd.touched < SOUND_TOUCHED_MS;

	soundFillDevices(side, kind);
	soundFillProfiles(side, kind);
	if (side->test)
		WMSetButtonEnabled(side->test, d != NULL);
	WMSetButtonEnabled(side->mute, d != NULL);
	WMSetButtonSelected(side->mute, d && d->mute);
	WMSetSliderMaxValue(side->vol, d && d->volume > soundMax() ? d->volume : soundMax());
	if (!waiting && d) {
		WMSetSliderValue(side->vol, d->volume);
		soundValueText(side->volV, d->volume);
		if (side->bal)
			WMSetSliderValue(side->bal, d->balance);
	} else if (d == NULL) {
		WMSetSliderValue(side->vol, 0);
		WMSetLabelText(side->volV, "");
	}
}

/* --- the speakers and the programs: their names and pictures ---------------------- */

/*
 * The positions of a channel map, as PulseAudio names them: what each is
 * called, the side it is on (-1 left, 1 right, 0 the middle). Another (aux0,
 * top-*) is shown by its own name.
 */
static const struct {
	const char *pos, *title;
	int side;
} soundPositions[] = {
	{ "mono", N_("Mono"), 0 },
	{ "front-left", N_("Front left"), -1 },
	{ "front-right", N_("Front right"), 1 },
	{ "front-center", N_("Front center"), 0 },
	{ "rear-left", N_("Rear left"), -1 },
	{ "rear-right", N_("Rear right"), 1 },
	{ "rear-center", N_("Rear center"), 0 },
	{ "lfe", N_("Subwoofer"), 0 },
	{ "side-left", N_("Side left"), -1 },
	{ "side-right", N_("Side right"), 1 },
	{ "front-left-of-center", N_("Front left of center"), -1 },
	{ "front-right-of-center", N_("Front right of center"), 1 },
};

static const char *soundPositionTitle(const char *pos, int *side)
{
	size_t i;

	for (i = 0; i < sizeof(soundPositions) / sizeof(soundPositions[0]); i++)
		if (strcmp(pos, soundPositions[i].pos) == 0) {
			if (side)
				*side = soundPositions[i].side;
			return _(soundPositions[i].title);
		}
	if (side)
		*side = strstr(pos, "left") ? -1 : strstr(pos, "right") ? 1 : 0;
	return pos;
}

/* a speaker, facing out of its side (the drawing faces right); lit: the one sounding, its waves shown */
static WMPixmap *soundSpeakerPixmap(Bool lit, int side, int size)
{
	RImage *img = sectionImage(lit ? "speaker-playing.svg" : "speaker.svg", size), *flipped;
	WMPixmap *pix;

	if (img == NULL)
		return NULL;
	if (side < 0 && (flipped = RFlipImage(img, RHorizontalFlip)) != NULL) {
		RReleaseImage(img);
		img = flipped;
	}
	pix = WMCreatePixmapFromRImage(wp.scr, img, 0);
	RReleaseImage(img);
	return pix;
}

/*
 * What a stream is, as its program says (media.role, the roles of PulseAudio);
 * else from the type of the file it plays (shared-mime-info): a title, NULL
 * when it says nothing. A browser playing a video says neither: only its program
 * and the title of the page are known.
 */
static const char *soundStreamKind(const AudioStream *s, const char *file)
{
	static const struct {
		const char *role, *title;
	} roles[] = {
		{ "video", N_("Video") }, { "music", N_("Music") }, { "game", N_("Game") },
		{ "event", N_("Alert") }, { "phone", N_("Call") }, { "animation", N_("Animation") },
		{ "production", N_("Production") }, { "a11y", N_("Accessibility") }, { "test", N_("Sound test") },
	};
	const char *kind = NULL;
	char *type;
	size_t i;

	for (i = 0; i < sizeof(roles) / sizeof(roles[0]); i++)
		if (strcasecmp(s->role, roles[i].role) == 0)
			return _(roles[i].title);
	if (file == NULL || (type = WMMimeTypeOfName(file)) == NULL)
		return NULL;
	if (strncmp(type, "video/", 6) == 0)
		kind = _("Video");
	else if (strncmp(type, "audio/", 6) == 0)
		kind = _("Audio");
	wfree(type);
	return kind;
}

/* text cut to width pixels with an ellipsis at a letter's end; width 0: as it is */
static void soundElide(const char *text, WMFont *font, int width, char *out, size_t size)
{
	static const char dots[] = "\xe2\x80\xa6";
	size_t n = strlen(text);

	snprintf(out, size, "%s", text);
	if (width <= 0 || WMWidthOfString(font, text, (int)n) <= width)
		return;
	while (n > 0) {
		do
			n--;
		while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80);
		snprintf(out, size, "%.*s%s", (int)n, text, dots);
		if (WMWidthOfString(font, out, (int)strlen(out)) <= width)
			return;
	}
}

static int soundAppNameWidth;	/* the room of the programs' names, set by soundColumns */

/* a program's row: its name and what it is on one line, what it plays under, both cut to the room */
static void soundAppLabel(int n)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	char title[200], detail[300], text[504];

	soundElide(snd.app[n].title, font, soundAppNameWidth, title, sizeof(title));
	soundElide(snd.app[n].detail, font, soundAppNameWidth, detail, sizeof(detail));
	snprintf(text, sizeof(text), "%s%s%s", title, *detail ? "\n" : "", detail);
	WMSetLabelText(snd.app[n].name, text);
	/* the whole of it in the balloon, when cut */
	snprintf(text, sizeof(text), "%s%s%s", snd.app[n].title, *snd.app[n].detail ? "\n" : "", snd.app[n].detail);
	WMSetBalloonTextForView(strcmp(title, snd.app[n].title) || strcmp(detail, snd.app[n].detail) ? text : NULL,
				WMWidgetView(snd.app[n].name));
	WMReleaseFont(font);
}

/* the program's icon (its own, else that of its file, else of its kind); the test's: a speaker */
static void soundAppIcon(int n, const AudioStream *s, const char *kind)
{
	char want[64];
	WMPixmap *pix = NULL;

	if (s->speaker[0])
		snprintf(want, sizeof(want), "\x01%s", s->speaker);
	else
		snprintf(want, sizeof(want), "%s", s->icon[0] ? s->icon : s->binary);
	if (strcmp(want, snd.app[n].iconName) == 0 && *want)
		return;
	snprintf(snd.app[n].iconName, sizeof(snd.app[n].iconName), "%s", want);
	if (s->speaker[0]) {
		int side;

		soundPositionTitle(s->speaker, &side);
		pix = soundSpeakerPixmap(True, side, SOUND_APP_ICON);
	} else {
		if (*want)
			pix = WMCreatePixmapFromIconName(wp.scr, want, SOUND_APP_ICON);
		if (pix == NULL)
			pix = WMCreatePixmapFromIconName(wp.scr, kind && strcmp(kind, _("Video")) == 0 ? "video-x-generic" :
								   "audio-x-generic", SOUND_APP_ICON);
		snd.app[n].iconName[0] = 0;	/* a fallback: tried again with the next reading */
		if (pix && *want)
			snprintf(snd.app[n].iconName, sizeof(snd.app[n].iconName), "%s", want);
	}
	WMSetLabelImage(snd.app[n].icon, pix);
	if (pix)
		WMReleasePixmap(pix);
}

/* the program's line and what it plays: the test's speaker by its name, a file by its own name */
static void soundAppTexts(int n, const AudioStream *s)
{
	const char *file = s->file[0] ? s->file : s->media[0] == '/' ? s->media : NULL;
	const char *kind = soundStreamKind(s, file), *slash;

	if (s->speaker[0]) {
		snprintf(snd.app[n].title, sizeof(snd.app[n].title), "%s", _("Speaker test"));
		snprintf(snd.app[n].detail, sizeof(snd.app[n].detail), "%s", soundPositionTitle(s->speaker, NULL));
		kind = NULL;
	} else {
		if (kind)
			snprintf(snd.app[n].title, sizeof(snd.app[n].title), "%s \xc2\xb7 %s", s->app, kind);
		else
			snprintf(snd.app[n].title, sizeof(snd.app[n].title), "%s", s->app);
		if (file && (slash = strrchr(file, '/')) != NULL)
			snprintf(snd.app[n].detail, sizeof(snd.app[n].detail), "%s", slash + 1);
		else if (*s->media && strcmp(s->media, s->app) != 0 && strcmp(s->media, "AudioStream") != 0 &&
			 strcmp(s->media, "Playback") != 0 && strcasecmp(s->media, "playback") != 0)
			snprintf(snd.app[n].detail, sizeof(snd.app[n].detail), "%s", s->media);
		else
			snd.app[n].detail[0] = 0;
	}
	soundAppIcon(n, s, kind);
	soundAppLabel(n);
}

/* the programs playing, a row each */
static void soundFillApps(void)
{
	Bool waiting = tryNow() - snd.touched < SOUND_TOUCHED_MS;
	int i, n = 0;

	for (i = 0; i < snd.st.nplays && n < SOUND_APPS; i++, n++) {
		const AudioStream *s = &snd.st.plays[i];

		soundAppTexts(n, s);
		if (!waiting || snd.app[n].index != s->index) {
			WMSetSliderMaxValue(snd.app[n].vol, s->volume > soundMax() ? s->volume : soundMax());
			WMSetSliderValue(snd.app[n].vol, s->volume);
			soundValueText(snd.app[n].value, s->volume);
		}
		WMSetButtonSelected(snd.app[n].mute, s->mute);
		snd.app[n].index = s->index;
	}
	snd.napps = n;
}

static void relayout(void);

static void soundFill(void)
{
	if (!snd.created)
		return;
	snd.filling = True;
	soundFillSide(&snd.out, AUDIO_OUTPUT);
	soundFillSide(&snd.in, AUDIO_INPUT);
	soundFillApps();
	snd.filling = False;
	/* the programs' rows come and go: the page as tall as they need */
	if (snd.shown)
		relayout();
}

/* --- the level of the input: parec while the page shows ------------------------- */

static void soundMeterStop(void)
{
	if (snd.meterHandler) {
		WMDeleteInputHandler(snd.meterHandler);
		snd.meterHandler = NULL;
	}
	audio_meter_stop();
	snd.meterSource[0] = 0;
	memset(&snd.meter, 0, sizeof(snd.meter));
	if (snd.in.level)
		WMSetProgressIndicatorValue(snd.in.level, 0);
}

static void soundMeterRead(int fd, int mask, void *data)
{
	unsigned char buf[4096];
	ssize_t n;
	int level = -1;

	(void)mask;
	(void)data;
	while ((n = read(fd, buf, sizeof(buf))) > 0)
		level = audio_meter_follow(&snd.meter, buf, (size_t)n);
	if (n == 0) {
		/* parec ended: the input went away */
		soundMeterStop();
		return;
	}
	if (level >= 0 && level != WMGetProgressIndicatorValue(snd.in.level))
		WMSetProgressIndicatorValue(snd.in.level, level);
}

static void soundMeterFollow(void)
{
	const AudioDevice *d = soundDevice(AUDIO_INPUT);
	int fd;

	if (!snd.shown || d == NULL || d->mute) {
		soundMeterStop();
		return;
	}
	if (strcmp(d->name, snd.meterSource) == 0 && snd.meterHandler)
		return;
	soundMeterStop();
	fd = audio_meter_start(d->name);
	if (fd < 0)
		return;
	snprintf(snd.meterSource, sizeof(snd.meterSource), "%s", d->name);
	snd.meterHandler = WMAddInputHandler(fd, WIReadMask, soundMeterRead, NULL);
}

/* --- reading again when the server says something changed ------------------------- */

static void soundRefreshNow(void *data)
{
	(void)data;
	snd.refreshTimer = NULL;
	soundRefresh();
}

static void soundRefreshSoon(void)
{
	if (snd.refreshTimer == NULL)
		snd.refreshTimer = WMAddTimerHandler(150, soundRefreshNow, NULL);
}

static void soundSubscribeStop(void)
{
	if (snd.subHandler) {
		WMDeleteInputHandler(snd.subHandler);
		snd.subHandler = NULL;
	}
	audio_subscribe_stop();
	snd.subFd = -1;
}

static void soundEvent(int fd, int mask, void *data)
{
	int shown = audio_subscribe_read();

	(void)fd;
	(void)mask;
	(void)data;
	if (shown < 0) {
		soundSubscribeStop();
		return;
	}
	/* about what the page shows; not the clients of our own pactl runs, read again for ever */
	if (shown)
		soundRefreshSoon();
}

static void soundRefresh(void);

/* without pactl subscribe: what changed elsewhere (the Dock's wheel), read every second; not while a slider moves */
static void soundPoll(void *data)
{
	(void)data;
	if (snd.applyTimer == NULL)
		soundRefresh();
}

static void soundRefresh(void)
{
	if (!snd.created)
		return;
	if (wp.headless && getenv("WPREFS_DEMO_SOUND")) {
		/* the tests: a speaker, a microphone and three programs playing (one the test of the speakers), drawn without a server */
		memset(&snd.st, 0, sizeof(snd.st));
		snd.st.ok = 1;
		snd.st.nsinks = snd.st.nsources = 1;
		snprintf(snd.st.sinks[0].desc, sizeof(snd.st.sinks[0].desc), "Built-in Audio Analog Stereo");
		snprintf(snd.st.sinks[0].channelMap, sizeof(snd.st.sinks[0].channelMap), "front-left,front-right");
		snd.st.sinks[0].volume = 65;
		snd.st.sinks[0].isDefault = 1;
		snd.st.sinks[0].card = -1;
		snprintf(snd.st.sources[0].desc, sizeof(snd.st.sources[0].desc), "Built-in Microphone");
		snd.st.sources[0].volume = 40;
		snd.st.sources[0].isDefault = 1;
		snd.st.sources[0].card = -1;
		snd.st.nplays = 3;
		snprintf(snd.st.plays[0].app, sizeof(snd.st.plays[0].app), "Firefox");
		snprintf(snd.st.plays[0].media, sizeof(snd.st.plays[0].media), "A video with a rather long title, in two lines");
		snd.st.plays[0].volume = 80;
		snprintf(snd.st.plays[1].app, sizeof(snd.st.plays[1].app), "Music");
		snd.st.plays[1].volume = 100;
		snprintf(snd.st.plays[1].file, sizeof(snd.st.plays[1].file), "/home/demo/Music/A song.ogg");
		/* the test of the speakers sounding the left one: lit over the balance */
		snprintf(snd.st.plays[2].app, sizeof(snd.st.plays[2].app), "Speaker test");
		snprintf(snd.st.plays[2].speaker, sizeof(snd.st.plays[2].speaker), "front-left");
		snd.st.plays[2].volume = 100;
		snd.noPactl = False;
	} else if (wp.headless || snd.noPactl) {
		memset(&snd.st, 0, sizeof(snd.st));
	} else {
		audio_read(&snd.st, 1);
		if (snd.st.ok)
			audio_read_cards(&snd.st);
	}
	soundFill();
	soundMeterFollow();
}

/* the page shown or left: the server listened to and the meter running only while it shows */
static void soundShown(Bool shown)
{
	if (!snd.created || shown == snd.shown)
		return;
	snd.shown = shown;
	if (!shown) {
		soundMeterStop();
		soundSubscribeStop();
		if (snd.pollTimer)
			WMDeleteTimerHandler(snd.pollTimer);
		snd.pollTimer = NULL;
		return;
	}
	if (!wp.headless && !snd.noPactl) {
		snd.subFd = audio_subscribe();
		if (snd.subFd >= 0)
			snd.subHandler = WMAddInputHandler(snd.subFd, WIReadMask, soundEvent, NULL);
		else if (snd.pollTimer == NULL)
			snd.pollTimer = WMAddPersistentTimerHandler(SOUND_POLL_MS, soundPoll, NULL);
	}
	soundRefresh();
}

/* the contents made again or WPrefs ending */
static void soundStop(void)
{
	soundShown(False);
	if (snd.refreshTimer)
		WMDeleteTimerHandler(snd.refreshTimer);
	if (snd.applyTimer)
		WMDeleteTimerHandler(snd.applyTimer);
	snd.refreshTimer = snd.applyTimer = NULL;
	snd.created = False;
	memset(&snd.out, 0, sizeof(snd.out));
	memset(&snd.in, 0, sizeof(snd.in));
	memset(snd.app, 0, sizeof(snd.app));
}

/* --- changes -------------------------------------------------------------------- */

/* what the sliders say, sent: at most every SOUND_APPLY_MS while one moves */
static void soundApply(void *data)
{
	const AudioDevice *d;
	int i;

	(void)data;
	snd.applyTimer = NULL;
	if (snd.out.pendingVol && (d = soundDevice(AUDIO_OUTPUT)) != NULL)
		audio_set_volume_balance(AUDIO_OUTPUT, d, WMGetSliderValue(snd.out.vol), WMGetSliderValue(snd.out.bal));
	if (snd.in.pendingVol && (d = soundDevice(AUDIO_INPUT)) != NULL)
		audio_set_volume_balance(AUDIO_INPUT, d, WMGetSliderValue(snd.in.vol), d->balance);
	snd.out.pendingVol = snd.in.pendingVol = False;
	for (i = 0; i < snd.napps; i++) {
		if (snd.app[i].pending)
			audio_set_stream_volume(AUDIO_OUTPUT, snd.app[i].index, WMGetSliderValue(snd.app[i].vol));
		snd.app[i].pending = False;
	}
}

static void soundApplySoon(void)
{
	snd.touched = tryNow();
	if (snd.applyTimer == NULL)
		snd.applyTimer = WMAddTimerHandler(SOUND_APPLY_MS, soundApply, NULL);
}

static void soundVolumeMoved(WMWidget *w, void *data)
{
	SoundSide *side = data;

	(void)w;
	if (snd.filling)
		return;
	soundValueText(side->volV, WMGetSliderValue(side->vol));
	side->pendingVol = True;
	soundApplySoon();
}

/* the balance: in the middle when near it */
static void soundBalanceMoved(WMWidget *w, void *data)
{
	int b = WMGetSliderValue(snd.out.bal);

	(void)w;
	(void)data;
	if (snd.filling)
		return;
	if (b > -6 && b < 6 && b != 0)
		WMSetSliderValue(snd.out.bal, 0);
	snd.out.pendingVol = True;
	soundApplySoon();
}

static void soundMuteClicked(WMWidget *w, void *data)
{
	AudioKind kind = data == &snd.in ? AUDIO_INPUT : AUDIO_OUTPUT;
	const AudioDevice *d = soundDevice(kind);

	if (snd.filling || d == NULL)
		return;
	audio_set_mute(kind, d->name, WMGetButtonSelected((WMButton *)w) != 0);
	soundRefresh();
}

static void soundDeviceChosen(WMWidget *w, void *data)
{
	SoundSide *side = data;
	AudioKind kind = side == &snd.in ? AUDIO_INPUT : AUDIO_OUTPUT;
	const AudioDevice *d = kind == AUDIO_OUTPUT ? snd.st.sinks : snd.st.sources;
	int row = WMGetPopUpButtonSelectedItem((WMPopUpButton *)w);

	if (snd.filling || row < 0 || row >= side->ndevRows)
		return;
	audio_set_default(kind, d[side->deviceRow[row]].name);
	soundRefresh();
}

static void soundProfileChosen(WMWidget *w, void *data)
{
	SoundSide *side = data;
	AudioKind kind = side == &snd.in ? AUDIO_INPUT : AUDIO_OUTPUT;
	const AudioCard *c = audio_card_of(&snd.st, soundDevice(kind));
	int row = WMGetPopUpButtonSelectedItem((WMPopUpButton *)w);

	if (snd.filling || c == NULL || row < 0 || row >= side->nprofileRows)
		return;
	audio_set_profile(c->name, c->profiles[side->profileRow[row]].name);
	soundRefresh();
}

static void soundAppMoved(WMWidget *w, void *data)
{
	int i = (int)(intptr_t)data;

	(void)w;
	if (snd.filling || i >= snd.napps)
		return;
	soundValueText(snd.app[i].value, WMGetSliderValue(snd.app[i].vol));
	snd.app[i].pending = True;
	soundApplySoon();
}

static void soundAppMute(WMWidget *w, void *data)
{
	int i = (int)(intptr_t)data;

	(void)w;
	if (snd.filling || i >= snd.napps)
		return;
	audio_toggle_stream_mute(AUDIO_OUTPUT, snd.app[i].index);
	soundRefresh();
}

/* a sound of the theme (or freedesktop's): its file, False when none */
static Bool soundFile(const char *name, char *out, size_t size)
{
	static const char *const exts[] = { "oga", "ogg", "wav" };
	Option *o = optionByKey("SoundTheme");
	const char *themes[2] = { o && *o->value ? o->value : "freedesktop", "freedesktop" };
	const char *home = getenv("HOME"), *dataHome = getenv("XDG_DATA_HOME"), *dirs = getenv("XDG_DATA_DIRS");
	char list[2048], *dir, *save = NULL;
	int t;
	size_t e;

	for (t = 0; t < 2; t++) {
		if (dataHome && *dataHome)
			snprintf(list, sizeof(list), "%s:%s", dataHome, dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
		else
			snprintf(list, sizeof(list), "%s/.local/share:%s", home ? home : "",
				 dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
		for (dir = strtok_r(list, ":", &save); dir; dir = strtok_r(NULL, ":", &save))
			for (e = 0; e < sizeof(exts) / sizeof(exts[0]); e++) {
				snprintf(out, size, "%s/sounds/%s/stereo/%s.%s", dir, themes[t], name, exts[e]);
				if (access(out, R_OK) == 0)
					return True;
			}
	}
	return False;
}

/*
 * Test: each speaker of the output says where it is ("front left"...), one
 * after the other, from a process of its own (WPrefs is not kept waiting).
 * A window of its own shows it, over the middle of the screen and of one
 * size: a monitor controller's panel, a strip for each speaker of the output
 * (its channel map: only what the device has), in its order: the monitor
 * drawn, its channel's badge (L, R, C, LFE...), its name; the one speaking
 * lit, its signal LED on. The process tells through a pipe which speaker it
 * sounds (a line each); the pipe's end is the test's end. A click on a
 * strip sounds that speaker alone.
 */
#define TEST_STAGE_W 600
#define TEST_STAGE_H 270
#define TEST_TOP 46	/* the header: the device, the layout */
#define TEST_STRIP_MAX 116

static struct {
	WMWindow *win;
	WMWidget *stage;
	WMLabel *now, *hint;
	WMButton *again;
	char map[SOUND_SPEAKERS][32];	/* the output's speakers when the test started */
	int n;
	char device[160], title[340];	/* the device: pactl's name, what it is called */
	char lit[32];	/* the speaker sounding: a position, "" none */
	Bool running, signal;	/* signal: the test signal sounds (no speaker of its own) */
	pid_t pid;
	int fd;
	WMHandlerID handler;
	char line[128];
	size_t nline;
} tst = { .fd = -1 };

/* the short name of a channel on a mixer's strip (SMPTE's: L R C LFE Ls Rs...) */
static const char *soundChannelCode(const char *pos)
{
	static const struct {
		const char *pos, *code;
	} codes[] = {
		{ "mono", "M" },	    { "front-left", "L" },	{ "front-right", "R" },
		{ "front-center", "C" },    { "lfe", "LFE" },		{ "rear-left", "Ls" },
		{ "rear-right", "Rs" },	    { "rear-center", "Cs" },	{ "side-left", "Lss" },
		{ "side-right", "Rss" },    { "front-left-of-center", "Lc" }, { "front-right-of-center", "Rc" },
	};
	size_t i;

	for (i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
		if (strcmp(pos, codes[i].pos) == 0)
			return codes[i].code;
	return pos;
}

/* the layout of the output: "2.0", "5.1"... (the speakers, then the subwoofers), "1.0" mono */
static void soundLayoutName(char *out, size_t size)
{
	int i, full = 0, lfe = 0;

	for (i = 0; i < tst.n; i++) {
		if (strcmp(tst.map[i], "lfe") == 0)
			lfe++;
		else
			full++;
	}
	snprintf(out, size, "%d.%d", full, lfe);
}

/* the strips: as wide as the panel lets them, centered */
static double soundStripWidth(double w)
{
	return tst.n > 0 ? WMIN(TEST_STRIP_MAX, (w - 32) / tst.n) : TEST_STRIP_MAX;
}

static double soundStripX(int i, double w)
{
	double sw = soundStripWidth(w);

	return w / 2 + (i - (tst.n - 1) / 2.0) * sw;
}

static WMColor *testColor(unsigned rgb, unsigned alpha)
{
	return WMCreateRGBAColor(wp.scr, (unsigned short)((rgb >> 16 & 0xff) * 257), (unsigned short)((rgb >> 8 & 0xff) * 257),
				 (unsigned short)((rgb & 0xff) * 257), (unsigned short)(alpha * 257), True);
}

/* rgb over back at alpha (0-255), opaque: strokes overlapping without seams */
static unsigned testMix(unsigned rgb, unsigned back, unsigned alpha)
{
	unsigned out = 0;
	int s;

	for (s = 0; s <= 16; s += 8)
		out |= (((rgb >> s & 255) * alpha + (back >> s & 255) * (255 - alpha)) / 255) << s;
	return out;
}

static void testFill(WMPainter *p, unsigned rgb, int x, int y, int w, int h)
{
	WMColor *c = testColor(rgb, 255);

	WMPaintFillRect(p, c, x, y, (unsigned)WMAX(w, 0), (unsigned)WMAX(h, 0));
	WMReleaseColor(c);
}

static void testDisc(WMPainter *p, unsigned rgb, double x, double y, double r)
{
	WMColor *c = testColor(rgb, 255);

	WMPaintCapsule(p, c, x, y, x, y, r);
	WMReleaseColor(c);
}

/* a rectangle with round corners of radius r */
static void testRoundRect(WMPainter *p, unsigned rgb, double x, double y, double w, double h, double r)
{
	WMColor *c = testColor(rgb, 255);

	WMPaintFillRect(p, c, (int)floor(x + r), (int)floor(y), (unsigned)ceil(w - 2 * r) + 1, (unsigned)ceil(h));
	WMPaintFillRect(p, c, (int)floor(x), (int)floor(y + r), (unsigned)ceil(w), (unsigned)ceil(h - 2 * r) + 1);
	WMPaintCapsule(p, c, x + r, y + r, x + w - r, y + r, r);
	WMPaintCapsule(p, c, x + r, y + h - r, x + w - r, y + h - r, r);
	WMReleaseColor(c);
}

/* a driver seen from the front: its surround, the cone in rings, the dust cap; lit: edged in the accent */
static void testDriver(WMPainter *p, double x, double y, double r, Bool on, unsigned accent)
{
	if (on)
		testDisc(p, accent, x, y, r + 1.6);
	testDisc(p, 0x0d0e11, x, y, r);
	testDisc(p, 0x30343c, x, y, r * 0.86);
	testDisc(p, on ? 0x2c3038 : 0x24272e, x, y, r * 0.78);
	testDisc(p, on ? 0x353a43 : 0x2a2d34, x, y, r * 0.58);
	testDisc(p, 0x3d424c, x, y, r * 0.3);
	testDisc(p, 0x575d69, x - r * 0.08, y - r * 0.08, r * 0.12);
}

/* a studio monitor (a tweeter over a woofer) or a subwoofer (one large driver), its LED under */
static void testMonitor(WMPainter *p, double x, double top, double cw, double ch, Bool sub, Bool on, unsigned accent)
{
	double left = x - cw / 2;

	testRoundRect(p, 0x0b0c0e, left + 1, top + 3, cw, ch, 6);	/* its shadow */
	if (on)
		testRoundRect(p, accent, left - 2, top - 2, cw + 4, ch + 4, 8);
	testRoundRect(p, 0x34373e, left, top, cw, ch, 6);
	testRoundRect(p, 0x26292f, left + 3, top + 3, cw - 6, ch - 6, 4);
	if (sub) {
		testDriver(p, x, top + ch * 0.47, cw * 0.36, on, accent);
	} else {
		testDriver(p, x, top + ch * 0.2, cw * 0.13, on, accent);
		testDriver(p, x, top + ch * 0.58, cw * 0.34, on, accent);
	}
	/* the signal LED */
	if (on) {
		testDisc(p, testMix(0x3ddc84, 0x26292f, 90), x, top + ch - 9, 5);
		testDisc(p, 0x3ddc84, x, top + ch - 9, 2.6);
	} else {
		testDisc(p, 0x1a1c20, x, top + ch - 9, 2.6);
	}
}

static void soundTestDraw(WMPainter *p, double w, double h)
{
	WMFont *small = WMSystemFontOfSize(wp.scr, 11), *code = WMBoldSystemFontOfSize(wp.scr, 13);
	WMFont *head = WMBoldSystemFontOfSize(wp.scr, 12);
	WMColor *accentW = WMAccentColor(wp.scr), *c;
	RColor ac = WMGetRColorFromColor(accentW);
	unsigned accent = (unsigned)ac.red << 16 | (unsigned)ac.green << 8 | ac.blue;
	double sw = soundStripWidth(w), cw = WMIN(sw * 0.62, 66), ch = cw * 1.42, top;
	char layout[64], text[400];
	int y, i;

	WMReleaseColor(accentW);
	/* the panel: graphite, a little lighter at the top, a fine light edge under the header */
	for (y = 0; y < (int)h; y += 2)
		testFill(p, testMix(0x2a2d33, 0x16181b, (unsigned)(255 * (1 - y / h))), 0, y, (int)w, 2);
	testFill(p, 0x1b1d21, 0, 0, (int)w, TEST_TOP - 1);
	testFill(p, 0x3a3e46, 0, TEST_TOP - 1, (int)w, 1);
	/* the header: the device on the left, its layout on the right */
	soundLayoutName(layout, sizeof(layout));
	snprintf(text, sizeof(text), "%s", tst.title);
	c = testColor(0xe6e8ec, 255);
	WMPaintString(p, head, c, 16, (TEST_TOP - (int)WMFontHeight(head)) / 2, text, (int)strlen(text));
	WMReleaseColor(c);
	{
		int lw = WMWidthOfString(code, layout, (int)strlen(layout)) + 16, lh = (int)WMFontHeight(code) + 6;
		int lx = (int)w - 16 - lw, ly = (TEST_TOP - lh) / 2;

		testRoundRect(p, 0x2f333a, lx, ly, lw, lh, lh / 2.0);
		c = testColor(0xc9ced8, 255);
		WMPaintString(p, code, c, lx + 8, ly + 3, layout, (int)strlen(layout));
		WMReleaseColor(c);
	}
	/* the strips: the monitor, the channel's badge, its name */
	top = TEST_TOP + (h - TEST_TOP - (ch + 62)) / 2;
	for (i = 0; i < tst.n; i++) {
		double x = soundStripX(i, w);
		Bool on = tst.lit[0] && strcmp(tst.map[i], tst.lit) == 0, sub = strcmp(tst.map[i], "lfe") == 0;
		const char *badge = soundChannelCode(tst.map[i]), *title = soundPositionTitle(tst.map[i], NULL);
		int bw = WMWidthOfString(code, badge, (int)strlen(badge)) + 18, bh = (int)WMFontHeight(code) + 6;
		double by = top + ch + 14, mh = sub ? cw * 1.05 : ch;
		char name[120];

		if (i > 0)
			testFill(p, 0x23262b, (int)(x - sw / 2), (int)top, 1, (int)(ch + 62));	/* between the strips */
		testMonitor(p, x, top + (ch - mh), cw, mh, sub, on, accent);
		testRoundRect(p, on ? accent : 0x33373e, x - bw / 2.0, by, bw, bh, 4);
		c = testColor(on ? 0xffffff : 0xc9ced8, 255);
		WMPaintString(p, code, c, (int)(x - bw / 2.0 + 9), (int)by + 3, badge, (int)strlen(badge));
		WMReleaseColor(c);
		soundElide(title, small, (int)sw - 8, name, sizeof(name));
		c = testColor(on ? 0xe6e8ec : 0x8c93a1, 255);
		WMPaintString(p, small, c, (int)(x - WMWidthOfString(small, name, (int)strlen(name)) / 2.0),
			      (int)(by + bh + 6), name, (int)strlen(name));
		WMReleaseColor(c);
	}
	WMReleaseFont(small);
	WMReleaseFont(code);
	WMReleaseFont(head);
}

static void soundTestPaint(WMView *view, WMPainter *p, void *data)
{
	WMSize size = WMGetViewSize(view);

	(void)data;
	soundTestDraw(p, size.width, size.height);
}

/* the words under the stage: the speaker sounding, else what a click does */
static void soundTestShowState(void)
{
	char text[200];

	if (tst.win == NULL)
		return;
	if (tst.lit[0])
		snprintf(text, sizeof(text), "%s", soundPositionTitle(tst.lit, NULL));
	else if (tst.running && tst.signal)
		snprintf(text, sizeof(text), "%s", _("Test signal"));
	else if (tst.running)
		snprintf(text, sizeof(text), "%s", _("Speaker test"));
	else
		snprintf(text, sizeof(text), "%s", _("Done"));
	WMSetLabelText(tst.now, text);
	WMSetButtonEnabled(tst.again, !tst.running);
	WMRedisplayWidget(tst.stage);
}

static void soundTestEnded(void)
{
	if (tst.handler)
		WMDeleteInputHandler(tst.handler);
	tst.handler = NULL;
	if (tst.fd >= 0)
		close(tst.fd);
	tst.fd = -1;
	if (tst.pid > 0)
		waitpid(tst.pid, NULL, 0);
	tst.pid = 0;
	tst.running = tst.signal = False;
	tst.lit[0] = 0;
	tst.nline = 0;
	soundTestShowState();
}

/* a line of the process: the speaker it sounds now ("-": the test signal) */
static void soundTestRead(int fd, int mask, void *data)
{
	char buf[256];
	ssize_t got = read(fd, buf, sizeof(buf));
	ssize_t i;

	(void)mask;
	(void)data;
	if (got <= 0) {
		soundTestEnded();
		return;
	}
	for (i = 0; i < got; i++) {
		if (buf[i] != '\n') {
			if (tst.nline < sizeof(tst.line) - 1)
				tst.line[tst.nline++] = buf[i];
			continue;
		}
		tst.line[tst.nline] = 0;
		tst.nline = 0;
		tst.signal = strcmp(tst.line, "-") == 0;
		snprintf(tst.lit, sizeof(tst.lit), "%.31s", tst.signal ? "" : tst.line);
	}
	soundTestShowState();
}

/* the test stopped: its process group ended, what it plays with it */
static void soundTestStop(void)
{
	if (tst.pid > 0)
		kill(-tst.pid, SIGTERM);
	if (tst.running)
		soundTestEnded();
}

/* each speaker of the output in turn (only: that one alone, NULL: all) */
static void soundTestRun(const char *only)
{
	char files[SOUND_SPEAKERS][1024], speakers[SOUND_SPEAKERS][40], device[200];
	int fds[2], n = 0, i;
	/* OSS (FreeBSD without a sound server): played here, a tone where the sound theme has no voice */
	Bool oss = audio_uses_oss();
	pid_t pid;

	soundTestStop();
	for (i = 0; i < tst.n; i++) {
		char name[80];

		if (only && strcmp(only, tst.map[i]) != 0)
			continue;
		/* mono: the front center's voice */
		snprintf(name, sizeof(name), "audio-channel-%s", strcmp(tst.map[i], "mono") == 0 ? "front-center" : tst.map[i]);
		if (strcmp(tst.map[i], "lfe") == 0)
			continue;
		if (!soundFile(name, files[n], sizeof(files[n]))) {
			if (!oss)
				continue;
			files[n][0] = 0;	/* a tone on that speaker */
		}
		snprintf(speakers[n++], sizeof(speakers[0]), "%s", tst.map[i]);
	}
	if (n == 0 && only == NULL && soundFile("audio-test-signal", files[0], sizeof(files[0])))
		speakers[n++][0] = 0;
	if (n == 0 || pipe(fds) != 0)
		return;
	pid = fork();
	if (pid == 0) {
		Bool pa = cmd_have("paplay");

		setsid();	/* a group of its own: Close ends it and what it plays */
		close(fds[0]);
		wcloseinherited(fds[1]);	/* WPrefs closed while it sounds: its window with it */
		signal(SIGPIPE, SIG_IGN);
		snprintf(device, sizeof(device), "--device=%s", tst.device);
		for (i = 0; i < n; i++) {
			pid_t c;
			char said[48];

			snprintf(said, sizeof(said), "%.39s\n", speakers[i][0] ? speakers[i] : "-");
			if (write(fds[1], said, strlen(said)) < 0)
				break;	/* WPrefs gone */
			c = fork();
			if (c == 0) {
				/* named for what it is, in the list of the programs playing (waymaker.speaker) */
				const char *where = speakers[i][0] ? soundPositionTitle(speakers[i], NULL) : _("Test signal");
				char client[160], stream[200], speaker[80], props[512];

				snprintf(client, sizeof(client), "--client-name=%s", _("Speaker test"));
				snprintf(stream, sizeof(stream), "--stream-name=%s", where);
				snprintf(speaker, sizeof(speaker), "--property=waymaker.speaker=%s", speakers[i]);
				snprintf(props, sizeof(props),
					 "{ \"application.name\": \"%s\", \"media.name\": \"%s\", \"waymaker.speaker\": \"%s\" }",
					 _("Speaker test"), where, speakers[i]);
				if (oss)
					_exit(audio_play_test(tst.device, speakers[i], files[i][0] ? files[i] : NULL) ? 0 : 1);
				if (pa)
					execlp("paplay", "paplay", device, client, stream, "--property=media.role=test", speaker,
					       files[i], (char *)NULL);
				else
					execlp("pw-play", "pw-play", "--target", tst.device, "--media-role", "test", "-P", props,
					       files[i], (char *)NULL);
				_exit(127);
			}
			if (c > 0)
				waitpid(c, NULL, 0);
		}
		_exit(0);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return;
	}
	tst.pid = pid;
	tst.fd = fds[0];
	tst.running = True;
	tst.handler = WMAddInputHandler(tst.fd, WIReadMask, soundTestRead, NULL);
	soundTestShowState();
}

static void soundTestClose(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	soundTestStop();
	if (tst.win)
		WMUnmapWidget(tst.win);
}

static void soundTestAgain(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	soundTestRun(NULL);
}

/* a click on a strip: that speaker alone */
static void soundTestClicked(WMEvent *ev, void *data)
{
	WMSize size = WMGetViewSize(WMWidgetView(tst.stage));
	int i;

	(void)data;
	if (ev->type != ButtonPress)
		return;
	for (i = 0; i < tst.n; i++) {
		double x = soundStripX(i, size.width), sw = soundStripWidth(size.width);

		if (ev->y > TEST_TOP && fabs(ev->x - x) <= sw / 2) {
			soundTestRun(tst.map[i]);
			return;
		}
	}
}

static void soundTestMake(void)
{
	WMBox *box, *row;
	WMFont *big = WMBoldSystemFontOfSize(wp.scr, 18);
	WMColor *dim = WMSecondaryTextColor(wp.scr);
	WMButton *close;

	tst.win = WMCreateWindowWithStyle(wp.scr, "speakertest", WMTitledWindowMask | WMClosableWindowMask);
	WMSetWindowTitle(tst.win, _("Speaker test"));
	/* a modal panel of no window: the compositor opens it over the middle of the screen */
	WMSetWindowLevel(tst.win, WMModalPanelWindowLevel);
	WMSetWindowFixedSize(tst.win, True);
	WMSetWindowCloseAction(tst.win, soundTestClose, NULL);
	box = WMCreateWindowBox(tst.win);
	tst.stage = WMCreateDrawingArea(box);
	WMSetWidgetPreferredSize(tst.stage, TEST_STAGE_W, TEST_STAGE_H);
	WMSetViewPaintProc(WMWidgetView(tst.stage), soundTestPaint, NULL);
	WMCreateEventHandler(WMWidgetView(tst.stage), ButtonPressMask, soundTestClicked, NULL);
	WMSetWidgetAccessibleName(tst.stage, _("The speakers of the output"));
	WMAddBoxWidget(box, tst.stage, False, True);
	tst.now = WMCreateLabel(box);
	WMSetLabelTextAlignment(tst.now, WACenter);
	if (big)
		WMSetLabelFont(tst.now, big);
	WMAddBoxWidget(box, tst.now, False, True);
	tst.hint = WMCreateLabel(box);
	WMSetLabelTextAlignment(tst.hint, WACenter);
	WMSetLabelTextColor(tst.hint, dim);
	WMSetLabelText(tst.hint, _("Each speaker says where it is. Click one to hear it alone."));
	WMAddBoxWidget(box, tst.hint, False, True);
	row = WMCreateRowBox(box);
	WMAddBoxSpace(row, 0, True);
	tst.again = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(tst.again, _("Test All Again"));
	WMSetButtonAction(tst.again, soundTestAgain, NULL);
	WMAddBoxWidget(row, tst.again, False, False);
	close = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(close, _("Close"));
	WMSetButtonAction(close, soundTestClose, NULL);
	WMAddBoxWidget(row, close, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);
	WMSetWindowLayout(tst.win, box);
	WMRealizeWidget(tst.win);
	WMMapSubwidgets(box);
	WMMapWidget(box);
	if (big)
		WMReleaseFont(big);
	WMReleaseColor(dim);
}

/* Test: the window shown, the speakers of the output now in it, each sounded in turn */
static void soundTest(WMWidget *w, void *data)
{
	const AudioDevice *d = soundDevice(AUDIO_OUTPUT);
	const char *p;

	(void)w;
	(void)data;
	if (d == NULL)
		return;
	soundTestStop();
	tst.n = 0;
	for (p = d->channelMap; *p && tst.n < SOUND_SPEAKERS;) {
		size_t len = strcspn(p, ",");

		snprintf(tst.map[tst.n++], sizeof(tst.map[0]), "%.*s", (int)WMIN(len, 31), p);
		p += len;
		if (*p == ',')
			p++;
	}
	snprintf(tst.device, sizeof(tst.device), "%s", d->name);
	soundDeviceTitle(d, tst.title, sizeof(tst.title));
	if (tst.win == NULL)
		soundTestMake();
	soundTestRun(NULL);
	WMFitWindow(tst.win);
	WMMapWidget(tst.win);
	WMRaiseWidget(tst.win);
}

/* AllowVolumeAbove100 changed: the sliders go up to it */
static void soundOptionChanged(void)
{
	if (snd.created)
		soundFill();
}

/* --- the widgets ---------------------------------------------------------------- */

static WMLabel *soundLabel(WMFrame *f, const char *text, WMAlignment align)
{
	WMLabel *l = WMCreateLabel(f);

	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, align);
	return l;
}

static WMSlider *soundSlider(WMFrame *f, int min, int max, WMAction *action, void *data)
{
	WMSlider *s = WMCreateSlider(f);

	WMSetSliderMinValue(s, min);
	WMSetSliderMaxValue(s, max);
	WMSetSliderContinuous(s, True);
	WMSetSliderAction(s, action, data);
	return s;
}

/* a row of the sound's frames: its name (lined up by relayoutSound), its control taking the room, what goes after it */
static WMBox *soundRowBox(WMBox *box, WMLabel *l, WMWidget *control, WMWidget *after, WMWidget *last)
{
	WMBox *row = WMCreateRowBox(box);

	WMSetBoxSpacing(row, 8);
	WMSetLabelWraps(l, True);
	WMAddBoxWidget(row, l, False, True);
	WMAddBoxWidget(row, control, True, False);
	if (after) {
		WMAddBoxWidget(row, after, False, False);
	}
	if (last)
		WMAddBoxWidget(row, last, False, False);
	WMAddBoxWidget(box, row, False, True);
	return row;
}

static void soundCreateSide(SoundSide *side, AudioKind kind)
{
	WMFrame *f = WMCreateFrame(wp.panels[S_SOUND]);
	WMButton *b;

	side->frame = f;
	WMSetFrameTitle(f, kind == AUDIO_OUTPUT ? _("Output") : _("Input"));
	side->devL = soundLabel(f, kind == AUDIO_OUTPUT ? _("Output device") : _("Input device"), WALeft);
	side->dev = WMCreatePopUpButton(f);
	WMSetPopUpButtonAction(side->dev, soundDeviceChosen, side);
	side->profileL = soundLabel(f, _("Configuration"), WALeft);
	side->profile = WMCreatePopUpButton(f);
	WMSetPopUpButtonAction(side->profile, soundProfileChosen, side);
	side->volL = soundLabel(f, _("Volume"), WALeft);
	side->vol = soundSlider(f, 0, 100, soundVolumeMoved, side);
	side->volV = soundLabel(f, "", WARight);
	b = WMCreateButton(f, WBTSlideSwitch);
	WMSetButtonText(b, _("Mute"));
	WMSetButtonAction(b, soundMuteClicked, side);
	side->mute = b;
	if (kind == AUDIO_OUTPUT) {
		side->test = WMCreateButton(f, WBTMomentaryPush);
		WMSetButtonText(side->test, _("Test"));
		WMSetButtonAction(side->test, soundTest, NULL);
		WMSetBalloonTextForView(_("Each speaker says where it is, one after the other."),
					WMWidgetView(side->test));
		side->balL = soundLabel(f, _("Balance"), WALeft);
		side->bal = soundSlider(f, -100, 100, soundBalanceMoved, NULL);
		side->balLeft = soundLabel(f, _("Left"), WARight);
		side->balRight = soundLabel(f, _("Right"), WALeft);
	} else {
		side->levelL = soundLabel(f, _("Input level"), WALeft);
		side->level = WMCreateProgressIndicator(f);
		WMSetProgressIndicatorMinValue(side->level, 0);
		WMSetProgressIndicatorMaxValue(side->level, 100);
		WMSetProgressIndicatorValue(side->level, 0);
	}
	/* rows: a name in the labels' column, then its controls (they take the room left) */
	WMSetWidgetPreferredSize(side->dev, 120, 0);
	WMSetWidgetPreferredSize(side->profile, 120, 0);
	WMSetWidgetPreferredSize(side->vol, 80, 16);
	side->box = frameBox(f, 6);
	soundRowBox(side->box, side->devL, (WMWidget *)side->dev, side->test ? (WMWidget *)side->test : NULL, NULL);
	soundRowBox(side->box, side->profileL, (WMWidget *)side->profile, NULL, NULL);
	soundRowBox(side->box, side->volL, (WMWidget *)side->vol, (WMWidget *)side->volV, (WMWidget *)side->mute);
	if (side->bal) {
		/* Left, the slider, Right: the slider taking the room, the words at its ends */
		WMBox *row = WMCreateRowBox(side->box);

		WMSetBoxSpacing(row, 8);
		WMSetLabelWraps(side->balL, True);
		WMAddBoxWidget(row, side->balL, False, True);
		WMAddBoxWidget(row, side->balLeft, False, False);
		WMSetWidgetPreferredSize(side->bal, 80, 16);
		WMAddBoxWidget(row, side->bal, True, False);
		WMAddBoxWidget(row, side->balRight, False, False);
		WMAddBoxWidget(side->box, row, False, True);
	}
	if (side->level) {
		WMSetWidgetPreferredSize(side->level, 80, 18);
		soundRowBox(side->box, side->levelL, (WMWidget *)side->level, NULL, NULL);
	}
}

/* over the frames layoutSection made for the page's options */
static void createSound(void)
{
	int i;

	memset(&snd.out, 0, sizeof(snd.out));
	memset(&snd.in, 0, sizeof(snd.in));
	soundCreateSide(&snd.out, AUDIO_OUTPUT);
	soundCreateSide(&snd.in, AUDIO_INPUT);
	snd.noServer = WMCreateLabel(wp.panels[S_SOUND]);
	WMSetLabelText(snd.noServer, _("No sound server answers: pactl (of PulseAudio or PipeWire) is needed."));
	WMSetLabelWraps(snd.noServer, True);
	snd.apps = WMCreateFrame(wp.panels[S_SOUND]);
	WMSetFrameTitle(snd.apps, _("Volume Levels"));
	snd.noApps = WMCreateLabel(snd.apps);
	WMSetLabelText(snd.noApps, _("No program is playing sound."));
	{
		WMColor *dim = WMSecondaryTextColor(wp.scr);

		WMSetLabelTextColor(snd.noApps, dim);
		WMReleaseColor(dim);
	}
	snd.appsBox = frameBox(snd.apps, 6);
	for (i = 0; i < SOUND_APPS; i++) {
		snd.app[i].icon = WMCreateLabel(snd.apps);
		WMSetLabelImagePosition(snd.app[i].icon, WIPImageOnly);
		WMSetWidgetPreferredSize(snd.app[i].icon, SOUND_APP_ICON, SOUND_APP_ICON);
		snd.app[i].name = WMCreateLabel(snd.apps);
		snd.app[i].vol = soundSlider(snd.apps, 0, 100, soundAppMoved, (void *)(intptr_t)i);
		snd.app[i].value = WMCreateLabel(snd.apps);
		WMSetLabelTextAlignment(snd.app[i].value, WARight);
		snd.app[i].mute = WMCreateButton(snd.apps, WBTSlideSwitch);
		WMSetButtonText(snd.app[i].mute, _("Mute"));
		WMSetButtonAction(snd.app[i].mute, soundAppMute, (void *)(intptr_t)i);
		WMSetWidgetPreferredSize(snd.app[i].vol, 80, 16);
		/* the icon, the program and what it plays in the names' column, then its volume */
		snd.app[i].row = WMCreateRowBox(snd.appsBox);
		WMSetBoxSpacing(snd.app[i].row, 8);
		WMAddBoxWidget(snd.app[i].row, snd.app[i].icon, False, False);
		WMAddBoxWidget(snd.app[i].row, snd.app[i].name, False, True);
		WMAddBoxWidget(snd.app[i].row, snd.app[i].vol, True, False);
		WMAddBoxWidget(snd.app[i].row, snd.app[i].value, False, False);
		WMAddBoxWidget(snd.app[i].row, snd.app[i].mute, False, False);
		WMAddBoxWidget(snd.appsBox, snd.app[i].row, False, True);
		WMUnmapWidget(snd.app[i].row);
	}
	WMAddBoxWidget(snd.appsBox, snd.noApps, False, True);
	snd.created = True;
	snd.shown = False;
	snd.napps = 0;
	snd.noPactl = !WMHasSoundSettings();
	soundFill();
}

/* a row: the label, then the control from cx to the frame's end */

/* the labels' column as wide as the widest of them, up to two fifths of the page */
static int soundLabelColumn(int fw)
{
	WMLabel *const labels[] = { snd.out.devL, snd.out.profileL, snd.out.volL, snd.out.balL,
				    snd.in.devL, snd.in.profileL, snd.in.volL, snd.in.levelL };
	WMFont *font = WMDefaultSystemFont(wp.scr);
	size_t i;
	int need = 110;

	for (i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
		char *t = labels[i] ? WMGetLabelText(labels[i]) : NULL;

		if (t && WMWidthOfString(font, t, -1) + 10 > need)
			need = WMWidthOfString(font, t, -1) + 10;
	}
	WMReleaseFont(font);
	if (need > fw * 2 / 5)
		need = fw * 2 / 5;
	return need + 20;
}

/* the names lined up, the values as wide as "100%", the frame as tall as its rows; under the last frame */
static void soundColumns(WMBox *unused, int fw)
{
	WMLabel *const names[] = { snd.out.devL, snd.out.profileL, snd.out.volL, snd.out.balL,
				    snd.in.devL, snd.in.profileL, snd.in.volL, snd.in.levelL };
	unsigned lx = (unsigned)(soundLabelColumn(fw) - 25 - 8);
	size_t i;

	(void)unused;
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (names[i])
			WMSetWidgetPreferredSize(names[i], lx, 0);
	WMSetWidgetPreferredSize(snd.out.volV, 56, 0);
	WMSetWidgetPreferredSize(snd.in.volV, 56, 0);
	/* the programs' names beside their icons: the column, or a third of the frame when wider (titles are long) */
	soundAppNameWidth = WMAX((int)lx, fw / 3) - SOUND_APP_ICON - 8;
	for (i = 0; i < SOUND_APPS; i++) {
		WMSetWidgetPreferredSize(snd.app[i].name, (unsigned)soundAppNameWidth, 0);
		if ((int)i < snd.napps)
			soundAppLabel((int)i);
		WMSetWidgetPreferredSize(snd.app[i].value, 56, 0);
	}
}


/* what shows: the server's frames, or the words saying there is none; a row per program playing */
static void relayoutSound(void)
{
	int i;

	if (!snd.created)
		return;
	soundColumns(NULL, wp.pw);
	if (snd.noPactl || !snd.st.ok) {
		WMUnmapWidget(snd.out.frame);
		WMUnmapWidget(snd.in.frame);
		WMUnmapWidget(snd.apps);
		if (snd.noPactl)
			WMUnmapWidget(snd.noServer);
		else
			WMMapWidget(snd.noServer);
		return;
	}
	WMUnmapWidget(snd.noServer);
	WMMapWidget(snd.out.frame);
	WMMapWidget(snd.in.frame);
	WMMapWidget(snd.apps);
	for (i = 0; i < SOUND_APPS; i++) {
		if (i < snd.napps)
			WMMapWidget(snd.app[i].row);
		else
			WMUnmapWidget(snd.app[i].row);
	}
	if (snd.napps == 0)
		WMMapWidget(snd.noApps);
	else
		WMUnmapWidget(snd.noApps);
}

/* --- Network and Bluetooth: the settings of the dockapps, in their pages ------------- */

/*
 * The Network Settings of waynetwork and the Bluetooth Settings of
 * waybluetooth (libwings: WNetPanel.h, WBtPanel.h) drawn in the page, as
 * tall as the window leaves it; changed at once. They read the system only
 * while their page shows. Their pages are there only when the computer has
 * them (pruneSections).
 */
#define CONNECTION_MIN_H 380

static Bool netEmbedded, btEmbedded;
/*
 * The Network Settings are one panel for three tabs (Wi-Fi, Ethernet, VPN): it
 * lives in a frame of its own, moved into the page of the tab shown, which
 * picks its page (netpanel_select).
 */
static WMFrame *netHost;
static int netHostSection;	/* the page it is in */

static Bool isNetSection(int section)
{
	return section == S_NETWORK || section == S_WIRED || section == S_VPN;
}

static int netPageOf(int section)
{
	return section == S_WIRED ? NETPANEL_WIRED : section == S_VPN ? NETPANEL_VPN : NETPANEL_WIFI;
}

/* the panel in the page of that network tab, as large as it */
static void showNetIn(int section)
{
	WMWidget *page = (WMWidget *)wp.panels[section];

	if (!netEmbedded)
		return;
	if (netHostSection != section) {
		WMReparentWidget(netHost, page, 0, 0);
		netHostSection = section;
	}
	WMSetViewExpandsToParent(WMWidgetView(netHost), 0, 0, 0, 0);	/* the page's whole */
	netpanel_select(netPageOf(section));
	netpanel_layout();	/* laid out again at this page's size, not the last one's */
}

static void createConnection(int section)
{
	if (sectionHidden[section])
		return;
	if (isNetSection(section)) {
		if (netEmbedded)
			return;	/* made in the first network tab there is, moved into the others */
		netHost = WMCreateFrame(wp.panels[section]);
		netHostSection = section;
		WMSetFrameRelief(netHost, WRFlat);
		WMSetViewExpandsToParent(WMWidgetView(netHost), 0, 0, 0, 0);
		netpanel_embed(wp.scr, wp.win, (WMWidget *)netHost);
		netEmbedded = True;
	} else if (section == S_BLUETOOTH) {
		btpanel_embed(wp.scr, wp.win, (WMWidget *)wp.panels[S_BLUETOOTH]);
		btEmbedded = True;
	}
}

/* as tall as the room under the tabs */

/* after the pages were sized: the panels in them */
static void placeConnections(void)
{
	if (netEmbedded) {
		showNetIn(isNetSection(wp.current) ? wp.current : netHostSection);
		netpanel_layout();
	}
	if (btEmbedded)
		btpanel_layout();
}

static void connectionsShown(int section)
{
	if (wp.headless)
		return;	/* rendered without asking the system */
	if (netEmbedded) {
		if (isNetSection(section))
			showNetIn(section);
		netpanel_active(isNetSection(section));
	}
	if (btEmbedded)
		btpanel_active(section == S_BLUETOOTH);
}

static void connectionsStop(void)
{
	if (netEmbedded)
		netpanel_release();
	if (btEmbedded)
		btpanel_release();
	netEmbedded = btEmbedded = False;
	netHost = NULL;	/* gone with the page it was in */
}

/* --- Power: the battery, the power mode (over the page's own options) -------------- */

/*
 * Over the options of the page (power saving, the power button): the
 * batteries (their charge, charging or not, the time left), read every few
 * seconds while the page shows; and the power mode of the power profiles
 * service of the system bus (Waymaker's wmpowerd, or any other of that interface):
 * Performance where the computer has it, Balanced, Power Saver, changed at
 * once. Each frame only when the computer has it: the mode only when a
 * service answers.
 */
#define POWER_MAX_BATTERIES 2
#define POWER_TICK_MS 5000
#define POWER_ROW 30

#define NMODES WMPowerProfileCount	/* in the order of WMPowerProfile */
/*
 * A service may take the mode and report it a moment later (one that applies
 * it first): the mode chosen stays selected that long.
 */
#define MODE_SETTLE_MS 3000

static const char *const modeTitles[NMODES] = { N_("Performance"), N_("Balanced"), N_("Power Saver") };
static const char *const modeHelps[NMODES] = { N_("High performance and power use."),
					       N_("Standard performance and power use."),
					       N_("Reduced performance and power use.") };

static struct {
	Bool created, shown, filling;
	WMFrame *battery, *mode;
	WMLabel *batName[POWER_MAX_BATTERIES], *batState[POWER_MAX_BATTERIES];
	WMProgressIndicator *batBar[POWER_MAX_BATTERIES];
	WMLabel *adapter;
	int nbat;
	WMButton *modes[NMODES];
	WMLabel *helps[NMODES];
	Bool modeHas[NMODES];
	int modeWanted;		/* the mode the service took, until it reports it; -1 none */
	long modeSetAt;
	PowerSupply *ps;
	WMHandlerID timer;
	/* the lights: the screen's, the keyboard's (in its steps when it has few) */
	WMFrame *bright;
	WMLabel *lightL[2], *lightV[2];
	WMSlider *light[2];
	int lightSteps[2];	/* the keyboard's levels (2, 3...), 0: percent */
	Bool lightPending[2];
	long lightTouched;
	WMHandlerID lightTimer;
} pw;

/* "1:05" */
static void hoursMinutes(int minutes, char *out, size_t size)
{
	snprintf(out, size, "%d:%02d", minutes / 60, minutes % 60);
}

static void powerReadBatteries(void)
{
	char text[160], time[16];
	size_t i;

	if (pw.ps == NULL)
		return;
	power_supply_read(pw.ps);
	for (i = 0; i < (size_t)pw.nbat && i < pw.ps->nbatteries; i++) {
		const Battery *b = &pw.ps->batteries[i];
		int pct = b->capacity == UINT64_MAX ? 0 : (int)b->capacity;

		WMSetProgressIndicatorValue(pw.batBar[i], pct);
		time[0] = 0;
		if (b->remaining_min > 0)
			hoursMinutes(b->remaining_min, time, sizeof(time));
		switch (b->status) {
		case BATTERY_CHARGING:
			if (*time)
				snprintf(text, sizeof(text), _("%d%%, charging: %s until full"), pct, time);
			else
				snprintf(text, sizeof(text), _("%d%%, charging"), pct);
			break;
		case BATTERY_DISCHARGING:
			if (*time)
				snprintf(text, sizeof(text), _("%d%%: %s left"), pct, time);
			else
				snprintf(text, sizeof(text), _("%d%%, on battery"), pct);
			break;
		case BATTERY_FULL:
			snprintf(text, sizeof(text), _("%d%%, fully charged"), pct);
			break;
		case BATTERY_NOT_CHARGING:
			snprintf(text, sizeof(text), _("%d%%, plugged in, not charging"), pct);
			break;
		default:
			snprintf(text, sizeof(text), "%d%%", pct);
			break;
		}
		WMSetLabelText(pw.batState[i], text);
	}
	if (pw.adapter)
		WMSetLabelText(pw.adapter, power_supply_status(pw.ps) == ADAPTER_ONLINE ? _("Plugged in") :
			       power_supply_status(pw.ps) == ADAPTER_OFFLINE ? _("On battery power") : "");
}

/*
 * The modes the service offers and the one in use (WMReadPowerProfiles, on
 * the system bus); False when it answers no more: every mode then disabled.
 */
static Bool powerReadModes(int *current)
{
	unsigned offered = 0;
	WMPowerProfile active = WMPowerProfileBalanced;
	Bool ok = !wp.headless && WMReadPowerProfiles(&offered, &active);
	int k;

	for (k = 0; k < NMODES; k++)
		pw.modeHas[k] = ok && (offered & (1u << k)) != 0;
	*current = ok ? (int)active : -1;
	return ok;
}

static void powerShowModes(void)
{
	int current, k;

	if (pw.mode == NULL)
		return;
	powerReadModes(&current);
	if (pw.modeWanted >= 0) {
		if (current == pw.modeWanted || current < 0 || tryNow() - pw.modeSetAt >= MODE_SETTLE_MS)
			pw.modeWanted = -1;
		else
			current = pw.modeWanted;	/* taken, not reported yet */
	}
	pw.filling = True;
	for (k = 0; k < NMODES; k++) {
		WMSetButtonEnabled(pw.modes[k], pw.modeHas[k]);
		WMSetButtonSelected(pw.modes[k], k == current);
	}
	pw.filling = False;
}

static void powerModeChosen(WMWidget *w, void *data)
{
	int k = (int)(intptr_t)data;

	(void)w;
	if (pw.filling || k < 0 || k >= NMODES)
		return;
	if (WMSetPowerProfile((WMPowerProfile)k)) {
		pw.modeWanted = k;
		pw.modeSetAt = tryNow();
	}
	powerShowModes();	/* what the service took; refused, the mode in use again */
}

/* --- the lights ---------------------------------------------------------------- */

#define LIGHT_APPLY_MS 60
#define LIGHT_TOUCHED_MS 1500	/* a slider moved: what /sys says waits that long */

static int lightPercent(int k)
{
	int v = WMGetSliderValue(pw.light[k]);

	return pw.lightSteps[k] > 0 ? v * 100 / pw.lightSteps[k] : v;
}

static void lightShowValue(int k)
{
	char text[16];

	snprintf(text, sizeof(text), "%d %%", lightPercent(k));
	WMSetLabelText(pw.lightV[k], text);
}

static void lightRead(void)
{
	int k;

	if (pw.bright == NULL || tryNow() - pw.lightTouched < LIGHT_TOUCHED_MS)
		return;
	for (k = 0; k < 2; k++) {
		int pct;

		if (pw.light[k] == NULL || (pct = WMLightGet(k == 0 ? WMLightScreen : WMLightKeyboard)) < 0)
			continue;
		WMSetSliderValue(pw.light[k], pw.lightSteps[k] > 0 ? (pct * pw.lightSteps[k] + 50) / 100 : pct);
		lightShowValue(k);
	}
}

static void lightApply(void *data)
{
	int k;

	(void)data;
	pw.lightTimer = NULL;
	for (k = 0; k < 2; k++)
		if (pw.lightPending[k] && pw.light[k])
			WMLightSet(k == 0 ? WMLightScreen : WMLightKeyboard, lightPercent(k));
	pw.lightPending[0] = pw.lightPending[1] = False;
}

static void lightMoved(WMWidget *w, void *data)
{
	int k = (int)(intptr_t)data;

	(void)w;
	lightShowValue(k);
	pw.lightPending[k] = True;
	pw.lightTouched = tryNow();
	if (pw.lightTimer == NULL)
		pw.lightTimer = WMAddTimerHandler(LIGHT_APPLY_MS, lightApply, NULL);
}

static void powerTick(void *data)
{
	(void)data;
	if (!pw.created)
		return;
	lightRead();	/* the keys of the keyboard change it too */
	powerReadBatteries();
	powerShowModes();	/* changed elsewhere (a low battery, the dockapp) */
}

static void powerShown(Bool shown)
{
	if (!pw.created || shown == pw.shown)
		return;
	pw.shown = shown;
	if (pw.timer) {
		WMDeleteTimerHandler(pw.timer);
		pw.timer = NULL;
	}
	if (!shown || wp.headless)
		return;
	powerTick(NULL);
	pw.timer = WMAddPersistentTimerHandler(POWER_TICK_MS, powerTick, NULL);
}

static void powerStop(void)
{
	powerShown(False);
	if (pw.lightTimer) {
		WMDeleteTimerHandler(pw.lightTimer);
		pw.lightTimer = NULL;
	}
	pw.bright = NULL;
	memset(pw.light, 0, sizeof(pw.light));
	pw.created = False;
	pw.battery = pw.mode = NULL;
	pw.adapter = NULL;
	memset(pw.modes, 0, sizeof(pw.modes));
}

static WMBox *pwBrightBox, *pwBatteryBox, *pwModeBox;	/* the frames' rows */

/* --- Users: your account, signing in, the other people ---------------------------------- */

/*
 * Your account: your picture (one of the system's pictures of people, a
 * picture file of yours, or none), your full name and your password, as the
 * login screen shows and checks them; the session you log in to and your
 * automatic login are the frame of options under it. The other people: new
 * accounts and accounts removed. What needs an administrator (a new account,
 * the automatic login) asks through the session's authentication agent
 * (wmpolkit); your name and picture go through the accounts service as
 * yours, your password through passwd.
 */
#define USER_PICTURE_SIZE 96
#define GALLERY_SIZE 48
#define GALLERY_COLUMNS 8	/* of Add User; the page has as many as its width holds */
#define GALLERY_GAP 4
#define USERS_FRAME_PAD 30	/* the sides of frameBox */
#define MAX_GALLERY 64
#define ACCOUNT_ERROR 512
#define ADD_PICTURE_SIZE 64	/* the new account's picture, in Add User */
#define ADD_THUMB_SIZE 32	/* the system's pictures to choose from there */
#define OTHER_PICTURE_SIZE 56	/* the picture of each of the other people */
#define OTHER_TILE_MIN 96	/* each of them as wide as the longest name asks, in these limits (then two lines, then cut) */
#define OTHER_TILE_MAX 176
#define OTHER_TILE_PAD 8
#define OTHER_TILE_GAP 4
#define OTHER_NAME_LINES 2
#define DOUBLE_CLICK_MS 400	/* two clicks on a tile this close: the account edited */
/* after Waymaker's own pictures (faces/, beside WPrefs in the build tree, else installed): those other
 * programs installed on the system, when there are */
#define AVATAR_DIRS { "/usr/local/share/pixmaps/faces", "/usr/share/pixmaps/faces", "/usr/share/plasma/avatars" }

static struct {
	WMFrame *accountF, *pictureF, *othersF;
	WMLabel *picture, *login;
	WMTextField *name;
	WMButton *rename, *password;
	WMButton *gallery[MAX_GALLERY];
	char *galleryFiles[MAX_GALLERY];
	int ngallery;
	Bool galleryRead;	/* the pictures read: when the page first shows (decoding them is slow) */
	WMButton *chooseFile, *noPicture;
	WMBox *galleryGrid;	/* the pictures, in rows as wide as the page */
	WMWidget *othersStrip;	/* the tiles, drawn in rows as wide as the page */
	int tileW, tileLines, tileCols;	/* each tile: its width, the lines of its name; the tiles of a row */
	Bool placed;	/* laid out with the page: what changes is laid out again */
	WMLabel *nobody;	/* said when there is no one else */
	WMPixmap **otherPix;	/* the picture of each of people */
	int selected;	/* the tile chosen, -1: none */
	int hover;	/* the tile under the pointer, -1: none */
	WMButton *add, *edit, *remove;
	WMArray *people;	/* WMUserAccount: the others */
	unsigned long lastClick;	/* a second click on the same tile soon after: edited */
	int lastClicked;
	WMUserAccount *me;
	/* Change Password */
	WMWindow *pwWin;
	WMTextField *pwCurrent, *pwNew, *pwAgain;
	WMLabel *pwInfo;
	/* Add User */
	WMWindow *addWin;
	WMTextField *addName, *addLogin, *addPw, *addAgain;
	WMButton *addAdmin, *addLater;
	WMLabel *addInfo;
	WMLabel *addPicture;
	WMButton *addThumbs[MAX_GALLERY];
	char *addFile;	/* the picture chosen for the new account; NULL: none (the initials) */
	Bool addPictureChanged;	/* editing: a picture (or none) chosen, else the account's own kept */
	char *editLogin;	/* the panel edits this account; NULL: it adds one */
	Bool addLoginFollows;	/* adding: the login name follows the full name, until one of its own is typed */
	WMButton *addOk;
	WMLabel *addLoginLabel, *addPwLabel;
} us;

static void usersAlert(const char *title, const char *text)
{
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, title, text, _("OK"), NULL, NULL, NULL, NULL), "users-alert.svg");
}

static void showMyPicture(void)
{
	WMPixmap *pix = us.me ? WMCreateUserAccountPixmap(wp.scr, us.me, USER_PICTURE_SIZE) : NULL;

	WMSetLabelImage(us.picture, pix);
	if (pix)
		WMReleasePixmap(pix);
}

/* the picture set (NULL: none): ~/.face, and the accounts service's copy where every login screen reads it */
static void setMyPicture(const char *file)
{
	char error[ACCOUNT_ERROR], *face;

	if (us.me == NULL || wp.headless)
		return;
	if (!WMSetUserAccountPicture(us.me->home, file)) {
		usersAlert(_("Picture"), _("That picture could not be read or saved."));
		return;
	}
	face = file ? wstrprintf("%s/.face", us.me->home) : NULL;
	if (WMAccountsServiceAvailable() && !WMSetAccountServicePicture(us.me->name, face ? face : "", error, sizeof(error)))
		usersAlert(_("Picture"), error);
	wfree(face);
	showMyPicture();
}

static void galleryClicked(WMWidget *w, void *data)
{
	int i = WMGetButtonTag((WMButton *)w);

	(void)data;
	if (i >= 0 && i < us.ngallery)
		setMyPicture(us.galleryFiles[i]);
}

static void chooseMyPicture(WMWidget *w, void *data)
{
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);

	(void)w;
	(void)data;
	if (panel && WMRunModalFilePanelForDirectory(panel, wp.win, getenv("HOME"), _("Your Picture"), NULL)) {
		char *f = WMGetFilePanelFileName(panel);

		if (f && *f)
			setMyPicture(f);
		free(f);
	}
}

static void noPicture(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	setMyPicture(NULL);
}

static void renameMe(WMWidget *w, void *data)
{
	char error[ACCOUNT_ERROR], *name = WMGetTextFieldText(us.name);

	(void)w;
	(void)data;
	if (us.me && name && *name && strcmp(name, us.me->realName) != 0) {
		if (WMSetAccountRealName(us.me->name, name, error, sizeof(error))) {
			wfree(us.me->realName);
			us.me->realName = wstrdup(name);
			showMyPicture();	/* the initials, without a picture */
		} else {
			usersAlert(_("Name"), *error ? error : _("The name was not changed."));
			WMSetTextFieldText(us.name, us.me->realName);
		}
	}
	wfree(name);
}

/* a panel of rows: a label over each field, a line of information, Cancel and the action */
static WMLabel *panelFieldLabel;	/* the label of the last panelField */

static WMTextField *panelField(WMBox *box, const char *label, Bool secure)
{
	WMLabel *l = WMCreateLabel(box);
	WMTextField *t = WMCreateTextField(box);

	panelFieldLabel = l;
	WMSetLabelText(l, label);
	WMAddBoxWidget(box, l, False, True);
	WMSetTextFieldSecure(t, secure);
	WMSetWidgetAccessibleName(t, label);
	WMAddBoxWidget(box, t, False, True);
	return t;
}

static WMButton *panelOk;	/* the action button of the last panelButtons */

/* over a dialog's fields: the picture of what it does, what it does beside it; the texts and the picture: panelHeading */
typedef struct {
	WMLabel *icon, *text;
} PanelHeader;

static PanelHeader panelHeader(WMBox *box)
{
	PanelHeader h;
	WMBox *row = WMCreateRowBox(box);
	WMFont *bold = WMBoldSystemFontOfSize(wp.scr, 18);

	WMSetBoxSpacing(row, 12);
	h.icon = WMCreateLabel(row);
	WMSetLabelImagePosition(h.icon, WIPImageOnly);
	WMSetWidgetPreferredSize(h.icon, WMPanelIconSize, WMPanelIconSize);
	WMAddBoxWidget(row, h.icon, False, False);
	h.text = WMCreateLabel(row);
	WMSetLabelFont(h.text, bold);
	WMSetLabelWraps(h.text, True);
	WMAddBoxWidget(row, h.text, True, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);
	WMReleaseFont(bold);
	return h;
}

/* each time the dialog opens: another action, another theme */
static void panelHeading(PanelHeader h, const char *file, const char *text)
{
	WMPixmap *pix = actionPixmap(file);

	WMSetLabelImage(h.icon, pix);
	if (pix)
		WMReleasePixmap(pix);
	WMSetLabelText(h.text, text);
}

static PanelHeader passwordHeader, userHeader;

static WMBox *panelButtons(WMBox *box, const char *action, WMAction *ok, WMAction *cancel)
{
	WMBox *row = WMCreateRowBox(box);
	WMButton *c = WMCreateButton(row, WBTMomentaryPush), *o = WMCreateButton(row, WBTMomentaryPush);

	WMAddBoxSpace(row, 0, True);
	WMSetButtonText(c, _("Cancel"));
	WMSetButtonAction(c, cancel, NULL);
	WMSetButtonKeyEquivalent(c, WK_Escape, 0);
	WMAddBoxWidget(row, c, False, False);
	WMSetButtonText(o, action);
	WMSetButtonImageDefault(o);
	WMSetButtonAction(o, ok, NULL);
	WMAddBoxWidget(row, o, False, False);
	WMAddBoxWidget(box, row, False, True);
	WMMapSubwidgets(row);
	panelOk = o;
	return row;
}

static void wipeField(WMTextField *t)
{
	char *s = WMGetTextFieldText(t);

	if (s) {
		memset(s, 0, strlen(s));
		wfree(s);
	}
	WMSetTextFieldText(t, "");
}

static void passwordCancel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	wipeField(us.pwCurrent);
	wipeField(us.pwNew);
	wipeField(us.pwAgain);
	WMUnmapWidget(us.pwWin);
}

static void passwordChange(WMWidget *w, void *data)
{
	char *cur = WMGetTextFieldText(us.pwCurrent), *pw = WMGetTextFieldText(us.pwNew), *again = WMGetTextFieldText(us.pwAgain);
	char error[ACCOUNT_ERROR];

	(void)w;
	(void)data;
	if (pw == NULL || *pw == 0) {
		WMSetLabelText(us.pwInfo, _("Type the new password."));
	} else if (again == NULL || strcmp(pw, again) != 0) {
		WMSetLabelText(us.pwInfo, _("The new passwords are not the same."));
	} else if (WMChangeOwnPassword(cur ? cur : "", pw, error, sizeof(error))) {
		passwordCancel(NULL, NULL);
		usersAlert(_("Password"), _("Your password was changed."));
	} else {
		WMSetLabelText(us.pwInfo, error);
	}
	if (cur)
		memset(cur, 0, strlen(cur));
	if (pw)
		memset(pw, 0, strlen(pw));
	if (again)
		memset(again, 0, strlen(again));
	wfree(cur);
	wfree(pw);
	wfree(again);
}

static void openPasswordPanel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (us.pwWin == NULL) {
		WMBox *box;

		us.pwWin = WMCreatePanelForWindow(wp.win, "password");
		WMSetWindowTitle(us.pwWin, _("Change Password"));
		box = WMCreateWindowBox(us.pwWin);
		passwordHeader = panelHeader(box);
		us.pwCurrent = panelField(box, _("Current password"), True);
		us.pwNew = panelField(box, _("New password"), True);
		us.pwAgain = panelField(box, _("The new password again"), True);
		us.pwInfo = WMCreateLabel(box);
		WMSetLabelWraps(us.pwInfo, True);
		WMAddBoxWidget(box, us.pwInfo, False, True);
		panelButtons(box, _("Change"), passwordChange, passwordCancel);
		WMSetWindowCloseAction(us.pwWin, passwordCancel, NULL);	/* its title bar's close: Cancel */
		WMSetTextFieldNextTextField(us.pwCurrent, us.pwNew);
		WMSetTextFieldNextTextField(us.pwNew, us.pwAgain);
		WMSetWindowLayout(us.pwWin, box);
		WMRealizeWidget(us.pwWin);
		WMMapSubwidgets(box);
		WMMapWidget(box);
	}
	WMSetLabelText(us.pwInfo, "");
	WMFitWindow(us.pwWin);
	panelHeading(passwordHeader, "users-password.svg", _("Change Password"));
	WMFitWindow(us.pwWin);
	WMMapWidget(us.pwWin);
	WMSetFocusToWidget(us.pwCurrent);
}

/* a line cut to width with an ellipsis, in buf */
static const char *fitLine(WMFont *font, const char *text, int width, char *buf, size_t size)
{
	size_t n = strlen(text);

	if (WMWidthOfString(font, text, (int)n) <= width)
		return text;
	while (n > 0) {
		n--;
		while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80)
			n--;	/* a whole UTF-8 letter */
		snprintf(buf, size, "%.*s\xe2\x80\xa6", (int)n, text);
		if (WMWidthOfString(font, buf, (int)strlen(buf)) <= width)
			break;
	}
	return buf;
}

/*
 * A name in two lines at most: the first broken at a space when there is
 * one (else wherever it fills the width), the rest on the second, cut with
 * an ellipsis when it is longer still.
 */
static void splitName(WMFont *font, const char *text, int width, char *line1, char *line2, size_t size)
{
	size_t n = strlen(text), cut = 0, space = 0, i;
	char tail[256];

	line2[0] = 0;
	if (WMWidthOfString(font, text, (int)n) <= width) {
		snprintf(line1, size, "%s", text);
		return;
	}
	for (i = 1; i <= n; i++) {
		if (i < n && ((unsigned char)text[i] & 0xc0) == 0x80)
			continue;	/* inside a letter */
		if (WMWidthOfString(font, text, (int)i) > width)
			break;
		cut = i;
		if (i < n && text[i] == ' ')
			space = i;
	}
	if (space > 0)
		cut = space;
	if (cut == 0)
		cut = 1;
	snprintf(line1, size, "%.*s", (int)cut, text);
	while (text[cut] == ' ')
		cut++;
	snprintf(line2, size, "%s", fitLine(font, text + cut, width, tail, sizeof(tail)));
}

static WMFont *otherNameFont(void)
{
	WMFont *font = WMDefaultSystemFont(wp.scr), *bold = WMBoldSystemFontOfSize(wp.scr, WMFontPixelSize(font));

	WMReleaseFont(font);
	return bold;
}

static int otherTileHeight(void)
{
	WMFont *bold = otherNameFont(), *font = WMDefaultSystemFont(wp.scr);
	int h = OTHER_TILE_PAD + OTHER_PICTURE_SIZE + 6 + us.tileLines * (int)WMFontHeight(bold) +
		(int)WMFontHeight(font) + OTHER_TILE_PAD;

	WMReleaseFont(bold);
	WMReleaseFont(font);
	return h;
}

/* the tile at a point of the strip, -1 between them or past the last */
static int otherAt(int x, int y)
{
	int w = us.tileW + OTHER_TILE_GAP, h = otherTileHeight() + OTHER_TILE_GAP, i;

	if (x < 0 || y < 0 || us.people == NULL || x / w >= us.tileCols || x % w >= us.tileW ||
	    y % h >= h - OTHER_TILE_GAP)
		return -1;
	i = y / h * us.tileCols + x / w;
	return i < WMGetArrayItemCount(us.people) ? i : -1;
}

/* the tiles in a page this wide: as wide as the longest name, as many rows as they need, as tall as their texts */
static void relayoutOthers(int width)
{
	WMFont *bold = otherNameFont(), *font = WMDefaultSystemFont(wp.scr);
	int i, n = us.people ? WMGetArrayItemCount(us.people) : 0, text = 0, rows;

	for (i = 0; i < n; i++) {
		WMUserAccount *a = WMGetFromArray(us.people, i);

		text = WMAX(text, WMWidthOfString(bold, a->realName, -1));
		text = WMAX(text, WMWidthOfString(font, a->name, -1));
	}
	us.tileW = WMIN(WMAX(text + 2 * OTHER_TILE_PAD, OTHER_TILE_MIN), OTHER_TILE_MAX);
	us.tileW = WMAX(1, WMIN(us.tileW, width));
	us.tileCols = WMAX(1, (width + OTHER_TILE_GAP) / (us.tileW + OTHER_TILE_GAP));
	if (n > us.tileCols)	/* more than a row: they share all of its width */
		us.tileW = WMAX(1, (width + OTHER_TILE_GAP) / us.tileCols - OTHER_TILE_GAP);
	us.tileLines = 1;
	for (i = 0; i < n; i++) {
		WMUserAccount *a = WMGetFromArray(us.people, i);

		if (WMWidthOfString(bold, a->realName, -1) > us.tileW - 2 * OTHER_TILE_PAD)
			us.tileLines = OTHER_NAME_LINES;
	}
	rows = WMAX(1, (n + us.tileCols - 1) / us.tileCols);
	WMSetWidgetPreferredSize(us.othersStrip, 1,
				 (unsigned)(rows * (otherTileHeight() + OTHER_TILE_GAP) - OTHER_TILE_GAP));
	WMReleaseFont(bold);
	WMReleaseFont(font);
}

static void relayoutUsers(void)
{
	int width = WMAX(1, wp.pw - USERS_FRAME_PAD);

	relayoutOthers(width);
	us.placed = True;
}

/* the tiles: the picture over the full name (bold, two lines) and the login name; the one chosen lit */
static void paintOthers(WMView *view, WMPainter *p, void *data)
{
	WMFont *bold = otherNameFont(), *font = WMDefaultSystemFont(wp.scr);
	int i, th = otherTileHeight(), lh = (int)WMFontHeight(bold);

	(void)view;
	(void)data;
	for (i = 0; us.people && i < WMGetArrayItemCount(us.people); i++) {
		WMUserAccount *a = WMGetFromArray(us.people, i);
		int x = i % us.tileCols * (us.tileW + OTHER_TILE_GAP), top = i / us.tileCols * (th + OTHER_TILE_GAP);
		int y = top + OTHER_TILE_PAD, inner = us.tileW - 2 * OTHER_TILE_PAD;
		Bool lit = i == us.selected;
		WMColor *ink = lit ? WMSelectedTextColor(wp.scr) : WMTextColor(wp.scr);
		WMColor *dim = lit ? WMSelectedTextColor(wp.scr) : WMSecondaryTextColor(wp.scr);
		char line1[256], line2[256], login[256];

		if (lit)
			WMPaintFillRect(p, WMSelectedColor(wp.scr), x, top, (unsigned)us.tileW, (unsigned)th);
		else if (i == us.hover)
			WMPaintFillRect(p, WMLightEdgeColor(wp.scr), x, top, (unsigned)us.tileW, (unsigned)th);
		if (us.otherPix[i])
			WMPaintPixmap(p, us.otherPix[i], x + (us.tileW - OTHER_PICTURE_SIZE) / 2, y);
		y += OTHER_PICTURE_SIZE + 6;
		splitName(bold, a->realName, inner, line1, line2, sizeof(line1));
		/* one line of name: it sits nearer the picture, the login under it */
		WMPaintText(p, bold, ink, x + OTHER_TILE_PAD, y, inner, WACenter, False, line1, -1);
		if (*line2) {
			y += lh;
			WMPaintText(p, bold, ink, x + OTHER_TILE_PAD, y, inner, WACenter, False, line2, -1);
		}
		y += lh;
		WMPaintText(p, font, dim, x + OTHER_TILE_PAD, y, inner, WACenter, False,
			    fitLine(font, a->name, inner, login, sizeof(login)), -1);
	}
	WMReleaseFont(bold);
	WMReleaseFont(font);
}

static void openEditPanel(WMWidget *w, void *data);

static void othersEvent(WMEvent *event, void *data)
{
	int i;

	(void)data;
	switch (event->type) {
	case ButtonPress:
		if (event->button != 1)
			return;
		us.selected = otherAt(event->x, event->y);
		WMSetButtonEnabled(us.edit, us.selected >= 0);
		WMSetButtonEnabled(us.remove, us.selected >= 0);
		WMRedisplayWidget(us.othersStrip);
		/* twice on the same one: changed */
		if (us.selected >= 0 && us.selected == us.lastClicked && event->time - us.lastClick < DOUBLE_CLICK_MS)
			openEditPanel(NULL, NULL);
		us.lastClicked = us.selected;
		us.lastClick = event->time;
		break;
	case MotionNotify:
		i = otherAt(event->x, event->y);
		if (i != us.hover) {
			us.hover = i;
			WMRedisplayWidget(us.othersStrip);
		}
		break;
	case LeaveNotify:
		if (us.hover >= 0) {
			us.hover = -1;
			WMRedisplayWidget(us.othersStrip);
		}
		break;
	default:
		break;
	}
}

static void relayout(void);

/* the other people of the computer, side by side: the picture (else the initials), the names under it */
static void fillOthers(void)
{
	WMArray *all = WMReadUserAccounts(NULL, 0);
	int i, n = 0;

	for (i = 0; us.otherPix && us.people && i < WMGetArrayItemCount(us.people); i++)
		if (us.otherPix[i])
			WMReleasePixmap(us.otherPix[i]);
	wfree(us.otherPix);
	WMFreeUserAccounts(us.people);
	us.people = WMCreateArray(8);
	us.otherPix = wmalloc(sizeof(WMPixmap *) * (size_t)(WMGetArrayItemCount(all) + 1));
	us.selected = us.hover = -1;
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		WMUserAccount *a = WMGetFromArray(all, i);

		if (us.me && a->uid == us.me->uid) {
			WMFreeUserAccount(a);
			continue;
		}
		us.otherPix[n++] = WMCreateUserAccountPixmap(wp.scr, a, OTHER_PICTURE_SIZE);
		WMAddToArray(us.people, a);
	}
	WMFreeArray(all);
	if (n > 0) {
		WMUnmapWidget(us.nobody);
		WMMapWidget(us.othersStrip);
	} else {
		WMUnmapWidget(us.othersStrip);
		WMMapWidget(us.nobody);
	}
	us.lastClicked = -1;
	WMSetButtonEnabled(us.edit, False);
	WMSetButtonEnabled(us.remove, False);
	if (us.placed)
		relayout();	/* the frame as tall as who is left in it */
	WMRedisplayWidget(us.othersStrip);
}

/* the new account's picture shown: the one chosen, else the initials of the name typed */
static void showAddPicture(void)
{
	WMPixmap *pix = NULL;

	if (us.addFile) {
		pix = WMCreateUserPicturePixmap(wp.scr, us.addFile, ADD_PICTURE_SIZE);
	}
	if (pix == NULL) {
		char *name = WMGetTextFieldText(us.addName), *login = WMGetTextFieldText(us.addLogin);
		WMUserAccount someone = { (char *)"", name && *name ? name : login && *login ? login : (char *)"?",
					  (char *)"/nonexistent", (char *)"", -1, -1 };
		/* editing, nothing chosen: the account's own picture (else the initials of the name typed) */
		WMUserAccount *own = us.editLogin && !us.addPictureChanged ? WMGetUserAccount(NULL, us.editLogin) : NULL;

		if (own) {
			wfree(own->realName);
			own->realName = wstrdup(someone.realName);
		}
		pix = WMCreateUserAccountPixmap(wp.scr, own ? own : &someone, ADD_PICTURE_SIZE);
		WMFreeUserAccount(own);
		wfree(name);
		wfree(login);
	}
	WMSetLabelImage(us.addPicture, pix);
	if (pix)
		WMReleasePixmap(pix);
}

static void setAddPicture(const char *file)
{
	wfree(us.addFile);
	us.addFile = file ? wstrdup(file) : NULL;
	us.addPictureChanged = True;
	showAddPicture();
}

static void addThumbClicked(WMWidget *w, void *data)
{
	int i = WMGetButtonTag((WMButton *)w);

	(void)data;
	if (i >= 0 && i < us.ngallery)
		setAddPicture(us.galleryFiles[i]);
}

static void addChooseFile(WMWidget *w, void *data)
{
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);

	(void)w;
	(void)data;
	if (panel && WMRunModalFilePanelForDirectory(panel, us.addWin, getenv("HOME"), _("Picture"), NULL)) {
		char *f = WMGetFilePanelFileName(panel);

		if (f && *f)
			setAddPicture(f);
		free(f);
	}
}

static void addNoPicture(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	setAddPicture(NULL);
}

/*
 * What the account still needs, said under the fields, Add (Save) enabled
 * only without it: a login name the system takes, and a password typed
 * twice the same, unless it is chosen at the first login. Editing, an
 * empty password keeps the one it has.
 */
static void addCheck(void)
{
	char *login = WMGetTextFieldText(us.addLogin), *pw = WMGetTextFieldText(us.addPw);
	char *again = WMGetTextFieldText(us.addAgain);
	Bool later = us.editLogin == NULL && WMGetButtonSelected(us.addLater), typed = (pw && *pw) || (again && *again);
	const char *missing = NULL;
	Bool ok = True;

	if (us.editLogin == NULL && !WMIsValidAccountName(login)) {
		ok = False;
		if (login && *login)
			missing = _("A login name: small letters, digits, _ and -, a letter first.");
	}
	if (missing == NULL && !later && (us.editLogin == NULL || typed)) {
		if (pw == NULL || *pw == 0) {
			ok = False;
			missing = _("Type a password, or let it be chosen at the first login.");
		} else if (again == NULL || *again == 0) {
			ok = False;
			missing = _("Type the password again.");
		} else if (strcmp(pw, again) != 0) {
			ok = False;
			missing = _("The passwords are not the same.");
		}
	}
	WMSetButtonEnabled(us.addOk, ok);
	if (!missing)
		missing = "";
	if (strcmp(missing, WMGetLabelText(us.addInfo) ? WMGetLabelText(us.addInfo) : "") != 0)
		WMSetLabelText(us.addInfo, missing);
	if (pw)
		memset(pw, 0, strlen(pw));
	if (again)
		memset(again, 0, strlen(again));
	wfree(login);
	wfree(pw);
	wfree(again);
}

/*
 * The name typed: the initials shown follow it while no picture is chosen.
 * Adding, the login name follows the full name ("Leandro Vital":
 * "leandro") until another is typed; emptied, it follows again.
 */
static void addNameChanged(void *self, WMNotification *notif)
{
	(void)self;
	if (us.addWin == NULL)
		return;
	if (us.editLogin == NULL) {
		char *name = WMGetTextFieldText(us.addName), *suggested = WMSuggestAccountName(name);

		if (WMGetNotificationObject(notif) == us.addName) {
			if (us.addLoginFollows)
				WMSetTextFieldText(us.addLogin, suggested);
		} else {
			char *login = WMGetTextFieldText(us.addLogin);

			us.addLoginFollows = login == NULL || *login == 0 || strcmp(login, suggested) == 0;
			wfree(login);
		}
		wfree(suggested);
		wfree(name);
	}
	if (us.addFile == NULL)
		showAddPicture();
	addCheck();
}

static void addPasswordChanged(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	if (us.addWin)
		addCheck();
}

static void addCancel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	wipeField(us.addPw);
	wipeField(us.addAgain);
	WMUnmapWidget(us.addWin);
	wfree(us.editLogin);
	us.editLogin = NULL;
}

static void addLaterChanged(WMWidget *w, void *data)
{
	Bool later = WMGetButtonSelected(us.addLater);

	(void)w;
	(void)data;
	if (later) {	/* not kept where it cannot be seen nor changed */
		wipeField(us.addPw);
		wipeField(us.addAgain);
	}
	WMSetTextFieldEditable(us.addPw, !later);
	WMSetTextFieldEditable(us.addAgain, !later);
	addCheck();
}

/*
 * Another account changed: its full name, its picture (or none), its
 * password when one is typed (empty: kept); each through the accounts
 * service, an administrator asked once (polkit keeps it a while).
 */
static void editConfirm(const char *name, const char *pw, const char *again)
{
	WMUserAccount *a = WMGetUserAccount(NULL, us.editLogin);
	char error[ACCOUNT_ERROR];
	Bool ok = True;

	error[0] = 0;
	if (a == NULL) {
		WMSetLabelText(us.addInfo, _("That account is not there any more."));
		return;
	}
	if (((pw && *pw) || (again && *again)) && (pw == NULL || again == NULL || strcmp(pw, again) != 0)) {
		WMSetLabelText(us.addInfo, _("The passwords are not the same."));
		WMFreeUserAccount(a);
		return;
	}
	if (name && *name && strcmp(name, a->realName) != 0)
		ok = WMSetAccountRealName(a->name, name, error, sizeof(error));
	if (ok && us.addPictureChanged)
		ok = WMSetAccountServicePicture(a->name, us.addFile ? us.addFile : "", error, sizeof(error));
	if (ok && pw && *pw)
		ok = WMSetAccountPassword(a->name, pw, error, sizeof(error));
	WMFreeUserAccount(a);
	if (ok) {
		addCancel(NULL, NULL);
		fillOthers();
	} else {
		WMSetLabelText(us.addInfo, *error ? error : _("The account was not changed."));
	}
}

static void addConfirm(WMWidget *w, void *data)
{
	char *name = WMGetTextFieldText(us.addName), *login = WMGetTextFieldText(us.addLogin);
	char *pw = WMGetTextFieldText(us.addPw), *again = WMGetTextFieldText(us.addAgain), error[ACCOUNT_ERROR];
	Bool later = WMGetButtonSelected(us.addLater);

	(void)w;
	(void)data;
	if (us.editLogin) {
		editConfirm(name, pw, again);
	} else if (!WMIsValidAccountName(login)) {
		WMSetLabelText(us.addInfo, _("A login name: small letters, digits, _ and -, a letter first."));
	} else if (!later && (pw == NULL || *pw == 0)) {
		WMSetLabelText(us.addInfo, _("Type a password, or let it be chosen at the first login."));
	} else if (!later && (again == NULL || strcmp(pw, again) != 0)) {
		WMSetLabelText(us.addInfo, _("The passwords are not the same."));
	} else if (WMCreateAccount(login, name, WMGetButtonSelected(us.addAdmin), later ? NULL : pw, error, sizeof(error))) {
		/* its picture, copied by the accounts service where the login screens read it */
		if (us.addFile && !WMSetAccountServicePicture(login, us.addFile, error, sizeof(error)))
			usersAlert(_("Picture"), *error ? error : _("The account was made, but its picture was not set."));
		addCancel(NULL, NULL);
		fillOthers();
	} else {
		WMSetLabelText(us.addInfo, *error ? error : _("The account was not made."));
	}
	if (pw)
		memset(pw, 0, strlen(pw));
	if (again)
		memset(again, 0, strlen(again));
	wfree(name);
	wfree(login);
	wfree(pw);
	wfree(again);
}

static void showGallery(void);

/* the panel adding an account (a NULL), else changing account a: the same fields, the login kept */
static void openUserPanel(const WMUserAccount *a)
{
	showGallery();	/* its pictures offered in the panel */
	if (us.addWin == NULL) {
		WMBox *box;

		us.addWin = WMCreatePanelForWindow(wp.win, "adduser");
		WMSetWindowTitle(us.addWin, _("Add User"));
		box = WMCreateWindowBox(us.addWin);
		userHeader = panelHeader(box);
		us.addName = panelField(box, _("Full name"), False);
		us.addLogin = panelField(box, _("Login name"), False);
		us.addLoginLabel = panelFieldLabel;
		{
			/* the picture: shown at the left; the system's pictures, a file, or none at the right */
			WMBox *pictureRow = WMCreateRowBox(box), *choices = WMCreateColumnBox(pictureRow), *line = NULL;
			WMButton *b;
			int i;

			WMSetBoxSpacing(pictureRow, 12);
			us.addPicture = WMCreateLabel(pictureRow);
			WMSetLabelImagePosition(us.addPicture, WIPImageOnly);
			WMSetLabelRelief(us.addPicture, WRSunken);
			WMSetWidgetPreferredSize(us.addPicture, ADD_PICTURE_SIZE + 4, ADD_PICTURE_SIZE + 4);
			WMSetWidgetAccessibleName(us.addPicture, _("Picture"));
			WMAddBoxWidget(pictureRow, us.addPicture, False, False);
			WMSetBoxSpacing(choices, 4);
			for (i = 0; i < us.ngallery; i++) {
				WMPixmap *pix = WMCreateUserPicturePixmap(wp.scr, us.galleryFiles[i], ADD_THUMB_SIZE);

				if (i % GALLERY_COLUMNS == 0) {
					if (line) {
						WMAddBoxSpace(line, 0, True);
						WMMapSubwidgets(line);
						WMAddBoxWidget(choices, line, False, True);
					}
					line = WMCreateRowBox(choices);
					WMSetBoxSpacing(line, 4);
				}
				us.addThumbs[i] = WMCreateButton(line, WBTMomentaryPush);
				if (pix) {
					WMSetButtonImage(us.addThumbs[i], pix);
					WMSetButtonImagePosition(us.addThumbs[i], WIPImageOnly);
					WMReleasePixmap(pix);
				}
				WMSetWidgetPreferredSize(us.addThumbs[i], ADD_THUMB_SIZE + 6, ADD_THUMB_SIZE + 6);
				WMSetButtonTag(us.addThumbs[i], i);
				WMSetButtonAction(us.addThumbs[i], addThumbClicked, NULL);
				WMSetWidgetAccessibleName(us.addThumbs[i], strrchr(us.galleryFiles[i], '/') + 1);
				WMAddBoxWidget(line, us.addThumbs[i], False, False);
			}
			if (line) {
				WMAddBoxSpace(line, 0, True);
				WMMapSubwidgets(line);
				WMAddBoxWidget(choices, line, False, True);
			}
			line = WMCreateRowBox(choices);
			WMSetBoxSpacing(line, 4);
			b = WMCreateButton(line, WBTMomentaryPush);
			WMSetButtonText(b, _("Choose a Picture File..."));
			WMSetButtonAction(b, addChooseFile, NULL);
			WMAddBoxWidget(line, b, False, False);
			b = WMCreateButton(line, WBTMomentaryPush);
			WMSetButtonText(b, _("No Picture"));
			WMSetButtonAction(b, addNoPicture, NULL);
			WMAddBoxWidget(line, b, False, False);
			WMAddBoxSpace(line, 0, True);
			WMMapSubwidgets(line);
			WMAddBoxWidget(choices, line, False, True);
			WMMapSubwidgets(choices);
			WMAddBoxWidget(pictureRow, choices, True, True);
			WMMapSubwidgets(pictureRow);
			WMAddBoxWidget(box, pictureRow, False, True);
			WMAddNotificationObserver(addNameChanged, NULL, WMTextDidChangeNotification, us.addName);
			WMAddNotificationObserver(addNameChanged, NULL, WMTextDidChangeNotification, us.addLogin);
		}
		us.addAdmin = WMCreateButton(box, WBTSlideSwitch);
		WMSetButtonText(us.addAdmin, _("Administrator (may change the system)"));
		WMAddBoxWidget(box, us.addAdmin, False, True);
		us.addLater = WMCreateButton(box, WBTSlideSwitch);
		WMSetButtonText(us.addLater, _("The password chosen at the first login"));
		WMSetButtonAction(us.addLater, addLaterChanged, NULL);
		WMAddBoxWidget(box, us.addLater, False, True);
		us.addPw = panelField(box, _("Password"), True);
		us.addPwLabel = panelFieldLabel;
		us.addAgain = panelField(box, _("The password again"), True);
		WMAddNotificationObserver(addPasswordChanged, NULL, WMTextDidChangeNotification, us.addPw);
		WMAddNotificationObserver(addPasswordChanged, NULL, WMTextDidChangeNotification, us.addAgain);
		us.addInfo = WMCreateLabel(box);
		WMSetLabelWraps(us.addInfo, True);
		WMAddBoxWidget(box, us.addInfo, False, True);
		panelButtons(box, _("Add"), addConfirm, addCancel);
		us.addOk = panelOk;
		WMSetWindowCloseAction(us.addWin, addCancel, NULL);	/* its title bar's close: Cancel */
		WMSetTextFieldNextTextField(us.addName, us.addLogin);
		WMSetTextFieldNextTextField(us.addLogin, us.addPw);
		WMSetTextFieldNextTextField(us.addPw, us.addAgain);
		WMSetWindowLayout(us.addWin, box);
		WMRealizeWidget(us.addWin);
		WMMapSubwidgets(box);
		WMMapWidget(box);
	}
	wfree(us.editLogin);
	us.editLogin = a ? wstrdup(a->name) : NULL;
	WMSetWindowTitle(us.addWin, a ? _("Edit User") : _("Add User"));
	WMSetButtonText(us.addOk, a ? _("Save") : _("Add"));
	panelHeading(userHeader, a ? "users-edit.svg" : "users-add.svg", a ? _("Edit User") : _("Add User"));
	WMSetTextFieldText(us.addName, a ? a->realName : "");
	WMSetTextFieldText(us.addLogin, a ? a->name : "");
	us.addLoginFollows = a == NULL;
	WMSetTextFieldEditable(us.addLogin, a == NULL);	/* a login name stays what it is */
	WMSetLabelText(us.addLoginLabel, a ? _("Login name (kept)") : _("Login name"));
	WMSetLabelText(us.addPwLabel, a ? _("New password (empty: the password is kept)") : _("Password"));
	if (a) {
		/* who may administer, and a password left for later, are for new accounts */
		WMUnmapWidget(us.addAdmin);
		WMUnmapWidget(us.addLater);
		WMSetButtonSelected(us.addLater, False);
		WMSetTextFieldEditable(us.addPw, True);
		WMSetTextFieldEditable(us.addAgain, True);
	} else {
		WMMapWidget(us.addAdmin);
		WMMapWidget(us.addLater);
	}
	setAddPicture(NULL);
	us.addPictureChanged = False;	/* editing: the account's own picture shown until another is chosen */
	showAddPicture();
	WMSetLabelText(us.addInfo, "");
	addCheck();	/* what is still missing said from the start, Add enabled once it is not */
	WMFitWindow(us.addWin);	/* as small as it is again: the last error said gone */
	WMMapWidget(us.addWin);
	WMSetFocusToWidget(us.addName);
}

static void openAddPanel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	openUserPanel(NULL);
}

static void openEditPanel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (us.people && us.selected >= 0 && us.selected < WMGetArrayItemCount(us.people))
		openUserPanel(WMGetFromArray(us.people, us.selected));
}

static void removeAnswered(WMAlertPanel *panel, int result, void *data)
{
	WMUserAccount *a = data;
	char error[ACCOUNT_ERROR];

	(void)panel;
	/* only the two answers that remove it: Cancel, Escape and closing the panel keep the account */
	if (a == NULL || (result != WAPRDefault && result != WAPRAlternate))
		return;
	if (!WMDeleteAccount(a->uid, result == WAPRDefault, error, sizeof(error)))
		usersAlert(_("Remove User"), *error ? error : _("The account was not removed."));
	fillOthers();
}

static void removeOther(WMWidget *w, void *data)
{
	int row = us.selected;
	WMUserAccount *a = row >= 0 && row < WMGetArrayItemCount(us.people) ? WMGetFromArray(us.people, row) : NULL;
	WMAlertPanel *panel;
	char *text;

	(void)w;
	(void)data;
	if (a == NULL)
		return;
	text = wstrprintf(_("Remove the account of %s (%s)? Its files can be deleted with it, or kept in %s."),
			  a->realName, a->name, a->home);
	/* Delete Files (default), Keep Files (alternate), Cancel (other: Escape pushes it) */
	panel = WMShowAlertPanel(wp.scr, wp.win, _("Remove User"), text, _("Delete Files"), _("Keep Files"), _("Cancel"),
				 removeAnswered, a);
	WMSetAlertPanelIconName(panel, "list-remove-user");	/* a person and a minus (the Waymaker icons have it) */
	wfree(text);
}

/* the files of pictures of a folder, in the order of their names */
static int byName(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* a picture of the gallery: at least so large, and square at the width its row gives it */
static WMSize gallerySize(WMWidget *w)
{
	WMSize size = { GALLERY_SIZE + 8, GALLERY_SIZE + 8 };

	(void)w;
	return size;
}

static int galleryHeight(WMWidget *w, int width)
{
	(void)w;
	return width;
}

static const WMMeasureProcs galleryMeasure = { NULL, gallerySize, galleryHeight };

/* a picture of the gallery, as a button (False: not an image) */
static Bool addGalleryPicture(char *path)
{
	/* read again from the file at a zoom: sharp */
	WMPixmap *pix = WMCreateUserPicturePixmap(wp.scr, path, GALLERY_SIZE);

	if (pix == NULL)
		return False;
	us.galleryFiles[us.ngallery] = path;
	us.gallery[us.ngallery] = WMCreateButton(us.galleryGrid, WBTMomentaryPush);
	WMSetWidgetMeasureProcs(us.gallery[us.ngallery], &galleryMeasure);
	WMSetButtonImage(us.gallery[us.ngallery], pix);
	WMSetButtonImagePosition(us.gallery[us.ngallery], WIPImageOnly);
	WMReleasePixmap(pix);
	WMSetButtonTag(us.gallery[us.ngallery], us.ngallery);
	WMSetButtonAction(us.gallery[us.ngallery], galleryClicked, NULL);
	WMSetWidgetAccessibleName(us.gallery[us.ngallery], strrchr(path, '/') + 1);
	WMAddBoxWidget(us.galleryGrid, us.gallery[us.ngallery], True, False);
	us.ngallery++;
	return True;
}

static void readGalleryFolder(const char *folder)
{
	DIR *dir = opendir(folder);
	struct dirent *e;
	char **names = NULL;
	size_t n = 0, cap = 0, i;

	while (dir && (e = readdir(dir)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		if (n == cap) {
			cap = cap ? 2 * cap : 32;
			names = wrealloc(names, cap * sizeof(*names));
		}
		names[n++] = wstrdup(e->d_name);
	}
	if (dir)
		closedir(dir);
	if (n)
		qsort(names, n, sizeof(*names), byName);
	for (i = 0; i < n; i++) {
		char *path = wstrprintf("%s/%s", folder, names[i]);

		if (us.ngallery >= MAX_GALLERY || !addGalleryPicture(path))
			wfree(path);
		wfree(names[i]);
	}
	wfree(names);
}

/*
 * The pictures of people offered: Waymaker's own (drawn, the same on every
 * system, nothing else installed), then those other programs installed
 */
static void readGallery(void)
{
	static const char *const dirs[] = AVATAR_DIRS;
	char own[1024];
	size_t d;

	snprintf(own, sizeof(own), "%s/faces", wp.programDir);
	if (access(own, R_OK) != 0)
		snprintf(own, sizeof(own), "%s/faces", WPREFS_DATADIR);
	readGalleryFolder(own);
	for (d = 0; d < sizeof(dirs) / sizeof(dirs[0]) && us.ngallery < MAX_GALLERY; d++)
		readGalleryFolder(dirs[d]);
}

/* the gallery's pictures read and shown, the first time the page shows: not at every opening of WPrefs */
static void showGallery(void)
{
	if (us.galleryRead || us.galleryGrid == NULL)
		return;
	us.galleryRead = True;
	readGallery();
	if (us.ngallery > 0)
		WMMapWidget(us.galleryGrid);	/* laid out with the page (showSection) */
}

static void createUsers(void)
{
	WMFrame *panel = wp.panels[S_USERS];
	WMBox *box, *row, *col, *nameRow, *top;
	int i;

	/* made again (another language): the pictures read again, the old buttons gone with their page */
	for (i = 0; i < us.ngallery; i++)
		wfree(us.galleryFiles[i]);
	us.ngallery = 0;
	us.galleryRead = False;
	us.placed = False;
	WMFreeUserAccount(us.me);
	us.me = WMGetUserAccount(NULL, getpwuid(getuid()) ? getpwuid(getuid())->pw_name : "");

	/* your account */
	us.accountF = WMCreateFrame(panel);
	WMSetFrameTitle(us.accountF, _("Your Account"));
	box = frameBox(us.accountF, 6);
	top = WMCreateRowBox(box);
	WMSetBoxSpacing(top, 12);
	us.picture = WMCreateLabel(top);
	WMSetLabelImagePosition(us.picture, WIPImageOnly);
	WMSetLabelRelief(us.picture, WRSunken);
	WMSetWidgetPreferredSize(us.picture, USER_PICTURE_SIZE + 4, USER_PICTURE_SIZE + 4);
	WMAddBoxWidget(top, us.picture, False, False);
	col = WMCreateColumnBox(top);
	nameRow = WMCreateRowBox(col);
	us.name = WMCreateTextField(nameRow);
	WMSetTextFieldText(us.name, us.me ? us.me->realName : "");
	WMSetWidgetAccessibleName(us.name, _("Full name"));
	WMAddBoxWidget(nameRow, us.name, True, True);
	us.rename = WMCreateButton(nameRow, WBTMomentaryPush);
	WMSetButtonText(us.rename, _("Change Name"));
	WMSetButtonAction(us.rename, renameMe, NULL);
	WMAddBoxWidget(nameRow, us.rename, False, False);
	WMMapSubwidgets(nameRow);
	WMAddBoxWidget(col, nameRow, False, True);
	us.login = WMCreateLabel(col);
	if (us.me) {
		char *text = wstrprintf(_("Login name: %s"), us.me->name);

		WMSetLabelText(us.login, text);
		wfree(text);
	}
	WMAddBoxWidget(col, us.login, False, True);
	us.password = WMCreateButton(col, WBTMomentaryPush);
	WMSetButtonText(us.password, _("Change Password..."));
	WMSetButtonAction(us.password, openPasswordPanel, NULL);
	row = WMCreateRowBox(col);
	WMAddBoxWidget(row, us.password, False, False);
	WMAddBoxSpace(row, 0, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(col, row, False, True);
	WMAddBoxWidget(top, col, True, True);
	WMMapSubwidgets(col);
	WMMapSubwidgets(top);
	WMAddBoxWidget(box, top, False, True);
	showMyPicture();

	/* the picture */
	us.pictureF = WMCreateFrame(panel);
	WMSetFrameTitle(us.pictureF, _("Picture"));
	box = frameBox(us.pictureF, 6);
	us.galleryGrid = WMCreateWrapBox(box);
	WMSetBoxSpacing(us.galleryGrid, GALLERY_GAP);
	WMSetBoxHomogeneous(us.galleryGrid, True);	/* from edge to edge, as many in each row as fit */
	WMAddBoxWidget(box, us.galleryGrid, False, True);
	WMUnmapWidget(us.galleryGrid);	/* its pictures read when the page shows (showGallery) */
	row = WMCreateRowBox(box);
	us.chooseFile = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(us.chooseFile, _("Choose a Picture File..."));
	WMSetButtonAction(us.chooseFile, chooseMyPicture, NULL);
	WMAddBoxWidget(row, us.chooseFile, False, False);
	us.noPicture = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(us.noPicture, _("No Picture"));
	WMSetButtonAction(us.noPicture, noPicture, NULL);
	WMAddBoxWidget(row, us.noPicture, False, False);
	WMAddBoxSpace(row, 0, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);

	/* the other people */
	us.othersF = WMCreateFrame(panel);
	WMSetFrameTitle(us.othersF, _("Other People"));
	box = frameBox(us.othersF, 6);
	us.othersStrip = WMCreateDrawingArea(box);
	WMSetViewPaintProc(WMWidgetView(us.othersStrip), paintOthers, NULL);
	WMCreateEventHandler(WMWidgetView(us.othersStrip), ButtonPressMask | PointerMotionMask | LeaveWindowMask,
			     othersEvent, NULL);
	WMAddBoxWidget(box, us.othersStrip, False, True);
	us.nobody = WMCreateLabel(box);
	WMSetLabelText(us.nobody, _("No one else has an account on this computer."));
	WMSetLabelTextColor(us.nobody, WMSecondaryTextColor(wp.scr));
	WMAddBoxWidget(box, us.nobody, False, True);
	row = WMCreateRowBox(box);
	us.add = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(us.add, _("Add User..."));
	WMSetButtonAction(us.add, openAddPanel, NULL);
	WMAddBoxWidget(row, us.add, False, False);
	us.edit = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(us.edit, _("Edit User..."));
	WMSetButtonAction(us.edit, openEditPanel, NULL);
	WMAddBoxWidget(row, us.edit, False, False);
	us.remove = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(us.remove, _("Remove User..."));
	WMSetButtonAction(us.remove, removeOther, NULL);
	WMAddBoxWidget(row, us.remove, False, False);
	WMAddBoxSpace(row, 0, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);
	fillOthers();
}

/* --- Default Applications ------------------------------------------------------------- */

/*
 * --- an icon to choose: a square with the icon drawn, its name beside it ----------------
 * A click opens the Icon Chooser (libwings, as Window Maker's); the name chosen is kept
 * and told to changed(). Without its own icon the square shows the one used instead.
 */
typedef struct {
	WMButton *square;
	WMLabel *name;
	char *value;	/* its own icon, NULL: none */
	WMWindow *owner;	/* whose panel the chooser is; NULL: the main window's */
	void (*changed)(void);
} IconWell;

static void iconWellShow(IconWell *w, const char *value, const char *fallback)
{
	const char *shown = value && *value ? value : fallback;
	WMPixmap *pix = shown && *shown ? WMCreatePixmapFromIconName(wp.scr, shown, 32) : NULL;
	const char *slash = value ? strrchr(value, '/') : NULL;

	if (w->value != value) {
		wfree(w->value);
		w->value = value && *value ? wstrdup(value) : NULL;
	}
	WMSetButtonImage(w->square, pix);
	if (pix)
		WMReleasePixmap(pix);
	/* a file by its name, the whole path in the balloon */
	WMSetLabelText(w->name, w->value ? (slash ? slash + 1 : w->value) : _("Default"));
	WMSetBalloonTextForView(w->value, WMWidgetView(w->name));
}

static void iconWellClicked(WMWidget *b, void *data)
{
	IconWell *w = data;
	char *chosen;

	(void)b;
	chosen = WMRunIconChooserPanel(wp.scr, w->owner ? w->owner : wp.win, _("Icon Chooser"), w->value);
	if (chosen == NULL)
		return;	/* cancelled */
	wfree(w->value);
	w->value = *chosen ? chosen : NULL;
	if (!*chosen)
		wfree(chosen);
	if (w->changed)
		w->changed();
}

/* the square and the name, for the caller to place */
static void iconWellMake(IconWell *w, WMWidget *parent, void (*changed)(void))
{
	w->square = WMCreateButton(parent, WBTMomentaryPush);
	WMSetButtonImagePosition(w->square, WIPImageOnly);
	WMSetWidgetPreferredSize(w->square, 44, 44);
	WMSetButtonAction(w->square, iconWellClicked, w);
	WMSetBalloonTextForView(_("Click to choose another icon"), WMWidgetView(w->square));
	w->name = WMCreateLabel(parent);
	WMSetWidgetPreferredSize(w->name, 60, 0);
	w->changed = changed;
}

/*
 * --- the Dock's main tile: its logo and what its click does ---------------------------
 * DockMainIcon: the logo it shows, one of a gallery: Waymaker's own first
 * (empty: drawn by libwings), then those installed with WPrefs (logos/,
 * beside it in the build tree, else installed), then those the user added:
 * copied into $XDG_DATA_HOME/waymaker/logos, the only ones that can be
 * removed. That folder is watched: what is put there or taken away shows.
 * DockMainAction: its click runs DockMainCommand (at first About of WPrefs)
 * or opens the main menu beside it, as waymaker --root-menu does there (the
 * field shows that command then). The logo is saved as it is chosen, the
 * click and its command with the page; the compositor applies them as it
 * reads them.
 */
#define DOCK_MAIN_COMMAND "WPrefs about"	/* what its click runs unless another command is given */
#define DOCK_MAIN_MENU_COMMAND "waymaker --root-menu"	/* what its click does when it opens the main menu */
#define LOGO_SIZE 48
#define LOGO_LINE 3	/* the line around the one chosen */
#define LOGO_RING (LOGO_LINE + 2)	/* it and the space between it and the logo */
#define LOGO_GAP (2 * LOGO_RING + 2)	/* room for it between two logos */
#define MAX_LOGOS 64
static const char *const dockMainActions[] = { "Command", "Menu", NULL };
static const char *const dockMainActionTitles[] = { N_("Runs a command"), N_("Opens the main menu"), NULL };

static struct {
	WMFrame *frame;
	WMBox *grid;	/* the logos, in rows as wide as the page */
	WMButton *logos[MAX_LOGOS];
	char *files[MAX_LOGOS];	/* NULL: Waymaker's own */
	Bool own[MAX_LOGOS];	/* added by the user: can be removed */
	int nlogos;
	Bool read;	/* the logos read: when the page first shows */
	char *userDir;	/* where those added are copied */
	struct W_FolderWatch *watch;
	WMButton *add, *remove;
	WMLabel *actionL, *commandL, *commandHint;
	WMPopUpButton *action;
	WMTextField *command;
	Bool filling;	/* the field set by the page, not typed */
} dk;

/* the logo of the gallery DockMainIcon names (empty: Waymaker's own), -1: another icon */
static int dkSelected(void)
{
	Option *o = optionByKey("DockMainIcon");
	int i;

	for (i = 0; o && i < dk.nlogos; i++)
		if (dk.files[i] ? strcmp(dk.files[i], o->value) == 0 : *o->value == 0)
			return i;
	return -1;
}

/* the logo, the click and the command as the page has them now (saved or not) */
static void showDockMain(void)
{
	Option *action = optionByKey("DockMainAction"), *command = optionByKey("DockMainCommand");
	int sel;
	Bool menu;

	if (dk.frame == NULL || action == NULL || command == NULL)
		return;
	sel = dkSelected();
	if (dk.grid)
		WMRedisplayWidget(dk.grid);	/* the line around the one chosen */
	WMSetButtonEnabled(dk.remove, sel >= 0 && dk.own[sel]);
	menu = strcasecmp(action->value, "Menu") == 0;
	WMSetPopUpButtonSelectedItem(dk.action, menu ? 1 : 0);
	dk.filling = True;
	WMSetTextFieldText(dk.command, menu ? DOCK_MAIN_MENU_COMMAND : *command->value ? command->value : DOCK_MAIN_COMMAND);
	dk.filling = False;
	WMSetTextFieldEditable(dk.command, !menu);
	WMSetLabelText(dk.commandHint, menu ? _("A double click still hides the docked icons.") :
		       _("WPrefs about: who made Waymaker, its version, the computer."));
}

/* the logo chosen (NULL: Waymaker's own): saved at once, the Dock shows it */
static void dkSetLogo(const char *file)
{
	Option *o = optionByKey("DockMainIcon");

	if (o == NULL)
		return;
	setValue(o, file ? file : "");
	readDefaults();
	saveOne(o);
	showDockMain();
}

static void dkLogoClicked(WMWidget *w, void *data)
{
	int i = WMGetButtonTag((WMButton *)w);

	(void)data;
	if (i >= 0 && i < dk.nlogos)
		dkSetLogo(dk.files[i]);
	else
		showDockMain();
}

/* the logo chosen: a line around it, its picture as it is (no other background) */
static void paintDockLogos(WMView *view, WMPainter *p, void *data)
{
	int sel = dkSelected(), x, y, s, t = LOGO_LINE;
	WMPoint at;

	(void)view;
	(void)data;
	if (sel < 0)
		return;
	at = WMGetViewPosition(WMWidgetView(dk.logos[sel]));
	x = at.x - LOGO_RING;
	y = at.y - LOGO_RING;
	s = (int)WMWidgetWidth(dk.logos[sel]) + 2 * LOGO_RING;
	WMPaintFillRect(p, WMSelectedColor(wp.scr), x, y, (unsigned)s, (unsigned)t);
	WMPaintFillRect(p, WMSelectedColor(wp.scr), x, y + s - t, (unsigned)s, (unsigned)t);
	WMPaintFillRect(p, WMSelectedColor(wp.scr), x, y, (unsigned)t, (unsigned)s);
	WMPaintFillRect(p, WMSelectedColor(wp.scr), x + s - t, y, (unsigned)t, (unsigned)s);
}

/* a logo of the gallery, as a button (False: not an image); path kept by it */
static Bool dkAddLogo(char *path, Bool own)
{
	WMPixmap *pix = path ? WMCreatePixmapFromIconName(wp.scr, path, LOGO_SIZE) :
		WMCreateDockLogoPixmap(wp.scr, LOGO_SIZE);
	WMButton *b;
	const char *slash = path ? strrchr(path, '/') : NULL;

	if (pix == NULL)
		return False;
	b = WMCreateButton(dk.grid, WBTMomentaryPush);
	WMSetButtonImage(b, pix);
	WMSetButtonImagePosition(b, WIPImageOnly);
	WMReleasePixmap(pix);
	WMSetButtonTag(b, dk.nlogos);
	WMSetButtonAction(b, dkLogoClicked, NULL);
	WMSetWidgetAccessibleName(b, slash ? slash + 1 : "Waymaker");
	WMSetWidgetPreferredSize(b, LOGO_SIZE + 8, LOGO_SIZE + 8);
	WMAddBoxWidget(dk.grid, b, False, False);
	WMRealizeWidget(b);
	dk.logos[dk.nlogos] = b;
	dk.files[dk.nlogos] = path;
	dk.own[dk.nlogos] = own;
	dk.nlogos++;
	return True;
}

static void dkReadFolder(const char *given, Bool own)
{
	char *folder = realpath(given, NULL);	/* absolute: the value the compositor reads */
	DIR *dir = folder ? opendir(folder) : NULL;
	struct dirent *e;
	char **names = NULL;
	size_t n = 0, cap = 0, i;

	while (dir && (e = readdir(dir)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		if (n == cap) {
			cap = cap ? 2 * cap : 16;
			names = wrealloc(names, cap * sizeof(*names));
		}
		names[n++] = wstrdup(e->d_name);
	}
	if (dir)
		closedir(dir);
	if (n)
		qsort(names, n, sizeof(*names), byName);
	for (i = 0; i < n; i++) {
		char *path = wstrprintf("%s/%s", folder, names[i]);

		if (dk.nlogos >= MAX_LOGOS || !dkAddLogo(path, own))
			wfree(path);
		wfree(names[i]);
	}
	wfree(names);
	free(folder);
}

/* the gallery read again: Waymaker's own, those installed, the user's */
static void dkReadLogos(void)
{
	char installed[1024];
	int i;

	for (i = 0; i < dk.nlogos; i++) {
		WMDestroyWidget(dk.logos[i]);
		wfree(dk.files[i]);
	}
	dk.nlogos = 0;
	dkAddLogo(NULL, False);
	snprintf(installed, sizeof(installed), "%s/logos", wp.programDir);
	if (access(installed, R_OK) != 0)
		snprintf(installed, sizeof(installed), "%s/logos", WPREFS_DATADIR);
	dkReadFolder(installed, False);
	if (dk.userDir)
		dkReadFolder(dk.userDir, True);
	showDockMain();
}

static void dkFolderChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)name;
	(void)data;
	if (what == WMFolderGone && dk.watch) {
		WMUnwatchFolder(dk.watch);
		dk.watch = NULL;
	}
	dkReadLogos();
	relayout();	/* the frame as tall as its rows */
}

/* the gallery read and shown, the first time the page shows: not at every opening of WPrefs */
static void showDockLogos(void)
{
	char *dir, *real = NULL;

	if (dk.read || dk.frame == NULL)
		return;
	dk.read = True;
	dir = wxdguserdir(WXDGData, "waymaker/logos");
	if (dir && (wmkdirhier(dir) || access(dir, R_OK) == 0))
		real = realpath(dir, NULL);	/* named as the files read from it are */
	if (real) {
		dk.userDir = wstrdup(real);
		dk.watch = WMWatchFolder(dk.userDir, dkFolderChanged, NULL);
	}
	free(real);
	wfree(dir);
	dkReadLogos();
}

/* a copy of the file in the user's folder, by its name (another free one when taken): new string, NULL: not copied */
static char *dkCopyLogo(const char *file)
{
	const char *base = strrchr(file, '/') ? strrchr(file, '/') + 1 : file, *dot = strrchr(base, '.');
	int len = dot && dot != base ? (int)(dot - base) : (int)strlen(base), in, out = -1, k;
	char buf[8192], *path = NULL;
	ssize_t r = 0;

	if (dk.userDir == NULL || (in = open(file, O_RDONLY | O_CLOEXEC)) < 0)
		return NULL;
	wmkdirhier(dk.userDir);
	for (k = 1; k < 1000 && out < 0; k++) {
		wfree(path);
		path = k == 1 ? wstrprintf("%s/%s", dk.userDir, base) :
			wstrprintf("%s/%.*s-%d%s", dk.userDir, len, base, k, dot && dot != base ? dot : "");
		out = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (out < 0 && errno != EEXIST)
			break;
	}
	while (out >= 0 && (r = read(in, buf, sizeof(buf))) > 0)
		if (write(out, buf, (size_t)r) != r) {
			r = -1;
			break;
		}
	close(in);
	if (out < 0 || close(out) != 0 || r < 0) {
		if (out >= 0)
			unlink(path);
		wfree(path);
		return NULL;
	}
	return path;
}

static void dkAlert(const char *text)
{
	WMShowAlertPanel(wp.scr, wp.win, _("Main Tile"), text, _("OK"), NULL, NULL, NULL, NULL);
}

static void dkAddImage(WMWidget *w, void *data)
{
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);
	char *f, *copy;
	WMPixmap *pix;

	(void)w;
	(void)data;
	if (panel == NULL || !WMRunModalFilePanelForDirectory(panel, wp.win, getenv("HOME"), _("Add an Image"), NULL))
		return;
	f = WMGetFilePanelFileName(panel);
	pix = f && *f ? WMCreatePixmapFromIconName(wp.scr, f, LOGO_SIZE) : NULL;
	if (pix == NULL) {
		if (f && *f)
			dkAlert(_("That image could not be read."));
		free(f);
		return;
	}
	WMReleasePixmap(pix);
	copy = dkCopyLogo(f);
	free(f);
	if (copy == NULL) {
		dkAlert(_("That image could not be copied."));
		return;
	}
	dkSetLogo(copy);	/* the one added is chosen */
	wfree(copy);
	dkReadLogos();	/* shown now, not only when the folder tells */
	relayout();
}

/* the logo chosen, one the user added: its file goes, Waymaker's own shown again */
static void dkRemoveImage(WMWidget *w, void *data)
{
	int i = dkSelected();

	(void)w;
	(void)data;
	if (i < 0 || !dk.own[i])
		return;
	if (unlink(dk.files[i]) != 0 && errno != ENOENT) {
		dkAlert(_("That image could not be removed."));
		return;
	}
	dkSetLogo(NULL);
	dkReadLogos();
	relayout();
}

static void dkActionChosen(WMWidget *w, void *data)
{
	Option *o = optionByKey("DockMainAction");
	int i = WMGetPopUpButtonSelectedItem(dk.action);

	(void)w;
	(void)data;
	if (o && i >= 0 && i < 2)
		setValue(o, dockMainActions[i]);
	showDockMain();
}

/* the command typed; the default one: the key goes */
static void dkCommandChanged(void *observer, WMNotification *n)
{
	Option *o = optionByKey("DockMainCommand");
	char *text;

	(void)observer;
	if (dk.filling || o == NULL)
		return;
	text = WMGetTextFieldText((WMTextField *)WMGetNotificationObject(n));
	setValue(o, text && strcmp(text, DOCK_MAIN_COMMAND) != 0 ? text : "");
	wfree(text);
}

/* a label as wide as its text, in a row */
static WMLabel *dkLabel(WMWidget *parent, const char *text)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	WMLabel *l = WMCreateLabel(parent);

	WMSetLabelText(l, text);
	WMSetWidgetPreferredSize(l, (unsigned)WMWidthOfString(font, text, -1) + 8, 0);
	WMReleaseFont(font);
	return l;
}

static void createDockMain(void)
{
	WMBox *box, *row, *clickRow, *commandRow;
	WMSize a, c;
	int i, k;

	/* made again (another language): the old widgets went with their page, the logos read again */
	for (i = 0; i < dk.nlogos; i++)
		wfree(dk.files[i]);
	if (dk.watch)
		WMUnwatchFolder(dk.watch);
	wfree(dk.userDir);
	WMRemoveNotificationObserver(&dk);
	memset(&dk, 0, sizeof(dk));
	dk.frame = WMCreateFrame(wp.panels[S_DOCK]);
	WMSetFrameTitle(dk.frame, _("Main Tile"));
	box = frameBox(dk.frame, WMDefaultSpacing);

	/* the logos: a click chooses one */
	dk.grid = WMCreateWrapBox(box);	/* in rows, room for the line around each */
	WMSetBoxBorderWidth(dk.grid, LOGO_RING);
	WMSetBoxSpacing(dk.grid, LOGO_GAP);
	WMSetViewPaintProc(WMWidgetView(dk.grid), paintDockLogos, NULL);
	WMAddBoxWidget(box, dk.grid, False, True);

	/* another image added, the one chosen removed (only those added) */
	row = WMCreateRowBox(box);
	WMSetBoxSpacing(row, WMDefaultSpacing);
	dk.add = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(dk.add, _("Add an Image..."));
	WMSetButtonAction(dk.add, dkAddImage, NULL);
	WMAddBoxWidget(row, dk.add, False, False);
	dk.remove = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(dk.remove, _("Remove"));
	WMSetButtonAction(dk.remove, dkRemoveImage, NULL);
	WMAddBoxWidget(row, dk.remove, False, False);
	WMAddBoxSpace(row, 0, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);
	WMAddBoxSpace(box, WMSmallSpacing, False);	/* the logo apart from its click */

	/* its click */
	clickRow = row = WMCreateRowBox(box);
	WMSetBoxSpacing(row, WMDefaultSpacing);
	dk.actionL = dkLabel((WMWidget *)row, _("A click"));
	WMAddBoxWidget(row, dk.actionL, False, True);
	dk.action = WMCreatePopUpButton(row);
	for (k = 0; dockMainActionTitles[k]; k++)
		WMAddPopUpButtonItem(dk.action, _(dockMainActionTitles[k]));
	WMSetPopUpButtonAction(dk.action, dkActionChosen, NULL);
	WMSetWidgetAccessibleName(dk.action, _("A click"));
	WMAddBoxWidget(row, dk.action, True, True);
	WMAddBoxWidget(box, row, False, True);

	commandRow = row = WMCreateRowBox(box);
	WMSetBoxSpacing(row, WMDefaultSpacing);
	dk.commandL = dkLabel((WMWidget *)row, _("Command"));
	WMAddBoxWidget(row, dk.commandL, False, True);
	dk.command = WMCreateTextField(row);
	WMSetWidgetAccessibleName(dk.command, _("Command"));
	WMAddNotificationObserver(dkCommandChanged, &dk, WMTextDidChangeNotification, dk.command);
	WMAddBoxWidget(row, dk.command, True, True);
	WMAddBoxWidget(box, row, False, True);

	/* the two labels as wide as the wider: the pop-up and the field start together */
	a = WMGetWidgetPreferredSize(dk.actionL);
	c = WMGetWidgetPreferredSize(dk.commandL);
	WMSetWidgetPreferredSize(dk.actionL, a.width > c.width ? a.width : c.width, 0);
	WMSetWidgetPreferredSize(dk.commandL, a.width > c.width ? a.width : c.width, 0);
	WMMapSubwidgets(clickRow);
	WMMapSubwidgets(commandRow);

	dk.commandHint = WMCreateLabel(box);
	WMSetLabelWraps(dk.commandHint, True);
	WMSetLabelTextAlignment(dk.commandHint, WALeft);
	WMSetLabelTextColor(dk.commandHint, WMSecondaryTextColor(wp.scr));
	WMAddBoxWidget(box, dk.commandHint, False, True);
	showDockMain();
}

/*
 * A row for each category of a key file (data/DefaultApps; the user's copy of
 * it, WMDefaultApps, once a category was added, changed or removed): the
 * programs that can be its default, the one that is. What is chosen is
 * written at once where every program looks for it: mimeapps.list (a
 * browser asking whether it is the default one, xdg-settings, xdg-open, the
 * file managers), xdg-terminals.list, ScreenshotProgram. What others write
 * there, and the programs installed or removed, show as they change.
 */
#define DFA_ICON 24
#define DFA_ITEM_ICON 16
#define DFA_POPUP_W 180	/* at least: it takes what the names leave */
#define DFA_NAME_LETTERS 18
#define DFA_MAX_FOLDERS 24

typedef struct DfaCategory {
	char *id;	/* its group in the file */
	char **icons;	/* the first the theme has */
	char *name, *kind, *main, *own;
	char **types, **categories, **keywords;
	WMPopUpButton *popup;
	WMArray *apps;	/* the desktop file IDs of the pop-up's items; "": no program */
} DfaCategory;

static struct {
	WMFrame *frame;
	WMBox *holder, *rows;
	WMArray *cats;	/* DfaCategory */
	WMArray *system;	/* those Waymaker comes with, as installed: never removed, nor their types */
	int nameW;	/* the names, as wide as the longest */
	Bool placed, stale;
	Bool editShown;	/* a category being added or changed */
	WMHandlerID timer;
	Bool rescan;	/* the programs installed changed: read again before showing them */
	struct W_FolderWatch *folders[DFA_MAX_FOLDERS];
	int nfolders;
	/* Other Application */
	WMWindow *otherWin;
	WMList *otherList;
	WMArray *otherRows;	/* its programs (WMCreateApplicationRows) */
	char *otherCategory;
	/* a category added or changed */
	WMWindow *editWin;
	PanelHeader otherHeader, editHeader;
	WMTextField *editName, *editSearch;
	WMBox *editTypesBox;	/* what is of the types: the terminal and the screenshots have none */
	WMList *editTypesL, *editAllL;
	WMPopUpButton *editFilter;
	WMButton *editAdd, *editTake;
	WMLabel *editInfo;
	WMArray *editTypes;	/* the types of the category being edited */
	IconWell editIcon;	/* a category of the user's: its icon */
	WMBox *editIconBox;
	WMArray *known;	/* DfaType: every type the system or a program knows, by what they are called */
	WMArray *shown;	/* those of the list of now (owned by known) */
	char *editId;	/* NULL: a new one */
} dfa;

static void dfaRefreshLater(void);
static void dfaOpenEdit(const char *id);

static void dfaAlert(const char *text)
{
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Default Applications"), text, _("OK"), NULL, NULL, NULL, NULL), "default-apps-alert.svg");
}

static char *dfaUserFile(void)
{
	WMArray *path = wxdgsearchpath(WXDGConfig, "waymaker/WMDefaultApps");
	char *file = wstrdup(WMGetFromArray(path, 0));

	WMFreeArray(path);
	return file;
}

/* the categories Waymaker is installed with (beside WPrefs in the build tree) */
static char *dfaSystemFile(void)
{
	char *file = wstrprintf("%s/data/DefaultApps", wp.programDir);

	if (access(file, R_OK) == 0)
		return file;
	wfree(file);
	return wstrdup(WPREFS_DATADIR "/DefaultApps");
}

static char *dfaFile(void)
{
	char *file = dfaUserFile();

	if (access(file, R_OK) == 0)
		return file;
	wfree(file);
	return dfaSystemFile();
}

static void dfaFreeCategory(void *item)
{
	DfaCategory *c = item;

	wfree(c->id);
	wfree(c->name);
	WMFreeStringList(c->icons);
	wfree(c->kind);
	wfree(c->main);
	wfree(c->own);
	WMFreeStringList(c->types);
	WMFreeStringList(c->categories);
	WMFreeStringList(c->keywords);
	if (c->apps)
		WMFreeArray(c->apps);
	wfree(c);
}

static char *dfaString(WMKeyFile *kf, const char *group, const char *key)
{
	const char *v = WMKeyFileLocaleString(kf, group, key);

	return v && *v ? wstrdup(v) : NULL;
}

static WMArray *dfaRead(const char *file)
{
	WMArray *cats = WMCreateArrayWithDestructor(12, dfaFreeCategory), *groups;
	WMKeyFile *kf = WMReadKeyFile(file);
	int i;

	groups = kf ? WMKeyFileGroups(kf) : NULL;
	for (i = 0; groups && i < WMGetArrayItemCount(groups); i++) {
		const char *g = WMGetFromArray(groups, i);
		DfaCategory *c;
		char *name = dfaString(kf, g, "Name");

		if (name == NULL)
			continue;
		c = wmalloc(sizeof(*c));
		memset(c, 0, sizeof(*c));
		c->id = wstrdup(g);
		c->name = name;
		c->icons = WMKeyFileList(kf, g, "Icon");
		c->kind = dfaString(kf, g, "Kind");
		c->main = dfaString(kf, g, "Main");
		c->own = dfaString(kf, g, "Default");
		c->types = WMKeyFileList(kf, g, "MimeType");
		c->categories = WMKeyFileList(kf, g, "Categories");
		c->keywords = WMKeyFileList(kf, g, "Keywords");
		WMAddToArray(cats, c);
	}
	if (kf)
		WMFreeKeyFile(kf);	/* groups with it */
	return cats;
}

static DfaCategory *dfaFind(const char *id)
{
	int i;

	for (i = 0; dfa.cats && id && i < WMGetArrayItemCount(dfa.cats); i++) {
		DfaCategory *c = WMGetFromArray(dfa.cats, i);

		if (strcmp(c->id, id) == 0)
			return c;
	}
	return NULL;
}

/* the category of that id Waymaker comes with; NULL: one the user made */
static DfaCategory *dfaBuiltin(const char *id)
{
	int i;

	for (i = 0; dfa.system && id && i < WMGetArrayItemCount(dfa.system); i++) {
		DfaCategory *c = WMGetFromArray(dfa.system, i);

		if (strcmp(c->id, id) == 0)
			return c;
	}
	return NULL;
}

/* a type the category comes with: it stays */
static Bool dfaOwnType(const char *id, const char *type)
{
	DfaCategory *c = dfaBuiltin(id);
	int i;

	for (i = 0; c && c->types && c->types[i]; i++)
		if (strcmp(c->types[i], type) == 0)
			return True;
	return False;
}

static Bool dfaIsKind(const DfaCategory *c, const char *kind)
{
	return c->kind && strcmp(c->kind, kind) == 0;
}

static Bool dfaWild(const char *type)
{
	size_t n = strlen(type);

	return n > 2 && strcmp(type + n - 2, "/" "*") == 0;
}

/* a type of a program is that one of a category ("image/" and a star: any of them), by any of its names */
static Bool dfaTypeMatches(const char *pattern, const char *type)
{
	char *a = dfaWild(pattern) ? wstrndup(pattern, strlen(pattern) - 1) : WMMimeCanonicalType(pattern);
	char *b = WMMimeCanonicalType(type);
	Bool same = dfaWild(pattern) ? strncmp(type, a, strlen(a)) == 0 || strncmp(b, a, strlen(a)) == 0 : strcmp(a, b) == 0;

	wfree(a);
	wfree(b);
	return same;
}

static char **dfaTypesOf(WMDesktopEntry *e)
{
	return WMKeyFileList(WMDesktopEntryKeyFile(e), "Desktop Entry", "MimeType");
}

static Bool dfaAnyOf(char *const *list, char *const *wanted)
{
	int i, k;

	for (i = 0; list && list[i]; i++)
		for (k = 0; wanted && wanted[k]; k++)
			if (strcasecmp(list[i], wanted[k]) == 0)
				return True;
	return False;
}

static Bool dfaIsCandidate(const DfaCategory *c, WMDesktopEntry *e)
{
	Bool found = False;
	char **list;
	int i, k;

	if (!WMDesktopEntryShouldShow(e) || WMDesktopEntryExec(e) == NULL)
		return False;
	if (c->categories && c->categories[0] && !dfaAnyOf(WMDesktopEntryCategories(e), c->categories))
		return False;
	if (c->types && c->types[0]) {
		list = dfaTypesOf(e);
		for (i = 0; list && list[i] && !found; i++)
			for (k = 0; c->types[k] && !found; k++)
				found = dfaTypeMatches(c->types[k], list[i]);
		WMFreeStringList(list);
		return found;
	}
	if (c->keywords && c->keywords[0]) {
		/* as written, not in the language of the session */
		list = WMKeyFileList(WMDesktopEntryKeyFile(e), "Desktop Entry", "Keywords");
		found = dfaAnyOf(list, c->keywords);
		WMFreeStringList(list);
		return found;
	}
	return c->categories && c->categories[0];
}

/* the type whose default stands for the category: Main, else its first one, else one a program of it opens; new */
static char *dfaMainType(const DfaCategory *c)
{
	char **list, *type = NULL;
	int i, k;

	if (c->main)
		return wstrdup(c->main);
	for (i = 0; c->types && c->types[i]; i++)
		if (!dfaWild(c->types[i]))
			return wstrdup(c->types[i]);
	for (i = 0; type == NULL && i < WMGetArrayItemCount(WMGetApplications()); i++) {
		WMDesktopEntry *e = WMGetFromArray(WMGetApplications(), i);

		if (!dfaIsCandidate(c, e))
			continue;
		list = dfaTypesOf(e);
		for (k = 0; list && list[k] && type == NULL; k++)
			if (c->types && c->types[0] && dfaTypeMatches(c->types[0], list[k]))
				type = wstrdup(list[k]);
		WMFreeStringList(list);
	}
	return type;
}

/* the program the category has now: NULL, none */
static WMDesktopEntry *dfaCurrent(const DfaCategory *c)
{
	WMDesktopEntry *e;
	char *type;

	if (dfaIsKind(c, "Terminal"))
		return WMDefaultTerminal();
	if (dfaIsKind(c, "Screenshot")) {
		const char *id = WMGetUDStringForKey(wp.db, "ScreenshotProgram");

		e = id && *id ? WMFindApplication(id) : NULL;
		return e ? e : c->own ? WMFindApplication(c->own) : NULL;
	}
	type = dfaMainType(c);
	e = type ? WMDefaultApplicationForMimeType(type) : NULL;
	wfree(type);
	return e;
}

static int dfaByName(const void *a, const void *b)
{
	WMDesktopEntry *const *x = a, *const *y = b;
	int r = strcoll(WMDesktopEntryName(*x), WMDesktopEntryName(*y));

	return r ? r : strcmp(WMDesktopEntryID(*x), WMDesktopEntryID(*y));
}

/* the programs of the category (NULL: every one in the menus), sorted; those of a new array */
static WMArray *dfaCandidates(const DfaCategory *c)
{
	WMArray *list = WMCreateArray(16);
	int i;

	for (i = 0; i < WMGetArrayItemCount(WMGetApplications()); i++) {
		WMDesktopEntry *e = WMGetFromArray(WMGetApplications(), i);

		if (c ? dfaIsCandidate(c, e) : WMDesktopEntryShouldShow(e) && WMDesktopEntryExec(e) != NULL)
			WMAddToArray(list, e);
	}
	WMSortArray(list, dfaByName);
	return list;
}

/* its name; with its ID too when another program of the list has the same name (new string) */
static char *dfaTitle(WMArray *list, WMDesktopEntry *e)
{
	const char *id = WMDesktopEntryID(e);
	int i, n = (int)strlen(id);

	for (i = 0; i < WMGetArrayItemCount(list); i++) {
		WMDesktopEntry *o = WMGetFromArray(list, i);

		if (o != e && strcmp(WMDesktopEntryName(o), WMDesktopEntryName(e)) == 0)
			return wstrprintf("%s (%.*s)", WMDesktopEntryName(e),
					  n > 8 && strcmp(id + n - 8, ".desktop") == 0 ? n - 8 : n, id);
	}
	return wstrdup(WMDesktopEntryName(e));
}

/* the program made the default of the category */
static Bool dfaApply(const DfaCategory *c, const char *id)
{
	WMDesktopEntry *e = WMFindApplication(id);
	char **own, *copy;
	Bool ok = True;
	int i, k;

	if (wp.headless || e == NULL)
		return True;
	copy = wstrdup(WMDesktopEntryID(e));
	if (dfaIsKind(c, "Terminal")) {
		ok = WMSetDefaultTerminal(copy);
		/* a command line of one's own would come before it */
		if (ok && wp.global && WMGetUDStringForKey(wp.global, "Terminal")) {
			WMRemoveUDObjectForKey(wp.global, "Terminal");
			WMSaveUserDefaults(wp.global);
		}
		if (ok && WMGetUDStringForKey(wp.db, "Terminal")) {
			WMRemoveUDObjectForKey(wp.db, "Terminal");
			WMSaveUserDefaults(wp.db);
		}
	} else if (dfaIsKind(c, "Screenshot")) {
		if (c->own && strcmp(copy, c->own) == 0)
			WMRemoveUDObjectForKey(wp.db, "ScreenshotProgram");
		else
			WMSetUDStringForKey(wp.db, copy, "ScreenshotProgram");
		WMSaveUserDefaults(wp.db);
	} else {
		own = dfaTypesOf(e);
		for (k = 0; c->types && c->types[k]; k++) {
			if (!dfaWild(c->types[k])) {
				ok = WMSetDefaultApplicationForMimeType(c->types[k], copy) && ok;
				continue;
			}
			for (i = 0; own && own[i]; i++)
				if (own[i][0] && dfaTypeMatches(c->types[k], own[i]))
					ok = WMSetDefaultApplicationForMimeType(own[i], copy) && ok;
		}
		/* a program that does not say it opens them (Other Application): the one asked about, at least */
		if (c->main)
			ok = WMSetDefaultApplicationForMimeType(c->main, copy) && ok;
		WMFreeStringList(own);
	}
	wfree(copy);
	return ok;
}

static void dfaChoose(const DfaCategory *c, const char *id)
{
	if (!dfaApply(c, id))
		dfaAlert(_("The default application could not be saved."));
	dfaRefreshLater();
}

/* --- Other Application --- */

static void dfaOtherDone(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	WMUnmapWidget(dfa.otherWin);
	dfaRefreshLater();
}

static void dfaOtherChosen(WMWidget *w, void *data)
{
	const char *id = WMApplicationRowID(dfa.otherRows, WMGetListSelectedItemRow(dfa.otherList));
	DfaCategory *c = dfaFind(dfa.otherCategory);

	(void)w;
	(void)data;
	if (id == NULL)
		return;
	if (c)
		dfaChoose(c, id);
	WMUnmapWidget(dfa.otherWin);
}

static void dfaOpenOther(const DfaCategory *c)
{
	WMArray *all;
	char *title;
	int i;

	if (dfa.otherWin == NULL) {
		WMFont *font = WMDefaultSystemFont(wp.scr);
		WMBox *box;

		dfa.otherWin = WMCreatePanelForWindow(wp.win, "otherapp");
		box = WMCreateWindowBox(dfa.otherWin);
		dfa.otherHeader = panelHeader(box);
		dfa.otherList = WMCreateList(box);
		WMSetListDoubleAction(dfa.otherList, dfaOtherChosen, NULL);
		WMSetWidgetPreferredSize(dfa.otherList, (unsigned)WMLettersWidth(font, 34), 260);
		WMAddBoxWidget(box, dfa.otherList, True, True);
		panelButtons(box, _("Choose"), dfaOtherChosen, dfaOtherDone);
		WMSetWindowCloseAction(dfa.otherWin, dfaOtherDone, NULL);
		WMSetWindowLayout(dfa.otherWin, box);
		WMRealizeWidget(dfa.otherWin);
		WMMapSubwidgets(box);
		WMMapWidget(box);
		WMReleaseFont(font);
	}
	wfree(dfa.otherCategory);
	dfa.otherCategory = wstrdup(c->id);
	title = wstrprintf(_("Application for %s"), c->name);
	WMSetWindowTitle(dfa.otherWin, title);
	panelHeading(dfa.otherHeader, "default-apps-choose.svg", title);
	wfree(title);
	WMClearList(dfa.otherList);
	if (dfa.otherRows)
		WMFreeArray(dfa.otherRows);
	dfa.otherRows = WMCreateApplicationRows();
	WMSetListShowsApplications(dfa.otherList);	/* each time: the font may be another */
	all = dfaCandidates(NULL);
	for (i = 0; i < WMGetArrayItemCount(all); i++) {
		char *name = dfaTitle(all, WMGetFromArray(all, i));

		WMAddListApplication(dfa.otherList, dfa.otherRows, WMGetFromArray(all, i), name);
		wfree(name);
	}
	WMFreeArray(all);
	WMMapWidget(dfa.otherWin);
	WMSetFocusToWidget(dfa.otherList);
}

/* --- the categories themselves --- */

/*
 * The group id of the file written again as text (its [header] first; NULL:
 * taken out), or added at the end; the rest kept as it is. Into the user's
 * file, made of the system's the first time.
 */
static Bool dfaRewrite(const char *id, const char *text)
{
	char *from = dfaFile(), *to = dfaUserFile(), *tmp = wstrconcat(to, ".new"), *dir = wstrdup(to);
	char line[4096], *header = wstrprintf("[%s]", id);
	Bool in = False, done = text == NULL, ok;
	FILE *src = fopen(from, "r"), *dst;

	if (strrchr(dir, '/'))
		*strrchr(dir, '/') = 0;
	wmkdirhier(dir);
	dst = fopen(tmp, "w");
	while (src && dst && fgets(line, sizeof(line), src)) {
		if (line[0] == '[') {
			in = strncmp(line, header, strlen(header)) == 0;
			if (in && text && !done) {
				fprintf(dst, "%s\n", text);
				done = True;
			}
		}
		if (!in)
			fputs(line, dst);
	}
	if (dst && !done)
		fprintf(dst, "\n%s", text);
	ok = dst != NULL && (text == NULL || *text);
	if (src)
		fclose(src);
	if (dst && (ferror(dst) | (fclose(dst) != 0)))
		ok = False;
	if (ok)
		ok = rename(tmp, to) == 0;
	if (!ok)
		unlink(tmp);
	wfree(header);
	wfree(dir);
	wfree(tmp);
	wfree(to);
	wfree(from);
	return ok;
}

/* the lines of a group of the file kept when its name, its types or its icon change; new string */
static char *dfaKeptLines(const char *file, const char *id, Bool name, Bool types, Bool nature, Bool icon, Bool *found)
{
	char *header = wstrprintf("[%s]", id), *out = wstrdup(""), line[4096];
	FILE *f = fopen(file, "r");
	Bool in = False;

	*found = False;
	while (f && fgets(line, sizeof(line), f)) {
		char *more;

		if (line[0] == '[') {
			in = strncmp(line, header, strlen(header)) == 0;
			*found = *found || in;
			continue;
		}
		if (!in || line[0] == '#' || line[0] == '\n')
			continue;
		if (!name && (strncmp(line, "Name=", 5) == 0 || strncmp(line, "Name[", 5) == 0))
			continue;
		if (!types && strncmp(line, "MimeType=", 9) == 0)
			continue;
		if (!icon && strncmp(line, "Icon=", 5) == 0)
			continue;
		/* without its main type, which programs are its own is no longer what it was */
		if (!nature && (strncmp(line, "Main=", 5) == 0 || strncmp(line, "Categories=", 11) == 0))
			continue;
		more = wstrconcat(out, line);
		wfree(out);
		out = more;
	}
	if (f)
		fclose(f);
	wfree(header);
	return out;
}

static Bool dfaFamily(const char *type)
{
	/* a program for every application/..., link or folder would be no category */
	return dfaWild(type) && strncmp(type, "application/", 12) != 0 && strncmp(type, "x-", 2) != 0 &&
		strncmp(type, "inode/", 6) != 0 && strncmp(type, "multipart/", 10) != 0;
}

/* what was typed for a type, as a type: a type ("image/" and a star: any), "mailto:", "pdf" or ".pdf" (the type of such files); new, NULL: unknown */
static char *dfaTypeTyped(const char *word)
{
	size_t n = strlen(word), i;
	char *name, *type;

	if (strpbrk(word, "=[]\\"))
		return NULL;
	if (n > 1 && word[n - 1] == ':') {
		type = wstrprintf("x-scheme-handler/%.*s", (int)(n - 1), word);
		for (i = 0; type[i]; i++)
			type[i] = (char)tolower((unsigned char)type[i]);
		return type;
	}
	if (strchr(word, '/'))
		return word[0] != '/' && word[n - 1] != '/' && (strchr(word, '*') == NULL || dfaFamily(word)) ? wstrdup(word) : NULL;
	name = wstrprintf("x%s%s", word[0] == '.' ? "" : ".", word);
	type = WMMimeTypeOfName(name);
	wfree(name);
	return type;
}

/* a name as a value of the key file */
static char *dfaEscaped(const char *text)
{
	char *out = wmalloc(2 * strlen(text) + 1), *o = out;

	for (; *text; text++) {
		if (*text == '\\' || *text == ';')
			*o++ = '\\';
		*o++ = *text;
	}
	*o = 0;
	return out;
}

static void dfaEditSay(const char *text)
{
	WMSetLabelText(dfa.editInfo, text);
}

static void dfaEditCancel(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	dfa.editShown = False;
	WMUnmapWidget(dfa.editWin);
}

/*
 * The types to choose from: those of shared-mime-info (mime/types, what they
 * are called and their extensions) and those the programs installed say
 * they open, links too (x-scheme-handler/...), and the families (image/...).
 */
typedef struct {
	char *type, *label;	/* "PDF document   application/pdf   .pdf" */
	char *folded;	/* the label and the type in small letters, for the search */
	int programs;	/* how many installed open it */
} DfaType;

static void dfaFreeType(void *item)
{
	DfaType *t = item;

	wfree(t->type);
	wfree(t->label);
	wfree(t->folded);
	wfree(t);
}

static void dfaForgetTypes(void)
{
	if (dfa.shown)
		WMFreeArray(dfa.shown);
	if (dfa.known)
		WMFreeArray(dfa.known);
	dfa.shown = dfa.known = NULL;
}

/* in small letters: those of Latin-1 in UTF-8 too ("Áudio" found by "áudio") */
static char *dfaFold(const char *text)
{
	char *out = wstrdup(text);
	unsigned char *p = (unsigned char *)out;

	for (; *p; p++) {
		if (*p >= 'A' && *p <= 'Z')
			*p = (unsigned char)(*p + 32);
		else if (p[0] == 0xc3 && p[1] >= 0x80 && p[1] <= 0x9e && p[1] != 0x97)
			p[1] = (unsigned char)(p[1] + 32);
	}
	return out;
}

static DfaType *dfaAddType(WMHashTable *seen, const char *type)
{
	DfaType *t;

	if (*type == 0 || strchr(type, '/') == NULL || strpbrk(type, "=[]; \t"))
		return NULL;
	if ((t = WMHashGet(seen, type)) != NULL)
		return t;
	t = wmalloc(sizeof(*t));
	memset(t, 0, sizeof(*t));
	t->type = wstrdup(type);
	WMAddToArray(dfa.known, t);
	WMHashInsert(seen, t->type, t);
	return t;
}

static int dfaByLabel(const void *a, const void *b)
{
	const DfaType *const *x = a, *const *y = b;
	Bool fx = dfaWild((*x)->type), fy = dfaWild((*y)->type);

	/* the families first */
	return fx != fy ? (fx ? -1 : 1) : strcoll((*x)->label, (*y)->label);
}

/* what a type is, then its name: new */
static char *dfaTypeLabel(const char *type, const char *extensions)
{
	const char *comment;

	if (dfaWild(type)) {
		const char *what = strncmp(type, "image/", 6) == 0 ? _("All images") :
			strncmp(type, "audio/", 6) == 0 ? _("All audio") :
			strncmp(type, "video/", 6) == 0 ? _("All videos") :
			strncmp(type, "text/", 5) == 0 ? _("All texts") :
			strncmp(type, "font/", 5) == 0 ? _("All fonts") : NULL;

		return what ? wstrprintf("%s   %s", what, type) : wstrdup(type);
	}
	if (strncmp(type, "x-scheme-handler/", 17) == 0)
		return wstrprintf(_("Links %s:"), type + 17);
	comment = WMMimeTypeComment(type);
	return wstrprintf("%s%s%s%s%s", comment ? comment : "", comment ? "   " : "", type,
			  extensions && *extensions ? "   " : "", extensions ? extensions : "");
}

static void dfaReadTypes(void)
{
	WMHashTable *seen, *globs;
	WMArray *files, *exts = WMCreateArrayWithDestructor(256, wfree);
	char line[512];
	int i, k, n;

	if (dfa.known)
		return;
	dfa.known = WMCreateArrayWithDestructor(1200, dfaFreeType);
	seen = WMCreateHashTable(WMStringPointerHashCallbacks);
	globs = WMCreateHashTable(WMStringPointerHashCallbacks);
	files = wxdgsearchpath(WXDGData, "mime/types");
	for (i = 0; i < WMGetArrayItemCount(files); i++) {
		FILE *f = fopen(WMGetFromArray(files, i), "r");

		while (f && fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			dfaAddType(seen, line);
		}
		if (f)
			fclose(f);
	}
	WMFreeArray(files);
	for (i = 0; i < WMGetArrayItemCount(WMGetApplications()); i++) {
		WMDesktopEntry *e = WMGetFromArray(WMGetApplications(), i);
		char **own = WMDesktopEntryShouldShow(e) ? dfaTypesOf(e) : NULL;

		for (k = 0; own && own[k]; k++) {
			/* by the name the system knows it by: never the same type twice under two names */
			char *type = WMMimeCanonicalType(own[k]);
			DfaType *t = dfaAddType(seen, type);

			if (t)
				t->programs++;
			wfree(type);
		}
		WMFreeStringList(own);
	}
	/* "50:application/pdf:*.pdf": the extensions, the first three of each */
	files = wxdgsearchpath(WXDGData, "mime/globs2");
	for (i = 0; i < WMGetArrayItemCount(files); i++) {
		FILE *f = fopen(WMGetFromArray(files, i), "r");

		while (f && fgets(line, sizeof(line), f)) {
			char *type, *glob, *old, *both;

			line[strcspn(line, "\r\n")] = 0;
			if ((type = strchr(line, ':')) == NULL || (glob = strchr(type + 1, ':')) == NULL ||
			    strncmp(glob, ":*.", 3) != 0 || strpbrk(glob + 3, "*?[:"))
				continue;
			*glob = 0;
			type++;
			old = WMHashGet(globs, type);
			for (both = old, k = 1; both && (both = strchr(both, ' ')) != NULL; both++)
				k++;
			if (WMHashGet(seen, type) == NULL || (old && k >= 3))
				continue;
			both = old ? wstrprintf("%s %s", old, glob + 2) : wstrdup(glob + 2);
			WMAddToArray(exts, both);
			WMHashInsert(globs, ((DfaType *)WMHashGet(seen, type))->type, both);
		}
		if (f)
			fclose(f);
	}
	WMFreeArray(files);
	/* the families of those there are */
	n = WMGetArrayItemCount(dfa.known);
	for (i = 0; i < n; i++) {
		DfaType *t = WMGetFromArray(dfa.known, i), *family;
		char *name = wstrprintf("%.*s/*", (int)strcspn(t->type, "/"), t->type);

		if (dfaFamily(name) && (family = dfaAddType(seen, name)) != NULL && t->programs)
			family->programs++;
		wfree(name);
	}
	for (i = 0; i < WMGetArrayItemCount(dfa.known); i++) {
		DfaType *t = WMGetFromArray(dfa.known, i);

		t->label = dfaTypeLabel(t->type, WMHashGet(globs, t->type));
		{
			char *all = wstrprintf("%s %s", t->label, t->type);

			t->folded = dfaFold(all);
			wfree(all);
		}
	}
	WMSortArray(dfa.known, dfaByLabel);
	WMFreeHashTable(globs);
	WMFreeHashTable(seen);
	WMFreeArray(exts);
}

/* the same type by any of its names, or one is the family of the other */
static Bool dfaOverlap(const char *a, const char *b)
{
	if (dfaWild(a) && dfaWild(b))
		return strcmp(a, b) == 0;
	return dfaWild(b) ? dfaTypeMatches(b, a) : dfaTypeMatches(a, b);
}

static char **dfaCopyList(char *const *list)
{
	char **out;
	int n = 0, i;

	for (; list && list[n]; n++)
		;
	if (list == NULL)
		return NULL;
	out = wmalloc((size_t)(n + 1) * sizeof(char *));
	for (i = 0; i < n; i++)
		out[i] = wstrdup(list[i]);
	out[n] = NULL;
	return out;
}

/*
 * The categories: the user's file, where those Waymaker comes with are all
 * there (one taken out of it by an earlier version, or new in this one, at
 * its place), with what the installation says of them -- its icon, its
 * programs, its types --, the user's name of it and the types added. A type
 * a category of the user's has already is left to it: one program each.
 */
static WMArray *dfaLoad(void)
{
	char *file = dfaFile(), *system = dfaSystemFile();
	WMArray *cats = dfaRead(file);
	int i, j, k, m;

	if (dfa.system)
		WMFreeArray(dfa.system);
	dfa.system = dfaRead(system);
	for (i = 0; i < WMGetArrayItemCount(dfa.system); i++) {
		DfaCategory *from = WMGetFromArray(dfa.system, i), *c = NULL;
		char **types;
		int n = 0, own = 0;

		for (j = 0; j < WMGetArrayItemCount(cats) && c == NULL; j++)
			if (strcmp(((DfaCategory *)WMGetFromArray(cats, j))->id, from->id) == 0)
				c = WMGetFromArray(cats, j);
		if (c == NULL) {
			c = wmalloc(sizeof(*c));
			memset(c, 0, sizeof(*c));
			c->id = wstrdup(from->id);
			c->name = wstrdup(from->name);
			WMInsertInArray(cats, WMIN(i, WMGetArrayItemCount(cats)), c);
		}
		wfree(c->kind);
		wfree(c->main);
		wfree(c->own);
		WMFreeStringList(c->icons);
		WMFreeStringList(c->categories);
		WMFreeStringList(c->keywords);
		c->kind = from->kind ? wstrdup(from->kind) : NULL;
		c->main = from->main ? wstrdup(from->main) : NULL;
		c->own = from->own ? wstrdup(from->own) : NULL;
		c->icons = dfaCopyList(from->icons);
		c->categories = dfaCopyList(from->categories);
		c->keywords = dfaCopyList(from->keywords);
		for (k = 0; from->types && from->types[k]; k++)
			own++;
		for (k = 0; c->types && c->types[k]; k++)
			n++;
		if (own + n == 0)
			continue;
		types = wmalloc((size_t)(own + n + 1) * sizeof(char *));
		n = 0;
		for (k = 0; k < own; k++) {
			Bool taken = False;

			for (j = 0; j < WMGetArrayItemCount(cats) && !taken; j++) {
				DfaCategory *other = WMGetFromArray(cats, j);

				for (m = 0; other != c && !dfaBuiltin(other->id) && other->types && other->types[m] && !taken; m++)
					taken = dfaOverlap(other->types[m], from->types[k]);
			}
			if (!taken)
				types[n++] = wstrdup(from->types[k]);
		}
		for (k = 0; c->types && c->types[k]; k++)
			if (!dfaOwnType(c->id, c->types[k]))
				types[n++] = wstrdup(c->types[k]);
		types[n] = NULL;
		WMFreeStringList(c->types);
		c->types = types;
	}
	wfree(system);
	wfree(file);
	return cats;
}

/* the name of the icon a type has in the theme, new; NULL: none */
static char *dfaTypeIcon(const char *type)
{
	WMArray *names = WMMimeTypeIconNames(type);
	char *found = NULL;
	int i;

	for (i = 0; found == NULL && i < WMGetArrayItemCount(names); i++) {
		char *file = WMFindIconFile(WMGetFromArray(names, i), DFA_ICON, 1);

		if (file)
			found = wstrdup(WMGetFromArray(names, i));
		wfree(file);
	}
	WMFreeArray(names);
	return found;
}

/* the icon of the category edited: the one chosen, else that of its first type */
static void dfaShowIcon(void)
{
	char *icon = WMGetArrayItemCount(dfa.editTypes) ? dfaTypeIcon(WMGetFromArray(dfa.editTypes, 0)) : NULL;

	iconWellShow(&dfa.editIcon, dfa.editIcon.value, icon ? icon : "application-x-executable");
	wfree(icon);
}

/* another category that has this type: a type has one program, so it is of one category */
static DfaCategory *dfaOwner(const char *type)
{
	int i, k;

	for (i = 0; i < WMGetArrayItemCount(dfa.cats); i++) {
		DfaCategory *c = WMGetFromArray(dfa.cats, i);

		if (dfa.editId && strcmp(c->id, dfa.editId) == 0)
			continue;
		for (k = 0; c->types && c->types[k]; k++)
			if (dfaOverlap(c->types[k], type))
				return c;
	}
	return NULL;
}

/* "X already belongs to Photos", said; False when the type is free */
static Bool dfaSayConflict(const char *type)
{
	DfaCategory *owner = dfaOwner(type);
	char *text;

	if (owner == NULL)
		return False;
	text = wstrprintf(_("%s already belongs to the category %s: take it out of there first."), type, owner->name);
	dfaEditSay(text);
	wfree(text);
	return True;
}

/* the types of the category, in its list */
static void dfaShowOwn(void)
{
	int i;

	WMClearList(dfa.editTypesL);
	for (i = 0; i < WMGetArrayItemCount(dfa.editTypes); i++) {
		const char *type = WMGetFromArray(dfa.editTypes, i);
		char *label = dfaTypeLabel(type, NULL);

		if (dfaOwnType(dfa.editId, type)) {
			char *marked = wstrprintf("%s   (%s)", label, _("Default"));

			wfree(label);
			label = marked;
		}
		WMAddListItem(dfa.editTypesL, label);
		wfree(label);
	}
	WMSetButtonEnabled(dfa.editTake, False);
	dfaShowIcon();
}

/* those that can be added: what is searched for, the ones programs open, the links or all */
static void dfaShowKnown(void)
{
	char *search = WMGetTextFieldText(dfa.editSearch), *folded = dfaFold(search);
	int filter = WMGetPopUpButtonSelectedItem(dfa.editFilter), i, k;

	if (dfa.shown)
		WMFreeArray(dfa.shown);
	dfa.shown = WMCreateArray(256);
	WMClearList(dfa.editAllL);
	for (i = 0; i < WMGetArrayItemCount(dfa.known); i++) {
		DfaType *t = WMGetFromArray(dfa.known, i);
		Bool own = False, link = strncmp(t->type, "x-scheme-handler/", 17) == 0;
		DfaCategory *owner;
		char *label;

		if ((filter == 0 && t->programs == 0) || (filter == 2 && !link) || strstr(t->folded, folded) == NULL)
			continue;
		for (k = 0; k < WMGetArrayItemCount(dfa.editTypes) && !own; k++)
			own = strcmp(t->type, WMGetFromArray(dfa.editTypes, k)) == 0;
		if (own)
			continue;
		/* taken: shown with whose it is */
		owner = dfaOwner(t->type);
		label = owner ? wstrprintf("%s   (%s)", t->label, owner->name) : wstrdup(t->label);
		WMAddListItem(dfa.editAllL, label);
		wfree(label);
		WMAddToArray(dfa.shown, t);
	}
	wfree(search);
	wfree(folded);
}

static void dfaSearchChanged(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	dfaShowKnown();
}

static void dfaFilterChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	dfaShowKnown();
}

/* a type chosen: the programs that open it, or whose it is */
static void dfaKnownSelected(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(dfa.editAllL), i, n = 0;
	DfaType *t = row >= 0 && dfa.shown ? WMGetFromArray(dfa.shown, row) : NULL;
	DfaCategory one;
	char *types[2], *text = NULL;
	WMArray *apps;

	(void)w;
	(void)data;
	if (t == NULL || dfaSayConflict(t->type))
		return;
	memset(&one, 0, sizeof(one));
	types[0] = t->type;
	types[1] = NULL;
	one.types = types;
	apps = dfaCandidates(&one);
	for (i = 0; i < WMGetArrayItemCount(apps) && n < 6; i++, n++) {
		char *more = wstrprintf("%s%s%s", text ? text : "", text ? ", " : "", WMDesktopEntryName(WMGetFromArray(apps, i)));

		wfree(text);
		text = more;
	}
	if (text) {
		char *say = wstrprintf(_("Opened by: %s%s"), text, WMGetArrayItemCount(apps) > n ? "..." : "");

		dfaEditSay(say);
		wfree(say);
	} else {
		dfaEditSay(_("No application installed says it opens this type."));
	}
	wfree(text);
	WMFreeArray(apps);
}

/* the type chosen in the list, else what was typed in the search: "pdf", ".pdf", "mailto:", "application/pdf" */
static void dfaAddChosen(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(dfa.editAllL), i;
	char *type;

	(void)w;
	(void)data;
	if (row >= 0) {
		type = wstrdup(((DfaType *)WMGetFromArray(dfa.shown, row))->type);
	} else {
		char *typed = WMGetTextFieldText(dfa.editSearch);

		type = *typed && strpbrk(typed, " \t;,") == NULL ? dfaTypeTyped(typed) : NULL;
		if (type == NULL) {
			char *text = *typed ? wstrprintf(_("\"%s\" is not a known file type."), typed) :
					      wstrdup(_("Choose a type in the list first."));

			dfaEditSay(text);
			wfree(text);
		}
		wfree(typed);
		if (type == NULL)
			return;
	}
	if (dfaSayConflict(type)) {
		wfree(type);
		return;
	}
	for (i = WMGetArrayItemCount(dfa.editTypes) - 1; i >= 0; i--) {
		const char *have = WMGetFromArray(dfa.editTypes, i);

		if (!dfaOverlap(have, type))
			continue;
		if (dfaWild(type) && !dfaWild(have)) {
			if (dfaOwnType(dfa.editId, have))
				continue;	/* it stays, the family beside it */
			WMDeleteFromArray(dfa.editTypes, i);	/* the family takes the place of its types */
			continue;
		}
		dfaEditSay(_("The category already has this type."));
		wfree(type);
		return;
	}
	WMAddToArray(dfa.editTypes, type);
	dfaEditSay("");
	dfaShowOwn();
	dfaShowKnown();
}

static void dfaOwnSelected(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(dfa.editTypesL);
	Bool own = row >= 0 && dfaOwnType(dfa.editId, WMGetFromArray(dfa.editTypes, row));

	(void)w;
	(void)data;
	WMSetButtonEnabled(dfa.editTake, row >= 0 && !own);
	dfaEditSay(own ? _("A type the category comes with: it cannot be removed.") : "");
}

static void dfaTakeChosen(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(dfa.editTypesL);

	(void)w;
	(void)data;
	if (row < 0)
		return;
	if (dfaOwnType(dfa.editId, WMGetFromArray(dfa.editTypes, row))) {
		dfaEditSay(_("A type the category comes with: it cannot be removed."));
		return;
	}
	WMDeleteFromArray(dfa.editTypes, row);
	dfaEditSay("");
	dfaShowOwn();
	dfaShowKnown();
}

static void dfaEditConfirm(WMWidget *w, void *data)
{
	DfaCategory *c = dfaFind(dfa.editId);
	char *name = WMGetTextFieldText(dfa.editName), *types = wstrdup(""), *id = NULL, *kept, *text, *escaped;
	Bool sameName, sameTypes, nature = False, builtin = c && dfaBuiltin(c->id);
	int i, k, n, count = WMGetArrayItemCount(dfa.editTypes);

	(void)w;
	(void)data;
	if (strspn(name, " \t") == strlen(name)) {
		dfaEditSay(_("The category needs a name."));
		goto out;
	}
	for (i = 0; i < WMGetArrayItemCount(dfa.cats); i++) {
		DfaCategory *other = WMGetFromArray(dfa.cats, i);

		if (other != c && strcmp(other->name, name) == 0) {
			dfaEditSay(_("There is already a category of this name."));
			goto out;
		}
	}
	if (count == 0 && !(c && c->kind)) {
		dfaEditSay(_("The category needs at least one file type."));
		goto out;
	}
	for (i = 0; i < count; i++) {
		const char *type = WMGetFromArray(dfa.editTypes, i);
		char *more;

		/* the other categories may have changed since it was added */
		if (dfaSayConflict(type))
			goto out;
		nature = nature || (c && c->main && dfaTypeMatches(type, c->main));
		more = wstrprintf("%s%s;", types, type);
		wfree(types);
		types = more;
	}
	nature = nature || (c && c->kind);
	sameName = c && strcmp(c->name, name) == 0;
	for (k = 0; c && c->types && c->types[k]; k++)
		;
	sameTypes = c && (c->kind || k == count);
	for (i = 0; sameTypes && !c->kind && i < count; i++)
		sameTypes = strcmp(c->types[i], WMGetFromArray(dfa.editTypes, i)) == 0;
	for (n = 1; c == NULL && id == NULL; n++) {
		id = wstrprintf("category-%d", n);
		if (dfaFind(id)) {
			wfree(id);
			id = NULL;
		}
	}
	if (c)
		id = wstrdup(c->id);
	if (c) {
		/* one the user's file has not (it came back from the installation): its lines there */
		char *file = dfaFile();
		Bool found, nat = sameTypes || nature || builtin;

		kept = dfaKeptLines(file, c->id, sameName, sameTypes, nat, builtin, &found);
		wfree(file);
		if (!found) {
			wfree(kept);
			file = dfaSystemFile();
			kept = dfaKeptLines(file, c->id, sameName, sameTypes, nat, builtin, &found);
			wfree(file);
		}
	} else {
		kept = wstrdup("");
	}
	if (!builtin && dfa.editIcon.value) {
		char *icon = dfaEscaped(dfa.editIcon.value), *more = wstrprintf("Icon=%s\n%s", icon, kept);

		wfree(icon);
		wfree(kept);
		kept = more;
	}
	escaped = dfaEscaped(name);
	text = wstrprintf("[%s]\n%s%s%s%s%s%s%s", id, sameName ? "" : "Name=", sameName ? "" : escaped, sameName ? "" : "\n",
			  sameTypes ? "" : "MimeType=", sameTypes ? "" : types, sameTypes ? "" : "\n", kept);
	if (dfaRewrite(id, text)) {
		dfa.editShown = False;
		WMUnmapWidget(dfa.editWin);
		dfaRefreshLater();
	} else {
		dfaEditSay(_("The categories could not be saved."));
	}
	wfree(text);
	wfree(escaped);
	wfree(kept);
	wfree(id);
out:
	wfree(types);
	wfree(name);
}

static void dfaMakeEdit(void)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	unsigned width = (unsigned)WMLettersWidth(font, 60), line = WMFontHeight(font) + 4;
	WMBox *box, *row, *types;
	WMLabel *l;

	dfa.editWin = WMCreatePanelForWindow(wp.win, "appcategory");
	box = WMCreateWindowBox(dfa.editWin);
	dfa.editHeader = panelHeader(box);
	dfa.editName = panelField(box, _("Name"), False);
	row = dfa.editIconBox = WMCreateRowBox(box);
	l = WMCreateLabel(row);
	WMSetLabelText(l, _("Icon"));
	WMAddBoxWidget(row, l, False, False);
	iconWellMake(&dfa.editIcon, row, dfaShowIcon);
	dfa.editIcon.owner = dfa.editWin;
	WMAddBoxWidget(row, dfa.editIcon.square, False, False);
	WMAddBoxWidget(row, dfa.editIcon.name, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);

	types = dfa.editTypesBox = WMCreateColumnBox(box);
	l = WMCreateLabel(types);
	WMSetLabelText(l, _("Types of this category"));
	WMAddBoxWidget(types, l, False, True);
	row = WMCreateRowBox(types);
	dfa.editTypesL = WMCreateList(row);
	WMSetListAllowEmptySelection(dfa.editTypesL, True);
	WMSetListAction(dfa.editTypesL, dfaOwnSelected, NULL);
	WMSetListDoubleAction(dfa.editTypesL, dfaTakeChosen, NULL);
	WMSetWidgetAccessibleName(dfa.editTypesL, _("Types of this category"));
	WMSetWidgetPreferredSize(dfa.editTypesL, width, 5 * line);
	WMAddBoxWidget(row, dfa.editTypesL, True, True);
	dfa.editTake = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(dfa.editTake, _("Remove"));
	WMSetButtonAction(dfa.editTake, dfaTakeChosen, NULL);
	WMAddBoxWidget(row, dfa.editTake, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(types, row, False, True);

	l = WMCreateLabel(types);
	WMSetLabelText(l, _("Types to add"));
	WMAddBoxWidget(types, l, False, True);
	row = WMCreateRowBox(types);
	dfa.editSearch = WMCreateTextField(row);
	WMSetTextFieldPlaceholder(dfa.editSearch, _("Search: a name, pdf, application/pdf, mailto:"));
	WMSetWidgetAccessibleName(dfa.editSearch, _("Types to add"));
	WMSetWidgetPreferredSize(dfa.editSearch, width / 2, 0);
	WMAddBoxWidget(row, dfa.editSearch, True, True);
	WMAddNotificationObserver(dfaSearchChanged, &dfa, WMTextDidChangeNotification, dfa.editSearch);
	dfa.editFilter = WMCreatePopUpButton(row);
	WMAddPopUpButtonItem(dfa.editFilter, _("Opened by the applications"));
	WMAddPopUpButtonItem(dfa.editFilter, _("All the system knows"));
	WMAddPopUpButtonItem(dfa.editFilter, _("Links"));
	WMSetPopUpButtonSelectedItem(dfa.editFilter, 0);
	WMSetPopUpButtonAction(dfa.editFilter, dfaFilterChanged, NULL);
	WMAddBoxWidget(row, dfa.editFilter, False, False);
	WMMapSubwidgets(row);
	WMAddBoxWidget(types, row, False, True);
	row = WMCreateRowBox(types);
	dfa.editAllL = WMCreateList(row);
	WMSetListAllowEmptySelection(dfa.editAllL, True);
	WMSetListAction(dfa.editAllL, dfaKnownSelected, NULL);
	WMSetListDoubleAction(dfa.editAllL, dfaAddChosen, NULL);
	WMSetWidgetAccessibleName(dfa.editAllL, _("Types to add"));
	WMSetWidgetPreferredSize(dfa.editAllL, width, 8 * line);
	WMAddBoxWidget(row, dfa.editAllL, True, True);
	dfa.editAdd = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(dfa.editAdd, _("Add"));
	WMSetButtonAction(dfa.editAdd, dfaAddChosen, NULL);
	WMAddBoxWidget(row, dfa.editAdd, False, False);
	{
		/* the two buttons as wide as the widest, the lists lined up */
		unsigned bw = WMAX(WMGetWidgetPreferredSize(dfa.editAdd).width, WMGetWidgetPreferredSize(dfa.editTake).width);

		WMSetWidgetPreferredSize(dfa.editAdd, bw, 0);
		WMSetWidgetPreferredSize(dfa.editTake, bw, 0);
	}
	WMMapSubwidgets(row);
	WMAddBoxWidget(types, row, True, True);
	WMMapSubwidgets(types);
	WMAddBoxWidget(box, types, True, True);

	dfa.editInfo = WMCreateLabel(box);
	WMSetLabelWraps(dfa.editInfo, True);
	/* room for two lines always: the lists stay where they are while it says something */
	WMSetWidgetPreferredSize(dfa.editInfo, width, 2 * line);
	WMAddBoxWidget(box, dfa.editInfo, False, True);
	panelButtons(box, _("Save"), dfaEditConfirm, dfaEditCancel);
	WMSetWindowCloseAction(dfa.editWin, dfaEditCancel, NULL);
	WMSetTextFieldNextTextField(dfa.editName, dfa.editSearch);
	WMSetWindowLayout(dfa.editWin, box);
	WMRealizeWidget(dfa.editWin);
	WMMapSubwidgets(box);
	WMMapWidget(box);
	WMReleaseFont(font);
}

static void dfaOpenEdit(const char *id)
{
	DfaCategory *c = dfaFind(id);
	char *copy = c ? wstrdup(c->id) : NULL;
	int i;

	if (dfa.editWin == NULL)
		dfaMakeEdit();
	wfree(dfa.editId);
	dfa.editId = copy;
	if (dfa.editTypes)
		WMFreeArray(dfa.editTypes);
	dfa.editTypes = WMCreateArrayWithDestructor(16, wfree);
	for (i = 0; c && c->types && c->types[i]; i++)
		WMAddToArray(dfa.editTypes, wstrdup(c->types[i]));
	WMSetWindowTitle(dfa.editWin, c ? _("Edit Category") : _("Add Category"));
	panelHeading(dfa.editHeader, c ? "default-apps-edit.svg" : "default-apps-add.svg",
		     c ? _("Edit Category") : _("Add Category"));
	WMSetTextFieldText(dfa.editName, c ? c->name : "");
	/* those Waymaker comes with keep their icon */
	wfree(dfa.editIcon.value);
	dfa.editIcon.value = c && !dfaBuiltin(c->id) && c->icons && c->icons[0] ? wstrdup(c->icons[0]) : NULL;
	if (c && dfaBuiltin(c->id))
		WMUnmapWidget(dfa.editIconBox);
	else
		WMMapWidget(dfa.editIconBox);
	WMSetLabelText(dfa.editInfo, "");
	if (c && c->kind) {
		/* the terminal and the screenshots are not of a file type */
		WMUnmapWidget(dfa.editTypesBox);
	} else {
		dfaReadTypes();
		WMMapWidget(dfa.editTypesBox);
		WMSetTextFieldText(dfa.editSearch, "");
		dfaShowOwn();
		dfaShowKnown();
	}
	WMFitWindow(dfa.editWin);
	dfa.editShown = True;
	WMMapWidget(dfa.editWin);
	WMSetFocusToWidget(dfa.editName);
}

static void dfaAdd(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	dfaOpenEdit(NULL);
}

static void dfaEdit(WMWidget *w, void *data)
{
	int i = WMGetButtonTag((WMButton *)w);

	(void)data;
	dfaOpenEdit(((DfaCategory *)WMGetFromArray(dfa.cats, i))->id);
}

static void dfaRemoveAnswered(WMAlertPanel *panel, int result, void *data)
{
	char *id = data;

	(void)panel;
	if (result == WAPRDefault) {
		if (!wp.headless && !dfaRewrite(id, NULL))
			dfaAlert(_("The categories could not be saved."));
		dfaRefreshLater();
	}
	wfree(id);
}

static void dfaRemove(WMWidget *w, void *data)
{
	DfaCategory *c = WMGetFromArray(dfa.cats, WMGetButtonTag((WMButton *)w));
	char *text;

	if (dfaBuiltin(c->id))
		return;
	text = wstrprintf(_("Remove the category %s? The applications stay as they are."), c->name);

	(void)data;
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Remove Category"), text, _("Remove"), _("Cancel"), NULL, dfaRemoveAnswered,
			 wstrdup(c->id)), "default-apps-remove.svg");
	wfree(text);
}

/* the categories of the installation, the programs of Waymaker the default of theirs */
static void dfaDefaultsConfirmed(WMAlertPanel *panel, int result, void *data)
{
	char *file;
	WMArray *cats;
	Bool ok = True;
	int i;

	(void)panel;
	(void)data;
	if (result != WAPRDefault || wp.headless)
		return;
	file = dfaUserFile();
	if (unlink(file) != 0 && errno != ENOENT)
		ok = False;
	wfree(file);
	file = dfaSystemFile();
	cats = dfaRead(file);
	wfree(file);
	for (i = 0; i < WMGetArrayItemCount(cats); i++) {
		DfaCategory *c = WMGetFromArray(cats, i);

		if (c->own)
			ok = dfaApply(c, c->own) && ok;
	}
	WMFreeArray(cats);
	if (!ok)
		dfaAlert(_("The default application could not be saved."));
	dfaRefreshLater();
}

static void dfaDefaults(void)
{
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Default Page"),
			 _("The categories go back to those Waymaker is installed with, and the applications of Waymaker "
			   "become the default of theirs (the others stay as they are)."),
			 _("Restore"), _("Cancel"), NULL, dfaDefaultsConfirmed, NULL), "default-apps-revert.svg");
}

/* --- the rows --- */

static void dfaPopUpChanged(WMWidget *w, void *data)
{
	DfaCategory *c = dfaFind(data);
	int k = WMGetPopUpButtonSelectedItem((WMPopUpButton *)w);

	if (c == NULL)
		return;
	if (k >= WMGetArrayItemCount(c->apps)) {
		dfaOpenOther(c);
		dfaRefreshLater();	/* the pop-up shows the program it has again */
	} else if (*(char *)WMGetFromArray(c->apps, k)) {
		dfaChoose(c, WMGetFromArray(c->apps, k));
	}
}

static void dfaAddItem(DfaCategory *c, WMDesktopEntry *e, const char *title)
{
	WMMenuItem *item = WMAddPopUpButtonItem(c->popup, title);
	WMPixmap *pix = e ? WMCreatePixmapForApplication(wp.scr, e, DFA_ITEM_ICON) : NULL;

	if (pix) {
		WMSetMenuItemPixmap(item, pix);
		WMReleasePixmap(pix);
	}
}

static WMButton *dfaSmallButton(WMBox *row, const char *icon, const char *text, const char *what, WMAction *action, int tag)
{
	WMButton *b = WMCreateButton(row, WBTMomentaryPush);
	/* painted in the ink of the theme of now, light or dark, whatever color the icon has */
	WMPixmap *pix = WMCreateSymbolicIconPixmap(wp.scr, icon, DFA_ITEM_ICON);

	if (pix) {
		WMSetButtonImage(b, pix);
		WMSetButtonImagePosition(b, WIPImageOnly);
		WMReleasePixmap(pix);
	} else {
		WMSetButtonText(b, text);
	}
	WMSetButtonTag(b, tag);
	WMSetButtonAction(b, action, NULL);
	WMSetWidgetAccessibleName(b, what);
	WMSetBalloonTextForView(what, WMWidgetView(b));
	WMSetWidgetPreferredSize(b, 28, 26);
	WMAddBoxWidget(row, b, False, False);
	return b;
}

static void dfaBuildRow(DfaCategory *c, int index)
{
	WMBox *row = WMCreateRowBox(dfa.rows);
	WMLabel *l = WMCreateLabel(row);
	WMPixmap *pix = NULL;
	WMDesktopEntry *current = dfaCurrent(c);
	WMArray *list = dfaCandidates(c);
	int i, at;

	for (i = 0; pix == NULL && c->icons && c->icons[i]; i++)
		pix = WMCreatePixmapFromIconName(wp.scr, c->icons[i], DFA_ICON);
	if (pix == NULL && (c->main || (c->types && c->types[0]))) {
		/* no icon of its own (a category the user made): its type's */
		char *icon = dfaTypeIcon(c->main ? c->main : c->types[0]);

		pix = icon ? WMCreatePixmapFromIconName(wp.scr, icon, DFA_ICON) : NULL;
		wfree(icon);
	}
	if (pix == NULL)
		pix = WMCreatePixmapFromIconName(wp.scr, "application-x-executable", DFA_ICON);
	WMSetLabelImagePosition(l, WIPImageOnly);
	if (pix) {
		WMSetLabelImage(l, pix);
		WMReleasePixmap(pix);
	}
	WMSetWidgetPreferredSize(l, DFA_ICON + 4, DFA_ICON + 4);
	WMAddBoxWidget(row, l, False, False);
	l = WMCreateLabel(row);
	WMSetLabelText(l, c->name);
	WMSetLabelWraps(l, True);
	WMSetWidgetPreferredSize(l, (unsigned)dfa.nameW, 0);
	WMAddBoxWidget(row, l, False, False);

	c->popup = WMCreatePopUpButton(row);
	c->apps = WMCreateArrayWithDestructor(16, wfree);
	if (current && WMFindInArray(list, NULL, current) == WM_NOTFOUND)
		WMInsertInArray(list, 0, current);	/* chosen with Other Application, or by another program */
	if (current == NULL) {
		dfaAddItem(c, NULL, WMGetArrayItemCount(list) ? _("None chosen") : _("None installed"));
		WMAddToArray(c->apps, wstrdup(""));
	}
	for (i = 0; i < WMGetArrayItemCount(list); i++) {
		char *title = dfaTitle(list, WMGetFromArray(list, i));

		dfaAddItem(c, WMGetFromArray(list, i), title);
		wfree(title);
		WMAddToArray(c->apps, wstrdup(WMDesktopEntryID(WMGetFromArray(list, i))));
	}
	dfaAddItem(c, NULL, _("Other Application..."));
	at = current ? WMFindInArray(list, NULL, current) : 0;
	WMSetPopUpButtonSelectedItem(c->popup, at);
	WMSetPopUpButtonAction(c->popup, dfaPopUpChanged, c->id);
	WMSetWidgetAccessibleName(c->popup, c->name);
	WMSetWidgetPreferredSize(c->popup, DFA_POPUP_W, 0);
	WMAddBoxWidget(row, c->popup, True, False);
	WMFreeArray(list);

	dfaSmallButton(row, "document-edit-symbolic", "...", _("Edit Category"), dfaEdit, index);
	if (dfaBuiltin(c->id)) {
		/* those Waymaker comes with stay: the room of the button, the rows lined up */
		l = WMCreateLabel(row);
		WMSetWidgetPreferredSize(l, 28, 26);
		WMAddBoxWidget(row, l, False, False);
	} else {
		dfaSmallButton(row, "list-remove-symbolic", "-", _("Remove Category"), dfaRemove, index);
	}
	WMMapSubwidgets(row);
	WMAddBoxWidget(dfa.rows, row, False, True);
}

static void dfaFill(void)
{
	WMFont *font;
	int i;

	if (dfa.rows) {
		WMRemoveBoxSubview(dfa.holder, WMWidgetView(dfa.rows));
		WMDestroyWidget(dfa.rows);
	}
	if (dfa.cats)
		WMFreeArray(dfa.cats);
	dfa.cats = dfaLoad();
	dfa.rows = WMCreateColumnBox(dfa.holder);
	font = WMDefaultSystemFont(wp.scr);
	dfa.nameW = 0;
	for (i = 0; i < WMGetArrayItemCount(dfa.cats); i++) {
		DfaCategory *c = WMGetFromArray(dfa.cats, i);

		dfa.nameW = WMAX(dfa.nameW, WMWidthOfString(font, c->name, -1) + 12);
	}
	dfa.nameW = WMIN(dfa.nameW, WMLettersWidth(font, DFA_NAME_LETTERS));	/* a longer one wraps */
	WMReleaseFont(font);
	for (i = 0; i < WMGetArrayItemCount(dfa.cats); i++)
		dfaBuildRow(WMGetFromArray(dfa.cats, i), i);
	WMMapSubwidgets(dfa.rows);
	WMAddBoxWidget(dfa.holder, dfa.rows, False, True);
	WMRealizeWidget(dfa.rows);
	if (dfa.placed)
		relayout();
}

static void dfaRefresh(void *data)
{
	int i;

	(void)data;
	dfa.timer = NULL;
	if (wp.current != S_DEFAULTAPPS) {
		dfa.stale = True;
		return;
	}
	for (i = 0; dfa.cats && i < WMGetArrayItemCount(dfa.cats); i++)
		if (WMIsPopUpButtonMenuVisible(((DfaCategory *)WMGetFromArray(dfa.cats, i))->popup)) {
			dfa.stale = True;	/* a list open is not taken from under the pointer: once the page shows again */
			return;
		}
	dfa.stale = False;
	if (dfa.rescan) {
		WMRescanApplications();
		dfaForgetTypes();	/* what the programs open */
		if (dfa.editShown) {
			dfaReadTypes();
			dfaShowKnown();
		}
	}
	dfa.rescan = False;
	dfaFill();
}

/* made again from the event loop: never under the widget whose action asks it, once for many changes */
static void dfaRefreshLater(void)
{
	if (dfa.timer == NULL)
		dfa.timer = WMAddTimerHandler(0, dfaRefresh, NULL);
}

/* the page shows: what changed while one of its lists was open */
static void defaultAppsShown(void)
{
	if (dfa.stale)
		dfaRefresh(NULL);
}

static Bool dfaEndsWith(const char *s, const char *end)
{
	size_t n = strlen(s), m = strlen(end);

	return n >= m && strcmp(s + n - m, end) == 0;
}

static void dfaFolderChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)what;
	if (name == NULL)
		return;
	if (data) {	/* a folder of .desktop files */
		if (!dfaEndsWith(name, ".desktop") && !dfaEndsWith(name, ".list") && !dfaEndsWith(name, ".cache"))
			return;
		dfa.rescan = True;
	} else if (!dfaEndsWith(name, "mimeapps.list") && !dfaEndsWith(name, "xdg-terminals.list") &&
		   strcmp(name, "WMDefaultApps") != 0) {
		return;
	}
	dfaRefreshLater();
}

static void dfaWatch(WXDGKind kind, const char *sub, Bool applications)
{
	WMArray *dirs = wxdgsearchpath(kind, sub);
	int i;

	for (i = 0; i < WMGetArrayItemCount(dirs) && dfa.nfolders < DFA_MAX_FOLDERS; i++) {
		struct W_FolderWatch *w = WMWatchFolder(WMGetFromArray(dirs, i), dfaFolderChanged, applications ? &dfa : NULL);

		if (w)
			dfa.folders[dfa.nfolders++] = w;
	}
	WMFreeArray(dirs);
}

static void createDefaultApps(void)
{
	WMFrame *panel = wp.panels[S_DEFAULTAPPS];
	WMBox *box, *row;
	WMButton *b;

	dfa.frame = WMCreateFrame(panel);
	WMSetFrameTitle(dfa.frame, _("Applications"));
	box = frameBox(dfa.frame, 10);
	dfa.holder = WMCreateColumnBox(box);
	WMAddBoxWidget(box, dfa.holder, False, True);
	row = WMCreateRowBox(box);
	b = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(b, _("Add Category..."));
	WMSetButtonAction(b, dfaAdd, NULL);
	WMAddBoxWidget(row, b, False, False);
	WMAddBoxSpace(row, 0, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(box, row, False, True);
	dfa.stale = True;	/* the programs looked for once the page shows: every .desktop file is read */
	if (!wp.headless && dfa.nfolders == 0) {
		dfaWatch(WXDGConfig, NULL, False);
		dfaWatch(WXDGConfig, "waymaker", False);
		dfaWatch(WXDGData, "applications", True);
	}
}

/* before the page's widgets go (another language): what points to them forgotten */
static void defaultAppsStop(void)
{
	if (dfa.timer)
		WMDeleteTimerHandler(dfa.timer);
	dfa.timer = NULL;
	dfa.rows = dfa.holder = NULL;
	dfa.placed = False;
	/* the panels are windows of their own: made again in the new language */
	if (dfa.otherWin)
		WMDestroyWidget(dfa.otherWin);
	if (dfa.otherRows)
		WMFreeArray(dfa.otherRows);
	dfa.otherRows = NULL;
	if (dfa.editWin)
		WMDestroyWidget(dfa.editWin);
	WMRemoveNotificationObserver(&dfa);
	dfaForgetTypes();
	dfa.otherWin = dfa.editWin = NULL;
	dfa.editShown = False;
}

/* a setting of the login screen asked of an administrator (pkexec wdm-config, polkit's agent): True when done */
static Bool changeLoginScreen(const char *option, const char *value, const char *missing, const char *refused)
{
	pid_t pid;
	int status = 0;

	if (wp.headless)
		return True;
	if (access(WDM_CONFIG_PROGRAM, X_OK) != 0) {
		usersAlert(_("Users"), missing);
		return False;
	}
	pid = fork();
	if (pid == 0) {
		execlp("pkexec", "pkexec", WDM_CONFIG_PROGRAM, option, value, (char *)NULL);
		_exit(127);
	}
	while (pid > 0 && waitpid(pid, &status, 0) < 0)
		;
	if (pid < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		usersAlert(_("Users"), refused);
		return False;
	}
	return True;
}

static Bool applyAutomaticLogin(const char *value)
{
	return changeLoginScreen("--autologin", isYes(value) ? "on" : "off",
				 _("The login manager (wdm) is not installed: there is no automatic login."),
				 _("The automatic login was not changed: it needs an administrator's password."));
}

static Bool applyLoginMonitor(const char *value)
{
	return changeLoginScreen("--login-monitor", value,
				 _("The login manager (wdm) is not installed: there is no login screen to change."),
				 _("The monitor of the login screen was not changed: it needs an administrator's password."));
}

/* saved when an administrator lets it, else shown as it was */
static void saveSystemLogin(const char *key, Bool (*apply)(const char *value))
{
	Option *o = optionByKey(key);

	if (o == NULL || strcmp(o->value, o->saved) == 0)
		return;
	if (apply(o->value)) {
		free(o->saved);
		o->saved = strdup(o->value);
	} else {
		setValue(o, o->saved);
		showValues(S_USERS);
	}
}

static void createPower(void)
{
	WMFrame *panel = wp.panels[S_POWER];
	size_t i;
	int k;

	memset(&pw.batName, 0, sizeof(pw.batName));
	pw.battery = pw.mode = NULL;
	pw.adapter = NULL;
	pw.nbat = 0;
	/* the lights this computer has */
	pw.bright = NULL;
	memset(pw.light, 0, sizeof(pw.light));
	for (k = 0; k < 2; k++) {
		WMLightKind kind = k == 0 ? WMLightScreen : WMLightKeyboard;
		int steps = WMLightSteps(kind);

		if (steps <= 0)
			continue;
		if (pw.bright == NULL) {
			pw.bright = WMCreateFrame(panel);
			WMSetFrameTitle(pw.bright, _("Brightness"));
		}
		pw.lightL[k] = WMCreateLabel(pw.bright);
		WMSetLabelText(pw.lightL[k], k == 0 ? _("Screen") : _("Keyboard light"));
		pw.light[k] = WMCreateSlider(pw.bright);
		pw.lightSteps[k] = k == 1 && steps <= 10 ? steps : 0;
		WMSetSliderMinValue(pw.light[k], k == 0 ? 1 : 0);
		WMSetSliderMaxValue(pw.light[k], pw.lightSteps[k] > 0 ? pw.lightSteps[k] : 100);
		WMSetSliderContinuous(pw.light[k], True);
		WMSetSliderAction(pw.light[k], lightMoved, (void *)(intptr_t)k);
		pw.lightV[k] = WMCreateLabel(pw.bright);
		WMSetLabelTextAlignment(pw.lightV[k], WARight);
	}
	if (pw.bright) {
		pwBrightBox = frameBox(pw.bright, 6);
		for (k = 0; k < 2; k++) {
			WMBox *row;

			if (pw.light[k] == NULL)
				continue;
			row = WMCreateRowBox(pwBrightBox);
			WMSetBoxSpacing(row, 10);
			WMSetLabelWraps(pw.lightL[k], True);
			WMAddBoxWidget(row, pw.lightL[k], False, True);
			WMSetWidgetPreferredSize(pw.light[k], 80, 16);
			WMAddBoxWidget(row, pw.light[k], True, False);
			WMSetWidgetPreferredSize(pw.lightV[k], SLIDER_VALUE_W, 0);
			WMAddBoxWidget(row, pw.lightV[k], False, False);
			WMAddBoxWidget(pwBrightBox, row, False, True);
		}
		pw.lightTouched = 0;
		lightRead();
	}
	if (WMHasBattery()) {
		if (pw.ps == NULL)
			pw.ps = power_supply_create(POWER_SUPPLY_DIR);
		pw.battery = WMCreateFrame(panel);
		WMSetFrameTitle(pw.battery, _("Battery"));
		for (i = 0; pw.ps && i < pw.ps->nbatteries && i < POWER_MAX_BATTERIES; i++) {
			char name[192], num[64];

			if (pw.ps->nbatteries > 1) {
				/* the model tells which one it is */
				snprintf(num, sizeof(num), _("Battery %d"), (int)i + 1);
				if (pw.ps->batteries[i].model)
					snprintf(name, sizeof(name), "%s (%s)", num, pw.ps->batteries[i].model);
				else
					snprintf(name, sizeof(name), "%s", num);
			} else
				snprintf(name, sizeof(name), "%s", _("Battery"));
			pw.batName[i] = WMCreateLabel(pw.battery);
			WMSetLabelText(pw.batName[i], name);
			pw.batBar[i] = WMCreateProgressIndicator(pw.battery);
			WMSetProgressIndicatorMinValue(pw.batBar[i], 0);
			WMSetProgressIndicatorMaxValue(pw.batBar[i], 100);
			pw.batState[i] = WMCreateLabel(pw.battery);
			pw.nbat++;
		}
		pw.adapter = WMCreateLabel(pw.battery);
		{
			WMColor *dim = WMSecondaryTextColor(wp.scr);

			WMSetLabelTextColor(pw.adapter, dim);
			WMReleaseColor(dim);
		}
		/* each battery: its name, then its bar over what it says; the charger under them */
		pwBatteryBox = frameBox(pw.battery, 6);
		for (i = 0; i < (size_t)pw.nbat; i++) {
			WMBox *row = WMCreateRowBox(pwBatteryBox), *col;

			WMSetBoxSpacing(row, 10);
			WMSetLabelWraps(pw.batName[i], True);
			WMAddBoxWidget(row, pw.batName[i], False, True);
			col = WMCreateColumnBox(row);
			WMSetBoxSpacing(col, 4);
			WMSetWidgetPreferredSize(pw.batBar[i], 80, 18);
			WMAddBoxWidget(col, pw.batBar[i], False, True);
			WMSetLabelWraps(pw.batState[i], True);
			WMSetWidgetPreferredSize(pw.batState[i], 100, 0);	/* wrapped in the room there is */
			WMAddBoxWidget(col, pw.batState[i], False, True);
			WMAddBoxWidget(row, col, True, True);
			WMAddBoxWidget(pwBatteryBox, row, False, True);
		}
		WMSetLabelWraps(pw.adapter, True);
		WMAddBoxWidget(pwBatteryBox, pw.adapter, False, True);
		powerReadBatteries();
	}
	pw.modeWanted = -1;
	if (WMHasPowerProfiles()) {
		pw.mode = WMCreateFrame(panel);
		WMSetFrameTitle(pw.mode, _("Power Mode"));
		for (k = 0; k < NMODES; k++) {
			pw.modes[k] = WMCreateButton(pw.mode, WBTRadio);
			WMSetButtonText(pw.modes[k], _(modeTitles[k]));
			WMSetButtonAction(pw.modes[k], powerModeChosen, (void *)(intptr_t)k);
			if (k > 0)
				WMGroupButtons(pw.modes[0], pw.modes[k]);
			pw.helps[k] = WMCreateLabel(pw.mode);
			WMSetLabelText(pw.helps[k], _(modeHelps[k]));
			{
				WMColor *dim = WMSecondaryTextColor(wp.scr);

				WMSetLabelTextColor(pw.helps[k], dim);
				WMReleaseColor(dim);
			}
		}
		/* each mode: its radio in the names' column, what it does beside it (wrapped) */
		pwModeBox = frameBox(pw.mode, 6);
		for (k = 0; k < NMODES; k++) {
			WMBox *row = WMCreateRowBox(pwModeBox);

			WMSetBoxSpacing(row, 10);
			WMAddBoxWidget(row, pw.modes[k], False, False);
			WMSetLabelWraps(pw.helps[k], True);
			WMSetWidgetPreferredSize(pw.helps[k], 120, 0);
			WMAddBoxWidget(row, pw.helps[k], True, True);
			WMAddBoxWidget(pwModeBox, row, False, True);
		}
		powerShowModes();
	}
	pw.created = True;
	pw.shown = False;
}

/* the battery and the mode first, the page's own frames under them */
/*
 * The frames of the page's own (the lights, the batteries, the modes) in
 * rows, their names in one column as wide as the widest; then the page's
 * options under them.
 */
static void relayoutPower(void)
{
	WMWidget *col[NMODES + POWER_MAX_BATTERIES];
	int k, n = 0;

	if (!pw.created)
		return;
	for (k = 0; k < 2; k++)
		if (pw.light[k])
			col[n++] = pw.lightL[k];
	columnWidth(col, n, 120, (unsigned)wp.pw / 2);
	/* the names' column (a radio's box before a mode) */
	n = 0;
	for (k = 0; k < NMODES && pw.mode; k++)
		col[n++] = pw.modes[k];
	for (k = 0; k < pw.nbat; k++)
		col[n++] = pw.batName[k];
	columnWidth(col, n, 170, (unsigned)wp.pw / 2);
}

/* --- Dockapps: those installed, those running, those this computer can run ---------- */

/*
 * Every dockapp of Waymaker and of the dockapps folder (WDockApps.h:
 * waymaker/dockapps of the data directories) and every other one the docks
 * keep (WMState: DockApp = YES), a row each: its icon, name and what it
 * shows, and whether it runs, can run, or why not (not installed, no
 * battery, no Bluetooth adapter). Start runs it (the Dock takes it and keeps
 * it, started again with the session); Stop ends it (its tile stays, not
 * running). What runs is read when the page shows and when the window
 * takes the focus again (started meanwhile from the Dock or a terminal);
 * each one running is then watched (a pidfd): its end shows at once.
 */
#define DOCKAPP_ROWS 48
#define DOCKAPP_ROW_H 52

typedef struct {
	char command[256];
	char program[64];
	const WMDockAppInfo *info;	/* Waymaker's, NULL: another */
	WMDockAppState state;
	const char *why;
	pid_t pid;
	int pidfd;	/* readable when it ends; -1: not watched */
	WMHandlerID ended;
	WMPixmap *icon;
} DockAppRow;

static struct {
	WMList *list;
	WMButton *start, *stop, *look;
	WMLabel *info;
	DockAppRow rows[DOCKAPP_ROWS];
	int n;
	Bool created;
	Bool shown;
} da;

static const char *daPlString(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = dict && WMIsPLDictionary(dict) ? WMGetFromPLDictionary(dict, k) : NULL;

	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static void daAdd(const char *command, const WMDockAppInfo *info)
{
	DockAppRow *r;
	const char *p, *slash;
	size_t n;
	int i;

	if (da.n >= DOCKAPP_ROWS || command == NULL || *command == 0)
		return;
	for (i = 0; i < da.n; i++)
		if ((info && da.rows[i].info == info) || strcmp(da.rows[i].command, command) == 0)
			return;
	r = &da.rows[da.n++];
	memset(r, 0, sizeof(*r));
	r->pidfd = -1;
	snprintf(r->command, sizeof(r->command), "%s", command);
	p = command;
	n = strcspn(p, " \t");
	for (slash = p; slash < command + n; slash++)
		if (*slash == '/')
			p = slash + 1;
	snprintf(r->program, sizeof(r->program), "%.*s", (int)(command + n - p), p);
	r->info = info;
}

/* the other dockapps the docks keep */
static void daAddKept(WMPropList *apps)
{
	int i, n = apps && WMIsPLArray(apps) ? WMGetPropListItemCount(apps) : 0;

	for (i = 0; i < n; i++) {
		WMPropList *app = WMGetFromPLArray(apps, i);
		const char *dockapp = daPlString(app, "DockApp"), *command = daPlString(app, "Command");

		if (dockapp == NULL || strcasecmp(dockapp, "YES") != 0)
			continue;
		if (command == NULL)
			command = daPlString(app, "Name");
		if (command && WMDockAppFind(command) == NULL)
			daAdd(command, NULL);
	}
}

static void daUnwatchAll(void);

static void daRead(void)
{
	char *path = wdefaultspathfordomain("WMState");
	WMPropList *state = path ? WMReadPropListFromFile(path) : NULL;
	int i;

	wfree(path);
	daUnwatchAll();
	for (i = 0; i < da.n; i++)
		if (da.rows[i].icon)
			WMReleasePixmap(da.rows[i].icon);
	da.n = 0;
	WMRescanDockApps();	/* one installed since */
	for (i = 0; i < WMDockAppCount(); i++) {
		const WMDockAppInfo *info = WMDockAppAt(i);

		daAdd(info->command ? info->command : info->program, info);
	}
	if (state) {
		const char *docks[] = { "Dock", "Clip" };
		size_t d;

		for (d = 0; d < 2; d++) {
			WMPropList *k = WMCreatePLString(docks[d]), *dock = WMGetFromPLDictionary(state, k), *a;

			WMReleasePropList(k);
			k = WMCreatePLString("Applications");
			a = dock && WMIsPLDictionary(dock) ? WMGetFromPLDictionary(dock, k) : NULL;
			WMReleasePropList(k);
			daAddKept(a);
		}
		WMReleasePropList(state);
	}
	for (i = 0; i < da.n; i++) {
		DockAppRow *r = &da.rows[i];

		if (r->info) {
			r->state = WMDockAppCheck(r->info, &r->why);
		} else {
			r->state = WMProgramInstalled(r->command) ? WMDockAppAvailable : WMDockAppNotInstalled;
			r->why = r->state == WMDockAppAvailable ? NULL : N_("Not installed");
		}
		r->icon = WMCreatePixmapFromIconName(wp.scr, r->info ? r->info->icon : r->program, 32);
		if (r->icon == NULL)
			r->icon = WMCreatePixmapFromIconName(wp.scr, "application-x-executable", 32);
	}
}

static void daUnwatch(DockAppRow *r)
{
	if (r->ended) {
		WMDeleteInputHandler(r->ended);
		r->ended = NULL;
	}
	if (r->pidfd >= 0)
		close(r->pidfd);
	r->pidfd = -1;
}

static void daUnwatchAll(void)
{
	int i;

	for (i = 0; i < da.n; i++)
		daUnwatch(&da.rows[i]);
}

static void daUpdateButtons(void);
static void daWatch(DockAppRow *r);

#ifdef SYS_pidfd_open
/* a dockapp running ended: shown stopped, or running still when another of it runs */
static void daEnded(int fd, int mask, void *data)
{
	int i;

	(void)mask;
	(void)data;
	for (i = 0; i < da.n; i++) {
		DockAppRow *r = &da.rows[i];

		if (r->pidfd != fd)
			continue;
		daUnwatch(r);
		r->pid = WMProgramRunning(r->program);
		daWatch(r);
		WMRedisplayWidget(da.list);
		daUpdateButtons();
		return;
	}
}
#endif

/* its end told by the kernel (a pidfd); where there is none it is seen at the next focus or showing */
static void daWatch(DockAppRow *r)
{
	if (r->pid == 0 || r->pidfd >= 0)
		return;
#ifdef SYS_pidfd_open
	r->pidfd = (int)syscall(SYS_pidfd_open, r->pid, 0);
	if (r->pidfd >= 0) {
		fcntl(r->pidfd, F_SETFD, FD_CLOEXEC);
		r->ended = WMAddInputHandler(r->pidfd, WIReadMask, daEnded, NULL);
	}
#endif
}

/* which run now, each watched */
static Bool daRunning(void)
{
	Bool changed = False;
	int i;

	for (i = 0; i < da.n; i++) {
		DockAppRow *r = &da.rows[i];
		pid_t pid = wp.headless ? 0 : WMProgramRunning(r->program);

		changed = changed || (pid != 0) != (r->pid != 0);
		if (pid != r->pid)
			daUnwatch(r);
		r->pid = pid;
		daWatch(r);
	}
	return changed;
}

static DockAppRow *daSelected(void)
{
	int row = da.list ? WMGetListSelectedItemRow(da.list) : -1;

	return row >= 0 && row < da.n ? &da.rows[row] : NULL;
}

static void daUpdateButtons(void)
{
	DockAppRow *r = daSelected();
	char text[300];

	WMSetButtonEnabled(da.start, r && r->pid == 0 && r->state == WMDockAppAvailable);
	WMSetButtonEnabled(da.stop, r && r->pid != 0);
	WMSetButtonEnabled(da.look, r && r->info && r->info->domain && r->info->looks);
	if (r == NULL)
		snprintf(text, sizeof(text), "%s", _("Choose a dockapp to start or stop it. "
						     "A dockapp started goes into the Dock and comes back with the session."));
	else if (r->pid)
		snprintf(text, sizeof(text), _("%s is running. Stop ends it; its tile stays in the Dock."), r->program);
	else if (r->state == WMDockAppAvailable)
		snprintf(text, sizeof(text), _("%s can run on this computer: Start puts it in the Dock."), r->program);
	else
		snprintf(text, sizeof(text), _("%s cannot run here: %s."), r->program, r->why ? _(r->why) : "");
	WMSetLabelText(da.info, text);
}

/* the list again, the dock app chosen kept (known by its command) */
static void daFill(void)
{
	int i;

	WMBeginListUpdate(da.list);
	WMClearList(da.list);
	for (i = 0; i < da.n; i++) {
		const WMDockAppInfo *info = da.rows[i].info;
		const char *name = info ? info->external ? info->title : _(info->title) : da.rows[i].program;

		WMSetListItemKey(WMAddListItem(da.list, name), da.rows[i].command);
	}
	WMEndListUpdate(da.list);
	daUpdateButtons();
}

/*
 * A row: the icon, the name over what it shows (cut with an ellipsis when
 * narrow), both in the middle of the row's height; at the right a dot, lit in
 * the accent when it runs, and its state.
 */
static void drawDockAppRow(WMList *list, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(list);
	int x = rect->pos.x, y = rect->pos.y, w = (int)rect->size.width, h = (int)rect->size.height;
	Bool lit = (state & WLDSSelected) != 0;
	DockAppRow *r = index >= 0 && index < da.n ? &da.rows[index] : NULL;
	/* the row's background and selection are the list's */
	WMColor *ink = WMListItemTextColor(scr, state & WLDSSelected);
	WMColor *dim = lit ? WMRetainColor(ink) : WMSecondaryTextColor(scr);
	WMFont *bold = WMBoldSystemFontOfSize(scr, 13), *small = WMSystemFontOfSize(scr, 11);
	const char *status;
	int sw, tx = x + 56, bh = (int)WMFontHeight(bold), sh = (int)WMFontHeight(small);
	int ty = y + (h - bh - sh - 2) / 2, right, room;

	if (r) {
		Bool runs = r->pid != 0, can = r->state == WMDockAppAvailable;
		char line[300];

		if (r->icon)
			WMPaintPixmap(p, r->icon, x + 14, y + (h - 32) / 2);
		status = runs ? _("Running") : can ? _("Not running") :
			 r->state == WMDockAppNotInstalled ? _("Not installed") : _("Cannot run here");
		sw = WMWidthOfString(small, status, -1);
		right = x + w - 12 - sw;
		WMPaintString(p, small, runs ? ink : dim, right, y + (h - sh) / 2, status, -1);
		{
			WMColor *dot = runs && !lit ? WMAccentColor(scr) : WMRetainColor(dim);
			double cx = right - 9, cy = y + h / 2.0;

			if (runs || can)
				WMPaintCapsule(p, dot, cx, cy, cx, cy, runs ? 3.5 : 2.5);
			WMReleaseColor(dot);
		}
		room = right - 24 - tx;
		WMPainterPushClip(p, tx, y, (unsigned)(room > 1 ? room : 1), (unsigned)h);
		tryFitted(p, bold, can || runs ? ink : dim, tx, ty, room, text ? text : "");
		if (r->info)
			snprintf(line, sizeof(line), "%s", r->info->external ? r->info->description : _(r->info->description));
		else
			snprintf(line, sizeof(line), _("A dockapp kept in the docks (%s)"), r->command);
		tryFitted(p, small, dim, tx, ty + bh + 2, room, line);
		WMPainterPopClip(p);
	}
	WMReleaseFont(bold);
	WMReleaseFont(small);
	WMReleaseColor(ink);
	WMReleaseColor(dim);
}

/* the window took the focus again: one may have started or ended meanwhile (the Dock, a terminal) */
static void daFocused(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type != FocusIn || !da.created || !da.shown)
		return;
	if (daRunning())
		WMRedisplayWidget(da.list);
	daUpdateButtons();
}

static void daSelectedRow(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	daUpdateButtons();
}

/*
 * Its own process, not ours: it outlives WPrefs (the compositor takes it
 * into the Dock). The child between tells the pid it started: shown running
 * at once, and watched for its end.
 */
static void daStart(WMWidget *w, void *data)
{
	DockAppRow *r = daSelected();
	char command[300];
	pid_t pid, started = 0;
	int fds[2];

	(void)w;
	(void)data;
	if (r == NULL || r->pid || r->state != WMDockAppAvailable || pipe(fds) != 0)
		return;
	snprintf(command, sizeof(command), "exec %s", r->command);	/* the shell becomes it: its pid is the dockapp's */
	pid = fork();
	if (pid == 0) {
		pid_t child;

		close(fds[0]);
		setsid();
		child = fork();
		if (child == 0) {
			close(fds[1]);
			execl("/bin/sh", "/bin/sh", "-c", command, (char *)NULL);
			_exit(127);
		}
		if (child > 0 && write(fds[1], &child, sizeof(child)) != (ssize_t)sizeof(child))
			_exit(1);
		_exit(0);
	}
	close(fds[1]);
	if (pid > 0) {
		if (read(fds[0], &started, sizeof(started)) != (ssize_t)sizeof(started))
			started = 0;
		waitpid(pid, NULL, 0);
	}
	close(fds[0]);
	if (started > 0) {
		daUnwatch(r);
		r->pid = started;
		daWatch(r);
	}
	WMRedisplayWidget(da.list);
	daUpdateButtons();
}

/* asked to end: its end, told by its pidfd, shows it stopped */
static void daStop(WMWidget *w, void *data)
{
	DockAppRow *r = daSelected();

	(void)w;
	(void)data;
	if (r == NULL || r->pid == 0)
		return;
	kill(r->pid, SIGTERM);
	if (r->pidfd < 0 && kill(r->pid, 0) != 0) {
		/* not watched: shown stopped when already gone */
		r->pid = 0;
		WMRedisplayWidget(da.list);
		daUpdateButtons();
	}
}

static void dockAppsShown(Bool shown)
{
	static Bool focusWatched;

	if (!da.created)
		return;
	da.shown = shown;
	if (!shown) {
		daUnwatchAll();	/* read again when it shows */
		return;
	}
	if (!focusWatched && !wp.headless) {
		WMCreateEventHandler(WMWidgetView(wp.win), FocusChangeMask, daFocused, NULL);
		focusWatched = True;
	}
	daRead();	/* installed since, or a dock changed */
	daRunning();
	daFill();
}

/* WMState written (a dockapp put in a dock or taken out): the rows read again while the page shows */
static void dockAppsStateChanged(const char *name)
{
	if (!da.created || !da.shown || name == NULL || strcmp(name, "WMState") != 0)
		return;
	daRead();
	daRunning();
	daFill();
}

static void dockAppsStop(void)
{
	dockAppsShown(False);
	da.created = False;
	da.list = NULL;
}

/* --- Dockapps › Appearance: the look of a dockapp, as a watch's faces (WDockLook.h) ------------
 *
 * A window of its own beside the page (Appearance... of the page, the
 * Dock's menu of the dockapp: WPrefs dockapps wayclock): its faces (wayclock's
 * dials, the date), the palettes, colors of one's own and the styles of the
 * digits, each a card to click, a tab each under the dockapp shown large.
 * Every card is the dockapp itself as the Dock shows it: the dockapp draws
 * them, on no display (WMDOCKAPP_RENDER of WDockApp.h), in the background
 * while the window goes on. Each choice is
 * saved at once in the dockapp's domain: the dockapp follows its file and
 * shows it in the Dock as it is chosen.
 */
#define LOOK_CARD 72
#define LOOK_GAP 16
#define LOOK_TITLE_H 36	/* two lines of a name */
#define LOOK_PER_ROW 6	/* cards a row at first: the window as wide; wider, more a row */
#define LOOK_PREVIEW 128
#define LOOK_GALLERIES 3	/* the faces, the palettes, the digits */
#define LOOK_MAX_CARDS 16

typedef struct {
	unsigned width, height;
	uint32_t *pixels;	/* premultiplied ARGB, as the dockapp drew it; NULL: not yet */
} LookPicture;

static struct {
	WMWindow *win;
	const WMDockAppInfo *info;
	WMUserDefaults *db;
	WMDockLook look;
	int face;	/* the face kept, its index in info->faces */
	uint32_t own[3];	/* the user's own colors: lit, background, second */
	WMWidget *preview, *gallery[LOOK_GALLERIES];
	WMColorWell *wells[3];
	/* the pictures the dockapp drew: the preview, then the cards of each gallery */
	LookPicture shown, cards[LOOK_GALLERIES][LOOK_MAX_CARDS];
	char dir[256];	/* where it draws them */
	pid_t pid;	/* drawing them, 0: not */
	int fd;
	WMHandlerID input;
	Bool again;	/* chosen again while it drew: drawn again after */
	double scale;	/* device pixels per unit of the painters: the pictures drawn as large */
	WMTabView *tabs;	/* a tab a gallery: the faces, the colors, the digits */
	WMScrollView *scroll[LOOK_GALLERIES];	/* the cards of each tab scroll in it */
	WMFrame *page[LOOK_GALLERIES];
	WMBox *column[LOOK_GALLERIES];
	int perRow[LOOK_GALLERIES];	/* cards a row: as many as the width takes */
	Bool laying;
} lk = { .fd = -1, .scale = 1 };

static uint32_t lkArgb(WMColor *c)
{
	return 0xff000000u | (uint32_t)(WMRedComponentOfColor(c) >> 8) << 16 |
	       (uint32_t)(WMGreenComponentOfColor(c) >> 8) << 8 | (uint32_t)(WMBlueComponentOfColor(c) >> 8);
}

static WMColor *lkColor(uint32_t argb)
{
	return WMCreateRGBColor(wp.scr, (unsigned short)((argb >> 16 & 0xff) * 257), (unsigned short)((argb >> 8 & 0xff) * 257),
				(unsigned short)((argb & 0xff) * 257), True);
}

static int lkCards(int gallery)
{
	if (gallery == 0)
		return lk.info && lk.info->faceKey && lk.info->faces ? WMIN(lk.info->nfaces, LOOK_MAX_CARDS) : 0;
	if (gallery == 1)
		return lk.info && (lk.info->looks & WMDockLookColors) ? WMDockPaletteCount() + 1 : 0;
	return lk.info && (lk.info->looks & WMDockLookDigits) ? WMDockDigitsCount : 0;
}

/* the look and face of card i of a gallery: a face, a palette (the last the user's own), a style of digits */
static void lkCardLook(int gallery, int i, WMDockLook *out, int *face, const char **title)
{
	*out = lk.look;
	*face = lk.face;
	if (gallery == 0) {
		*face = i;
		*title = _(lk.info->faces[i].title);
	} else if (gallery == 1) {
		out->palette = i < WMDockPaletteCount() ? i : WMDockPaletteCustom;
		if (i < WMDockPaletteCount())
			WMGetDockPalette(wp.scr, i, &out->colors);
		else
			WMMakeDockPalette(lk.own[0], lk.own[1], lk.own[2], &out->colors);
		*title = _(WMDockPaletteTitle(out->palette));
		if (WMDockPaletteIsTheme(out->palette) && !WMDockPaletteIsTheme(lk.look.palette) &&
		    out->digits == WMDockDigitsSegments && (lk.info->looks & WMDockLookDigits))
			out->digits = WMDockDigitsText;	/* the theme's colors with its font (the digits below can change it) */
	} else {
		out->digits = (WMDockDigits)i;
		*title = _(WMDockDigitsTitle(out->digits));
	}
}

static Bool lkChosen(int gallery, int i)
{
	if (gallery == 0)
		return lk.face == i;
	if (gallery == 1)
		return lk.look.palette == (i < WMDockPaletteCount() ? i : WMDockPaletteCustom);
	return (int)lk.look.digits == i;
}

/* --- the pictures, drawn by the dockapp ---------------------------------------------------- */

static void lkForget(LookPicture *pic)
{
	free(pic->pixels);
	pic->pixels = NULL;
}

static void lkForgetAll(void)
{
	int g, i;

	lkForget(&lk.shown);
	for (g = 0; g < LOOK_GALLERIES; g++)
		for (i = 0; i < LOOK_MAX_CARDS; i++)
			lkForget(&lk.cards[g][i]);
}

static Bool lkLoad(int n, LookPicture *pic)
{
	char path[300];
	unsigned w, h;
	uint32_t *px;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%d.argb", lk.dir, n);
	f = fopen(path, "rb");
	if (f == NULL)
		return False;
	if (fscanf(f, "%u %u", &w, &h) != 2 || fgetc(f) != '\n' || w == 0 || h == 0 || w > 1024 || h > 1024 ||
	    (px = malloc((size_t)w * h * sizeof(uint32_t))) == NULL) {
		fclose(f);
		unlink(path);
		return False;
	}
	if (fread(px, sizeof(uint32_t), (size_t)w * h, f) != (size_t)w * h) {
		free(px);
		px = NULL;
	}
	fclose(f);
	unlink(path);
	if (px == NULL)
		return False;
	lkForget(pic);
	pic->width = w;
	pic->height = h;
	pic->pixels = px;
	return True;
}

static void lkRedisplay(void)
{
	int g;

	if (lk.win == NULL)
		return;
	WMRedisplayWidget(lk.preview);
	for (g = 0; g < LOOK_GALLERIES; g++)
		if (lk.gallery[g])
			WMRedisplayWidget(lk.gallery[g]);
}

static void lkRender(void);

/* the dockapp said done (or ended): its pictures read */
static void lkRendered(int fd, int mask, void *data)
{
	char buf[256];
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	int g, i, k = 0;

	(void)mask;
	(void)data;
	if (n > 0) {
		buf[n] = 0;
		if (strstr(buf, "done") == NULL)
			return;
	}
	WMDeleteInputHandler(lk.input);
	lk.input = NULL;
	close(lk.fd);
	lk.fd = -1;
	waitpid(lk.pid, NULL, 0);
	lk.pid = 0;
	lkLoad(k++, &lk.shown);
	for (g = 0; g < LOOK_GALLERIES; g++)
		for (i = 0; i < lkCards(g); i++)
			lkLoad(k++, &lk.cards[g][i]);
	lkRedisplay();
	if (lk.again) {
		lk.again = False;
		lkRender();
	}
}

/* a line of the file the dockapp reads: the size, its look and face */
static void lkLine(FILE *f, unsigned size, const WMDockLook *look, int face)
{
	fprintf(f, "%u;Palette=%s;Digits=%s", size, WMDockPaletteName(look->palette), WMDockDigitsName(look->digits));
	fprintf(f, ";LitColor=#%06x;BackColor=#%06x;AccentColor=#%06x", (unsigned)(look->colors.lit & 0xffffff),
		(unsigned)(look->colors.back & 0xffffff), (unsigned)(look->colors.accent & 0xffffff));
	if (lk.info->faceKey && lk.info->faces && face >= 0 && face < lk.info->nfaces)
		fprintf(f, ";%s=%s", lk.info->faceKey, lk.info->faces[face].name);
	fputc('\n', f);
}

/* the dockapp draws the preview and every card, in the background */
static void lkRender(void)
{
	const char *command = lk.info->command ? lk.info->command : lk.info->program;
	unsigned card = (unsigned)(LOOK_CARD * lk.scale + 0.5), big = (unsigned)(LOOK_PREVIEW * lk.scale + 0.5);
	char path[300];
	int fds[2], g, i;
	FILE *f;

	if (lk.pid > 0) {
		lk.again = True;
		return;
	}
	if (lk.dir[0] == 0) {
		const char *run = getenv("XDG_RUNTIME_DIR");

		snprintf(lk.dir, sizeof(lk.dir), "%s/wprefs-look-XXXXXX", run && *run ? run : "/tmp");
		if (mkdtemp(lk.dir) == NULL) {
			lk.dir[0] = 0;
			return;
		}
	}
	snprintf(path, sizeof(path), "%s/looks", lk.dir);
	if ((f = fopen(path, "w")) == NULL)
		return;
	lkLine(f, big, &lk.look, lk.face);
	for (g = 0; g < LOOK_GALLERIES; g++)
		for (i = 0; i < lkCards(g); i++) {
			WMDockLook look;
			const char *title;
			int face;

			lkCardLook(g, i, &look, &face, &title);
			lkLine(f, card, &look, face);
		}
	fclose(f);
	if (pipe(fds) != 0)
		return;
	lk.pid = fork();
	if (lk.pid == 0) {
		dup2(fds[1], 1);
		close(fds[0]);
		close(fds[1]);
		setenv("WMDOCKAPP_RENDER", lk.dir, 1);
		if (lk.info->command)	/* a dockapp of the folder: its Exec, which may have arguments */
			execl("/bin/sh", "/bin/sh", "-c", command, (char *)NULL);
		else
			execlp(command, command, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	if (lk.pid < 0) {
		lk.pid = 0;
		close(fds[0]);
		return;
	}
	lk.fd = fds[0];
	fcntl(lk.fd, F_SETFD, FD_CLOEXEC);
	lk.input = WMAddInputHandler(lk.fd, WIReadMask, lkRendered, NULL);
}

static void lkRemoveDir(void)
{
	char path[300];

	if (lk.dir[0] == 0)
		return;
	snprintf(path, sizeof(path), "%s/looks", lk.dir);
	unlink(path);
	rmdir(lk.dir);
	lk.dir[0] = 0;
}

/* the picture, or while the dockapp draws it a sample of the look */
static void lkPaintPicture(WMPainter *p, const LookPicture *pic, const WMDockLook *look, int x, int y, unsigned size)
{
	double scale = WMPainterDeviceScale(p);

	if (scale > 0 && fabs(scale - lk.scale) > 0.01) {
		lk.scale = scale;	/* another output: drawn again as sharp */
		lkRender();
	}
	if (pic->pixels) {
		WMPaintScaledARGB(p, pic->pixels, pic->width, pic->height, pic->width, x, y, size, size);
	} else {
		unsigned cw = (unsigned)(size * (scale > 0 ? scale : 1) + 0.5);
		Canvas *cv = canvas_create(cw, cw);

		if (cv == NULL)
			return;
		canvas_set_scale(cv, scale > 0 ? scale : 1, 0, 0);
		WMDrawDockLookSample(cv, wp.scr, look, "");
		WMPaintScaledARGB(p, cv->pixels, cw, cw, cw, x, y, size, size);
		canvas_destroy(cv);
	}
}

/* --- the window ---------------------------------------------------------------------------- */

/* the cards of a row as wide as they are, the ring round them included */
static int lkRowWidth(int per)
{
	return per * LOOK_CARD + (per - 1) * LOOK_GAP + 8;
}

static unsigned lkGalleryHeight(int gallery)
{
	int per = WMAX(1, lk.perRow[gallery]), rows = (lkCards(gallery) + per - 1) / per;

	return (unsigned)(rows * (LOOK_CARD + LOOK_TITLE_H + 10) + 4);
}

/* the cards of a gallery in the middle of its width, row after row */
static void lkCardRect(int gallery, int i, int *x, int *y)
{
	int per = WMAX(1, lk.perRow[gallery]);
	int width = lk.gallery[gallery] ? (int)WMWidgetWidth(lk.gallery[gallery]) : 0;
	int left = WMAX(0, (width - lkRowWidth(per)) / 2);

	*x = left + 4 + (i % per) * (LOOK_CARD + LOOK_GAP);
	*y = 4 + (i / per) * (LOOK_CARD + LOOK_TITLE_H + 10);
}

static void lkPaintGallery(WMView *view, WMPainter *p, void *data)
{
	int gallery = (int)(intptr_t)data, i;
	WMFont *font = WMSystemFontOfSize(wp.scr, 12), *bold = WMBoldSystemFontOfSize(wp.scr, 12);
	WMColor *ink = WMTextColor(wp.scr), *dim = WMSecondaryTextColor(wp.scr), *ring = WMAccentColor(wp.scr);

	(void)view;
	for (i = 0; i < lkCards(gallery); i++) {
		WMDockLook look;
		const char *title;
		int x, y, tw, face;
		Bool chosen = lkChosen(gallery, i);
		WMFont *f = chosen ? bold : font;

		lkCardLook(gallery, i, &look, &face, &title);
		lkCardRect(gallery, i, &x, &y);
		if (chosen) {
			/* a ring round the one chosen, a gap from it */
			WMPaintFillRect(p, ring, x - 4, y - 4, LOOK_CARD + 8, 3);
			WMPaintFillRect(p, ring, x - 4, y + LOOK_CARD + 1, LOOK_CARD + 8, 3);
			WMPaintFillRect(p, ring, x - 4, y - 1, 3, LOOK_CARD + 2);
			WMPaintFillRect(p, ring, x + LOOK_CARD + 1, y - 1, 3, LOOK_CARD + 2);
		}
		lkPaintPicture(p, &lk.cards[gallery][i], &look, x, y, LOOK_CARD);
		WMPainterPushClip(p, x - LOOK_GAP / 2, y + LOOK_CARD, LOOK_CARD + LOOK_GAP, LOOK_TITLE_H + 6);
		tw = WMWidthOfString(f, title, -1);
		if (tw <= LOOK_CARD + LOOK_GAP - 4 || strchr(title, ' ') == NULL) {
			WMPaintString(p, f, chosen ? ink : dim, x + (LOOK_CARD - tw) / 2, y + LOOK_CARD + 7, title, -1);
		} else {
			/* too wide: two lines, broken at the space nearest the middle */
			const char *best = NULL, *s;
			int len = (int)strlen(title), lh = (int)WMFontHeight(f);

			for (s = title; (s = strchr(s, ' ')) != NULL; s++)
				if (best == NULL || abs((int)(s - title) * 2 - len) < abs((int)(best - title) * 2 - len))
					best = s;
			tw = WMWidthOfString(f, title, (int)(best - title));
			WMPaintString(p, f, chosen ? ink : dim, x + (LOOK_CARD - tw) / 2, y + LOOK_CARD + 6, title,
				      (int)(best - title));
			tw = WMWidthOfString(f, best + 1, -1);
			WMPaintString(p, f, chosen ? ink : dim, x + (LOOK_CARD - tw) / 2, y + LOOK_CARD + 6 + lh, best + 1, -1);
		}
		WMPainterPopClip(p);
	}
	WMReleaseFont(font);
	WMReleaseFont(bold);
	WMReleaseColor(ink);
	WMReleaseColor(dim);
	WMReleaseColor(ring);
}

static void lkPaintPreview(WMView *view, WMPainter *p, void *data)
{
	(void)view;
	(void)data;
	lkPaintPicture(p, &lk.shown, &lk.look, 0, 0, LOOK_PREVIEW);
}

/* what was chosen kept in the dockapp's domain, as it is on disk (its clicks change it too) */
static void lkSave(void)
{
	if (lk.db == NULL)
		return;
	WMWriteDockLook(lk.db, &lk.look);
	if (lk.info->faceKey && lk.info->faces && lk.face >= 0 && lk.face < lk.info->nfaces)
		WMSetUDStringForKey(lk.db, lk.info->faces[lk.face].name, lk.info->faceKey);
	WMSaveUserDefaults(lk.db);
}

static void lkChose(void)
{
	lkSave();
	lkRedisplay();	/* the ring at once */
	lkRender();	/* the cards in what was chosen: the others drawn again */
}

static void lkGalleryClicked(WMEvent *ev, void *data)
{
	int gallery = (int)(intptr_t)data, i;

	if (ev->type != ButtonPress || ev->button != 1)
		return;
	for (i = 0; i < lkCards(gallery); i++) {
		WMDockLook look;
		const char *title;
		int x, y, face;

		lkCardRect(gallery, i, &x, &y);
		if (ev->x < x - 4 || ev->x > x + LOOK_CARD + 4 || ev->y < y - 4 || ev->y > y + LOOK_CARD + LOOK_TITLE_H)
			continue;
		lkCardLook(gallery, i, &look, &face, &title);
		if (lk.db)
			WMSynchronizeUserDefaults(lk.db);
		lk.look = look;
		lk.face = face;
		lkChose();
		return;
	}
}

/* a color of one's own: the palette becomes the user's */
static void lkWellChanged(WMWidget *w, void *data)
{
	int i;

	(void)w;
	(void)data;
	for (i = 0; i < 3; i++)
		if (WMGetColorWellColor(lk.wells[i]))
			lk.own[i] = lkArgb(WMGetColorWellColor(lk.wells[i]));
	if (lk.db)
		WMSynchronizeUserDefaults(lk.db);
	lk.look.palette = WMDockPaletteCustom;
	WMMakeDockPalette(lk.own[0], lk.own[1], lk.own[2], &lk.look.colors);
	lkChose();
}

/* the face kept, the first when none or one unknown */
static int lkFaceIndex(void)
{
	char *name = lk.db && lk.info->faceKey ? WMGetUDStringForKey(lk.db, lk.info->faceKey) : NULL;
	int i;

	for (i = 0; name && lk.info->faces && i < lk.info->nfaces; i++)
		if (strcmp(name, lk.info->faces[i].name) == 0)
			return i;
	return 0;
}

static void lkWells(void)
{
	int i;

	for (i = 0; i < 3 && lk.wells[i]; i++) {
		WMColor *c = lkColor(lk.own[i]);

		WMSetColorWellColor(lk.wells[i], c);
		WMReleaseColor(c);
	}
}

/* as it came: the cyan display in segments, the first face */
static void lkDefault(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (lk.db == NULL)
		return;
	WMSynchronizeUserDefaults(lk.db);
	WMDefaultDockLook(&lk.look);
	lk.face = 0;
	WMRemoveUDObjectForKey(lk.db, "Palette");
	WMRemoveUDObjectForKey(lk.db, "Digits");
	WMRemoveUDObjectForKey(lk.db, "LitColor");
	WMRemoveUDObjectForKey(lk.db, "BackColor");
	WMRemoveUDObjectForKey(lk.db, "AccentColor");
	if (lk.info->faceKey)
		WMRemoveUDObjectForKey(lk.db, lk.info->faceKey);
	WMSaveUserDefaults(lk.db);
	lkRedisplay();
	lkRender();
}

static void lkClose(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (lk.win)
		WMUnmapWidget(lk.win);
}

/* WPrefs ends: the folder the pictures were drawn in goes */
static void lkEnd(void)
{
	if (lk.pid > 0) {
		kill(lk.pid, SIGTERM);
		waitpid(lk.pid, NULL, 0);
	}
	lkRemoveDir();
}

static void lkHeading(WMBox *box, const char *text)
{
	WMLabel *l = WMCreateLabel(box);
	WMFont *bold = WMBoldSystemFontOfSize(wp.scr, 13);

	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, WACenter);	/* over the cards, in the middle as they are */
	if (bold) {
		WMSetLabelFont(l, bold);
		WMReleaseFont(bold);
	}
	WMAddBoxWidget(box, l, False, True);
}

/* a tab of cards: its gallery in a column that scrolls, under the tabs */
static WMBox *lkGallery(int gallery, const char *title)
{
	WMWidget *area;
	WMBox *box;

	if (lkCards(gallery) == 0)
		return NULL;
	lk.scroll[gallery] = WMCreateScrollView(lk.tabs);
	WMSetScrollViewRelief(lk.scroll[gallery], WRFlat);
	WMSetScrollViewHasVerticalScroller(lk.scroll[gallery], True);
	WMSetScrollViewHasHorizontalScroller(lk.scroll[gallery], False);	/* the rows as wide as it is */
	lk.page[gallery] = WMCreateFrame(lk.win);
	WMSetFrameRelief(lk.page[gallery], WRFlat);
	lk.column[gallery] = box = WMCreateColumnBox(lk.page[gallery]);
	WMSetViewExpandsToParent(WMWidgetView(box), WMDefaultMargin, WMDefaultMargin, WMDefaultMargin, WMDefaultMargin);
	WMMapWidget(box);
	area = WMCreateDrawingArea(box);
	lk.perRow[gallery] = WMIN(LOOK_PER_ROW, lkCards(gallery));
	WMSetWidgetPreferredSize(area, (unsigned)lkRowWidth(lk.perRow[gallery]), lkGalleryHeight(gallery));
	WMSetViewPaintProc(WMWidgetView(area), lkPaintGallery, (void *)(intptr_t)gallery);
	WMCreateEventHandler(WMWidgetView(area), ButtonPressMask, lkGalleryClicked, (void *)(intptr_t)gallery);
	WMAddBoxWidget(box, area, False, True);
	lk.gallery[gallery] = area;
	WMSetScrollViewContentView(lk.scroll[gallery], WMWidgetView(lk.page[gallery]));
	WMMapWidget(lk.page[gallery]);
	WMAddTabViewItemWithView(lk.tabs, WMWidgetView(lk.scroll[gallery]), gallery, title);
	WMSetViewNotifySizeChanges(WMWidgetView(lk.scroll[gallery]), True);
	return box;
}

/* a tab laid out at the width shown: as many cards a row as it takes, in the middle; the rest scrolls */
static void lkLayoutGallery(int gallery)
{
	WMRect visible;
	WMSize need;
	int m = WMDefaultMargin, colW, colH, per;

	if (lk.scroll[gallery] == NULL)
		return;
	visible = WMGetScrollViewVisibleRect(lk.scroll[gallery]);
	colW = (int)visible.size.width - 2 * m;
	per = (colW - 8 + LOOK_GAP) / (LOOK_CARD + LOOK_GAP);
	per = WMAX(1, WMIN(per, lkCards(gallery)));
	if (per != lk.perRow[gallery]) {
		lk.perRow[gallery] = per;
		WMSetWidgetPreferredSize(lk.gallery[gallery], (unsigned)lkRowWidth(per), lkGalleryHeight(gallery));
	}
	need = WMGetWidgetPreferredSize(lk.column[gallery]);
	colW = WMAX(colW, (int)need.width);
	colH = WMAX((int)WMGetWidgetHeightForWidth(lk.column[gallery], (unsigned)colW), (int)need.height);
	WMResizeWidget(lk.page[gallery], (unsigned)(colW + 2 * m), (unsigned)(colH + 2 * m));
	WMRelayoutBox(lk.column[gallery]);
}

static void lkLayoutPage(void)
{
	int g;

	if (lk.tabs == NULL || lk.laying)
		return;
	lk.laying = True;
	for (g = 0; g < LOOK_GALLERIES; g++)
		lkLayoutGallery(g);
	lkRedisplay();
	lk.laying = False;
}

static void lkScrollResized(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	lkLayoutPage();
}

/* the window of the dockapp's look, made for it (another dockapp: made again) */
static void lookOpen(const WMDockAppInfo *info)
{
	static const char *const wellNames[3] = { N_("Lit"), N_("Background"), N_("Second") };
	static Bool ending;
	WMBox *box, *row, *col, *outer, *bottom;
	WMLabel *l;
	WMButton *b;
	char *path, text[200];
	int i, g;

	if (info == NULL || info->domain == NULL || info->looks == 0)
		return;
	if (!ending) {
		atexit(lkEnd);
		ending = True;
	}
	if (lk.win && lk.info == info) {
		WMMapWidget(lk.win);
		WMRaiseWidget(lk.win);
		return;
	}
	if (lk.win) {
		WMRemoveNotificationObserver(&lk);
		WMDestroyWidget(lk.win);
		lk.win = NULL;
	}
	if (lk.pid > 0) {
		/* drawing another dockapp's: its pictures are not wanted */
		WMDeleteInputHandler(lk.input);
		close(lk.fd);
		kill(lk.pid, SIGTERM);
		waitpid(lk.pid, NULL, 0);
		lk.pid = 0;
		lk.fd = -1;
	}
	lkForgetAll();
	memset(lk.gallery, 0, sizeof(lk.gallery));
	memset(lk.wells, 0, sizeof(lk.wells));
	memset(lk.scroll, 0, sizeof(lk.scroll));
	memset(lk.page, 0, sizeof(lk.page));
	memset(lk.column, 0, sizeof(lk.column));
	lk.tabs = NULL;
	lk.again = False;
	lk.info = info;
	path = wdefaultspathfordomain(info->domain);
	lk.db = path ? WMGetDefaultsFromPath(path) : NULL;
	wfree(path);
	if (lk.db)
		WMSynchronizeUserDefaults(lk.db);
	WMReadDockLook(wp.scr, lk.db, &lk.look);
	lk.face = lkFaceIndex();
	lk.own[0] = lk.look.colors.lit;
	lk.own[1] = lk.look.colors.back;
	lk.own[2] = lk.look.colors.accent;

	lk.win = WMCreateWindowWithStyle(wp.scr, "dockapplook",
					 WMTitledWindowMask | WMClosableWindowMask | WMResizableWindowMask);
	snprintf(text, sizeof(text), _("Appearance of %s"), info->external ? info->title : _(info->title));
	WMSetWindowTitle(lk.win, text);
	WMSetWindowCloseAction(lk.win, lkClose, NULL);

	/* above, still: the dockapp as the Dock shows it; under it a tab a gallery; Default and Close at the bottom */
	outer = WMCreateColumnBox(lk.win);
	WMSetBoxSpacing(outer, 0);
	WMSetWindowLayout(lk.win, outer);

	row = WMCreateRowBox(outer);
	WMSetBoxBorderWidth(row, WMDefaultMargin);
	WMSetBoxSpacing(row, 16);
	lk.preview = WMCreateDrawingArea(row);
	WMSetWidgetPreferredSize(lk.preview, LOOK_PREVIEW, LOOK_PREVIEW);
	WMSetViewPaintProc(WMWidgetView(lk.preview), lkPaintPreview, NULL);
	WMAddBoxWidget(row, lk.preview, False, False);
	col = WMCreateColumnBox(row);
	l = WMCreateLabel(col);
	{
		WMFont *big = WMBoldSystemFontOfSize(wp.scr, 18);

		if (big) {
			WMSetLabelFont(l, big);
			WMReleaseFont(big);
		}
	}
	WMSetLabelText(l, info->external ? info->title : _(info->title));
	WMAddBoxWidget(col, l, False, True);
	l = WMCreateLabel(col);
	WMSetLabelWraps(l, True);
	WMSetLabelTextColor(l, WMSecondaryTextColor(wp.scr));
	WMSetLabelText(l, _("What you choose shows at once in the Dock. A display, its colors and its digits: "
			    "pick them as the faces of a watch."));
	WMSetWidgetPreferredSize(l, LOOK_CARD * 2, 0);	/* wrapped at the room left beside the preview */
	WMAddBoxWidget(col, l, False, True);
	WMMapSubwidgets(col);
	WMAddBoxWidget(row, col, True, True);
	WMMapSubwidgets(row);
	WMAddBoxWidget(outer, row, False, True);

	lk.tabs = WMCreateTabView(outer);
	WMSetViewHandlesWheel(WMWidgetView(lk.tabs), True);
	WMSetTabViewSeparators(lk.tabs, True);
	WMSetWidgetPreferredSize(lk.tabs, 240, 200);	/* the smallest: the rest scrolls */
	lkGallery(0, _("Face"));
	box = lkGallery(1, _("Colors"));
	if (box) {
		/* one's own: three colors, the traces mixed from them; each name beside its well, under the palettes */
		lkHeading(box, _("Your own:"));
		row = WMCreateRowBox(box);
		WMSetBoxSpacing(row, 8);
		WMAddBoxSpace(row, 0, True);
		for (i = 0; i < 3; i++) {
			if (i > 0)
				WMAddBoxSpace(row, 8, False);
			l = WMCreateLabel(row);
			WMSetLabelText(l, _(wellNames[i]));
			WMSetLabelTextColor(l, WMSecondaryTextColor(wp.scr));
			WMAddBoxWidget(row, l, False, False);
			lk.wells[i] = WMCreateColorWell(row);
			WMSetWidgetPreferredSize(lk.wells[i], 44, 28);
			WMSetColorWellAction(lk.wells[i], lkWellChanged, NULL);
			WMAddBoxWidget(row, lk.wells[i], False, False);
		}
		WMAddBoxSpace(row, 0, True);
		lkWells();
		WMMapSubwidgets(row);
		WMAddBoxWidget(box, row, False, True);
	}
	lkGallery(2, _("Digits"));
	for (g = 0; g < LOOK_GALLERIES; g++)
		if (lk.column[g])
			WMMapSubwidgets(lk.column[g]);
	WMAddBoxWidget(outer, lk.tabs, True, True);

	bottom = WMCreateRowBox(outer);
	WMSetBoxBorderWidth(bottom, WMDefaultMargin);
	b = WMCreateButton(bottom, WBTMomentaryPush);
	WMSetButtonText(b, _("Default"));
	WMSetButtonAction(b, lkDefault, NULL);
	WMAddBoxWidget(bottom, b, False, False);
	WMAddBoxSpace(bottom, 0, True);
	b = WMCreateButton(bottom, WBTMomentaryPush);
	WMSetButtonText(b, _("Close"));
	WMSetButtonAction(b, lkClose, NULL);
	WMAddBoxWidget(bottom, b, False, False);
	WMMapSubwidgets(bottom);
	WMAddBoxWidget(outer, bottom, False, True);

	for (g = 0; g < LOOK_GALLERIES; g++)
		if (lk.scroll[g])
			WMAddNotificationObserver(lkScrollResized, &lk, WMViewSizeDidChangeNotification,
						  WMWidgetView(lk.scroll[g]));

	/* at first as large as the tallest tab needs, six cards a row, within most of the screen: the rest scrolls */
	{
		WMSize low = WMGetWidgetPreferredSize(bottom);
		int sw = (int)WMScreenWidth(wp.scr), sh = (int)WMScreenHeight(wp.scr);
		int m = WMDefaultMargin, w = lkRowWidth(LOOK_PER_ROW) + 2 * m + 24, tall = 0, h;

		for (g = 0; g < LOOK_GALLERIES; g++)
			if (lk.column[g])
				tall = WMAX(tall, (int)WMGetWidgetPreferredSize(lk.column[g]).height);
		h = LOOK_PREVIEW + 2 * m + WMGetTabViewTabHeight(lk.tabs) + tall + 2 * m + (int)low.height + 8;
		if (sw > 0 && w > sw * 9 / 10)
			w = sw * 9 / 10;
		if (sh > 0 && h > sh * 85 / 100)
			h = sh * 85 / 100;
		WMResizeWidget(lk.win, (unsigned)WMAX(w, 320), (unsigned)WMAX(h, 360));
	}
	WMRealizeWidget(lk.win);
	WMMapSubwidgets(lk.win);
	WMMapWidget(lk.tabs);
	lkLayoutPage();
	WMMapWidget(lk.win);
	lkRender();
}

/* the tests: the cards the dockapp draws there before the snapshot */
static void lookWaitDrawn(void)
{
	int i;

	for (i = 0; i < 300 && (lk.pid > 0 || lk.again); i++)
		WHandleEvents(20);
}

/* the dockapp a program names (WPrefs dockapps wayclock, the Dock's menu): chosen in the list, its look opened */
static void lookOpenProgram(const char *program)
{
	const WMDockAppInfo *info = program && *program ? WMDockAppFind(program) : NULL;
	int i;

	if (info == NULL)
		return;
	for (i = 0; da.created && i < da.n; i++)
		if (da.rows[i].info == info) {
			WMSelectListItem(da.list, i);
			WMSetListPosition(da.list, i);
			daUpdateButtons();
		}
	lookOpen(info);
}

static void daLook(WMWidget *w, void *data)
{
	DockAppRow *r = daSelected();

	(void)w;
	(void)data;
	if (r)
		lookOpen(r->info);
}

static void createDockApps(void)
{
	WMFrame *panel = wp.panels[S_DOCKAPPS];

	da.list = WMCreateList(panel);
	WMSetListUserDrawProc(da.list, drawDockAppRow);
	WMSetListUserDrawItemHeight(da.list, DOCKAPP_ROW_H);
	WMSetListAction(da.list, daSelectedRow, NULL);
	WMSetListDoubleAction(da.list, daStart, NULL);
	da.start = WMCreateButton(panel, WBTMomentaryPush);
	WMSetButtonText(da.start, _("Start"));
	WMSetButtonAction(da.start, daStart, NULL);
	da.stop = WMCreateButton(panel, WBTMomentaryPush);
	WMSetButtonText(da.stop, _("Stop"));
	WMSetButtonAction(da.stop, daStop, NULL);
	da.look = WMCreateButton(panel, WBTMomentaryPush);
	WMSetButtonText(da.look, _("Appearance..."));
	WMSetButtonAction(da.look, daLook, NULL);
	da.info = WMCreateLabel(panel);
	WMSetLabelWraps(da.info, True);
	da.created = True;
	daRead();
	daRunning();
	daFill();
}

/*
 * The list as tall as the page; under it what the chosen dockapp is, as wide
 * as the page (wrapped), and under that Appearance at the left, Start and
 * Stop at the right: the text never squeezed by the buttons.
 */
static WMBox *daBox;

static void relayoutDockApps(void)
{
	int h = (int)WMWidgetHeight(wp.win) - HEADER_H - tabsHeight() - BAR_H - 8;

	if (!da.created)
		return;
	if (daBox == NULL) {
		WMBox *row;

		daBox = WMCreateColumnBox(pageBox[S_DOCKAPPS]);
		WMMapWidget(daBox);
		WMSetWidgetPreferredSize(da.list, 200, 160);
		WMAddBoxWidget(daBox, da.list, True, True);
		WMSetLabelWraps(da.info, True);
		WMSetWidgetPreferredSize(da.info, 120, 0);
		WMAddBoxWidget(daBox, da.info, False, True);
		row = WMCreateRowBox(daBox);
		WMSetBoxSpacing(row, 8);
		WMAddBoxWidget(row, da.look, False, False);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(row, da.start, False, False);
		WMAddBoxWidget(row, da.stop, False, False);
		WMAddBoxWidget(daBox, row, False, True);
		WMAddBoxWidget(pageBox[S_DOCKAPPS], daBox, True, True);	/* the list as tall as the page */
	}
	/* Start and Stop alike, as wide as the wider text (100 at least) */
	{
		WMWidget *const both[] = { da.start, da.stop };

		columnWidth(both, 2, 100, 0);
	}
	(void)h;
}

/*
 * The keyboard's frame as wide as the page: the lists take what the
 * buttons beside them leave, the three choices under them start after the
 * widest of their names.
 */
/* the buttons' column as wide as its widest text, the labels of the lists lined up; the frames under it follow */
static void relayoutKeyboard(void)
{
	WMLabel *const names[] = { kb.modelL, kb.switcherL, kb.composeL };
	WMWidget *const col[] = { (WMWidget *)kb.removeB, (WMWidget *)kb.upB, (WMWidget *)kb.addB };
	unsigned bw;
	int fw = wp.pw;

	if (kb.mine == NULL || kb.box == NULL)
		return;
	bw = columnWidth(col, 3, 110, 0);
	if (bw < 180) {
		bw = fw - 30 > 600 ? 210 : fw - 30 > 440 ? 170 : bw;	/* the variant's choice under them */
		columnWidth(col, 3, bw, bw);
	}
	WMSetWidgetPreferredSize(kb.variantPop, bw, 0);
	columnWidth((WMWidget *const *)names, 3, 0, (unsigned)(fw - 30) / 2);
}

/* --- Keyboard Shortcuts --------------------------------------------------------- */

/*
 * The built-in shortcuts, then the user's own (CustomShortcuts, an array
 * of { Name; Key; Action; Command; } the compositor runs as the root
 * menu's entries: src/rootmenu.c). The custom ones are kept in the
 * option's value as a property list description, so Save and Revert
 * treat them as every other option.
 */
#define MAX_CUSTOM 64

static const char *const customActions[] = { "SHEXEC", "ROOT_MENU", "WINDOWS_MENU", "WORKSPACE_MENU",
	"HIDE_OTHERS", "SHOW_ALL", "EXIT", "SUSPEND", "HIBERNATE", "REBOOT", "POWEROFF", NULL };
static const char *const customActionTitles[] = { N_("Run a command"), N_("Open the applications menu"),
	N_("Open the window list"), N_("Open the workspaces menu"), N_("Hide the other applications"), N_("Show all"),
	N_("Exit Waymaker"), N_("Suspend"), N_("Hibernate"), N_("Reboot"), N_("Power off"), NULL };

static struct {
	WMPropList *list;	/* the array, owned */
	WMLabel *title, *nameL, *actionL, *commandL, *note;
	WMTextField *name, *command;
	WMPopUpButton *action;
	WMButton *add, *remove;
	WMPopUpButton *group;	/* the shortcuts of one group, or all */
	Bool filling;
} cs;

static Option *optionByKey(const char *key);
static WMButton *smallButton(WMWidget *parent, const char *text, WMAction *action);

static Option *customOption(void)
{
	return optionByKey("CustomShortcuts");
}

static WMPropList *plKey(const char *s)
{
	return WMCreatePLString(s);
}

static const char *customString(int k, const char *key)
{
	WMPropList *d = WMGetFromPLArray(cs.list, k), *pk, *v;

	if (d == NULL || !WMIsPLDictionary(d))
		return NULL;
	pk = plKey(key);
	v = WMGetFromPLDictionary(d, pk);
	WMReleasePropList(pk);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static void setCustomString(int k, const char *key, const char *value)
{
	WMPropList *d = WMGetFromPLArray(cs.list, k), *pk, *v;

	if (d == NULL || !WMIsPLDictionary(d))
		return;
	pk = plKey(key);
	v = WMCreatePLString(value ? value : "");
	WMPutInPLDictionary(d, pk, v);
	WMReleasePropList(pk);
	WMReleasePropList(v);
}

/* the option's value read again (after Revert, at first) */
static void loadCustom(void)
{
	Option *o = customOption();
	WMPropList *pl = o && o->value ? WMCreatePropListFromDescription(o->value) : NULL;

	if (cs.list)
		WMReleasePropList(cs.list);
	if (pl && !WMIsPLArray(pl)) {
		WMReleasePropList(pl);
		pl = NULL;
	}
	cs.list = pl ? pl : WMCreatePLArray(NULL);
}

/* the array back into the option */
static void storeCustom(void)
{
	Option *o = customOption();
	char *d;

	if (o == NULL)
		return;
	d = WMGetPropListDescription(cs.list, False);
	setValue(o, d ? d : "()");
	wfree(d);
}

static int customCount(void)
{
	return cs.list ? WMGetPropListItemCount(cs.list) : 0;
}

/* the groups the list is shown by (Window Maker's list is one long column) */
enum { G_ALL, G_WINDOWS, G_PLACE, G_WORKSPACES, G_MENUS, G_MARKS, G_SESSION, G_CUSTOM, G_COUNT };

static const char *const keyGroupTitles[G_COUNT + 1] = { N_("All shortcuts"), N_("Windows: focus, stacking, state"),
	N_("Windows: maximize and place"), N_("Workspaces"), N_("Menus"), N_("Window shortcuts and marks"),
	N_("Applications, docks and session"), N_("Custom shortcuts"), NULL };

static int keyGroup(const char *key)
{
	static const char *const session[] = { "HideOthersKey", "MinimizeAllKey", "WindowRelaunchKey", "RunKey",
		"ExitKey", "ToggleKbdModeKey", "ScreenCaptureKey", "WindowCaptureKey", "PartialCaptureKey",
		"FullScreenCaptureKey", "PickWindowCaptureKey", "ScreenshotPanelKey", "ScreenRecordKey",
		"ScreenSwitchKey", "DockRaiseLowerKey", "ClipRaiseLowerKey", NULL };
	int i;

	for (i = 0; session[i]; i++)
		if (strcmp(key, session[i]) == 0)
			return G_SESSION;
	if (strncmp(key, "WindowShortcut", 14) == 0 || strncmp(key, "Mark", 4) == 0)
		return G_MARKS;
	if (strstr(key, "Workspace"))
		return G_WORKSPACES;
	if (strcmp(key, "RootMenuKey") == 0 || strcmp(key, "WindowListKey") == 0 || strcmp(key, "WindowMenuKey") == 0)
		return G_MENUS;
	if (strstr(key, "Maximiz") || strstr(key, "Maximus") || strstr(key, "Center") || strstr(key, "Head") ||
	    strstr(key, "MoveResize") || strncmp(key, "Arrange", 7) == 0 || strcmp(key, "SelectAllKey") == 0)
		return G_PLACE;
	return G_WINDOWS;
}

static int shownGroup(void)
{
	return cs.group ? WMGetPopUpButtonSelectedItem(cs.group) : G_ALL;
}

/*
 * A key as the compositor reads it (src/defaults.c): the modifiers as
 * bits, in any order and by any of their names, and the key's name; Mod2
 * (Num Lock) left out as it leaves it out. Two texts are the same key when
 * both match: Mod+1 and Mod4+1 when Mod is Super.
 */
enum { KM_SHIFT = 1, KM_CONTROL = 2, KM_ALT = 4, KM_SUPER = 8, KM_MOD3 = 16, KM_MOD5 = 32 };

/* what Mod is: the one chosen at the top of the shortcuts, Alt when not set */
static unsigned modBit(void)
{
	Option *o = optionByKey("ModifierKey");
	const char *m = o && o->value ? o->value : "";

	if (strcasecmp(m, "Mod4") == 0 || strcasecmp(m, "Super") == 0)
		return KM_SUPER;
	if (strcasecmp(m, "Control") == 0)
		return KM_CONTROL;
	return KM_ALT;
}

/* False for None, nothing or a modifier it does not know (the compositor ignores those) */
static Bool parseKey(const char *text, unsigned *mods, char *name, size_t size)
{
	char buf[128], *part, *next;

	*mods = 0;
	if (text == NULL || *text == 0 || strcasecmp(text, "None") == 0 || strlen(text) >= sizeof(buf))
		return False;
	strcpy(buf, text);
	for (part = buf; part; part = next) {
		next = strchr(part, '+');
		/* "Mod1++" is the plus key: a '+' at the end is the key */
		if (next && next[1] == 0 && next == part)
			next = NULL;
		else if (next)
			*next++ = 0;
		if (next == NULL) {
			snprintf(name, size, "%s", part);
			return *part != 0;
		}
		if (strcasecmp(part, "Shift") == 0)
			*mods |= KM_SHIFT;
		else if (strcasecmp(part, "Control") == 0 || strcasecmp(part, "Ctrl") == 0)
			*mods |= KM_CONTROL;
		else if (strcasecmp(part, "Mod1") == 0 || strcasecmp(part, "Alt") == 0 || strcasecmp(part, "Meta") == 0)
			*mods |= KM_ALT;
		else if (strcasecmp(part, "Mod4") == 0 || strcasecmp(part, "Super") == 0)
			*mods |= KM_SUPER;
		else if (strcasecmp(part, "Mod3") == 0)
			*mods |= KM_MOD3;
		else if (strcasecmp(part, "Mod5") == 0)
			*mods |= KM_MOD5;
		else if (strcasecmp(part, "Mod") == 0)
			*mods |= modBit();
		else if (strcasecmp(part, "Mod2") != 0)
			return False;
	}
	return False;
}

static Bool sameKey(const char *a, const char *b)
{
	unsigned ma, mb;
	char na[128], nb[128];

	return parseKey(a, &ma, na, sizeof(na)) && parseKey(b, &mb, nb, sizeof(nb)) && ma == mb &&
		strcasecmp(na, nb) == 0;
}

/*
 * A shortcut by its id, as keyRows holds them: a built-in one its index
 * in options, a custom one -(its index + 1); NO_SHORTCUT is none.
 */
#define NO_SHORTCUT (-0x7fffffff)

static const char *shortcutName(int id)
{
	const char *name;

	if (id >= 0)
		return _(options[id].label);
	name = customString(-id - 1, "Name");
	return name && *name ? name : _("Custom shortcut");
}

static void setShortcutKey(int id, const char *text)
{
	if (id >= 0) {
		setValue(&options[id], text);
	} else {
		setCustomString(-id - 1, "Key", text);
		storeCustom();
	}
}

/* every shortcut, not only the group shown: the first other one with the same key */
static int keyTakenBy(int self, const char *text)
{
	int i;

	if (text == NULL || *text == 0 || strcasecmp(text, "None") == 0)
		return NO_SHORTCUT;
	for (i = 0; i < NOPTIONS; i++)
		if (options[i].kind == KEY && i != self && sameKey(options[i].value, text))
			return i;
	for (i = 0; i < customCount(); i++)
		if (-(i + 1) != self && sameKey(customString(i, "Key"), text))
			return -(i + 1);
	return NO_SHORTCUT;
}

/* the rows' texts: a warning sign before those whose key another shortcut has too */
static void markConflicts(void)
{
	struct parsed {
		int id;
		unsigned mods;
		char name[128];
	} *all;
	int n = 0, i, j, k, ncustom = customCount();
	Bool changed = False;

	all = wmalloc(sizeof(*all) * (NOPTIONS + ncustom + 1));
	for (i = 0; i < NOPTIONS; i++)
		if (options[i].kind == KEY && parseKey(options[i].value, &all[n].mods, all[n].name, sizeof(all[n].name)))
			all[n++].id = i;
	for (k = 0; k < ncustom; k++)
		if (parseKey(customString(k, "Key"), &all[n].mods, all[n].name, sizeof(all[n].name)))
			all[n++].id = -(k + 1);
	for (i = 0; i < wp.nkeyRows; i++) {
		WMListItem *item = WMGetListItem(wp.keyList, i);
		int id = wp.keyRows[i], self = -1;
		Bool conflict = False;
		char *text;

		for (j = 0; j < n && self < 0; j++)
			if (all[j].id == id)
				self = j;
		for (j = 0; self >= 0 && j < n && !conflict; j++)
			conflict = j != self && all[j].mods == all[self].mods && strcasecmp(all[j].name, all[self].name) == 0;
		text = id >= 0 ? wstrprintf("%s%s", conflict ? "\xe2\x9a\xa0 " : "", shortcutName(id)) :
			wstrprintf("%s\xe2\x98\x85 %s", conflict ? "\xe2\x9a\xa0 " : "", shortcutName(id));
		if (item && strcmp(item->text, text) != 0) {
			wfree(item->text);
			item->text = text;
			changed = True;
		} else {
			wfree(text);
		}
	}
	wfree(all);
	if (changed)
		WMRedisplayWidget(wp.keyList);
}

static void refreshKeyList(void)
{
	int i, sel = WMGetListSelectedItemRow(wp.keyList);

	loadCustom();
	WMClearList(wp.keyList);
	wp.nkeyRows = 0;
	for (i = 0; i < NOPTIONS && wp.nkeyRows < MAX_KEY_ROWS; i++)
		if (options[i].kind == KEY && (shownGroup() == G_ALL || shownGroup() == keyGroup(options[i].key))) {
			WMAddListItem(wp.keyList, "");
			wp.keyRows[wp.nkeyRows++] = i;
		}
	for (i = 0; (shownGroup() == G_ALL || shownGroup() == G_CUSTOM) && i < customCount() &&
		    wp.nkeyRows < MAX_KEY_ROWS; i++) {
		WMAddListItem(wp.keyList, "");
		wp.keyRows[wp.nkeyRows++] = -(i + 1);	/* a custom one */
	}
	markConflicts();
	if (sel >= 0 && sel < wp.nkeyRows)
		WMSelectListItem(wp.keyList, sel);
}

static Option *selectedKey(void)
{
	int row = WMGetListSelectedItemRow(wp.keyList);

	return row >= 0 && row < wp.nkeyRows && wp.keyRows[row] >= 0 ? &options[wp.keyRows[row]] : NULL;
}

/* the custom shortcut selected, -1 when none (or a built-in one) */
static int selectedCustom(void)
{
	int row = WMGetListSelectedItemRow(wp.keyList);

	return row >= 0 && row < wp.nkeyRows && wp.keyRows[row] < 0 ? -wp.keyRows[row] - 1 : -1;
}

/* the key of the row selected, whichever kind it is */
static const char *selectedKeyText(void)
{
	Option *o = selectedKey();
	int k = selectedCustom();

	if (o)
		return o->value;
	if (k >= 0) {
		const char *key = customString(k, "Key");

		return key && *key ? key : "None";
	}
	return NULL;
}

static void setSelectedKey(const char *text)
{
	Option *o = selectedKey();
	int k = selectedCustom();

	if (o) {
		setValue(o, text);
	} else if (k >= 0) {
		setCustomString(k, "Key", text);
		storeCustom();
	}
}

/* the shortcut of the row selected, NO_SHORTCUT when none */
static int selectedShortcut(void)
{
	int row = WMGetListSelectedItemRow(wp.keyList);

	return row >= 0 && row < wp.nkeyRows ? wp.keyRows[row] : NO_SHORTCUT;
}

static void showConflict(void)
{
	int other = keyTakenBy(selectedShortcut(), selectedKeyText());
	char *text = other != NO_SHORTCUT ?
		wstrprintf(_("Also the key of \"%s\": only one of them runs."), shortcutName(other)) : NULL;
	Option *o = selectedKey();

	WMSetLabelText(cs.note, text ? text : "");
	wfree(text);
	/* a built-in one has a default to go back to; a custom one has none */
	WMSetButtonEnabled(wp.defaultBtn, o && strcmp(o->value, o->fallback) != 0);
}

/*
 * A key set by Capture or Default that another shortcut has: asked which
 * keeps it. Take it leaves the other without a key, Keep Both lets both
 * have it (only one runs), Cancel puts back the key it had.
 */
static struct {
	int self, other;
	char *previous;
} kc = { NO_SHORTCUT, NO_SHORTCUT, NULL };

static void keyShown(void)
{
	const char *text = selectedKeyText();

	if (!wp.capturing)
		WMSetTextFieldText(wp.keyField, text ? text : "");
	markConflicts();
	showConflict();
}

static void keyConflictDone(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (kc.self == NO_SHORTCUT)
		return;
	if (result == WAPRDefault)
		setShortcutKey(kc.other, "None");
	else if ((result == WAPROther || result == WAPRError) && kc.previous)	/* Cancel (Escape), or the panel closed */
		setShortcutKey(kc.self, kc.previous);
	kc.self = kc.other = NO_SHORTCUT;
	free(kc.previous);
	kc.previous = NULL;
	keyShown();
}

/* the key of the row selected set to text, the other shortcut with it asked about */
static void assignKey(const char *text)
{
	int self = selectedShortcut(), other;
	const char *now = selectedKeyText();
	char *msg;

	if (self == NO_SHORTCUT || now == NULL)
		return;
	free(kc.previous);
	kc.previous = strdup(now);
	setShortcutKey(self, text);
	keyShown();
	other = keyTakenBy(self, text);
	if (other == NO_SHORTCUT)
		return;
	kc.self = self;
	kc.other = other;
	msg = wstrprintf(_("%s is already the key of \"%s\". Take it from that one (it is left without a key), "
			   "keep it on both (only one of them runs), or put back %s?"),
			 text, shortcutName(other), kc.previous && *kc.previous ? kc.previous : "None");
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Key already in use"), msg, _("Take It"), _("Keep Both"), _("Cancel"),
			 keyConflictDone, NULL), "shortcuts-alert.svg");	/* Cancel the other button: Escape's */
	wfree(msg);
}

/* a built-in shortcut that runs a command (the capture keys): XKey runs XCommand; NULL: none */
static Option *keyCommand(const Option *key)
{
	char name[128];
	size_t n;
	Option *o;

	if (key == NULL || (n = strlen(key->key)) < 4 || strcmp(key->key + n - 3, "Key") != 0 ||
	    n - 3 + sizeof("Command") > sizeof(name))
		return NULL;
	snprintf(name, sizeof(name), "%.*sCommand", (int)(n - 3), key->key);
	o = optionByKey(name);
	return o && o->section == S_KEYS && o->kind == CUSTOM ? o : NULL;
}

static void showCustom(void)
{
	int k = selectedCustom(), a = 0, i;
	const char *action;
	Bool on = k >= 0;
	Option *run = keyCommand(selectedKey());

	cs.filling = True;
	WMSetTextFieldText(cs.name, on && customString(k, "Name") ? customString(k, "Name") : "");
	WMSetTextFieldText(cs.command, on && customString(k, "Command") ? customString(k, "Command") :
				       run ? run->value : "");
	action = on ? customString(k, "Action") : NULL;
	for (i = 0; action && customActions[i]; i++)
		if (strcmp(customActions[i], action) == 0)
			a = i;
	WMSetPopUpButtonSelectedItem(cs.action, a);
	WMSetTextFieldEditable(cs.name, on);
	WMSetTextFieldEditable(cs.command, (on && a == 0) || run);
	WMSetPopUpButtonEnabled(cs.action, on);
	WMSetButtonEnabled(cs.remove, on);
	cs.filling = False;
}

static void keySelected(WMWidget *w, void *data)
{
	const char *text = selectedKeyText();

	(void)w;
	(void)data;
	wp.capturing = False;
	WMSetWindowInhibitsShortcuts(wp.win, False);
	WMSetButtonText(wp.captureBtn, _("Capture"));
	WMSetTextFieldText(wp.keyField, text ? text : "");
	showCustom();
	showConflict();
}

static void keyTyped(void *observer, WMNotification *n)
{
	char *text = WMGetTextFieldText(wp.keyField);

	(void)observer;
	(void)n;
	if (text && !wp.capturing && selectedKeyText()) {
		setSelectedKey(*text ? text : "None");
		markConflicts();
		showConflict();
	}
	free(text);
}

static void captureKey(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (selectedKeyText() == NULL)
		return;
	wp.capturing = !wp.capturing;
	/* the keys the compositor keeps (Mod+1, F12...) come to us meanwhile */
	WMSetWindowInhibitsShortcuts(wp.win, wp.capturing);
	WMSetButtonText(wp.captureBtn, wp.capturing ? _("Cancel") : _("Capture"));
	if (wp.capturing)
		WMSetTextFieldText(wp.keyField, _("Press the key..."));
	else
		WMSetTextFieldText(wp.keyField, selectedKeyText());
}

static void clearKey(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (selectedKeyText()) {
		setSelectedKey("None");
		keyShown();
	}
}

/* a built-in shortcut back to its default key (Mod+1...), asked about when another has it now */
static void defaultKey(WMWidget *w, void *data)
{
	Option *o = selectedKey();

	(void)w;
	(void)data;
	if (o == NULL)
		return;
	wp.capturing = False;
	WMSetWindowInhibitsShortcuts(wp.win, False);
	WMSetButtonText(wp.captureBtn, _("Capture"));
	assignKey(o->fallback);
}

static Bool isModifier(unsigned sym)
{
	return (sym >= 0xffe1 && sym <= 0xffee) || sym == 0xfe03;	/* Shift_L ... Hyper_R, ISO_Level3_Shift */
}

/* the key pressed while capturing: modifiers and its name, as Window Maker writes them */
static void keyPressed(WMEvent *ev, void *data)
{
	const char *name;
	char buf[128] = "";
	unsigned sym = ev->keysym;

	(void)data;
	if (!wp.capturing || ev->type != KeyPress || selectedKeyText() == NULL || isModifier(sym))
		return;
	if (sym >= 'A' && sym <= 'Z')
		sym += 'a' - 'A';
	name = WMNameForKeysym(sym);
	if (name == NULL)
		return;
	if (ev->state & Mod4Mask)
		strcat(buf, "Mod4+");
	if (ev->state & Mod1Mask)
		strcat(buf, "Mod1+");
	if (ev->state & ControlMask)
		strcat(buf, "Control+");
	if (ev->state & ShiftMask)
		strcat(buf, "Shift+");
	strncat(buf, name, sizeof(buf) - strlen(buf) - 1);
	wp.capturing = False;
	WMSetWindowInhibitsShortcuts(wp.win, False);
	WMSetButtonText(wp.captureBtn, _("Capture"));
	assignKey(buf);
}

/*
 * While capturing, the key comes here before any widget sees it: the list
 * would take a letter as the start of a row's name and select that row
 * (the key then set on it), Tab would move the focus, Ctrl+- zoom.
 */
static WMEventHook *otherKeyHook;

static int captureHook(WMEvent *ev)
{
	if (wp.capturing && wp.win && ev->window == WMWidgetView(wp.win) &&
	    (ev->type == KeyPress || ev->type == KeyRelease)) {
		if (ev->type == KeyPress)
			keyPressed(ev, NULL);
		return 1;
	}
	return otherKeyHook ? otherKeyHook(ev) : 0;
}

static void customEdited(void *observer, WMNotification *n)
{
	int k = selectedCustom();
	char *name, *command;

	(void)observer;
	(void)n;
	if (cs.filling)
		return;
	if (k < 0) {
		/* a capture key's command */
		Option *run = keyCommand(selectedKey());

		if (run && WMGetNotificationObject(n) == cs.command) {
			command = WMGetTextFieldText(cs.command);
			setValue(run, command ? command : "");
			free(command);
		}
		return;
	}
	name = WMGetTextFieldText(cs.name);
	command = WMGetTextFieldText(cs.command);
	setCustomString(k, "Name", name);
	setCustomString(k, "Command", command);
	free(name);
	free(command);
	storeCustom();
}

static void customNameDone(void *observer, WMNotification *n)
{
	int row = WMGetListSelectedItemRow(wp.keyList);

	(void)observer;
	(void)n;
	if (selectedCustom() < 0)
		return;
	refreshKeyList();
	WMSelectListItem(wp.keyList, row);
}

static void customActionChanged(WMWidget *w, void *data)
{
	int k = selectedCustom(), a = WMGetPopUpButtonSelectedItem(cs.action);

	(void)w;
	(void)data;
	if (cs.filling || k < 0 || a < 0)
		return;
	setCustomString(k, "Action", customActions[a]);
	storeCustom();
	WMSetTextFieldEditable(cs.command, a == 0);
}

static void addCustom(WMWidget *w, void *data)
{
	WMPropList *d;

	(void)w;
	(void)data;
	if (customCount() >= MAX_CUSTOM)
		return;
	/* the new one shows at the end of All and of Custom */
	if (shownGroup() != G_ALL && shownGroup() != G_CUSTOM)
		WMSetPopUpButtonSelectedItem(cs.group, G_CUSTOM);
	d = WMCreatePLDictionary(NULL, NULL);
	WMAddToPLArray(cs.list, d);
	WMReleasePropList(d);
	setCustomString(customCount() - 1, "Name", _("New shortcut"));
	setCustomString(customCount() - 1, "Key", "None");
	setCustomString(customCount() - 1, "Action", "SHEXEC");
	setCustomString(customCount() - 1, "Command", "");
	storeCustom();
	refreshKeyList();
	WMSelectListItem(wp.keyList, wp.nkeyRows - 1);
	WMSetListPosition(wp.keyList, wp.nkeyRows - 1);
	keySelected(NULL, NULL);
}

static void removeCustom(WMWidget *w, void *data)
{
	int k = selectedCustom(), row = WMGetListSelectedItemRow(wp.keyList);

	(void)w;
	(void)data;
	if (k < 0)
		return;
	WMDeleteFromPLArray(cs.list, k);
	storeCustom();
	refreshKeyList();
	if (row >= wp.nkeyRows)
		row = wp.nkeyRows - 1;
	WMSelectListItem(wp.keyList, row);
	keySelected(NULL, NULL);
}

static void keyGroupChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	WMUnselectAllListItems(wp.keyList);
	refreshKeyList();
	keySelected(NULL, NULL);
}

/*
 * The page in boxes: at the left the group, the list taking the room, Add
 * and Remove under it; at the right the shortcut's frame, as wide as its
 * texts need and its help wrapped in it. The page scrolls when that frame
 * is taller than the window.
 */
static WMBox *keysBox;

static void relayoutKeys(void)
{
	/* the page's box measures it; the page scrolls when the shortcut's frame is taller than the window */
}

static WMLabel *keyLabel(WMBox *box, const char *text)
{
	WMLabel *l = WMCreateLabel(box);

	WMSetLabelText(l, text);
	WMAddBoxWidget(box, l, False, True);
	return l;
}

static void createKeys(void)
{
	WMFrame *panel = wp.panels[S_KEYS], *frame;
	WMBox *left, *right, *row, *col;
	WMLabel *l;
	WMPopUpButton *p;
	Option *mod;
	WMFont *font = WMDefaultSystemFont(wp.scr);
	int k;

	keysBox = WMCreateRowBox(panel);
	WMSetBoxSpacing(keysBox, 12);
	WMSetBoxBorderWidth(keysBox, 2);
	WMMapWidget(keysBox);

	left = WMCreateColumnBox(keysBox);
	WMSetBoxSpacing(left, 6);

	cs.group = WMCreatePopUpButton(left);
	for (k = 0; keyGroupTitles[k]; k++)
		WMAddPopUpButtonItem(cs.group, _(keyGroupTitles[k]));
	WMSetPopUpButtonSelectedItem(cs.group, G_ALL);
	WMSetPopUpButtonAction(cs.group, keyGroupChanged, NULL);
	WMSetWidgetPreferredSize(cs.group, 160, 0);	/* it fills the column: it asks for little */
	WMAddBoxWidget(left, cs.group, False, True);

	wp.keyList = WMCreateList(left);
	WMSetListAction(wp.keyList, keySelected, NULL);
	WMSetWidgetPreferredSize(wp.keyList, 160, 120);	/* the least: it takes the room there is */
	WMAddBoxWidget(left, wp.keyList, True, True);

	row = WMCreateRowBox(left);
	WMSetBoxSpacing(row, 6);
	cs.add = smallButton((WMWidget *)row, _("Add"), addCustom);
	WMAddBoxWidget(row, cs.add, False, False);
	cs.remove = smallButton((WMWidget *)row, _("Remove"), removeCustom);
	WMAddBoxWidget(row, cs.remove, False, False);
	WMAddBoxWidget(left, row, False, True);
	WMAddBoxWidget(keysBox, left, True, True);

	/* on the right, at the top: Mod, the key the shortcuts with Mod are held with; the shortcut under it */
	right = WMCreateColumnBox(keysBox);
	WMSetBoxSpacing(right, 6);
	mod = optionByKey("ModifierKey");
	row = WMCreateRowBox(right);
	WMSetBoxSpacing(row, 6);
	l = WMCreateLabel(row);
	WMSetLabelText(l, _(mod->label));
	WMSetWidgetPreferredSize(l, WMWidthOfString(font, _(mod->label), -1) + 8, 0);
	WMAddBoxWidget(row, l, False, True);
	p = WMCreatePopUpButton(row);
	for (k = 0; mod->titles[k]; k++)
		WMAddPopUpButtonItem(p, _(mod->titles[k]));
	WMSetPopUpButtonAction(p, choiceChanged, mod);
	WMSetWidgetPreferredSize(p, 120, 0);
	WMAddBoxWidget(row, p, True, True);
	mod->widget = p;
	mod->labelWidget = l;
	WMAddBoxWidget(right, row, False, True);

	frame = WMCreateFrame(right);
	WMSetFrameTitle(frame, _("Shortcut"));
	wp.keyFrame = frame;
	col = WMCreateColumnBox(frame);
	WMSetBoxSpacing(col, 4);
	WMSetViewExpandsToParent(WMWidgetView(col), WMAX(20, (int)WMFontHeight(font) + 6), 10, 10, 10);
	WMMapWidget(col);

	wp.keyField = WMCreateTextField(col);
	WMAddNotificationObserver(keyTyped, NULL, WMTextDidChangeNotification, wp.keyField);
	WMSetWidgetPreferredSize(wp.keyField, 180, 0);	/* the frame at least as wide as it was (200) */
	WMAddBoxWidget(col, wp.keyField, False, True);

	row = WMCreateRowBox(col);
	WMSetBoxSpacing(row, 8);
	wp.clearBtn = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(wp.clearBtn, _("Clear"));
	WMSetButtonAction(wp.clearBtn, clearKey, NULL);
	WMAddBoxWidget(row, wp.clearBtn, True, True);
	wp.defaultBtn = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(wp.defaultBtn, _("Default"));
	WMSetButtonAction(wp.defaultBtn, defaultKey, NULL);
	WMSetBalloonTextForView(_("Back to the key it has when Waymaker is installed."), WMWidgetView(wp.defaultBtn));
	WMAddBoxWidget(row, wp.defaultBtn, True, True);
	wp.captureBtn = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(wp.captureBtn, _("Capture"));
	WMSetButtonAction(wp.captureBtn, captureKey, NULL);
	WMAddBoxWidget(row, wp.captureBtn, True, True);
	WMAddBoxWidget(col, row, False, True);

	/* the help and the notes wrap at the frame's width (they ask for little of it) */
	cs.note = WMCreateLabel(col);
	WMSetLabelWraps(cs.note, True);
	WMSetWidgetPreferredSize(cs.note, 160, 0);
	WMAddBoxWidget(col, cs.note, False, True);

	/* the user's own: what it is called and what it does */
	WMAddBoxSpace(col, 6, False);
	cs.nameL = keyLabel(col, _("Name (custom shortcuts)"));
	cs.name = WMCreateTextField(col);
	WMAddNotificationObserver(customEdited, NULL, WMTextDidChangeNotification, cs.name);
	WMAddNotificationObserver(customNameDone, NULL, WMTextDidEndEditingNotification, cs.name);
	WMSetWidgetPreferredSize(cs.name, 120, 0);
	WMAddBoxWidget(col, cs.name, False, True);
	cs.actionL = keyLabel(col, _("Action"));
	cs.action = WMCreatePopUpButton(col);
	for (k = 0; customActionTitles[k]; k++)
		WMAddPopUpButtonItem(cs.action, _(customActionTitles[k]));
	WMSetPopUpButtonAction(cs.action, customActionChanged, NULL);
	WMSetWidgetPreferredSize(cs.action, 120, 0);
	WMAddBoxWidget(col, cs.action, False, True);
	cs.commandL = keyLabel(col, _("Command (custom and capture shortcuts)"));
	cs.command = WMCreateTextField(col);
	WMAddNotificationObserver(customEdited, NULL, WMTextDidChangeNotification, cs.command);
	WMSetWidgetPreferredSize(cs.command, 120, 0);
	WMAddBoxWidget(col, cs.command, False, True);

	WMAddBoxSpace(col, 6, False);
	l = WMCreateLabel(col);
	WMSetLabelWraps(l, True);
	WMSetLabelText(l, _("Capture, then press the key (Waymaker's own keys too). Mod is the key chosen "
		       "at the top (Alt when not chosen). None: no key. Default puts back "
		       "the key it came with. A sign before a shortcut: another has its key too. Add makes a "
		       "shortcut of your own: a command, or one of Waymaker's actions. A capture key runs its "
		       "Command: wmshot, builtin (the compositor's own capture) or another program."));
	WMSetWidgetPreferredSize(l, 160, 0);
	WMAddBoxWidget(col, l, False, True);
	WMAddBoxWidget(right, frame, True, True);
	WMAddBoxWidget(keysBox, right, False, True);	/* as wide as its texts need (its box and its edges) */
	WMReleaseFont(font);

	/* the key pressed while capturing, taken before the widget with the focus sees it */
	if (!wp.rebuilding)	/* the window stays when its contents are made again */
		otherKeyHook = WMHookEventHandler(captureHook);
	refreshKeyList();
	showCustom();
	showConflict();
}

static void save(WMWidget *w, void *data);

/* --- Appearance: the style and the background ---------------------------------------- */

#define THUMB_W 168
#define THUMB_H 95
#define MAX_WALLS 256
#define MAX_WORKERS 4

static int byStyleNamePlain(const void *a, const void *b);
static void showInGrid(WMButton *b);

typedef struct {
	char *name;
	char *light, *dark;	/* the files (dark: NULL when there is one) */
	WMButton *button;
	WMWidget *remove;	/* over the thumbnail while the pointer is: the pictures added here only */
	WMWidget *check;	/* over the thumbnail of the background's picture */
	Bool thumbed;
	Bool removed;	/* taken away: its place kept, nothing shown */
} Wallpaper;

static const char *const fills[] = { "fpixmap", "spixmap", "cpixmap", "tpixmap", "mpixmap", NULL };
static const char *const fillTitles[] = { N_("Zoom"), N_("Stretch"), N_("Center"), N_("Tile"), N_("Fit"), NULL };

static struct {
	Option *option;	/* WorkspaceBack */
	WMButton *light, *dark;
	WMFrame *styleF, *backF;	/* the titled frames, as the other pages' */
	WMButton *none;	/* no picture: the color alone */
	WMWidget *noneCheck;
	WMButton *add;
	int addW;	/* as wide as its text: one line in every language */
	WMPopUpButton *fill;
	WMLabel *colorL;
	WMColorWell *color;	/* the color around the picture (or the background's only one): a click opens the color panel */
	WMHandlerID colorTimer;	/* the color saved once the panel rests on it */
	Wallpaper walls[MAX_WALLS];
	int count;
	WMHandlerID timer;	/* looks for the thumbnails made */
	pid_t workers[MAX_WORKERS];	/* making them */
	int nworkers;
	Bool filling;	/* the fill shown, not chosen */
	Bool userFill;	/* the fill chosen here: kept for the next picture */
} ap;

static Option *optionByKey(const char *key)
{
	int i;

	for (i = 0; i < NOPTIONS; i++)
		if (strcmp(options[i].key, key) == 0)
			return &options[i];
	return NULL;
}

static Bool isDark(void)
{
	const char *s = stored("ColorScheme");

	return s && strcasecmp(s, "dark") == 0;
}

static Bool alreadyListed(const char *file)
{
	int i;

	for (i = 0; i < ap.count; i++)
		if (!ap.walls[i].removed && ((ap.walls[i].light && strcmp(ap.walls[i].light, file) == 0) ||
		    (ap.walls[i].dark && strcmp(ap.walls[i].dark, file) == 0)))
			return True;
	return False;
}

static void addWallpaper(const char *name, const char *light, const char *dark)
{
	Wallpaper *w;

	if (ap.count >= MAX_WALLS || light == NULL || access(light, R_OK) != 0 || alreadyListed(light))
		return;
	w = &ap.walls[ap.count++];
	w->name = wstrdup(name ? name : strrchr(light, '/') ? strrchr(light, '/') + 1 : light);
	w->light = wstrdup(light);
	w->dark = dark && access(dark, R_OK) == 0 ? wstrdup(dark) : NULL;
}

/* the text between <tag> and </tag> after p, NULL when it ends first */
static char *xmlValue(const char *p, const char *end, const char *tag)
{
	char open[64], close[64];
	const char *a, *b;

	snprintf(open, sizeof(open), "<%s>", tag);
	snprintf(close, sizeof(close), "</%s>", tag);
	a = strstr(p, open);
	if (a == NULL || a > end)
		return NULL;
	a += strlen(open);
	b = strstr(a, close);
	if (b == NULL || b > end)
		return NULL;
	return wstrndup(a, (size_t)(b - a));
}

/* GNOME's list of backgrounds: <wallpaper> name, filename, filename-dark */
static void readGnomeList(const char *path)
{
	FILE *f = fopen(path, "r");
	char *text = NULL;
	size_t len = 0, cap = 0, n;
	char buf[4096];
	const char *p;

	if (f == NULL)
		return;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		text = wrealloc(text, cap = len + n + 1);
		memcpy(text + len, buf, n);
		len += n;
	}
	fclose(f);
	if (text == NULL)
		return;
	text[len] = 0;
	(void)cap;
	for (p = strstr(text, "<wallpaper"); p; p = strstr(p + 1, "<wallpaper")) {
		const char *end = strstr(p, "</wallpaper>");
		char *name, *light, *dark;

		if (end == NULL)
			break;
		if (strstr(p, "deleted=\"true\"") && strstr(p, "deleted=\"true\"") < end)
			continue;
		name = xmlValue(p, end, "name");
		light = xmlValue(p, end, "filename");
		dark = xmlValue(p, end, "filename-dark");
		if (light && !strstr(light, ".xml"))
			addWallpaper(name, light, dark);
		wfree(name);
		wfree(light);
		wfree(dark);
	}
	wfree(text);
}

static Bool isImageFile(const char *name)
{
	static const char *const exts[] = { ".png", ".jpg", ".jpeg", ".jxl", ".svg", ".webp", ".xpm", NULL };
	size_t n = strlen(name);
	int i;

	for (i = 0; exts[i]; i++) {
		size_t e = strlen(exts[i]);

		if (n > e && strcasecmp(name + n - e, exts[i]) == 0)
			return True;
	}
	return False;
}

/* the images of a directory, its subdirectories too (KDE: Name/contents/images/...) */
static void readDirectory(const char *dir, int depth)
{
	char *d = wexpandpath(dir);
	DIR *dp = d ? opendir(d) : NULL;
	struct dirent *e;
	char *names[256];
	int n = 0, i;

	while (dp && (e = readdir(dp)) != NULL && n < 256)
		if (e->d_name[0] != '.')
			names[n++] = wstrdup(e->d_name);
	if (dp)
		closedir(dp);
	qsort(names, (size_t)n, sizeof(char *), byStyleNamePlain);
	for (i = 0; i < n; i++) {
		char *path = wstrprintf("%s/%s", d, names[i]);
		struct stat st;

		if (stat(path, &st) == 0) {
			if (S_ISDIR(st.st_mode) && depth < 4)
				readDirectory(path, depth + 1);
			else if (S_ISREG(st.st_mode) && isImageFile(names[i]))
				addWallpaper(NULL, path, NULL);
		}
		wfree(path);
		wfree(names[i]);
	}
	wfree(d);
}

static void findWallpapers(void)
{
	const char *dirs = getenv("XDG_DATA_DIRS");
	char *list = wstrprintf("%s/.local/share:%s", getenv("HOME") ? getenv("HOME") : "",
				dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	char *p, *next;

	/* GNOME's lists first: they pair the light and the dark pictures */
	for (p = list; p && *p; p = next) {
		char *gdir;
		DIR *dp;
		struct dirent *e;

		next = strchr(p, ':');
		if (next)
			*next++ = 0;
		gdir = wstrprintf("%s/gnome-background-properties", p);
		dp = opendir(gdir);
		while (dp && (e = readdir(dp)) != NULL) {
			if (strstr(e->d_name, ".xml")) {
				char *f = wstrprintf("%s/%s", gdir, e->d_name);

				readGnomeList(f);
				wfree(f);
			}
		}
		if (dp)
			closedir(dp);
		wfree(gdir);
	}
	wfree(list);
	/* then the pictures themselves: the user's, the system's, KDE's */
	readDirectory("~/.local/share/backgrounds", 0);
	readDirectory("~/.local/share/wallpapers", 0);
	readDirectory("/usr/share/backgrounds", 0);
	readDirectory("/usr/share/wallpapers", 0);
}

/* the thumbnails are kept in ~/.cache/waymaker/thumbnails, by the file's path and time */
static char *thumbPath(const char *file)
{
	struct stat st;
	unsigned long h = 5381;
	const char *c;
	const char *cache = getenv("XDG_CACHE_HOME");
	char base[1024];

	for (c = file; *c; c++)
		h = h * 33 + (unsigned char)*c;
	if (stat(file, &st) == 0)
		h = h * 33 + (unsigned long)st.st_mtime;
	if (cache && *cache)
		snprintf(base, sizeof(base), "%s", cache);
	else
		snprintf(base, sizeof(base), "%s/.cache", getenv("HOME") ? getenv("HOME") : ".");
	return wstrprintf("%s/waymaker/thumbnails/%lx-%dx%d.png", base, h, THUMB_W, THUMB_H);
}

static void ensureDir(const char *file)
{
	char *d = wstrdup(file), *s;

	for (s = d + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(d, 0755);
			*s = '/';
		}
	wfree(d);
}

/* the thumbnail of a picture into the cache: filled and cut, as the background will be */
static void makeThumbnail(const char *file, const char *cached)
{
	/* a drawing made as wide as needed, its proportions kept; a large JPEG read at an eighth */
	RImage *full = RLoadImageAtSize(file, THUMB_W * 2, 0), *thumb, *img = NULL;
	char tmp[1100];

	if (full == NULL || full->width == 0 || full->height == 0)
		return;
	{
		double sx = (double)THUMB_W / full->width, sy = (double)THUMB_H / full->height, s = sx > sy ? sx : sy;
		unsigned w = (unsigned)(full->width * s + 0.5), h = (unsigned)(full->height * s + 0.5);

		thumb = RSmoothScaleImage(full, w < THUMB_W ? THUMB_W : w, h < THUMB_H ? THUMB_H : h);
	}
	RReleaseImage(full);
	if (thumb) {
		img = RCreateImage(THUMB_W, THUMB_H, 0);
		if (img)
			RCopyArea(img, thumb, (int)(thumb->width - THUMB_W) / 2, (int)(thumb->height - THUMB_H) / 2,
				  THUMB_W, THUMB_H, 0, 0);
		RReleaseImage(thumb);
	}
	if (img == NULL)
		return;
	/* whole or not at all: the window reads it while others are made */
	ensureDir(cached);
	snprintf(tmp, sizeof(tmp), "%s.%ld", cached, (long)getpid());
	if (RSaveImage(img, tmp, "PNG"))
		rename(tmp, cached);
	else
		unlink(tmp);
	RReleaseImage(img);
}

static const char *shownFile(const Wallpaper *w)
{
	return isDark() && w->dark ? w->dark : w->light;
}

/*
 * The thumbnails missing from the cache are made by a few child processes
 * (a JPEG XL of 4096 pixels takes a second): the window stays alive and
 * shows each one as it comes.
 */
static void startWorkers(void)
{
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	int n = cpus < 1 ? 1 : cpus > 4 ? 4 : (int)cpus, k;

	for (k = 0; k < n && k < MAX_WORKERS; k++) {
		pid_t pid = fork();

		if (pid == 0) {
			int i;

			wcloseinherited(-1);	/* WPrefs closed meanwhile: its window with it */
			for (i = k; i < ap.count; i += n) {
				char *cached;

				if (ap.walls[i].removed)
					continue;
				cached = thumbPath(shownFile(&ap.walls[i]));

				if (access(cached, R_OK) != 0)
					makeThumbnail(shownFile(&ap.walls[i]), cached);
				wfree(cached);
			}
			_exit(0);	/* not exit: what the window ends with is the parent's */
		}
		if (pid > 0)
			ap.workers[ap.nworkers++] = pid;
	}
}

static Bool workersRunning(void)
{
	int k, alive = 0;

	for (k = 0; k < ap.nworkers; k++)
		if (ap.workers[k] > 0 && waitpid(ap.workers[k], NULL, WNOHANG) == 0)
			ap.workers[alive++] = ap.workers[k];
	ap.nworkers = alive;
	return alive > 0;
}

/* every few moments: the thumbnails made since, the selection marked */
static void pollThumbnails(void *data)
{
	Bool running = workersRunning(), missing = False;
	int i;

	(void)data;
	ap.timer = NULL;
	for (i = 0; i < ap.count; i++) {
		Wallpaper *w = &ap.walls[i];
		char *cached;
		RImage *img;

		if (w->thumbed || w->removed || w->button == NULL)
			continue;
		cached = thumbPath(shownFile(w));
		img = RLoadImage(cached, 0);
		wfree(cached);
		if (img) {
			WMPixmap *pix = WMCreatePixmapFromRImage(wp.scr, img, 0);

			RReleaseImage(img);
			if (pix) {
				WMSetButtonImage(w->button, pix);
				WMSetButtonImagePosition(w->button, WIPImageOnly);
				WMReleasePixmap(pix);
			}
			w->thumbed = True;
		} else if (!running) {
			WMSetButtonText(w->button, _("(cannot be read)"));
			WMSetButtonImagePosition(w->button, WIPNoImage);
			w->thumbed = True;
		} else {
			missing = True;
		}
	}
	if (missing || running)
		ap.timer = WMAddTimerHandler(200, pollThumbnails, NULL);
}

static void loadThumbnails(void)
{
	int i;

	for (i = 0; i < ap.count; i++)
		ap.walls[i].thumbed = False;
	startWorkers();
	if (ap.timer == NULL)
		ap.timer = WMAddTimerHandler(30, pollThumbnails, NULL);
}

static const char *currentFile(void)
{
	static char file[1024];
	WMPropList *pl = WMCreatePropListFromDescription(ap.option->value);
	WMPropList *v = pl && WMIsPLArray(pl) && WMGetPropListItemCount(pl) > 1 ? WMGetFromPLArray(pl, 1) : NULL;
	WMPropList *t = v ? WMGetFromPLArray(pl, 0) : NULL;
	const char *type = t && WMIsPLString(t) ? WMGetFromPLString(t) : "";
	size_t n = strlen(type);

	file[0] = 0;
	/* a picture's: of (solid, color) or a gradient the second is a color */
	if (v && WMIsPLString(v) && n > 6 && strcasecmp(type + n - 6, "pixmap") == 0)
		snprintf(file, sizeof(file), "%s", WMGetFromPLString(v));
	if (pl)
		WMReleasePropList(pl);
	return file;
}

/* the background is a color alone */
static Bool backIsSolid(void)
{
	WMPropList *pl = WMCreatePropListFromDescription(ap.option->value);
	WMPropList *t = pl && WMIsPLArray(pl) && WMGetPropListItemCount(pl) > 0 ? WMGetFromPLArray(pl, 0) : NULL;
	Bool solid = t && WMIsPLString(t) && strcasecmp(WMGetFromPLString(t), "solid") == 0;

	if (pl)
		WMReleasePropList(pl);
	return solid;
}

/* the first card: the color, as the background without a picture shows it */
static void showNone(void)
{
	WMColor *color = WMGetColorWellColor(ap.color);
	RColor c = color ? WMGetRColorFromColor(color) : (RColor){ 0, 0, 0, 255 }, line = { 0x77, 0x76, 0x7b, 255 };
	RImage *img = RCreateImage(THUMB_W - 12, THUMB_H - 28, 0);
	WMPixmap *pix;

	if (img == NULL)
		return;
	RFillImage(img, &c);
	RDrawLine(img, 0, 0, img->width - 1, 0, &line);
	RDrawLine(img, 0, img->height - 1, img->width - 1, img->height - 1, &line);
	RDrawLine(img, 0, 0, 0, img->height - 1, &line);
	RDrawLine(img, img->width - 1, 0, img->width - 1, img->height - 1, &line);
	pix = WMCreatePixmapFromRImage(wp.scr, img, 0);
	RReleaseImage(img);
	if (pix) {
		WMSetButtonImage(ap.none, pix);
		WMReleasePixmap(pix);
	}
}

/* the picture of the background pressed in, framed */
static void markChosen(void)
{
	const char *file = currentFile();
	Bool solid = backIsSolid();
	int i;

	if (ap.none) {
		showNone();
		WMSetButtonSelected(ap.none, solid);
		if (solid) {
			WMMapWidget(ap.noneCheck);
			WMRaiseWidget(ap.noneCheck);
		} else {
			WMUnmapWidget(ap.noneCheck);
		}
	}

	for (i = 0; i < ap.count; i++) {
		Bool chosen;

		if (ap.walls[i].button == NULL)
			continue;
		chosen = strcmp(file, ap.walls[i].light) == 0 || (ap.walls[i].dark && strcmp(file, ap.walls[i].dark) == 0);
		WMSetButtonSelected(ap.walls[i].button, chosen);
		if (ap.walls[i].check) {
			if (chosen) {
				WMMapWidget(ap.walls[i].check);
				WMRaiseWidget(ap.walls[i].check);
			} else {
				WMUnmapWidget(ap.walls[i].check);
			}
		}
	}
}

static void setBackground(const char *file)
{
	int f = WMGetPopUpButtonSelectedItem(ap.fill);
	char *color = WMGetColorWellColor(ap.color) ? WMGetColorRGBDescription(WMGetColorWellColor(ap.color)) : NULL, *desc;

	if (f < 0)
		f = 0;
	desc = wstrprintf("(%s, \"%s\", \"%s\")", fills[f], file, color && *color ? color : "black");
	setValue(ap.option, desc);
	wfree(desc);
	wfree(color);
	markChosen();
}

/* no picture: the color of the well, the whole background */
static void setNoPicture(void)
{
	char *color = WMGetColorWellColor(ap.color) ? WMGetColorRGBDescription(WMGetColorWellColor(ap.color)) : NULL;
	char *desc = wstrprintf("(solid, \"%s\")", color && *color ? color : "black");

	setValue(ap.option, desc);
	wfree(desc);
	wfree(color);
	markChosen();
}

static void noneClicked(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	setNoPicture();
	saveOne(ap.option);	/* a background applies at once */
}

/* the color resting a moment in the panel: saved (not at each step of a drag in it) */
static void saveBackColor(void *data)
{
	(void)data;
	ap.colorTimer = NULL;
	saveOne(ap.option);
}

/*
 * A color chosen in the panel: around the picture (centered, fitted), or the
 * whole background when it has no picture; seen at once, saved when it rests.
 */
static void backColorChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (*currentFile())
		setBackground(currentFile());
	else
		setNoPicture();
	if (ap.colorTimer)
		WMDeleteTimerHandler(ap.colorTimer);
	ap.colorTimer = WMAddTimerHandler(400, saveBackColor, NULL);
}

static void wallpaperClicked(WMWidget *w, void *data)
{
	Wallpaper *wall = &ap.walls[(int)(intptr_t)data];
	int f = WMGetPopUpButtonSelectedItem(ap.fill);

	(void)w;
	/* tiled or centered came with an old theme's small pattern: a picture fills the screen */
	if (!ap.userFill && (f < 0 || strcmp(fills[f], "tpixmap") == 0 || strcmp(fills[f], "cpixmap") == 0)) {
		ap.filling = True;
		WMSetPopUpButtonSelectedItem(ap.fill, 0);
		ap.filling = False;
	}
	setBackground(shownFile(wall));
	saveOne(ap.option);	/* a background applies at once */
}

static void fillChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (ap.filling)
		return;
	ap.userFill = True;
	if (*currentFile()) {
		setBackground(currentFile());
		saveOne(ap.option);
	}
}

/* the pictures added here: copied into the user's backgrounds, theirs to take away */
static char *userBackgrounds(void)
{
	return wstrprintf("%s/.local/share/backgrounds/", getenv("HOME") ? getenv("HOME") : ".");
}

static Bool isRemovable(const Wallpaper *w)
{
	char *dir = userBackgrounds();
	Bool mine = strncmp(w->light, dir, strlen(dir)) == 0 && w->dark == NULL;

	wfree(dir);
	return mine;
}

/*
 * The remove mark: a red disc, a white bin drawn on it (its lid and handle,
 * its body narrowing down, two grooves).
 */
#define REMOVE_SIZE 24

static void paintRemove(WMView *view, WMPainter *p, void *data)
{
	WMColor *red = WMCreateRGBColor(wp.scr, 0xe0 * 257, 0x1b * 257, 0x24 * 257, True);
	WMColor *white = WMWhiteColor(wp.scr);
	double c = REMOVE_SIZE / 2.0;

	(void)view;
	(void)data;
	WMPaintCapsule(p, red, c, c, c, c, c - 0.5);
	/* the lid and its handle */
	WMPaintCapsule(p, white, c - 5.5, 8, c + 5.5, 8, 0.9);
	WMPaintCapsule(p, white, c - 2, 6.2, c + 2, 6.2, 0.8);
	/* the body and its two grooves */
	WMPaintFillRect(p, white, 8, 10, 8, 8);
	WMPaintCapsule(p, white, 9, 17.3, 15, 17.3, 0.9);
	WMPaintCapsule(p, red, 10.8, 11.8, 10.8, 16, 0.5);
	WMPaintCapsule(p, red, 13.2, 11.8, 13.2, 16, 0.5);
	WMReleaseColor(red);
	WMReleaseColor(white);
}

/* the chosen mark: a green disc, a white check on it */
static void paintCheck(WMView *view, WMPainter *p, void *data)
{
	WMColor *green = WMCreateRGBColor(wp.scr, 0x2e * 257, 0xc2 * 257, 0x7e * 257, True);
	WMColor *white = WMWhiteColor(wp.scr);
	double c = REMOVE_SIZE / 2.0;

	(void)view;
	(void)data;
	WMPaintCapsule(p, green, c, c, c, c, c - 0.5);
	WMPaintCapsule(p, white, 7, 12.5, 10.5, 16, 1.2);
	WMPaintCapsule(p, white, 10.5, 16, 17, 8.5, 1.2);
	WMReleaseColor(green);
	WMReleaseColor(white);
}

static void removeWallpaper(int i);

/* after the click: the mark and its button go with the picture */
static void removeLater(void *data)
{
	removeWallpaper((int)(intptr_t)data);
}

static void removeEvent(WMEvent *event, void *data)
{
	if (event->type == ButtonRelease && event->button == 1)
		WMAddTimerHandler(0, removeLater, data);
}

/* the pointer over a picture added here: the remove mark in its bottom right corner */
static void thumbCrossing(WMEvent *event, void *data)
{
	Wallpaper *w = &ap.walls[(int)(intptr_t)data];

	if (w->remove == NULL)
		return;
	if (event->type == EnterNotify) {
		WMMapWidget(w->remove);
		WMRaiseWidget(w->remove);
	} else if (event->type == LeaveNotify) {
		WMUnmapWidget(w->remove);
	}
}

/* a mark over a picture's button, in one of its bottom corners; not shown yet */
static WMWidget *cornerMark(WMButton *b, Bool atRight, void (*paint)(WMView *, WMPainter *, void *), const char *balloon)
{
	WMWidget *mark = WMCreateDrawingArea((WMWidget *)b);

	WMResizeWidget(mark, REMOVE_SIZE, REMOVE_SIZE);
	WMSetViewAlignsInParent(WMWidgetView(mark), atRight ? WMLayoutAlignEnd : WMLayoutAlignStart, WMLayoutAlignEnd, 5, 5, 5, 5);
	WMSetViewTransparent(WMWidgetView(mark), True);	/* the disc only, the picture around it */
	WMSetViewPaintProc(WMWidgetView(mark), paint, NULL);
	if (balloon)
		WMSetBalloonTextForView(balloon, WMWidgetView(mark));
	WMUnmapWidget(mark);
	return mark;
}

/* the button of a picture, with its remove mark when it was added here */
static void makeWallpaperButton(int i)
{
	Wallpaper *w = &ap.walls[i];
	WMButton *b = WMCreateButton(ap.backF, WBTOnOff);

	/* pressed in: the picture of the background */
	WMSetButtonImagePosition(b, WIPImageOnly);
	WMSetButtonAction(b, wallpaperClicked, (void *)(intptr_t)i);
	WMSetBalloonTextForView(w->name, WMWidgetView(b));
	WMSetWidgetPreferredSize(b, THUMB_W + 6, THUMB_H + 6);
	w->button = b;
	w->remove = NULL;
	/* the chosen one's mark, in the bottom left corner (markChosen shows it) */
	w->check = cornerMark(b, False, paintCheck, _("The picture of the background"));
	if (!isRemovable(w))
		return;
	/* shown while the pointer is over the picture */
	w->remove = cornerMark(b, True, paintRemove, _("Remove this picture"));
	WMCreateEventHandler(WMWidgetView(w->remove), ButtonPressMask | ButtonReleaseMask, removeEvent,
			     (void *)(intptr_t)i);
	WMCreateEventHandler(WMWidgetView(b), EnterWindowMask | LeaveWindowMask, thumbCrossing, (void *)(intptr_t)i);
}

/* a picture just added: its button with the others; False: there already, or too many */
static Bool showAddedPicture(const char *file)
{
	int before = ap.count;

	addWallpaper(NULL, file, NULL);
	if (ap.count == before)
		return False;
	makeWallpaperButton(before);
	showInGrid(ap.walls[before].button);
	return True;
}

/* a picture added here taken away: its file, its thumbnail, its button; the background, if it was, a color */
static void pictureRemoveAnswered(WMAlertPanel *panel, int result, void *data)
{
	int i = (int)(intptr_t)data;
	Wallpaper *w = &ap.walls[i];
	char *cached;

	(void)panel;
	if (result != WAPRDefault || i < 0 || i >= ap.count || w->removed)
		return;
	if (strcmp(currentFile(), w->light) == 0) {
		setNoPicture();
		saveOne(ap.option);
	}
	cached = thumbPath(w->light);
	unlink(cached);
	wfree(cached);
	unlink(w->light);
	w->removed = True;
	if (w->button) {
		WMDestroyWidget(w->button);
		relayout();	/* the page as tall as its rows */
	}
	w->button = NULL;
	w->remove = NULL;
	w->check = NULL;
}

/* asked first: Remove (default), Cancel (Escape) */
static void removeWallpaper(int i)
{
	Wallpaper *w = &ap.walls[i];
	WMAlertPanel *panel;
	char *msg;

	if (i < 0 || i >= ap.count || w->removed || !isRemovable(w))
		return;
	msg = wstrprintf(_("Remove the picture \"%s\" from the backgrounds?"), w->name);
	panel = WMShowAlertPanel(wp.scr, wp.win, _("Remove Picture"), msg, _("Remove"), _("Cancel"), NULL,
				 pictureRemoveAnswered, (void *)(intptr_t)i);
	WMSetAlertPanelIconName(panel, "image-remove");	/* a picture and the red bin (the Waymaker icons have it) */
	wfree(msg);
}

/* a copy of the picture kept with the user's: its path (new string), NULL when it could not be copied */
static char *keepPicture(const char *file)
{
	char *dir = userBackgrounds(), *dest = wstrprintf("%s%s", dir, strrchr(file, '/') ? strrchr(file, '/') + 1 : file);
	char *from = wshellquote(file), *to = wshellquote(dest), *cmd = wstrprintf("cp -f -- %s %s", from, to);

	wmkdirhier(dir);
	if (system(cmd) != 0) {
		wfree(dest);
		dest = NULL;
	}
	wfree(cmd);
	wfree(to);
	wfree(from);
	wfree(dir);
	return dest;
}

/* one picture or several at once (Shift or Control clicks): all kept, the first one the background */
static void addPicture(WMWidget *w, void *data)
{
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);
	WMArray *files = NULL;
	Bool shown = False, chosen = False;
	int i;

	(void)w;
	(void)data;
	WMSetFilePanelAllowsMultipleSelection(panel, True);
	if (WMRunModalFilePanelForDirectory(panel, wp.win, getenv("HOME"), NULL, NULL))
		files = WMGetFilePanelFileNames(panel);
	WMSetFilePanelAllowsMultipleSelection(panel, False);	/* the panel is shared: one file for the others */
	if (files == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(files); i++) {
		const char *file = WMGetFromArray(files, i);
		struct stat st;
		char *dest;

		if (file == NULL || stat(file, &st) != 0 || !S_ISREG(st.st_mode))
			continue;	/* a folder among them */
		dest = keepPicture(file);
		if (dest && showAddedPicture(dest))
			shown = True;
		if (!chosen) {
			chosen = True;
			setBackground(dest ? dest : file);
			saveOne(ap.option);
		}
		wfree(dest);
	}
	WMFreeArray(files);	/* its strings with it */
	if (shown) {
		relayout();	/* the page as tall as its rows */
		loadThumbnails();
	}
}

/* the theme of the other style (Waymaker and Waymaker Dark) */
#define OWN_THEME "Waymaker"	/* the theme when none was chosen */
static void applyPaired(const char *name);
static char *pairOf(const char *theme, Bool dark);
static void syncDesktop(Bool dark, const char *theme);

/*
 * Light or dark: the cards, the background when it has two pictures, the
 * applications (syncDesktop); the theme too when followTheme and it is one
 * of a built-in pair (not when a theme was just chosen in Themes: it is
 * the one wanted, even if its name is that of a built-in one).
 */
static void setColorScheme(Bool dark, Bool followTheme)
{
	const char *theme = stored("ThemeName");
	char *pair;
	WMPropList *v = WMCreatePLString(dark ? "dark" : "light");
	int i;

	readDefaults();
	WMSetUDObjectForKey(wp.db, v, "ColorScheme");
	WMReleasePropList(v);
	WMSetButtonSelected(ap.light, !dark);
	WMSetButtonSelected(ap.dark, dark);
	/* the theme follows when it is one of a pair, the background when it has two pictures */
	pair = followTheme ? pairOf(theme ? theme : OWN_THEME, dark) : NULL;
	if (pair)
		applyPaired(pair);
	wfree(pair);
	for (i = 0; i < ap.count; i++)
		if (!ap.walls[i].removed && ap.walls[i].dark && (strcmp(currentFile(), ap.walls[i].light) == 0 ||
					  strcmp(currentFile(), ap.walls[i].dark) == 0)) {
			setBackground(dark ? ap.walls[i].dark : ap.walls[i].light);
			break;
		}
	loadThumbnails();	/* those of the other variant */
	saveOne(ap.option);	/* ColorScheme and the background; the other pages keep their changes */
	theme = stored("ThemeName");
	syncDesktop(dark, theme ? theme : OWN_THEME);
}

static void styleClicked(WMWidget *w, void *data)
{
	(void)w;
	setColorScheme((int)(intptr_t)data != 0, True);
}

static WMButton *styleCard(WMWidget *parent, const char *title, Bool dark)
{
	WMButton *b = WMCreateButton(parent, WBTOnOff);
	RImage *img = RCreateImage(150, 84, 0);
	WMPixmap *pix;
	RColor back = dark ? (RColor){ 0x24, 0x24, 0x24, 255 } : (RColor){ 0xfa, 0xfa, 0xfb, 255 };
	RColor bar = dark ? (RColor){ 0x30, 0x30, 0x30, 255 } : (RColor){ 0xeb, 0xeb, 0xed, 255 };
	RColor text = dark ? (RColor){ 0xff, 0xff, 0xff, 255 } : (RColor){ 0x2e, 0x2e, 0x32, 255 };
	RColor accent = { 0x35, 0x84, 0xe4, 255 };
	int y;

	if (img) {
		RFillImage(img, &back);
		for (y = 0; y < 18; y++)
			RDrawLine(img, 0, y, 149, y, &bar);
		RDrawLine(img, 10, 34, 110, 34, &text);
		RDrawLine(img, 10, 46, 90, 46, &text);
		for (y = 60; y < 72; y++)
			RDrawLine(img, 10, y, 60, y, &accent);
		pix = WMCreatePixmapFromRImage(wp.scr, img, 0);
		RReleaseImage(img);
		if (pix) {
			WMSetButtonImage(b, pix);
			WMReleasePixmap(pix);
		}
	}
	WMSetButtonText(b, title);
	WMSetButtonImagePosition(b, WIPAbove);
	WMSetWidgetPreferredSize(b, 170, 120);
	WMSetButtonAction(b, styleClicked, (void *)(intptr_t)dark);
	return b;
}

static WMBox *apStyleBox;
static WMBox *apGrid;	/* No picture, then the pictures: in rows of as many as fit, each row in the middle */

static void showInGrid(WMButton *b)
{
	WMAddBoxWidget(apGrid, b, False, False);
	WMSetLayoutAlign(b, WMLayoutAlignCenter, WMLayoutAlignDefault);
}

/* Style, light or dark: on the page of the themes, its two cards in the middle */
static void createStyle(void)
{
	WMBox *row;

	ap.styleF = WMCreateFrame(wp.panels[S_THEMES]);
	WMSetFrameTitle(ap.styleF, _("Style"));
	ap.light = styleCard((WMWidget *)ap.styleF, _("Default"), False);
	ap.dark = styleCard((WMWidget *)ap.styleF, _("Dark"), True);
	WMGroupButtons(ap.light, ap.dark);
	WMSetButtonSelected(isDark() ? ap.dark : ap.light, True);
	apStyleBox = frameBox(ap.styleF, 6);
	row = WMCreateRowBox(apStyleBox);
	WMSetBoxSpacing(row, 0);	/* 16 between the cards only: none at the edges */
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(row, ap.light, False, False);
	WMAddBoxSpace(row, 16, False);
	WMAddBoxWidget(row, ap.dark, False, False);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(apStyleBox, row, False, True);
}

static void createAppearance(void)
{
	WMFrame *panel = wp.panels[S_APPEARANCE];
	int i, k;

	ap.option = optionByKey("WorkspaceBack");
	ap.backF = WMCreateFrame(panel);
	WMSetFrameTitle(ap.backF, _("Wallpaper"));

	ap.add = WMCreateButton(ap.backF, WBTMomentaryPush);
	WMSetButtonText(ap.add, _("Add Picture..."));
	{
		WMFont *font = WMDefaultSystemFont(wp.scr);
		const char *text = _("Add Picture...");

		ap.addW = WMWidthOfString(font, text, (int)strlen(text)) + 20;
		if (ap.addW < 120)
			ap.addW = 120;
		WMReleaseFont(font);
	}
	WMSetButtonAction(ap.add, addPicture, NULL);
	ap.fill = WMCreatePopUpButton(ap.backF);
	for (k = 0; fillTitles[k]; k++)
		WMAddPopUpButtonItem(ap.fill, _(fillTitles[k]));
	WMSetPopUpButtonAction(ap.fill, fillChanged, NULL);
	ap.colorL = WMCreateLabel(ap.backF);
	WMSetLabelText(ap.colorL, _("Color"));
	ap.color = WMCreateColorWell(ap.backF);
	WMSetColorWellAction(ap.color, backColorChanged, NULL);
	WMSetBalloonTextForView(_("The color of the background around the picture, or the whole of it without one: "
				  "click to choose it."), WMWidgetView(ap.color));

	ap.none = WMCreateButton(ap.backF, WBTOnOff);
	WMSetButtonText(ap.none, _("No picture"));
	WMSetButtonImagePosition(ap.none, WIPAbove);
	WMSetWidgetPreferredSize(ap.none, THUMB_W + 6, THUMB_H + 6);
	WMSetButtonAction(ap.none, noneClicked, NULL);
	WMSetBalloonTextForView(_("No picture: the color alone"), WMWidgetView(ap.none));
	ap.noneCheck = cornerMark(ap.none, False, paintCheck, NULL);

	findWallpapers();
	for (i = 0; i < ap.count; i++)
		if (!ap.walls[i].removed)
			makeWallpaperButton(i);
	if (wp.headless) {
		ap.timer = WMAddTimerHandler(30, pollThumbnails, NULL);	/* the cached ones only */
	} else {
		loadThumbnails();
	}
	markChosen();
	/* Background: the controls in the middle, the pictures in rows */
	{
		WMBox *box = frameBox(ap.backF, 12), *row = WMCreateRowBox(box);

		WMSetBoxSpacing(row, 8);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(row, ap.colorL, False, False);
		WMSetWidgetPreferredSize(ap.color, BACK_WELL_W, 30);
		WMAddBoxWidget(row, ap.color, False, False);
		WMAddBoxWidget(row, ap.fill, False, False);
		WMSetWidgetPreferredSize(ap.add, (unsigned)ap.addW, 0);
		WMAddBoxWidget(row, ap.add, False, False);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(box, row, False, True);
		apGrid = WMCreateWrapBox(box);
		WMSetBoxSpacing(apGrid, 12);
		showInGrid(ap.none);
		for (i = 0; i < ap.count; i++)
			if (ap.walls[i].button && !ap.walls[i].removed)
				showInGrid(ap.walls[i].button);
		WMAddBoxWidget(box, apGrid, False, True);
	}
}

static void showBack(void)
{
	const char *file = currentFile();
	WMPropList *pl = WMCreatePropListFromDescription(ap.option->value);
	const char *type = pl && WMIsPLArray(pl) && WMGetPropListItemCount(pl) > 0 &&
		WMIsPLString(WMGetFromPLArray(pl, 0)) ? WMGetFromPLString(WMGetFromPLArray(pl, 0)) : "";
	int k;

	ap.filling = True;
	for (k = 0; fills[k]; k++)
		if (strcasecmp(type, fills[k]) == 0)
			WMSetPopUpButtonSelectedItem(ap.fill, k);
	ap.filling = False;
	{
		/* its color: (solid, c), or the last of (fpixmap, file, c) */
		int n = pl && WMIsPLArray(pl) ? WMGetPropListItemCount(pl) : 0;
		WMPropList *c = n >= 2 ? WMGetFromPLArray(pl, strcasecmp(type, "solid") == 0 ? 1 : n - 1) : NULL;
		WMColor *color = c && WMIsPLString(c) ?
			WMCreateNamedColor(wp.scr, WMGetFromPLString(c), True) : NULL;

		if (color == NULL)
			color = WMCreateNamedColor(wp.scr, "black", True);
		if (color) {
			WMSetColorWellColor(ap.color, color);
			WMReleaseColor(color);
		}
	}
	(void)file;
	if (pl)
		WMReleasePropList(pl);
	markChosen();
}

/*
 * The forms of the menu editor's frames (the entry, the application): rows
 * in the frame's box (formBox), their names in a column as wide as the
 * widest (WMSetLayoutSameWidth, joined to the first one made).
 */
static WMBox *formBox, *formRow;	/* the box being filled; the last row made */
static WMLabel *formFirst;	/* the first name made: the others as wide as the widest with it */

static WMBox *formLine(WMLabel *name, WMWidget *w, Bool expand)
{
	WMBox *row = WMCreateRowBox(formBox);

	WMSetBoxSpacing(row, 8);
	if (name) {
		WMAddBoxWidget(row, name, False, False);
		if (formFirst)
			WMSetLayoutSameWidth(name, formFirst);
		else
			formFirst = name;
	}
	if (w)
		WMAddBoxWidget(row, w, expand, expand);
	WMAddBoxWidget(formBox, row, False, True);
	formRow = row;
	return row;
}

static WMBox *medFormBox, *amFormBox;

static void iconWellCreate(IconWell *w, WMFrame *frame, int y, void (*changed)(void))
{
	WMLabel *l = WMCreateLabel(frame);

	(void)y;
	WMSetLabelText(l, _("Icon"));
	iconWellMake(w, frame, changed);
	formLine(l, (WMWidget *)w->square, False);
	WMAddBoxWidget(formRow, w->name, True, True);
}

/* --- the applications menu (WMRootMenu), as WPrefs.app's Menu.c edits it ------------- */

typedef struct MNode {
	char *title, *command, *parameter, *shortcut, *icon;
	struct MNode **children;	/* a submenu when not NULL (even empty) */
	int count;
	Bool hidden;	/* HIDDEN YES: kept, not in the menu ("Show in the menu" off) */
	struct MNode *parent;
} MNode;

static const char *const menuCommands[] = { "EXEC", "SHEXEC", "OPEN_MENU", "OPEN_PLMENU", "APPLICATIONS_MENU",
					    "WORKSPACE_MENU", "WINDOWS_MENU", "HIDE_OTHERS", "SHOW_ALL", "ARRANGE_CASCADE",
					    "ARRANGE_GRID", "ARRANGE_SIDE_BY_SIDE", "ARRANGE_STACKED", "ARRANGE_MENU", "INFO_PANEL",
					    "LEGAL_PANEL", "RESTART", "EXIT", "SHUTDOWN", "SUSPEND", "HIBERNATE", "REBOOT",
					    "POWEROFF", "SEPARATOR", NULL };

static struct {
	MNode *root;
	Bool changed;
	WMMenuEditor *list;	/* the menu drawn as it shows (wmaker-crm's editmenu) */
	WMMenu *shown;	/* made from root for it */
	MNode *sel;	/* chosen: an entry, or a menu by its title */
	struct {
		WMMenu *menu;
		MNode *node;
	} map[512];	/* each menu shown, its node */
	int nmap;
	WMTextField *title, *parameter, *shortcut;
	IconWell icon;
	WMButton *show;
	WMPopUpButton *command;
	Bool filling;
	char path[1024];
	WMButton *buttons[7];	/* New Entry, New Submenu, Separator, Remove, up, down, Restore Applications */
	WMFrame *frame;
} med;

static char *dupOrNull(const char *s)
{
	return s && *s ? wstrdup(s) : NULL;
}

static void freeNode(MNode *n)
{
	int i;

	if (n == NULL)
		return;
	for (i = 0; i < n->count; i++)
		freeNode(n->children[i]);
	wfree(n->children);
	wfree(n->title);
	wfree(n->command);
	wfree(n->parameter);
	wfree(n->shortcut);
	wfree(n->icon);
	wfree(n);
}

static void addChild(MNode *parent, MNode *child, int at)
{
	int i;

	parent->children = wrealloc(parent->children, sizeof(MNode *) * (size_t)(parent->count + 1));
	if (at < 0 || at > parent->count)
		at = parent->count;
	for (i = parent->count; i > at; i--)
		parent->children[i] = parent->children[i - 1];
	parent->children[at] = child;
	parent->count++;
	child->parent = parent;
}

static const char *plStr(WMPropList *pl)
{
	return pl && WMIsPLString(pl) ? WMGetFromPLString(pl) : NULL;
}

/* (title, [SHORTCUT k] [ICON i] COMMAND [param]) or (title, [ICON i] entries...) */
static MNode *nodeFrom(WMPropList *elem, int depth)
{
	MNode *n = wmalloc(sizeof(MNode));
	int count, idx = 1, i;

	if (plStr(elem) && strcmp(plStr(elem), "SEPARATOR") == 0) {
		n->title = wstrdup("-");
		n->command = wstrdup("SEPARATOR");
		return n;
	}
	if (!WMIsPLArray(elem) || (count = WMGetPropListItemCount(elem)) < 1) {
		wfree(n);
		return NULL;
	}
	n->title = wstrdup(plStr(WMGetFromPLArray(elem, 0)) ? plStr(WMGetFromPLArray(elem, 0)) : "?");
	while (idx + 1 < count && plStr(WMGetFromPLArray(elem, idx))) {
		const char *w = plStr(WMGetFromPLArray(elem, idx));

		if (strcmp(w, "SHORTCUT") == 0)
			n->shortcut = dupOrNull(plStr(WMGetFromPLArray(elem, idx + 1)));
		else if (strcmp(w, "ICON") == 0)
			n->icon = dupOrNull(plStr(WMGetFromPLArray(elem, idx + 1)));
		else if (strcmp(w, "HIDDEN") == 0)
			n->hidden = plStr(WMGetFromPLArray(elem, idx + 1)) &&
				strcasecmp(plStr(WMGetFromPLArray(elem, idx + 1)), "YES") == 0;
		else
			break;
		idx += 2;
	}
	if (count == 1 || (idx < count && WMIsPLArray(WMGetFromPLArray(elem, idx)))) {
		n->children = wmalloc(sizeof(MNode *));
		for (i = idx; i < count && depth < 16; i++) {
			MNode *c = nodeFrom(WMGetFromPLArray(elem, i), depth + 1);

			if (c)
				addChild(n, c, -1);
		}
		return n;
	}
	n->command = dupOrNull(plStr(WMGetFromPLArray(elem, idx)));
	if (idx + 1 < count)
		n->parameter = dupOrNull(plStr(WMGetFromPLArray(elem, idx + 1)));
	return n;
}

static void put(WMPropList *array, const char *s)
{
	WMPropList *v = WMCreatePLString(s);

	WMAddToPLArray(array, v);
	WMReleasePropList(v);
}

static WMPropList *nodeTo(MNode *n)
{
	WMPropList *a;
	int i;

	if (n->command && strcmp(n->command, "SEPARATOR") == 0)
		return WMCreatePLString("SEPARATOR");
	a = WMCreatePLArray(NULL);
	put(a, n->title ? n->title : "");
	if (n->shortcut && !n->children) {
		put(a, "SHORTCUT");
		put(a, n->shortcut);
	}
	if (n->icon) {
		put(a, "ICON");
		put(a, n->icon);
	}
	if (n->hidden) {
		put(a, "HIDDEN");
		put(a, "YES");
	}
	if (n->children) {
		for (i = 0; i < n->count; i++) {
			WMPropList *c = nodeTo(n->children[i]);

			WMAddToPLArray(a, c);
			WMReleasePropList(c);
		}
	} else {
		put(a, n->command ? n->command : "EXEC");
		if (n->parameter)
			put(a, n->parameter);
	}
	return a;
}

/* a text as a quoted string of a property list */
static void plQuote(const char *text, char *out, size_t size)
{
	size_t k = 0;

	if (size < 3)
		return;
	out[k++] = '"';
	for (; *text && k + 3 < size; text++) {
		if (*text == '"' || *text == '\\')
			out[k++] = '\\';
		out[k++] = *text;
	}
	out[k++] = '"';
	out[k] = 0;
}

/*
 * the menu Waymaker shows without a WMRootMenu (rootmenu.c), its titles in the language
 * of the session as Waymaker's: the power entries this system has
 */
static char *defaultMenu(void)
{
	static char text[4096];
	char t[11][192];
	const char *titles[11] = { "Waymaker", _("Applications"), _("Terminal"), _("Workspaces"), _("Windows"),
				   _("Exit"), _("Exit Waymaker"), _("Suspend"), _("Hibernate"), _("Reboot"),
				   _("Power Off") };
	char power[4][256];
	int i;

	for (i = 0; i < 11; i++)
		plQuote(titles[i], t[i], sizeof(t[i]));
	snprintf(power[0], sizeof(power[0]), ", (%s, SUSPEND)", t[7]);
	snprintf(power[1], sizeof(power[1]), ", (%s, HIBERNATE)", t[8]);
	snprintf(power[2], sizeof(power[2]), ", (%s, REBOOT)", t[9]);
	snprintf(power[3], sizeof(power[3]), ", (%s, POWEROFF)", t[10]);
	snprintf(text, sizeof(text),
		 "(%s, (%s, APPLICATIONS_MENU),"
		 " (%s, ICON, \"utilities-terminal\", EXEC, \"wterm\"),"
		 " (%s, WORKSPACE_MENU), (%s, WINDOWS_MENU),"
		 " (%s, ICON, \"system-shutdown\", (%s, EXIT)%s%s%s%s))",
		 t[0], t[1], t[2], t[3], t[4], t[5], t[6],
		 WMPowerActionAvailable(WMPowerSuspend) ? power[0] : "",
		 WMPowerActionAvailable(WMPowerHibernate) ? power[1] : "",
		 WMPowerActionAvailable(WMPowerReboot) ? power[2] : "",
		 WMPowerActionAvailable(WMPowerOff) ? power[3] : "");
	return text;
}

static void setMenuFrom(WMPropList *pl);

static void loadMenu(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	WMPropList *pl;

	if (xdg && *xdg)
		snprintf(med.path, sizeof(med.path), "%s/waymaker/WMRootMenu", xdg);
	else
		snprintf(med.path, sizeof(med.path), "%s/.config/waymaker/WMRootMenu", home ? home : ".");
	/* either format, a text menu of Window Maker too (it is written back as a property list) */
	pl = access(med.path, R_OK) == 0 ? WMReadMenuDescription(med.path) : NULL;
	if (pl == NULL)
		pl = WMCreatePropListFromDescription(defaultMenu());
	setMenuFrom(pl);
	med.changed = False;
}

/* the root menu Waymaker has when installed, not saved yet: Save writes it, Revert Page goes back */
static void loadDefaultMenu(void)
{
	setMenuFrom(WMCreatePropListFromDescription(defaultMenu()));
	med.changed = True;
}

/* the nodes of a menu's property list (released) */
static void setMenuFrom(WMPropList *pl)
{
	freeNode(med.root);
	med.root = pl ? nodeFrom(pl, 0) : NULL;
	if (med.root && med.root->children == NULL) {
		freeNode(med.root);
		med.root = NULL;
	}
	if (med.root == NULL) {
		med.root = wmalloc(sizeof(MNode));
		med.root->title = wstrdup("Waymaker");
		med.root->children = wmalloc(sizeof(MNode *));
	}
	if (pl)
		WMReleasePropList(pl);
}


static WMMenu *buildAppsTop(const char *title);
static void rebuildMenus(void);

/* the menu of the editor made from the nodes: as WMCreateMenuFromPropList makes the root menu */
static WMMenu *buildRootMenu(MNode *n)
{
	WMMenu *m = WMCreateMenu(wp.scr, n->title ? n->title : "");
	int i;

	if (med.nmap < 512) {
		med.map[med.nmap].menu = m;
		med.map[med.nmap].node = n;
		med.nmap++;
	}
	for (i = 0; i < n->count; i++) {
		MNode *c = n->children[i];
		WMMenuItem *it;

		if (c->command && strcmp(c->command, "SEPARATOR") == 0) {
			WMAddMenuSeparator(m);
			it = WMGetMenuItemAt(m, WMGetMenuItemCount(m) - 1);
		} else if (c->children) {
			it = WMAddMenuSubmenu(m, c->title ? c->title : "", buildRootMenu(c));
			WMSetMenuItemIconForCommand(m, it, c->icon, NULL, NULL);
		} else if (c->command && strcmp(c->command, "APPLICATIONS_MENU") == 0) {
			/* the applications menu (the Desktop Menu Specification), edited in place as alacarte edits it */
			it = WMAddMenuSubmenu(m, c->title ? c->title : "", buildAppsTop(c->title));
			WMSetMenuItemIconForCommand(m, it, c->icon, c->command, NULL);
		} else {
			it = WMAddMenuItem(m, c->title ? c->title : "", NULL, NULL);
			WMSetMenuItemIconForCommand(m, it, c->icon, c->command, c->parameter);
			if (c->shortcut)
				WMSetMenuItemShortcut(it, c->shortcut);
		}
		WMSetMenuItemEnabled(it, !c->hidden);	/* greyed, as the hidden applications */
		WMSetMenuItemRepresentedObject(it, c);
	}
	return m;
}

static WMMenu *rootMenuOf(MNode *n)
{
	int i;

	for (i = 0; i < med.nmap; i++)
		if (med.map[i].node == n)
			return med.map[i].menu;
	return NULL;
}

static MNode *rootNodeOf(WMMenu *m)
{
	int i;

	for (i = 0; i < med.nmap; i++)
		if (med.map[i].menu == m)
			return med.map[i].node;
	return NULL;
}

static int indexInParent(MNode *n);

/* the menu made again from the nodes, select chosen in it (its menus opened) */
static void refreshMenuList(MNode *select)
{
	med.sel = select;
	rebuildMenus();
}

static MNode *selectedNode(void)
{
	return med.sel;
}

static void showNode(void)
{
	MNode *n = selectedNode();
	int i, c = 0;

	med.filling = True;
	WMSetTextFieldText(med.title, n && n->title ? n->title : "");
	WMSetTextFieldText(med.parameter, n && n->parameter ? n->parameter : "");
	WMSetTextFieldText(med.shortcut, n && n->shortcut ? n->shortcut : "");
	{
		char buf[256];
		Bool sep = n && n->command && strcmp(n->command, "SEPARATOR") == 0;

		iconWellShow(&med.icon, n ? n->icon : NULL,
			     n && !sep ? WMMenuEntryIconName(NULL, n->command, n->parameter, buf, sizeof(buf)) : NULL);
		WMSetButtonEnabled(med.icon.square, n && n != med.root && !sep);
		WMSetButtonSelected(med.show, n && !n->hidden);
		WMSetButtonEnabled(med.show, n && n != med.root && !sep);
	}
	for (i = 0; n && n->command && menuCommands[i]; i++)
		if (strcmp(menuCommands[i], n->command) == 0)
			c = i;
	WMSetPopUpButtonSelectedItem(med.command, c);
	WMSetPopUpButtonEnabled(med.command, n && !n->children);
	WMSetTextFieldEditable(med.parameter, n && !n->children);
	WMSetTextFieldEditable(med.shortcut, n && !n->children);
	med.filling = False;
}


static void setField(char **slot, WMTextField *t)
{
	char *text = WMGetTextFieldText(t);

	wfree(*slot);
	*slot = dupOrNull(text);
	free(text);
}

static void nodeEdited(void *observer, WMNotification *n)
{
	MNode *node = selectedNode();

	(void)observer;
	(void)n;
	if (med.filling || node == NULL)
		return;
	setField(&node->title, med.title);
	if (node->title == NULL)
		node->title = wstrdup("");
	setField(&node->parameter, med.parameter);
	setField(&node->shortcut, med.shortcut);
	med.changed = True;
}

static void titleDone(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	refreshMenuList(selectedNode());
	showNode();	/* the icon of a command or a program it has without its own */
}

/* chosen in the Icon Chooser: the entry's own icon (none: its command's) */
static void entryIconChanged(void)
{
	MNode *node = selectedNode();

	if (node == NULL || node == med.root)
		return;
	wfree(node->icon);
	node->icon = dupOrNull(med.icon.value);
	med.changed = True;
	refreshMenuList(node);
	showNode();
}

/* "Show in the menu": off, the entry stays in WMRootMenu (HIDDEN YES) but is not shown */
static void entryShowToggled(WMWidget *w, void *data)
{
	MNode *node = selectedNode();

	(void)w;
	(void)data;
	if (med.filling || node == NULL || node == med.root)
		return;
	node->hidden = !WMGetButtonSelected(med.show);
	med.changed = True;
	refreshMenuList(node);
}

static void commandChanged(WMWidget *w, void *data)
{
	MNode *node = selectedNode();
	int i = WMGetPopUpButtonSelectedItem(med.command);

	(void)w;
	(void)data;
	if (med.filling || node == NULL || node->children || i < 0)
		return;
	wfree(node->command);
	node->command = wstrdup(menuCommands[i]);
	med.changed = True;
	refreshMenuList(node);
	showNode();
}

/* a new entry after the one selected (in its submenu), or into the selected submenu */
static void addNode(Bool submenu)
{
	MNode *sel = selectedNode(), *parent, *n = wmalloc(sizeof(MNode));
	int at = -1, i;

	n->title = wstrdup(submenu ? _("New Submenu") : _("New Entry"));
	if (submenu)
		n->children = wmalloc(sizeof(MNode *));
	else
		n->command = wstrdup("EXEC");
	if (sel == NULL || sel == med.root) {
		parent = med.root;
	} else if (sel->children) {
		parent = sel;
	} else {
		parent = sel->parent;
		for (i = 0; i < parent->count; i++)
			if (parent->children[i] == sel)
				at = i + 1;
	}
	addChild(parent, n, at);
	med.changed = True;
	refreshMenuList(n);
	showNode();
}



static void removeNode(WMWidget *w, void *data)
{
	MNode *sel = selectedNode(), *parent;
	int i;

	(void)w;
	(void)data;
	if (sel == NULL || sel == med.root)
		return;
	parent = sel->parent;
	for (i = 0; i < parent->count; i++)
		if (parent->children[i] == sel) {
			memmove(&parent->children[i], &parent->children[i + 1],
				sizeof(MNode *) * (size_t)(parent->count - i - 1));
			parent->count--;
			break;
		}
	freeNode(sel);
	med.changed = True;
	refreshMenuList(parent);
	showNode();
}

static void moveNode(int dir)
{
	MNode *sel = selectedNode(), *parent, *t;
	int i;

	if (sel == NULL || sel == med.root)
		return;
	parent = sel->parent;
	for (i = 0; i < parent->count; i++)
		if (parent->children[i] == sel)
			break;
	if (i + dir < 0 || i + dir >= parent->count)
		return;
	t = parent->children[i + dir];
	parent->children[i + dir] = sel;
	parent->children[i] = t;
	med.changed = True;
	refreshMenuList(sel);
}



/* written as a property list menu; Waymaker reads it again when it changed */
static void saveMenu(void)
{
	WMPropList *pl;
	char *slash;

	if (!med.changed || med.root == NULL)
		return;
	pl = nodeTo(med.root);
	{
		/* the menu of the installation: no file of one's own, so Waymaker's follows (the
		 * language of the session, the power entries of the system) */
		WMPropList *def = WMCreatePropListFromDescription(defaultMenu());
		Bool same = def && WMIsPropListEqualTo(pl, def);

		if (def)
			WMReleasePropList(def);
		if (same) {
			WMReleasePropList(pl);
			if (unlink(med.path) != 0 && errno != ENOENT)
				wwarning("%s: %s", med.path, strerror(errno));
			med.changed = False;
			return;
		}
	}
	slash = strrchr(med.path, '/');
	if (slash) {
		*slash = 0;
		mkdir(med.path, 0755);
		*slash = '/';
	}
	WMWritePropListToFile(pl, med.path);
	WMReleasePropList(pl);
	med.changed = False;
}

static WMButton *smallButton(WMWidget *parent, const char *text, WMAction *action)
{
	WMButton *b = WMCreateButton(parent, WBTMomentaryPush);

	WMSetButtonText(b, text);
	WMSetButtonAction(b, action, NULL);
	return b;
}

static WMTextField *editField(WMFrame *frame, const char *text, int y)
{
	WMLabel *l = WMCreateLabel(frame);
	WMTextField *t = WMCreateTextField(frame);

	(void)y;
	WMSetLabelText(l, text);
	WMSetWidgetPreferredSize(t, 120, 0);
	formLine(l, (WMWidget *)t, True);
	WMAddNotificationObserver(nodeEdited, NULL, WMTextDidChangeNotification, t);
	/* the menu drawn again with what was typed */
	WMAddNotificationObserver(titleDone, NULL, WMTextDidEndEditingNotification, t);
	return t;
}

/* a row of the tree dragged (Window Maker's menu editor moves entries so): into a submenu, or to a gap */
static Bool nodeInside(MNode *n, MNode *ancestor)
{
	for (; n; n = n->parent)
		if (n == ancestor)
			return True;
	return False;
}

static void detachNode(MNode *n)
{
	MNode *parent = n->parent;
	int i;

	for (i = 0; parent && i < parent->count; i++)
		if (parent->children[i] == n) {
			memmove(&parent->children[i], &parent->children[i + 1],
				sizeof(MNode *) * (size_t)(parent->count - i - 1));
			parent->count--;
			break;
		}
	n->parent = NULL;
}

static int indexInParent(MNode *n)
{
	int i;

	for (i = 0; n->parent && i < n->parent->count; i++)
		if (n->parent->children[i] == n)
			return i;
	return -1;
}



/* an entry dragged to another place of the menus shown (Window Maker's editor moves them so) */
static void rootMoved(WMMenuEditor *ed, WMMenu *from, int index, WMMenu *to, int at, void *data)
{
	MNode *n = WMGetMenuItemRepresentedObject(WMGetMenuItemAt(from, index)), *parent = rootNodeOf(to);

	(void)ed;
	(void)data;
	if (n == NULL || parent == NULL || rootNodeOf(from) == NULL || nodeInside(parent, n))
		return;	/* the applications are not edited here; a submenu not into itself */
	if (parent == n->parent && at > indexInParent(n))
		at--;
	detachNode(n);
	addChild(parent, n, at);
	med.changed = True;
	refreshMenuList(n);
	showNode();
}

/* --- the Applications tab: the menu of the Desktop Menu Specification, as alacarte edits it -- */

#define MAX_APP_MENUS 512

static struct {
	WMAppMenuNode *tree;
	WMAppMenuNode *sel;
	struct {
		WMMenu *menu;
		WMAppMenuNode *node;
	} map[MAX_APP_MENUS];
	int nmap;
	WMFrame *frame;
	WMButton *show, *terminal, *browse, *apply, *revert;
	WMTextField *name, *exec, *comment;
	IconWell icon;
	WMPopUpButton *menu;	/* the menu it is in */
	WMAppMenuNode *menus[256];	/* in the order of the popup */
	int nmenus;
	WMLabel *note;
	char pendingKey[512];	/* selected again after an alert */
	Bool filling;
	Bool ctx;	/* what is chosen is in the applications menu (else in the root menu) */
} am;

/* a node as a path of IDs from the top ("Internet/firefox.desktop"); a separator by its place */
static void appKey(WMAppMenuNode *n, char *buf, size_t size)
{
	WMAppMenuNode *chain[64];
	int depth = 0;
	size_t len = 0;

	for (; n && n->parent && depth < 64; n = n->parent)
		chain[depth++] = n;
	buf[0] = 0;
	while (depth-- > 0) {
		WMAppMenuNode *c = chain[depth];
		char part[256];
		size_t pl;

		if (c->kind == WMAppMenuSeparator) {
			int i;

			for (i = 0; i < c->parent->count && c->parent->items[i] != c; i++)
				;
			snprintf(part, sizeof(part), "#%d", i);
		} else {
			snprintf(part, sizeof(part), "%.200s", c->id ? c->id : "");
		}
		pl = strlen(part);
		if (len + pl + 2 > size)
			break;
		if (len)
			buf[len++] = '/';
		memcpy(buf + len, part, pl + 1);
		len += pl;
	}
}

static WMAppMenuNode *appByKey(WMAppMenuNode *n, const char *key)
{
	char k[512];
	int i;

	for (i = 0; n && i < n->count; i++) {
		WMAppMenuNode *c = n->items[i], *found;

		appKey(c, k, sizeof(k));
		if (strcmp(k, key) == 0)
			return c;
		if (c->kind == WMAppMenuMenu && strncmp(key, k, strlen(k)) == 0 && key[strlen(k)] == '/' &&
		    (found = appByKey(c, key)) != NULL)
			return found;
	}
	return NULL;
}



/* the menu of the editor made from the tree, as WMCreateApplicationsMenu makes it; hidden ones greyed */
static WMMenu *buildAppsMenu(WMAppMenuNode *n, const char *title)
{
	WMMenu *m = WMCreateMenu(wp.scr, title ? title : n->name ? n->name : n->id ? n->id : "");
	int i;

	if (am.nmap < MAX_APP_MENUS) {
		am.map[am.nmap].menu = m;
		am.map[am.nmap].node = n;
		am.nmap++;
	}
	for (i = 0; i < n->count; i++) {
		WMAppMenuNode *c = n->items[i];
		const char *name = c->name ? c->name : c->id ? c->id : "?";
		WMMenuItem *it;

		if (c->kind == WMAppMenuSeparator) {
			WMAddMenuSeparator(m);
			it = WMGetMenuItemAt(m, WMGetMenuItemCount(m) - 1);
		} else if (c->kind == WMAppMenuMenu) {
			it = WMAddMenuSubmenu(m, name, buildAppsMenu(c, NULL));
			if (!c->icon || !WMSetMenuItemIconName(m, it, c->icon))
				WMSetMenuItemIconName(m, it, "applications-other");
		} else {
			it = WMAddMenuItem(m, name, NULL, NULL);
			if (!c->icon || !WMSetMenuItemIconName(m, it, c->icon))
				WMSetMenuItemIconName(m, it, "application-x-executable");
		}
		WMSetMenuItemEnabled(it, c->visible);
		WMSetMenuItemRepresentedObject(it, c);
	}
	return m;
}

static WMMenu *appsMenuOf(WMAppMenuNode *n)
{
	int i;

	for (i = 0; i < am.nmap; i++)
		if (am.map[i].node == n)
			return am.map[i].menu;
	return NULL;
}

static WMAppMenuNode *appsNodeOf(WMMenu *m)
{
	int i;

	for (i = 0; i < am.nmap; i++)
		if (am.map[i].menu == m)
			return am.map[i].node;
	return NULL;
}

static WMAppMenuNode *appSelected(void)
{
	return am.sel;
}

static void addMenuChoices(WMAppMenuNode *n, int depth)
{
	char *title;
	int i;

	if (am.nmenus >= 256)
		return;
	title = wstrprintf("%*s%s", depth * 3, "", n->name ? n->name : n->id ? n->id : "?");
	WMAddPopUpButtonItem(am.menu, title);
	wfree(title);
	am.menus[am.nmenus++] = n;
	for (i = 0; i < n->count; i++)
		if (n->items[i]->kind == WMAppMenuMenu)
			addMenuChoices(n->items[i], depth + 1);
}

static void showApp(void)
{
	WMAppMenuNode *n = appSelected();
	Bool entry = n && n->kind == WMAppMenuEntry, menu = n && n->kind == WMAppMenuMenu && n->parent;
	int i;

	am.filling = True;
	WMSetTextFieldText(am.name, n && n->name && n->kind != WMAppMenuSeparator ? n->name : "");
	WMSetTextFieldText(am.exec, entry && n->exec ? n->exec : "");
	WMSetTextFieldText(am.comment, n && n->comment ? n->comment : "");
	iconWellShow(&am.icon, n && n->kind != WMAppMenuSeparator ? n->icon : NULL,
		     entry ? "application-x-executable" : n && n->kind == WMAppMenuMenu ? "applications-other" : NULL);
	WMSetButtonSelected(am.show, n ? n->visible : 0);
	WMSetButtonSelected(am.terminal, entry && n->terminal);
	WMSetTextFieldEditable(am.name, entry || menu);
	WMSetTextFieldEditable(am.exec, entry);
	WMSetTextFieldEditable(am.comment, entry || menu);
	WMSetButtonEnabled(am.icon.square, entry || menu);
	WMSetButtonEnabled(am.show, entry || menu);
	WMSetButtonEnabled(am.terminal, entry);
	WMSetButtonEnabled(am.browse, entry);
	WMSetButtonEnabled(am.apply, entry || menu);
	WMSetButtonEnabled(am.revert, n && WMAppMenuCanRevert(n));
	WMSetPopUpButtonEnabled(am.menu, n != NULL);
	for (i = 0; n && i < am.nmenus; i++)
		if (am.menus[i] == n->parent)
			WMSetPopUpButtonSelectedItem(am.menu, i);
	am.filling = False;
}

/* the menu read again (after each change, which is already written), key selected */

/* the applications menu read again (after each change, which is already written), key chosen in it */
static void loadApps(const char *key)
{
	WMAppMenuNode *old = am.tree;

	am.tree = WMReadApplicationsMenu(True);
	am.sel = key ? appByKey(am.tree, key) : NULL;
	am.ctx = True;
	med.sel = NULL;
	rebuildMenus();	/* the old menus gone with the old tree's pointers */
	WMFreeApplicationsMenu(old);
	while (WMGetPopUpButtonNumberOfItems(am.menu) > 0)
		WMRemovePopUpButtonItem(am.menu, 0);
	am.nmenus = 0;
	addMenuChoices(am.tree, 0);
	showApp();
}

/* the top of the applications menu, as the root menu shows it under its entry's title */
static WMMenu *buildAppsTop(const char *title)
{
	return am.tree ? buildAppsMenu(am.tree, title) : WMCreateMenu(wp.scr, title ? title : "");
}

/* the frame of what is chosen: an entry of the root menu, or an item of the applications */
/* nothing chosen: neither (the frame shows once an item is clicked to edit it) */
static void showFrames(void)
{
	if (am.ctx ? am.sel == NULL : med.sel == NULL) {
		WMUnmapWidget(med.frame);
		WMUnmapWidget(am.frame);
	} else if (am.ctx) {
		WMUnmapWidget(med.frame);
		WMMapWidget(am.frame);
	} else {
		WMUnmapWidget(am.frame);
		WMMapWidget(med.frame);
	}
}

static int appIndex(WMAppMenuNode *n)
{
	int i;

	for (i = 0; n->parent && i < n->parent->count; i++)
		if (n->parent->items[i] == n)
			return i;
	return -1;
}

/*
 * The menus made again from the root menu and the applications menu in it
 * (set in the editor before the old ones go), what is chosen chosen again.
 */
static void rebuildMenus(void)
{
	WMMenu *old = med.shown;

	if (med.list == NULL)
		return;
	med.nmap = am.nmap = 0;
	med.shown = buildRootMenu(med.root);
	WMSetMenuEditorMenu(med.list, med.shown);
	if (old)
		WMDestroyMenu(old);
	if (am.ctx && am.sel && am.sel->parent && appsMenuOf(am.sel->parent))
		WMMenuEditorSelect(med.list, appsMenuOf(am.sel->parent), appIndex(am.sel));
	else if (am.ctx && am.sel && appsMenuOf(am.sel))
		WMMenuEditorSelect(med.list, appsMenuOf(am.sel), -1);
	else if (!am.ctx && med.sel && med.sel != med.root && rootMenuOf(med.sel->parent))
		WMMenuEditorSelect(med.list, rootMenuOf(med.sel->parent), indexInParent(med.sel));
	else if (!am.ctx && med.sel == med.root)
		WMMenuEditorSelect(med.list, med.shown, -1);	/* its title */
	else
		WMMenuEditorSelect(med.list, NULL, -1);	/* nothing chosen */
	showFrames();
}

/* the item at a place of a menu once read again (a new one), selected */
static void loadAppsAt(WMAppMenuNode *menu, int at)
{
	char mk[512], k[600];
	WMAppMenuNode *m;

	appKey(menu, mk, sizeof(mk));
	loadApps(NULL);
	m = mk[0] ? appByKey(am.tree, mk) : am.tree;
	if (m && m->count > 0) {
		WMAppMenuNode *n = m->items[at < 0 || at >= m->count ? m->count - 1 : at];

		appKey(n, k, sizeof(k));
		loadApps(k);
	}
}

static void reloadSelected(void)
{
	WMAppMenuNode *n = appSelected();
	char k[512] = "";

	if (n)
		appKey(n, k, sizeof(k));
	loadApps(k[0] ? k : NULL);
}

static void appFailed(void)
{
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Applications Menu"), _("The change could not be written (see the files in "
			 "~/.config/menus and ~/.local/share)."), _("OK"), NULL, NULL, NULL, NULL), "applications-menu-alert.svg");
}

/* chosen in the menu drawn: an item, or a menu by its title */
static void appChosen(WMMenuEditor *ed, WMMenu *menu, int index, void *data)
{
	(void)ed;
	(void)data;
	if (menu && appsNodeOf(menu)) {
		/* an item of the applications menu, or one of its menus by its title */
		am.ctx = True;
		med.sel = NULL;
		am.sel = index < 0 ? appsNodeOf(menu) : WMGetMenuItemRepresentedObject(WMGetMenuItemAt(menu, index));
	} else {
		am.ctx = False;
		am.sel = NULL;
		if (menu == NULL)
			med.sel = NULL;
		else if (index < 0)
			med.sel = rootNodeOf(menu);
		else
			med.sel = WMGetMenuItemRepresentedObject(WMGetMenuItemAt(menu, index));
	}
	showFrames();
	showNode();
	showApp();
}


/* shown or hidden at once, as alacarte's check box */
static void appShowToggled(WMWidget *w, void *data)
{
	WMAppMenuNode *n = appSelected();

	(void)w;
	(void)data;
	if (am.filling || n == NULL)
		return;
	if (!WMAppMenuSetVisible(n, WMGetButtonSelected(am.show) != 0))
		appFailed();
	reloadSelected();
}

static Bool sameText(const char *a, WMTextField *t)
{
	char *s = WMGetTextFieldText(t);
	Bool same = strcmp(a ? a : "", s ? s : "") == 0;

	free(s);
	return same;
}

/* the properties written (a user copy of the file), and the item moved when its menu changed */
static void appApply(WMWidget *w, void *data)
{
	WMAppMenuNode *n = appSelected(), *to;
	char *name, *exec, *comment, *icon, key[512];
	Bool ok = True, term;
	int m;

	(void)w;
	(void)data;
	if (n == NULL || n->kind == WMAppMenuSeparator)
		return;
	name = WMGetTextFieldText(am.name);
	exec = WMGetTextFieldText(am.exec);
	comment = WMGetTextFieldText(am.comment);
	icon = strdup(am.icon.value ? am.icon.value : "");
	term = WMGetButtonSelected(am.terminal) != 0;
	if (n->kind == WMAppMenuEntry) {
		if (!sameText(n->name, am.name) || !sameText(n->exec, am.exec) || !sameText(n->comment, am.comment) ||
		    strcmp(n->icon ? n->icon : "", icon) != 0 || term != n->terminal)
			ok = WMAppMenuEditEntry(n, icon, name, comment, exec, term);
	} else if (!sameText(n->name, am.name) || !sameText(n->comment, am.comment) ||
		   strcmp(n->icon ? n->icon : "", icon) != 0) {
		ok = WMAppMenuEditMenu(n, icon, name, comment);
	}
	free(name);
	free(exec);
	free(comment);
	free(icon);
	m = WMGetPopUpButtonSelectedItem(am.menu);
	to = m >= 0 && m < am.nmenus ? am.menus[m] : NULL;
	if (ok && to && to != n->parent) {
		ok = WMAppMenuMove(n, to, -1);
		if (ok) {
			loadAppsAt(to, -1);
			return;
		}
	}
	if (!ok)
		appFailed();
	appKey(n, key, sizeof(key));
	loadApps(key);
}

static void appRevert(WMWidget *w, void *data)
{
	WMAppMenuNode *n = appSelected();

	(void)w;
	(void)data;
	if (n && !WMAppMenuRevert(n))
		appFailed();
	reloadSelected();
}

static void appBrowse(WMWidget *w, void *data)
{
	WMOpenPanel *panel = WMGetOpenPanel(wp.scr);

	(void)w;
	(void)data;
	if (panel && WMRunModalFilePanelForDirectory(panel, wp.win, "/usr/bin", _("Command"), NULL)) {
		char *f = WMGetFilePanelFileName(panel);

		if (f)
			WMSetTextFieldText(am.exec, f);
		free(f);
	}
}

/* where a new item goes: into a selected menu, else after the selected item */
static WMAppMenuNode *insertionPoint(int *at)
{
	WMAppMenuNode *n = appSelected();
	int i;

	*at = -1;
	if (n == NULL)
		return am.tree;
	if (n->kind == WMAppMenuMenu)
		return n;
	for (i = 0; i < n->parent->count; i++)
		if (n->parent->items[i] == n)
			*at = i + 1;
	return n->parent;
}

static void appNew(WMWidget *w, void *data)
{
	int what = (int)(intptr_t)data, at;
	WMAppMenuNode *menu = insertionPoint(&at);
	Bool ok;

	(void)w;
	if (what == 0)
		ok = WMAppMenuNewMenu(menu, at, "folder", _("New Menu"), NULL);
	else if (what == 1)
		ok = WMAppMenuNewEntry(menu, at, "application-x-executable", _("New Item"), NULL, "", False);
	else
		ok = WMAppMenuNewSeparator(menu, at);
	if (!ok)
		appFailed();
	loadAppsAt(menu, at);
}

static void appDeleteConfirmed(WMAlertPanel *panel, int result, void *data)
{
	WMAppMenuNode *n;

	(void)panel;
	(void)data;
	if (result != WAPRDefault)
		return;
	n = appByKey(am.tree, am.pendingKey);
	if (n && !WMAppMenuDelete(n))
		appFailed();
	loadApps(NULL);
}

static void appDelete(WMWidget *w, void *data)
{
	WMAppMenuNode *n = appSelected();
	char msg[400];

	(void)w;
	(void)data;
	if (n == NULL)
		return;
	appKey(n, am.pendingKey, sizeof(am.pendingKey));
	if (n->kind == WMAppMenuSeparator) {
		appDeleteConfirmed(NULL, WAPRDefault, NULL);
		return;
	}
	snprintf(msg, sizeof(msg), n->kind == WMAppMenuMenu ? _("Delete \"%s\"? The menu goes with what is in it.") :
		 _("Delete \"%s\"? It goes from every menu (Restore System Configuration brings it back)."),
		 n->name ? n->name : n->id);
	actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Delete"), msg, _("Delete"), _("Cancel"), NULL, appDeleteConfirmed, NULL), "applications-menu-remove.svg");
}

static void appMove(WMWidget *w, void *data)
{
	WMAppMenuNode *n = appSelected();
	int dir = (int)(intptr_t)data, i;
	char key[512];

	(void)w;
	if (n == NULL)
		return;
	for (i = 0; i < n->parent->count && n->parent->items[i] != n; i++)
		;
	if (i + dir < 0 || i + dir >= n->parent->count)
		return;
	if (n->kind == WMAppMenuSeparator) {
		WMAppMenuNode *menu = n->parent;

		if (WMAppMenuMove(n, menu, dir < 0 ? i - 1 : i + 2))
			loadAppsAt(menu, i + dir);
		return;
	}
	appKey(n, key, sizeof(key));
	if (!WMAppMenuMove(n, n->parent, dir < 0 ? i - 1 : i + 2))
		appFailed();
	loadApps(key);
}

static void appRestoreConfirmed(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (result != WAPRDefault)
		return;
	if (!WMAppMenuRestoreSystem(am.tree))
		appFailed();
	loadApps(NULL);
}

/* the revert picture of the icons, not WPrefs' icon: the changes turned back */
static void revertIcon(WMAlertPanel *panel)
{
	WMSetAlertPanelIconName(panel, "document-revert");
}

static void appRestore(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	revertIcon(WMShowAlertPanel(wp.scr, wp.win, _("Restore System Configuration"),
				    _("Every change to the applications menu, by WPrefs, alacarte or menulibre, is undone."),
				    _("Restore"), _("Cancel"), NULL, appRestoreConfirmed, NULL));
}

/* an item dragged in the menus drawn: to another place, into another menu */
static void appMoved(WMMenuEditor *ed, WMMenu *from, int index, WMMenu *to, int at, void *data)
{
	WMAppMenuNode *n = WMGetMenuItemRepresentedObject(WMGetMenuItemAt(from, index)), *menu = appsNodeOf(to);
	int old;
	char key[512], mk[512];

	(void)ed;
	(void)data;
	if (n == NULL || menu == NULL)
		return;
	for (old = 0; old < n->parent->count && n->parent->items[old] != n; old++)
		;
	appKey(menu, mk, sizeof(mk));
	if (n->kind == WMAppMenuSeparator) {
		key[0] = 0;
	} else if (strlen(mk) + strlen(n->id) + 2 <= sizeof(key)) {
		size_t ml = strlen(mk);

		memcpy(key, mk, ml);
		if (ml)
			key[ml++] = '/';
		memcpy(key + ml, n->id, strlen(n->id) + 1);
	} else {
		key[0] = 0;
	}
	if (!WMAppMenuMove(n, menu, at)) {
		if (n->kind != WMAppMenuMenu)	/* a menu into itself: nothing to say */
			appFailed();
		reloadSelected();
		return;
	}
	if (key[0]) {
		loadApps(key);
		return;
	}
	/* a separator: by the place it took */
	if (menu == n->parent && at > old)
		at--;
	loadAppsAt(menu, at);
}

/*
 * Where a dragged entry may go: the menus of its own file (WMRootMenu, or the applications'
 * .menu); the others are dimmed while it is carried. A submenu not into itself.
 */
static Bool menuTakes(WMMenuEditor *ed, WMMenu *from, int index, WMMenu *to, void *data)
{
	(void)ed;
	(void)data;
	if (appsNodeOf(from))
		return appsNodeOf(to) != NULL;
	if (rootNodeOf(from) && rootNodeOf(to)) {
		MNode *n = WMGetMenuItemRepresentedObject(WMGetMenuItemAt(from, index));

		return n == NULL || !nodeInside(rootNodeOf(to), n);
	}
	return False;
}

/* an entry dragged: within the root menu, or within the applications menu */
static void menuMoved(WMMenuEditor *ed, WMMenu *from, int index, WMMenu *to, int at, void *data)
{
	if (appsNodeOf(from) && appsNodeOf(to))
		appMoved(ed, from, index, to, at, data);
	else if (rootNodeOf(from) && rootNodeOf(to))
		rootMoved(ed, from, index, to, at, data);
	/* from one menu file to the other: they are kept apart (WMRootMenu, the .menu of alacarte) */
}

static WMTextField *appField(WMFrame *frame, const char *text, int y, int w)
{
	WMLabel *l = WMCreateLabel(frame);
	WMTextField *t = WMCreateTextField(frame);

	(void)y;
	(void)w;
	WMSetLabelText(l, text);
	WMSetWidgetPreferredSize(t, 80, 0);
	formLine(l, (WMWidget *)t, True);
	return t;
}

static WMButton *appSwitch(WMFrame *frame, const char *text, int y, WMAction *action)
{
	WMButton *b = WMCreateButton(frame, WBTSlideSwitch);

	(void)y;
	WMSetButtonText(b, text);
	if (action)
		WMSetButtonAction(b, action, NULL);
	WMAddBoxWidget(formBox, b, False, True);
	return b;
}


/* the frame of an item of the applications menu (where the root menu's Entry frame is) */
static void createAppsFrame(WMFrame *panel)
{
	WMFrame *frame;
	WMLabel *l;

	frame = WMCreateFrame(panel);
	WMSetFrameTitle(frame, _("Application"));
	am.frame = frame;
	formBox = amFormBox = frameBox(frame, 6);
	am.show = appSwitch(frame, _("Show in the menu"), 20, appShowToggled);
	am.name = appField(frame, _("Name"), 46, 150);
	am.exec = appField(frame, _("Command"), 76, 84);
	am.browse = WMCreateButton(frame, WBTMomentaryPush);
	WMSetButtonText(am.browse, _("Browse"));
	WMSetButtonAction(am.browse, appBrowse, NULL);
	WMAddBoxWidget(formRow, am.browse, False, False);	/* beside the command */
	am.comment = appField(frame, _("Comment"), 106, 150);
	iconWellCreate(&am.icon, frame, 136, NULL);	/* written with Apply, as the other fields */
	am.terminal = appSwitch(frame, _("Launch in a terminal"), 190, NULL);
	WMAddBoxSpace(formBox, 2, False);
	l = WMCreateLabel(frame);
	WMSetLabelText(l, _("In menu"));
	am.menu = WMCreatePopUpButton(frame);
	WMSetWidgetPreferredSize(am.menu, 120, 0);
	formLine(l, (WMWidget *)am.menu, True);
	{
		/* Revert and Apply at the right */
		WMBox *row = WMCreateRowBox(formBox);

		WMSetBoxSpacing(row, 6);
		WMAddBoxSpace(row, 0, True);
		am.revert = WMCreateButton(row, WBTMomentaryPush);
		WMSetButtonText(am.revert, _("Revert"));
		WMSetButtonAction(am.revert, appRevert, NULL);
		WMAddBoxWidget(row, am.revert, False, False);
		am.apply = WMCreateButton(row, WBTMomentaryPush);
		WMSetButtonText(am.apply, _("Apply"));
		WMSetButtonAction(am.apply, appApply, NULL);
		WMAddBoxWidget(row, am.apply, False, False);
		WMAddBoxWidget(formBox, row, False, True);
	}
	am.note = WMCreateLabel(frame);
	WMSetLabelWraps(am.note, True);
	WMSetLabelText(am.note, _("The applications menu: written at once to ~/.config/menus, shared with alacarte "
		       "and menulibre."));
	WMSetWidgetPreferredSize(am.note, 160, 0);
	WMAddBoxWidget(formBox, am.note, False, True);
}

/* the buttons under the menus: on the root menu or on the applications menu, as what is chosen */
static void addSeparatorNode(void)
{
	MNode *sel = selectedNode(), *parent, *n = wmalloc(sizeof(MNode));
	int at = -1;

	n->title = wstrdup("-");
	n->command = wstrdup("SEPARATOR");
	if (sel == NULL || sel == med.root) {
		parent = med.root;
	} else if (sel->children) {
		parent = sel;
	} else {
		parent = sel->parent;
		at = indexInParent(sel) + 1;
	}
	addChild(parent, n, at);
	med.changed = True;
	refreshMenuList(n);
	showNode();
}

static void editorButton(WMWidget *w, void *data)
{
	int what = (int)(intptr_t)data;

	if (what == 6) {
		appRestore(w, NULL);
		return;
	}
	if (am.ctx) {
		switch (what) {
		case 0:
			appNew(w, (void *)(intptr_t)1);	/* an application */
			break;
		case 1:
			appNew(w, (void *)(intptr_t)0);	/* a menu */
			break;
		case 2:
			appNew(w, (void *)(intptr_t)2);
			break;
		case 3:
			appDelete(w, NULL);
			break;
		default:
			appMove(w, (void *)(intptr_t)(what == 4 ? -1 : 1));
		}
		return;
	}
	switch (what) {
	case 0:
		addNode(False);
		break;
	case 1:
		addNode(True);
		break;
	case 2:
		addSeparatorNode();
		break;
	case 3:
		removeNode(w, NULL);
		break;
	default:
		moveNode(what == 4 ? -1 : 1);
	}
}

/* the menus as large as the page, the buttons under them, the frame at their right (under all when narrow) */
/*
 * The menus taking the page, the buttons under them on as many rows as
 * they need (their texts are translated), the frame of what is chosen
 * beside them (under them when the page is narrow): one box that turns
 * from a row into a column.
 */
static WMBox *medBox, *medLeft, *medButtons, *medRight;

static void relayoutMenuEditor(void)
{
	int pw = wp.pw, ph = wp.ph - tabsHeight(), lw, i, buttonsH;
	unsigned fw;
	Bool narrow;

	if (med.list == NULL)
		return;
	if (medBox == NULL) {
		medBox = WMCreateRowBox(pageBox[S_MENUEDIT]);
		WMSetBoxSpacing(medBox, 12);
		WMMapWidget(medBox);
		medLeft = WMCreateColumnBox(medBox);
		WMSetBoxSpacing(medLeft, 6);
		WMSetWidgetPreferredSize(med.list, 200, 200);
		WMAddBoxWidget(medLeft, med.list, True, True);
		medButtons = WMCreateWrapBox(medLeft);
		WMSetBoxSpacing(medButtons, WMSmallSpacing);
		for (i = 0; i < 7; i++) {
			if (i == 4 || i == 5)
				WMSetWidgetPreferredSize(med.buttons[i], 26, 0);	/* the arrows */
			WMAddBoxWidget(medButtons, med.buttons[i], False, False);
		}
		WMAddBoxWidget(medLeft, medButtons, False, True);
		WMAddBoxWidget(medBox, medLeft, True, True);
		medRight = WMCreateColumnBox(medBox);
		WMAddBoxWidget(medRight, med.frame, False, True);
		WMAddBoxWidget(medRight, am.frame, False, True);
		WMAddBoxWidget(medBox, medRight, False, True);
		WMAddBoxWidget(pageBox[S_MENUEDIT], medBox, True, True);	/* the menus as tall as the page */
	}
	/* the frames as wide as they need (236 at least); their names lined up by themselves (formLine) */
	{
		WMWidget *const frames[] = { med.frame, am.frame };

		fw = columnWidth(frames, 2, 236, 0);
	}
	narrow = pw < 290 + 12 + (int)fw;	/* the frame beside the menus while they and their buttons have room */
	lw = narrow ? pw : pw - (int)fw - 12;
	buttonsH = (int)WMGetWidgetHeightForWidth(medButtons, (unsigned)lw) + 6;	/* with the space over them */
	WMSetBoxHorizontal(medBox, !narrow);
	/* narrow: the menus 360 at most, the frame under them, the page scrolling */
	WMSetWidgetPreferredSize(med.list, 200, (unsigned)(narrow ? WMIN(360, WMAX(200, ph - 16 - buttonsH)) : 200));
	showFrames();
}


static void createMenuEditor(void)
{
	static const char *const titles[] = { N_("New Entry"), N_("New Submenu"), N_("Separator"), N_("Remove"),
					      "\xe2\x86\x91", "\xe2\x86\x93", N_("Restore Applications") };
	WMFrame *panel = wp.panels[S_MENUEDIT], *frame;
	WMLabel *l;
	int k;

	/* the root menu drawn as it shows, the applications menu in it; entries dragged to their place
	 * (Window Maker's editor); scrolled both ways, the scrollers shown under the pointer */
	med.list = WMCreateMenuEditor(panel);
	WMSetMenuEditorSelectAction(med.list, appChosen, NULL);
	WMSetMenuEditorMoveAction(med.list, menuMoved, NULL);
	WMSetMenuEditorAcceptAction(med.list, menuTakes, NULL);
	for (k = 0; k < 7; k++) {
		med.buttons[k] = WMCreateButton(panel, WBTMomentaryPush);
		WMSetButtonText(med.buttons[k], _(titles[k]));
		WMSetButtonAction(med.buttons[k], editorButton, (void *)(intptr_t)k);
	}

	frame = WMCreateFrame(panel);
	WMSetFrameTitle(frame, _("Entry"));
	med.frame = frame;
	formFirst = NULL;
	formBox = medFormBox = frameBox(frame, 6);
	med.show = appSwitch(frame, _("Show in the menu"), 20, entryShowToggled);
	med.title = editField(frame, _("Title"), 46);
	l = WMCreateLabel(frame);
	WMSetLabelText(l, _("Command"));
	med.command = WMCreatePopUpButton(frame);
	for (k = 0; menuCommands[k]; k++)
		WMAddPopUpButtonItem(med.command, menuCommands[k]);
	WMSetWidgetPreferredSize(med.command, 120, 0);
	WMSetPopUpButtonAction(med.command, commandChanged, NULL);
	formLine(l, (WMWidget *)med.command, True);
	med.parameter = editField(frame, _("Parameter"), 106);
	med.shortcut = editField(frame, _("Shortcut"), 136);
	iconWellCreate(&med.icon, frame, 166, entryIconChanged);
	l = WMCreateLabel(frame);
	WMSetLabelWraps(l, True);
	WMSetLabelText(l, _("The root menu: saved to WMRootMenu with Save. Drag entries to move them."));
	WMSetWidgetPreferredSize(l, 160, 0);
	WMAddBoxWidget(formBox, l, False, True);
	createAppsFrame(panel);
	WMMapSubwidgets(panel);
	if (!wp.rebuilding || med.root == NULL)	/* made again: the menu being edited stays */
		loadMenu();
	am.tree = WMReadApplicationsMenu(True);
	addMenuChoices(am.tree, 0);
	refreshMenuList(NULL);	/* nothing chosen: no frame until an item is clicked */
	if (wp.headless && getenv("WPREFS_DEMO_MENU") && med.root && med.root->count > 1)
		refreshMenuList(med.root->children[1]);	/* the tests: an entry chosen, its frame shown */
	showNode();
	showApp();
}

/* --- Themes: Waymaker's, the installed ones of the toolkits, Window Maker's ------------------ */

#define MAX_STYLES 256

enum { T_BUILTIN, T_LIVE, T_FILE, T_GTK, T_KDE };

typedef struct {
	int kind;
	char *name;	/* as listed */
	char *path;	/* the .style, the gtk.css or the .colors; of T_LIVE the toolkit */
	Bool swatched;	/* its colors read (when its row is first drawn) */
	RColor swatch[3];	/* the title bar of a focused window, a menu, what is chosen */
} Theme;

static struct {
	WMList *list;
	WMLabel *preview;
	WMPopUpButton *icons;	/* the themes of icons installed */
	WMLabel *iconsLabel;
	WMArray *iconIds;	/* of the items after the first */
	WMArray *covered;	/* the folders and files a .style stands for: not listed by themselves */
	WMHandlerID timer;	/* themes installed or removed: the lists made again */
	Theme themes[MAX_STYLES];
	int count;
	int rowTheme[MAX_STYLES + 8];	/* a row of the list -> its theme, -1: the heading of a group */
	int lastRow;	/* the row chosen before: a heading is passed over the way the choice went */
} th;

/* the groups of the list, in this order: Waymaker's own, the desktop's, GTK's, KDE's, Window Maker's */
static int kindRank(int kind)
{
	static const int rank[] = { [T_BUILTIN] = 0, [T_LIVE] = 1, [T_GTK] = 2, [T_KDE] = 3, [T_FILE] = 4 };

	return rank[kind];
}

static const char *kindTitle(int kind)
{
	static const char *const titles[] = { [T_BUILTIN] = "Waymaker", [T_LIVE] = N_("Following the desktop"),
					      [T_GTK] = N_("GTK themes"), [T_KDE] = N_("KDE color schemes"),
					      [T_FILE] = N_("Window Maker themes") };

	return _(titles[kind]);
}

/*
 * Every theme is a file where its kind has them, in the user's folder and in
 * those of $XDG_DATA_DIRS, and listed while it is there:
 *   waymaker/Themes/NAME.style         Waymaker's own
 *   waymaker/Styles/NAME.style         Window Maker's (and its .themed folders)
 *   waymaker/DesktopThemes/NAME.style  the look of a toolkit's theme, listed
 *                                   while what it Requires is installed
 *   themes/<name>/gtk-{3,4}.0       GTK's
 *   color-schemes/NAME.colors          Qt's
 * Besides Window Maker's keys, a .style of the first and the third says
 * ThemePair (the same in the other variant), ThemeDark, IconTheme, Group,
 * Requires and Covers (what it stands for, not listed again).
 */

/* the keys a theme sets: those of the old theme go before the new one comes */
static const char *const styleKeys[] = {
	"FTitleBack", "UTitleBack", "PTitleBack", "FTitleColor", "UTitleColor", "PTitleColor", "ResizebarBack",
	"TitleJustify", "MenuTitleBack", "MenuTitleColor", "MenuTextBack", "MenuTextColor", "MenuDisabledColor",
	"HighlightColor", "HighlightTextColor", "MenuStyle", "IconBack", "IconTitleColor", "IconTitleBack",
	"FrameBorderColor", "FrameFocusedBorderColor", "FrameSelectedBorderColor",
	"ClipTitleColor", "CClipTitleColor", "WindowTitleFont", "MenuTitleFont", "MenuTextFont", "ClipTitleFont",
	"IconTitleFont", "LargeDisplayFont", NULL,
};

/* the colors of the widgets of every libwings program (libwings/src/screen.c), in WMGLOBAL */
static const char *const widgetKeys[] = {
	"WidgetBackColor", "WidgetTextColor", "WidgetBaseColor", "WidgetSelectedColor",
	"WidgetSelectedTextColor", "WidgetAccentColor", "WidgetColors", NULL,
};

static WMPropList *styleValue(WMPropList *style, const char *key);
static int themeInUse(void);

static const char *styleText(WMPropList *style, const char *key)
{
	WMPropList *v = style ? styleValue(style, key) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static Bool isStyleFile(const char *path)
{
	size_t n = strlen(path);

	return n > 6 && strcmp(path + n - 6, ".style") == 0;
}

/* the theme of that name that says what it is paired with */
static int pairedTheme(const char *name)
{
	int i;

	for (i = 0; i < th.count; i++)
		if (th.themes[i].kind != T_FILE && isStyleFile(th.themes[i].path) && strcmp(th.themes[i].name, name) == 0)
			return i;
	return -1;
}

/* the variant wanted of a theme: itself, the one it is paired with (installed); NULL: it has none. New */
static char *pairOf(const char *theme, Bool dark)
{
	int used = themeInUse(), i = used >= 0 && th.themes[used].kind == T_FILE ? -1 : pairedTheme(theme);
	WMPropList *style = i >= 0 ? WMReadPropListFromFile(th.themes[i].path) : NULL;
	const char *isDarkOne = styleText(style, "ThemeDark"), *pair = styleText(style, "ThemePair");
	char *name = NULL;

	if (style && isYes(isDarkOne ? isDarkOne : "NO") == dark)
		name = wstrdup(theme);
	else if (pair && pairedTheme(pair) >= 0)
		name = wstrdup(pair);
	if (style)
		WMReleasePropList(style);
	return name;
}

static int byStyleNamePlain(const void *a, const void *b)
{
	return strcasecmp(*(char *const *)a, *(char *const *)b);
}

/* a path under the data folders (a theme's folder, a .colors file), there in one of them */
static Bool dataFileExists(const char *rel)
{
	char *found = wxdgfindfile(WXDGData, rel);
	Bool there = found != NULL;

	wfree(found);
	return there;
}

static Bool coveredByStyle(const char *rel)
{
	int i;

	for (i = 0; th.covered && i < WMGetArrayItemCount(th.covered); i++)
		if (strcmp(WMGetFromArray(th.covered, i), rel) == 0)
			return True;
	return False;
}

static void addTheme(int kind, const char *name, const char *path)
{
	int i;

	if (th.count >= MAX_STYLES)
		return;
	for (i = 0; i < th.count; i++)
		if (th.themes[i].kind == kind && strcasecmp(th.themes[i].name, name) == 0)
			return;	/* the first directory wins: the user's own */
	th.themes[th.count].kind = kind;
	th.themes[th.count].name = wstrdup(name);
	th.themes[th.count].path = wstrdup(path);
	th.count++;
}

/* Window Maker's .style files and .themed bundles of a directory */
static void addStyles(const char *dir)
{
	char *d = wexpandpath(dir);
	DIR *dp = d ? opendir(d) : NULL;
	struct dirent *e;

	while (dp && (e = readdir(dp)) != NULL) {
		size_t n = strlen(e->d_name);
		char *path = NULL, *name = NULL;

		if (n > 6 && strcmp(e->d_name + n - 6, ".style") == 0) {
			path = wstrprintf("%s/%s", d, e->d_name);
			name = wstrndup(e->d_name, n - 6);
		} else if (n > 7 && strcmp(e->d_name + n - 7, ".themed") == 0) {
			path = wstrprintf("%s/%s/style", d, e->d_name);
			name = wstrndup(e->d_name, n - 7);
		}
		if (path && access(path, R_OK) == 0)
			addTheme(T_FILE, name, path);
		wfree(path);
		wfree(name);
	}
	if (dp)
		closedir(dp);
	wfree(d);
}

/* GTK themes with colors of their own (gtk-3.0/gtk.css with @define-color), KDE color schemes */
/* the first file of css and those it imports from its folder that defines colors: new, NULL when none does */
static char *cssWithColors(const char *css, int depth)
{
	FILE *f = fopen(css, "r");
	char line[2048], *found = NULL;

	while (f && found == NULL && fgets(line, sizeof(line), f)) {
		char *p;

		if (strstr(line, "@define-color theme_bg_color")) {
			found = wstrdup(css);
		} else if (depth < 4 && (p = strstr(line, "@import")) != NULL && strstr(p, "://") == NULL &&
			   (p = strpbrk(p, "\"'")) != NULL) {
			char quote = *p++, *end = strchr(p, quote);
			const char *slash = strrchr(css, '/');

			if (end && slash) {
				char *other = p[0] == '/' ? wstrndup(p, (size_t)(end - p)) :
					wstrprintf("%.*s/%.*s", (int)(slash - css), css, (int)(end - p), p);

				found = cssWithColors(other, depth + 1);
				wfree(other);
			}
		}
	}
	if (f)
		fclose(f);
	return found;
}

/* Waymaker's themes and the looks of the toolkits' ones that are installed; what they stand for remembered */
static void addThemeFiles(const char *base, const char *folder)
{
	char *d = wstrprintf("%s/%s", base, folder);
	DIR *dp = opendir(d);
	struct dirent *e;
	int i;

	while (dp && (e = readdir(dp)) != NULL) {
		char *path, *name;
		WMPropList *style, *v;
		const char *group;
		Bool there = True;

		if (!isStyleFile(e->d_name))
			continue;
		path = wstrprintf("%s/%s", d, e->d_name);
		style = WMReadPropListFromFile(path);
		v = style && WMIsPLDictionary(style) ? styleValue(style, "Requires") : NULL;
		for (i = 0; v && WMIsPLArray(v) && i < WMGetPropListItemCount(v); i++)
			there = there && dataFileExists(WMGetFromPLString(WMGetFromPLArray(v, i)));
		if (style && WMIsPLDictionary(style) && there) {
			name = wstrndup(e->d_name, strlen(e->d_name) - 6);
			group = styleText(style, "Group");
			addTheme(group == NULL ? T_BUILTIN : strcasecmp(group, "Qt") == 0 ? T_KDE : T_GTK, name, path);
			wfree(name);
			v = styleValue(style, "Covers");
			for (i = 0; v && WMIsPLArray(v) && i < WMGetPropListItemCount(v); i++)
				WMAddToArray(th.covered, wstrdup(WMGetFromPLString(WMGetFromPLArray(v, i))));
		}
		if (style)
			WMReleasePropList(style);
		wfree(path);
	}
	if (dp)
		closedir(dp);
	wfree(d);
}

static void addDesktopThemes(const char *base, const char *themesFolder)
{
	char *d = wstrprintf("%s/%s", base, themesFolder), *k = wstrprintf("%s/color-schemes", base);
	DIR *dp = opendir(d);
	struct dirent *e;

	while (dp && (e = readdir(dp)) != NULL) {
		static const char *const versions[] = { "gtk-3.0", "gtk-4.0" };
		char *rel = wstrprintf("themes/%s", e->d_name), *colors = NULL;
		int v;

		for (v = 0; v < 2 && colors == NULL && e->d_name[0] != '.' && !coveredByStyle(rel); v++) {
			char *css = wstrprintf("%s/%s/%s/gtk.css", d, e->d_name, versions[v]);

			colors = cssWithColors(css, 0);
			wfree(css);
		}
		if (colors)
			addTheme(T_GTK, e->d_name, colors);
		wfree(colors);
		wfree(rel);
	}
	if (dp)
		closedir(dp);
	dp = opendir(k);
	while (dp && (e = readdir(dp)) != NULL) {
		size_t n = strlen(e->d_name);

		if (n > 7 && strcmp(e->d_name + n - 7, ".colors") == 0) {
			char *path = wstrprintf("%s/%s", k, e->d_name), *name = wstrndup(e->d_name, n - 7);
			char *rel = wstrprintf("color-schemes/%s", e->d_name);

			if (!coveredByStyle(rel))
				addTheme(T_KDE, name, path);
			wfree(rel);
			wfree(path);
			wfree(name);
		}
	}
	if (dp)
		closedir(dp);
	wfree(d);
	wfree(k);
}

static int byKindAndName(const void *a, const void *b)
{
	const Theme *x = a, *y = b;

	if (x->kind != y->kind)
		return kindRank(x->kind) - kindRank(y->kind);
	return x->kind == T_LIVE ? 0 : strcasecmp(x->name, y->name);
}

static void findStyles(void)
{
	const char *config = getenv("XDG_CONFIG_HOME");
	WMArray *data = wxdgsearchpath(WXDGData, NULL);
	Bool gtk = False, qt = False;
	char *own;
	int i;

	for (i = 0; i < th.count; i++) {
		wfree(th.themes[i].name);
		wfree(th.themes[i].path);
	}
	memset(th.themes, 0, sizeof(th.themes));
	th.count = 0;
	WMClearList(th.list);
	if (th.covered)
		WMFreeArray(th.covered);
	th.covered = WMCreateArrayWithDestructor(16, wfree);
	/* these first: what they stand for is not listed again */
	for (i = 0; i < WMGetArrayItemCount(data); i++) {
		addThemeFiles(WMGetFromArray(data, i), "waymaker/Themes");
		addThemeFiles(WMGetFromArray(data, i), "waymaker/DesktopThemes");
	}
	own = wstrprintf("%s/waymaker/Styles", config && *config ? config : "~/.config");
	addStyles(own);
	wfree(own);
	own = wexpandpath("~");
	addDesktopThemes(own, ".themes");
	wfree(own);
	for (i = 0; i < WMGetArrayItemCount(data); i++) {
		char *d = wstrprintf("%s/waymaker/Styles", (char *)WMGetFromArray(data, i));

		addStyles(d);
		wfree(d);
		addDesktopThemes(WMGetFromArray(data, i), "themes");
	}
	WMFreeArray(data);
	addStyles("~/GNUstep/Library/WindowMaker/Styles");
	addStyles("~/GNUstep/Library/WindowMaker/Themes");
	addStyles("/usr/share/WindowMaker/Styles");
	addStyles("/usr/share/WindowMaker/Themes");
	/* the colors of a toolkit followed as they change, while it has a theme here */
	for (i = 0; i < th.count; i++) {
		gtk = gtk || th.themes[i].kind == T_GTK;
		qt = qt || th.themes[i].kind == T_KDE;
	}
	if (gtk)
		addTheme(T_LIVE, "GTK", "gtk");
	if (qt)
		addTheme(T_LIVE, "Qt", "qt");
	qsort(th.themes, (size_t)th.count, sizeof(Theme), byKindAndName);
	/* each group under its heading (a row that cannot be chosen), the themes by their names */
	for (i = 0; i < th.count; i++) {
		int row;

		if (i == 0 || th.themes[i].kind != th.themes[i - 1].kind) {
			row = WMGetListNumberOfRows(th.list);
			WMAddListItem(th.list, kindTitle(th.themes[i].kind));
			WMGetListItem(th.list, row)->disabled = 1;
			th.rowTheme[row] = -1;
		}
		row = WMGetListNumberOfRows(th.list);
		WMAddListItem(th.list, th.themes[i].name);
		th.rowTheme[row] = i;
	}
}


/* the theme of a row of the list, -1: a heading or none */
static int themeOfRow(int row)
{
	return row >= 0 && row < WMGetListNumberOfRows(th.list) ? th.rowTheme[row] : -1;
}

static int rowOfTheme(int theme)
{
	int r;

	for (r = 0; r < WMGetListNumberOfRows(th.list); r++)
		if (th.rowTheme[r] == theme)
			return r;
	return -1;
}

/* the groups by name, kept with ThemeName: two of them may have a theme of the same name */
static const char *const kindNames[] = { [T_BUILTIN] = "waymaker", [T_LIVE] = "desktop", [T_GTK] = "gtk", [T_KDE] = "qt",
					 [T_FILE] = "windowmaker" };

/* the theme in use (ThemeName and ThemeGroup; without the group the first of that name) */
static int themeInUse(void)
{
	const char *current = stored("ThemeName"), *group = stored("ThemeGroup");
	int i;

	for (i = 0; current && i < th.count; i++)
		if (strcmp(th.themes[i].name, current) == 0 &&
		    (group == NULL || strcmp(group, kindNames[th.themes[i].kind]) == 0))
			return i;
	return -1;
}

static void putColor(WMPropList *d, const char *key, const char *color)
{
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePLString(color);

	WMPutInPLDictionary(d, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
}

static void putSolid(WMPropList *d, const char *key, const char *color)
{
	char *desc = wstrprintf("(solid, \"%s\")", color);
	WMPropList *k = WMCreatePLString(key), *v = WMCreatePropListFromDescription(desc);

	if (v)
		WMPutInPLDictionary(d, k, v);
	WMReleasePropList(k);
	if (v)
		WMReleasePropList(v);
	wfree(desc);
}

/* the style of colors: a background, its text, the dimmed text, the chosen ones */
static WMPropList *styleFromColors(const char *bg, const char *fg, const char *dim, const char *base,
				   const char *selBg, const char *selFg, const char *titleBg, const char *titleFg,
				   const char *inTitleBg, const char *inTitleFg)
{
	WMPropList *d = WMCreatePLDictionary(NULL, NULL);

	putSolid(d, "FTitleBack", titleBg);
	putSolid(d, "UTitleBack", inTitleBg);
	putSolid(d, "PTitleBack", titleBg);
	putColor(d, "FTitleColor", titleFg);
	putColor(d, "UTitleColor", inTitleFg);
	putColor(d, "PTitleColor", titleFg);
	putSolid(d, "ResizebarBack", bg);
	putSolid(d, "MenuTitleBack", titleBg);
	putColor(d, "MenuTitleColor", titleFg);
	putSolid(d, "MenuTextBack", base);
	putColor(d, "MenuTextColor", fg);
	putColor(d, "MenuDisabledColor", dim);
	putColor(d, "HighlightColor", selBg);
	putColor(d, "HighlightTextColor", selFg);
	putColor(d, "MenuStyle", "flat");
	putColor(d, "TitleJustify", "center");
	putSolid(d, "IconBack", bg);
	putColor(d, "ClipTitleColor", fg);
	putColor(d, "CClipTitleColor", dim);
	/* the widgets of libwings programs, WPrefs first */
	putColor(d, "WidgetBackColor", bg);
	putColor(d, "WidgetTextColor", fg);
	putColor(d, "WidgetBaseColor", base);
	putColor(d, "WidgetSelectedColor", selBg);
	putColor(d, "WidgetSelectedTextColor", selFg);
	putColor(d, "WidgetAccentColor", selBg);
	return d;
}

/* a color of gtk.css: @define-color name value; (named colors of the same file too) */
static char *gtkColor(const char *css, const char *name, const char *fallback)
{
	FILE *f = fopen(css, "r");
	char line[512], key[96], *found = NULL;

	snprintf(key, sizeof(key), "@define-color %s ", name);
	while (f && found == NULL && fgets(line, sizeof(line), f)) {
		char *p = strstr(line, key), *end;

		if (p == NULL)
			continue;
		p += strlen(key);
		while (*p == ' ')
			p++;
		end = strpbrk(p, ";\n");
		if (end)
			*end = 0;
		if (*p == '@') {
			if (f)
				fclose(f);
			return gtkColor(css, p + 1, fallback);
		}
		if (*p == '#' || strncmp(p, "rgb", 3) == 0)
			found = wstrdup(p);
	}
	if (f)
		fclose(f);
	if (found && strncmp(found, "rgb", 3) == 0) {
		/* rgb(r, g, b) or rgba(...): as #rrggbb */
		int r = 0, g = 0, b = 0;
		char *q = strchr(found, '(');

		if (q && sscanf(q + 1, "%d , %d , %d", &r, &g, &b) == 3) {
			wfree(found);
			found = wstrprintf("#%02x%02x%02x", r & 255, g & 255, b & 255);
		}
	}
	return found ? found : wstrdup(fallback);
}

/* a color of a KDE scheme: [section] key=r,g,b */
static char *kdeColor(const char *path, const char *section, const char *name, const char *fallback)
{
	FILE *f = fopen(path, "r");
	char line[512], want[96], *found = NULL;
	Bool in = False;

	snprintf(want, sizeof(want), "[%s]", section);
	while (f && found == NULL && fgets(line, sizeof(line), f)) {
		int r, g, b;
		size_t n = strlen(name);

		if (line[0] == '[') {
			in = strncmp(line, want, strlen(want)) == 0;
			continue;
		}
		if (in && strncmp(line, name, n) == 0 && line[n] == '=' && sscanf(line + n + 1, "%d,%d,%d", &r, &g, &b) == 3)
			found = wstrprintf("#%02x%02x%02x", r & 255, g & 255, b & 255);
	}
	if (f)
		fclose(f);
	return found ? found : wstrdup(fallback);
}

/* a + (b - a) t of two "#rrggbb", into out */
static void mixHex(const char *a, const char *b, double t, char out[8])
{
	RColor x = { 0, 0, 0, 255 }, y = { 0, 0, 0, 255 };

	RParseColor(a, &x);
	RParseColor(b, &y);
	snprintf(out, 8, "#%02x%02x%02x", (int)(x.red + (y.red - x.red) * t + 0.5),
		 (int)(x.green + (y.green - x.green) * t + 0.5), (int)(x.blue + (y.blue - x.blue) * t + 0.5));
}

/*
 * The colors of the GTK or the Qt theme of the desktop: the style of
 * Waymaker made of them as of now (title bars a shade apart from the face,
 * as the themes of our own), and WidgetColors, so the widgets of every
 * libwings program follow the theme as it changes.
 */
static WMPropList *liveStyle(const char *toolkit)
{
	WMDesktopColors c;
	WMPropList *pl, *k, *v;
	char dim[8], title[8], inTitle[8];

	if (!WMGetDesktopColors(toolkit, &c))
		return NULL;
	mixHex(c.windowText, c.window, 0.55, dim);
	mixHex(c.window, c.dark ? "#ffffff" : "#000000", c.dark ? 0.06 : 0.11, title);
	mixHex(c.window, c.dark ? "#000000" : "#ffffff", 0.03, inTitle);
	pl = styleFromColors(c.window, c.windowText, dim, c.base, c.selected, c.selectedText, title, c.windowText,
			     inTitle, dim);
	k = WMCreatePLString("WidgetColors");
	v = WMCreatePLString(toolkit);
	WMPutInPLDictionary(pl, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	k = WMCreatePLString("WidgetAccentColor");
	v = WMCreatePLString(c.accent);
	WMPutInPLDictionary(pl, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	return pl;
}

static WMPropList *styleOf(int row)
{
	Theme *t;
	WMPropList *pl = NULL;

	if (row < 0 || row >= th.count)
		return NULL;
	t = &th.themes[row];
	if (t->kind == T_BUILTIN || t->kind == T_FILE || isStyleFile(t->path)) {
		pl = WMReadPropListFromFile(t->path);
		if (pl && !WMIsPLDictionary(pl)) {
			WMReleasePropList(pl);
			pl = NULL;
		}
	} else if (t->kind == T_LIVE) {
		pl = liveStyle(t->path);
	} else if (t->kind == T_GTK) {
		char *bg = gtkColor(t->path, "theme_bg_color", "#f6f5f4"), *fg = gtkColor(t->path, "theme_fg_color", "#2e3436");
		char *base = gtkColor(t->path, "theme_base_color", "#ffffff");
		char *selBg = gtkColor(t->path, "theme_selected_bg_color", "#3584e4");
		char *selFg = gtkColor(t->path, "theme_selected_fg_color", "#ffffff");
		char *dim = gtkColor(t->path, "insensitive_fg_color", "#929595");
		char *hbBg = gtkColor(t->path, "headerbar_bg_color", bg), *hbFg = gtkColor(t->path, "headerbar_fg_color", fg);

		pl = styleFromColors(bg, fg, dim, base, selBg, selFg, hbBg, hbFg, bg, dim);
		wfree(bg);
		wfree(fg);
		wfree(base);
		wfree(selBg);
		wfree(selFg);
		wfree(dim);
		wfree(hbBg);
		wfree(hbFg);
	} else {
		char *bg = kdeColor(t->path, "Colors:Window", "BackgroundNormal", "#eff0f1");
		char *fg = kdeColor(t->path, "Colors:Window", "ForegroundNormal", "#232629");
		char *dim = kdeColor(t->path, "Colors:Window", "ForegroundInactive", "#7f8c8d");
		char *base = kdeColor(t->path, "Colors:View", "BackgroundNormal", "#ffffff");
		char *selBg = kdeColor(t->path, "Colors:Selection", "BackgroundNormal", "#3daee9");
		char *selFg = kdeColor(t->path, "Colors:Selection", "ForegroundNormal", "#ffffff");
		char *aBg = kdeColor(t->path, "WM", "activeBackground", bg), *aFg = kdeColor(t->path, "WM", "activeForeground", fg);
		char *iBg = kdeColor(t->path, "WM", "inactiveBackground", bg);
		char *iFg = kdeColor(t->path, "WM", "inactiveForeground", dim);

		pl = styleFromColors(bg, fg, dim, base, selBg, selFg, aBg, aFg, iBg, iFg);
		wfree(bg);
		wfree(fg);
		wfree(dim);
		wfree(base);
		wfree(selBg);
		wfree(selFg);
		wfree(aBg);
		wfree(aFg);
		wfree(iBg);
		wfree(iFg);
	}
	if (pl && !WMIsPLDictionary(pl)) {
		WMReleasePropList(pl);
		pl = NULL;
	}
	return pl;
}

static WMPropList *styleValue(WMPropList *style, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = WMGetFromPLDictionary(style, k);

	WMReleasePropList(k);
	return v;
}

static WMColor *styleColor(WMPropList *style, const char *key, const char *fallback)
{
	WMPropList *v = *key ? styleValue(style, key) : NULL;
	RColor c = { 0, 0, 0, 255 };

	if (!(v && WMIsPLString(v) && RParseColor(WMGetFromPLString(v), &c)))
		RParseColor(fallback, &c);
	return WMCreateRGBColor(wp.scr, (unsigned short)(c.red * 257), (unsigned short)(c.green * 257),
				(unsigned short)(c.blue * 257), True);
}

static void paintTexture(WMPainter *p, WMPropList *style, const char *key, int x, int y, int w, int h,
			 const char *fallback, Bool relief)
{
	WMPropList *t = styleValue(style, key);
	RImage *img = t ? WMRenderTexture(t, (unsigned)w, (unsigned)h) : NULL;

	if (img) {
		WMPaintRImage(p, img, x, y);
		RReleaseImage(img);
	} else {
		WMColor *c = styleColor(style, "", fallback);

		WMPaintFillRect(p, c, x, y, (unsigned)w, (unsigned)h);
		WMReleaseColor(c);
	}
	if (relief)
		WMPaintRelief(p, x, y, (unsigned)w, (unsigned)h, WRRaised);
}

/* how the theme looks: two windows' title bars, a menu with an entry lit, an icon */
static void showStyle(WMWidget *w, void *data)
{
	int pw = 330, ph = 190, i;
	uint32_t *pixels = wmalloc(sizeof(uint32_t) * (size_t)pw * (size_t)ph);
	WMPropList *style = styleOf(themeOfRow(WMGetListSelectedItemRow(th.list))), *ms;
	WMPainter *p;
	WMFont *bold = WMBoldSystemFontOfSize(wp.scr, 12), *font = WMSystemFontOfSize(wp.scr, 12);
	RImage *img;
	WMPixmap *pix;
	Bool flat;

	(void)w;
	(void)data;
	if (style == NULL) {
		wfree(pixels);
		WMReleaseFont(bold);
		WMReleaseFont(font);
		return;
	}
	ms = styleValue(style, "MenuStyle");
	flat = ms && WMIsPLString(ms) && strcasecmp(WMGetFromPLString(ms), "flat") == 0;
	p = WMCreateImagePainter(wp.scr, pixels, (unsigned)pw, (unsigned)ph, (unsigned)pw, 1.0);
	{
		/* the background chosen, not the theme's: themes do not change it here */
		WMColor *back = WMCreateRGBColor(wp.scr, 0x5050, 0x5050, 0x7575, True);
		WMPropList *wb = ap.option ? WMCreatePropListFromDescription(ap.option->value) : NULL;
		RImage *wimg = wb ? WMRenderTexture(wb, (unsigned)pw, (unsigned)ph) : NULL;

		if (wb)
			WMReleasePropList(wb);

		WMPaintFillRect(p, back, 0, 0, (unsigned)pw, (unsigned)ph);
		if (wimg) {
			WMPaintRImage(p, wimg, 0, 0);
			RReleaseImage(wimg);
		}
		WMReleaseColor(back);
	}
	for (i = 0; i < 2; i++) {
		WMColor *c = styleColor(style, i == 0 ? "FTitleColor" : "UTitleColor", i == 0 ? "white" : "black");
		int y = 12 + i * 32;

		paintTexture(p, style, i == 0 ? "FTitleBack" : "UTitleBack", 12, y, 190, 24, i == 0 ? "black" : "gray",
			     !flat);
		const char *name = i == 0 ? _("Focused Window") : _("Unfocused Window");

		WMPaintString(p, bold, c, 12 + (190 - WMWidthOfString(bold, name, -1)) / 2,
			      y + (24 - (int)WMFontHeight(bold)) / 2, name, -1);
		WMReleaseColor(c);
	}
	{
		WMColor *tc = styleColor(style, "MenuTitleColor", "white"), *xc = styleColor(style, "MenuTextColor", "black");
		WMColor *hc = styleColor(style, "HighlightColor", "white"), *htc = styleColor(style, "HighlightTextColor", "black");
		WMColor *dc = styleColor(style, "MenuDisabledColor", "gray40");
		static const char *const entries[] = { N_("Applications"), N_("Terminal"), N_("Workspaces"), N_("Disabled") };
		int y = 84;

		paintTexture(p, style, "MenuTitleBack", 12, y, 160, 22, "black", !flat);
		WMPaintString(p, bold, tc, 18, y + (22 - (int)WMFontHeight(bold)) / 2, _("Menu"), -1);
		for (i = 0; i < 4; i++) {
			int ey = y + 22 + i * 20;

			if (i == 1)
				WMPaintFillRect(p, hc, 12, ey, 160, 20);
			else
				paintTexture(p, style, "MenuTextBack", 12, ey, 160, 20, "gray", !flat);
			WMPaintString(p, font, i == 1 ? htc : i == 3 ? dc : xc, 18, ey + (20 - (int)WMFontHeight(font)) / 2,
				      _(entries[i]), -1);
		}
		WMReleaseColor(tc);
		WMReleaseColor(xc);
		WMReleaseColor(hc);
		WMReleaseColor(htc);
		WMReleaseColor(dc);
	}
	paintTexture(p, style, "IconBack", 220, 84, 64, 64, "gray", True);
	{
		WMPixmap *logo = WMCreatePixmapFromIconName(wp.scr, "waymaker", 48);

		if (logo) {
			WMPaintPixmap(p, logo, 228, 92);
			WMReleasePixmap(logo);
		}
	}
	WMDestroyPainter(p);
	img = RCreateImage((unsigned)pw, (unsigned)ph, 0);
	for (i = 0; img && i < pw * ph; i++) {
		unsigned char *d = img->data + (size_t)i * 3;

		d[0] = (unsigned char)(pixels[i] >> 16);
		d[1] = (unsigned char)(pixels[i] >> 8);
		d[2] = (unsigned char)pixels[i];
	}
	pix = img ? WMCreatePixmapFromRImage(wp.scr, img, 0) : NULL;
	if (pix) {
		WMSetLabelImage(th.preview, pix);
		WMReleasePixmap(pix);
	}
	if (img)
		RReleaseImage(img);
	wfree(pixels);
	WMReleaseFont(bold);
	WMReleaseFont(font);
	WMReleasePropList(style);
}

/*
 * As setstyle: the keys of the old theme out, every key of the new one in,
 * saved (Waymaker takes them at once). The background is not the theme's
 * to change: WorkspaceBack of the style is left out.
 */
static void paintSidebar(void);
static void reloadSectionIcons(void);

static Bool inList(const char *const *list, const char *key)
{
	int i;

	for (i = 0; list[i]; i++)
		if (strcmp(list[i], key) == 0)
			return True;
	return False;
}

/*
 * The values read again after a theme was written: the theme's keys take
 * what it wrote, the changes not yet saved on the other pages stay (for
 * Save or Revert).
 */
static void reloadStyleValues(void)
{
	char **pending = calloc(NOPTIONS, sizeof(char *));
	int i;

	for (i = 0; pending && i < NOPTIONS; i++)
		if (strcmp(options[i].value, options[i].saved) != 0 && !inList(styleKeys, options[i].key) &&
		    !inList(widgetKeys, options[i].key) && strcmp(options[i].key, "ThemeName") != 0)
			pending[i] = strdup(options[i].value);
	loadValues();
	for (i = 0; pending && i < NOPTIONS; i++)
		if (pending[i]) {
			setValue(&options[i], pending[i]);
			free(pending[i]);
		}
	free(pending);
}

/* what a .style says of itself: not settings */
static const char *const aboutKeys[] = { "ThemePair", "ThemeDark", "Group", "Requires", "Covers", NULL };

static Bool iconThemeExists(const char *id)
{
	WMArray *all = WMListIconThemes();
	Bool found = False;
	int i;

	for (i = 0; id && i < WMGetArrayItemCount(all); i++)
		found = found || strcmp(WMGetFromArray(all, i), id) == 0;
	WMFreeArray(all);
	return found;
}

static void showIconThemes(void);
static void chooseIcons(const char *id, int theme);
static const char *chosenIcons(void);
static char *iconsOfTheme(int theme);

static void applyStyle(WMPropList *style, const char *name, int kind)
{
	WMPropList *keys = WMGetPLDictionaryKeys(style), *v;
	char *path = wdefaultspathfordomain("WMGLOBAL");
	WMUserDefaults *global = WMGetDefaultsFromPath(path);
	int i;

	wfree(path);
	for (i = 0; styleKeys[i]; i++)
		WMRemoveUDObjectForKey(wp.db, styleKeys[i]);
	for (i = 0; widgetKeys[i]; i++)
		WMRemoveUDObjectForKey(global, widgetKeys[i]);
	for (i = 0; i < WMGetPropListItemCount(keys); i++) {
		WMPropList *k = WMGetFromPLArray(keys, i);
		const char *key = WMGetFromPLString(k);

		/* the widgets' colors to WMGLOBAL, read by every libwings program; the rest is Waymaker's */
		if (strcmp(key, "IconTheme") == 0) {
			;	/* the icons chosen beside the list (chooseIcons) */
		} else if (inList(aboutKeys, key))
			;
		else if (strncmp(key, "Widget", 6) == 0)
			WMSetUDObjectForKey(global, WMGetFromPLDictionary(style, k), key);
		else if (strcmp(key, "WorkspaceBack") != 0)
			WMSetUDObjectForKey(wp.db, WMGetFromPLDictionary(style, k), key);
	}
	WMReleasePropList(keys);
	v = WMCreatePLString(name);
	WMSetUDObjectForKey(wp.db, v, "ThemeName");
	WMReleasePropList(v);
	WMSetUDStringForKey(wp.db, kindNames[kind], "ThemeGroup");
	WMSaveUserDefaults(global);
	WMSaveUserDefaults(wp.db);
	reloadStyleValues();
	fillMonitorChoices();
	/* WPrefs itself in the new colors at once */
	WMReloadWidgetPalette(wp.scr);
	paintSidebar();
	reloadSectionIcons();
}

/* the other variant of the theme: its icons too, unless others were chosen in place of the theme's */
static void selectThemeRow(int theme);

static void applyPaired(const char *name)
{
	int i = pairedTheme(name), used = themeInUse();
	int shown = th.list ? themeOfRow(WMGetListSelectedItemRow(th.list)) : -1;
	WMPropList *style = i >= 0 ? WMReadPropListFromFile(th.themes[i].path) : NULL;
	char *was = used >= 0 ? iconsOfTheme(used) : NULL, *icons = i >= 0 ? iconsOfTheme(i) : NULL;
	const char *now = chosenIcons();
	Bool own = now == NULL || (was && strcmp(was, now) == 0);

	if (style) {
		/* Automatic stays so: those of the other variant */
		if (own && (icons || now == NULL))
			chooseIcons(now ? icons : NULL, i);
		applyStyle(style, name, th.themes[i].kind);
		WMReleasePropList(style);
		showIconThemes();
		if (th.list && (shown < 0 || shown == used))
			selectThemeRow(i);	/* the row chosen goes with the theme in use; another one looked at stays */
		if (th.list)
			WMRedisplayWidget(th.list);
	}
	wfree(was);
	wfree(icons);
}

/* --- The applications: GTK, libadwaita, Qt and Firefox follow the theme --------------------- */

static Bool endsWithDark(const char *name, size_t *base)
{
	size_t n = strlen(name);

	if (n > 5 && strcasecmp(name + n - 4, "dark") == 0 && (name[n - 5] == ' ' || name[n - 5] == '-')) {
		*base = n - 5;
		return True;
	}
	*base = n;
	return False;
}

static Bool hasGtkTheme(const char *themes, const char *name)
{
	char *d = wexpandpath(themes), *path = wstrprintf("%s/%s/gtk-3.0", d, name);
	Bool found = access(path, R_OK) == 0;

	wfree(path);
	wfree(d);
	return found;
}

/* a GTK 3 theme of that name: GTK's own, or one in ~/.themes or the themes of the data directories */
static Bool gtkThemeExists(const char *name)
{
	const char *dataHome = getenv("XDG_DATA_HOME"), *dirs = getenv("XDG_DATA_DIRS");
	char *list, *p, *next, *d;
	Bool found;

	/* those GTK 3 has inside itself */
	if (strcmp(name, "Adwaita") == 0 || strcmp(name, "Adwaita-dark") == 0 || strcmp(name, "HighContrast") == 0 ||
	    strcmp(name, "HighContrastInverse") == 0)
		return True;
	d = wstrprintf("%s/themes", dataHome && *dataHome ? dataHome : "~/.local/share");
	found = hasGtkTheme("~/.themes", name) || hasGtkTheme(d, name);
	wfree(d);
	list = wstrdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	for (p = list; !found && p && *p; p = next) {
		next = strchr(p, ':');
		if (next)
			*next++ = 0;
		d = wstrprintf("%s/themes", p);
		found = hasGtkTheme(d, name);
		wfree(d);
	}
	wfree(list);
	return found;
}

/*
 * The GTK theme of a Waymaker theme: the GTK theme of that name in the
 * variant wanted ("Arc-Dark" for Arc dark,
 * "Waymaker-Dark" for Waymaker Dark), else Waymaker's in that variant.
 */
static char *gtkThemeFor(const char *theme, Bool dark)
{
	size_t n;
	Bool themeDark = endsWithDark(theme, &n);
	char *base = wstrndup(theme, n), *name;
	int i;

	for (i = 0; base[i]; i++)
		if (base[i] == ' ')
			base[i] = '-';
	if (themeDark == dark && gtkThemeExists(theme))
		name = wstrdup(theme);
	else if (!dark)
		name = gtkThemeExists(base) ? wstrdup(base) : NULL;
	else {
		name = wstrprintf("%s-dark", base);
		if (!gtkThemeExists(name)) {
			wfree(name);
			name = wstrprintf("%s-Dark", base);
			if (!gtkThemeExists(name)) {
				wfree(name);
				name = NULL;
			}
		}
	}
	wfree(base);
	if (name == NULL)	/* Waymaker's own colors; without them, what the toolkit has inside itself */
		name = wstrdup(gtkThemeExists(dark ? OWN_THEME "-Dark" : OWN_THEME) ? (dark ? OWN_THEME "-Dark" : OWN_THEME) :
			       dark ? "Adwaita-dark" : "Adwaita");
	return name;
}

static void runQuietly(char *const argv[])
{
	pid_t pid = fork();

	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);

		if (null >= 0) {
			dup2(null, 0);
			dup2(null, 1);
			dup2(null, 2);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

/*
 * KDE applications (Dolphin, Kate, Konsole...) take the colors of their
 * views, the names of the files and folders among them, from the color
 * scheme in kdeglobals, not from the GTK theme. No scheme is named here:
 * the .colors files installed ($XDG_DATA_HOME and $XDG_DATA_DIRS
 * color-schemes) are read and the one that fits the theme is chosen, by
 * its file name or its Name ("Some Dark", "SomeDark", "some-dark"
 * are the same), else one of the same family in the variant wanted
 * ("Some" light: "Some Light"), else any of that variant, light or dark
 * as the background of its views. Its groups are copied into kdeglobals,
 * and the running programs told on the session bus, no program run.
 */

/* a name to compare: lower case, letters and digits only */
static char *schemeKey(const char *name)
{
	char *k = wmalloc(strlen(name) + 1);
	int n = 0;

	for (; *name; name++)
		if (isalnum((unsigned char)*name))
			k[n++] = (char)tolower((unsigned char)*name);
	k[n] = 0;
	return k;
}

/* the key without the variant at its end ("breezedark", "breezelight": "breeze") */
static void stripVariant(char *k)
{
	static const char *const variants[] = { "dark", "light", NULL };
	size_t n = strlen(k), v;
	int i;

	for (i = 0; variants[i]; i++) {
		v = strlen(variants[i]);
		if (n > v && strcmp(k + n - v, variants[i]) == 0) {
			k[n - v] = 0;
			return;
		}
	}
}

typedef struct {
	char *path, *id;	/* the file, and its name without .colors (the ColorScheme of kdeglobals) */
	int score, dir;	/* how well it fits, the directory it was found in */
} KdeScheme;

/* what a .colors file says: its Name and whether the background of its views is dark */
static Bool readKdeScheme(const char *path, char **name, Bool *dark)
{
	FILE *f = fopen(path, "r");
	char line[512], group[512] = "";
	int r, g, b;
	Bool colors = False;

	*name = NULL;
	*dark = False;
	if (f == NULL)
		return False;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == '[') {
			snprintf(group, sizeof(group), "%s", line);
			continue;
		}
		if (strcmp(group, "[General]") == 0 && strncmp(line, "Name=", 5) == 0 && *name == NULL)
			*name = wstrdup(line + 5);
		else if (strcmp(group, "[Colors:View]") == 0 && strncmp(line, "BackgroundNormal=", 17) == 0 &&
			 sscanf(line + 17, "%d,%d,%d", &r, &g, &b) == 3) {
			*dark = r * 299 + g * 587 + b * 114 < 128 * 1000;
			colors = True;
		}
	}
	fclose(f);
	if (!colors) {
		wfree(*name);
		*name = NULL;
	}
	return colors;
}

static void scoreKdeSchemes(const char *dir, int dirIndex, const char *themeKey, const char *familyKey,
			    Bool dark, KdeScheme *best)
{
	DIR *d = opendir(dir);
	struct dirent *e;

	if (d == NULL)
		return;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		char *path, *name, *id, *idKey, *nameKey;
		Bool schemeDark;
		int score;

		if (n <= 7 || strcmp(e->d_name + n - 7, ".colors") != 0)
			continue;
		path = wstrprintf("%s/%s", dir, e->d_name);
		if (!readKdeScheme(path, &name, &schemeDark)) {
			wfree(path);
			continue;
		}
		id = wstrndup(e->d_name, n - 7);
		idKey = schemeKey(id);
		nameKey = schemeKey(name ? name : id);
		if (schemeDark != dark)
			score = 0;	/* never the other variant: its text would not be read on that background */
		else if (strcmp(idKey, themeKey) == 0 || strcmp(nameKey, themeKey) == 0)
			score = 4;
		else {
			stripVariant(idKey);
			stripVariant(nameKey);
			if (*familyKey && (strcmp(idKey, familyKey) == 0 || strcmp(nameKey, familyKey) == 0))
				score = 3;
			else if (*familyKey && (strncmp(idKey, familyKey, strlen(familyKey)) == 0 ||
						strncmp(familyKey, idKey, strlen(idKey)) == 0))
				score = 2;
			else
				score = 1;
		}
		/* on a tie the first directory (the user's), then the name: the same choice each time */
		if (score > best->score ||
		    (score > 0 && score == best->score && dirIndex == best->dir && strcmp(id, best->id) < 0)) {
			wfree(best->path);
			wfree(best->id);
			best->path = path;
			best->id = id;
			best->score = score;
			best->dir = dirIndex;
			path = id = NULL;
		}
		wfree(path);
		wfree(id);
		wfree(idKey);
		wfree(nameKey);
		wfree(name);
	}
	closedir(d);
}
/* the color scheme that fits the theme, in the variant wanted; NULL when none is installed */
static Bool findKdeScheme(const char *theme, Bool dark, KdeScheme *best)
{
	const char *dataHome = getenv("XDG_DATA_HOME"), *dirs = getenv("XDG_DATA_DIRS");
	char *themeKey = schemeKey(theme), *familyKey = schemeKey(theme), *list, *p, *next, *d, *home;
	int i = 0;

	stripVariant(familyKey);
	memset(best, 0, sizeof(*best));
	home = wexpandpath(dataHome && *dataHome ? dataHome : "~/.local/share");
	d = wstrprintf("%s/color-schemes", home);
	scoreKdeSchemes(d, i++, themeKey, familyKey, dark, best);
	wfree(d);
	wfree(home);
	list = wstrdup(dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	for (p = list; p && *p; p = next) {
		next = strchr(p, ':');
		if (next)
			*next++ = 0;
		d = wstrprintf("%s/color-schemes", p);
		scoreKdeSchemes(d, i++, themeKey, familyKey, dark, best);
		wfree(d);
	}
	wfree(list);
	wfree(themeKey);
	wfree(familyKey);
	return best->path != NULL;
}

/* the groups that a color scheme sets: [Colors:*], [ColorEffects:*], [WM] */
static Bool isSchemeGroup(const char *line)
{
	return strncmp(line, "[Colors:", 8) == 0 || strncmp(line, "[ColorEffects:", 14) == 0 ||
	       strncmp(line, "[WM]", 4) == 0;
}

static void copyKdeScheme(const char *colors, const char *scheme)
{
	const char *cfgHome = getenv("XDG_CONFIG_HOME");
	char *cfg, *path, *tmp, line[1024];
	FILE *in, *src, *out;
	Bool skip = False, general = False, named = False, any = False;

	cfg = wexpandpath(cfgHome && *cfgHome ? cfgHome : "~/.config");
	path = wstrprintf("%s/kdeglobals", cfg);
	tmp = wstrprintf("%s/kdeglobals.waymaker", cfg);
	out = fopen(tmp, "w");
	if (out) {
		/*
		 * What was there, without the groups of the old scheme and its name.
		 * Its blank lines too: one is written before each group, so that
		 * applying a theme again and again does not pile them up.
		 */
		in = fopen(path, "r");
		while (in && fgets(line, sizeof(line), in)) {
			if (line[strspn(line, " \t\r\n")] == 0)
				continue;
			if (line[0] == '[') {
				skip = isSchemeGroup(line);
				general = strncmp(line, "[General]", 9) == 0;
				if (!skip) {
					fprintf(out, "%s%s", any ? "\n" : "", line);
					any = True;
				}
				if (general) {
					fprintf(out, "ColorScheme=%s\n", scheme);
					named = True;
				}
				continue;
			}
			if (skip || (general && (strncmp(line, "ColorScheme=", 12) == 0 ||
						 strncmp(line, "ColorSchemeHash=", 16) == 0)))
				continue;
			fputs(line, out);
			any = True;
		}
		if (in)
			fclose(in);
		/* the name of the scheme, the reason [General] is there when the file had none */
		if (!named) {
			fprintf(out, "%s[General]\nColorScheme=%s\n", any ? "\n" : "", scheme);
			any = True;
		}
		/* then those of the new one */
		src = fopen(colors, "r");
		skip = True;
		while (src && fgets(line, sizeof(line), src)) {
			if (line[strspn(line, " \t\r\n")] == 0)
				continue;
			if (line[0] == '[') {
				skip = !isSchemeGroup(line);
				if (!skip)
					fputs("\n", out);
			}
			if (!skip)
				fputs(line, out);
		}
		if (src)
			fclose(src);
		if (fclose(out) == 0)
			rename(tmp, path);
		else
			unlink(tmp);
	}
	wfree(tmp);
	wfree(path);
	wfree(cfg);
}

/* a key of a group of a settings file of the user's (ini), the rest of the file kept; existing: not made when missing */
static void setConfigValue(const char *file, const char *group, const char *key, const char *value, Bool existing)
{
	char *path = wxdguserdir(WXDGConfig, file), *tmp, line[1024];
	FILE *in = fopen(path, "r"), *out;
	size_t n = strlen(key), g = strlen(group);
	Bool inGroup = False, done = False;

	if (in == NULL && existing) {
		wfree(path);
		return;
	}
	tmp = wstrconcat(path, ".waymaker");
	out = fopen(tmp, "w");

	while (in && out && fgets(line, sizeof(line), in)) {
		if (line[0] == '[') {
			inGroup = strncmp(line, group, g) == 0 && (line[g] == '\n' || line[g] == 0);
			fputs(line, out);
			if (inGroup && !done) {
				fprintf(out, "%s=%s\n", key, value);
				done = True;
			}
		} else if (!(inGroup && strncmp(line, key, n) == 0 && line[n + strspn(line + n, " \t")] == '=')) {
			fputs(line, out);	/* the key's line, "key=value" or "key = value", is the one written */
		}
	}
	if (out && !done)
		fprintf(out, "\n%s\n%s=%s\n", group, key, value);
	if (in)
		fclose(in);
	if (out && fclose(out) == 0)
		rename(tmp, path);
	else
		unlink(tmp);
	wfree(tmp);
	wfree(path);
}

/* a key of a group of kdeglobals */
static void setKdeValue(const char *group, const char *key, const char *value)
{
	setConfigValue("kdeglobals", group, key, value, False);
}

static void syncKde(Bool dark, const char *theme)
{
	KdeScheme scheme;
	/* KGlobalSettings::PaletteChanged: the running KDE and Qt programs read kdeglobals again */
	static const int paletteChanged[] = { 0, 0 };

	if (!findKdeScheme(theme, dark, &scheme))
		return;	/* no KDE color scheme installed: no KDE application to follow */
	copyKdeScheme(scheme.path, scheme.id);
	WMEmitSessionSignal("/KGlobalSettings", "org.kde.KGlobalSettings", "notifyChange", paletteChanged, 2);
	wfree(scheme.path);
	wfree(scheme.id);
}

/*
 * The icons given to the applications: the settings (GTK through the
 * portal), kdeglobals (Qt and KDE ones), and GTK's settings.ini where there
 * is one (read before the others when no settings daemon runs). Waymaker's
 * own too: what they lack comes from the themes they inherit (Breeze).
 */
static void syncIcons(const char *id)
{
	char *set[] = { "gsettings", "set", "org.gnome.desktop.interface", "icon-theme", (char *)id, NULL };

	if (wp.headless || id == NULL || *id == 0)
		return;
	runQuietly(set);
	setKdeValue("[Icons]", "Theme", id);
	setConfigValue("gtk-3.0/settings.ini", "[Settings]", "gtk-icon-theme-name", id, True);
	setConfigValue("gtk-4.0/settings.ini", "[Settings]", "gtk-icon-theme-name", id, True);
}

/*
 * The pointer of the applications, the compositor's (CursorTheme,
 * CursorSize): the settings (GTK through the portal), GTK's settings.ini
 * where there is one, kcminputrc (Qt and KDE ones). The system's default
 * is the theme named default, which libXcursor and the toolkits look up
 * as the compositor does.
 */
static void syncCursor(void)
{
	Option *t = optionByKey("CursorTheme"), *z = optionByKey("CursorSize");
	char *theme = (char *)(t && *t->value ? t->value : "default"), *size = (char *)(z && *z->value ? z->value : "24");
	char *setTheme[] = { "gsettings", "set", "org.gnome.desktop.interface", "cursor-theme", theme, NULL };
	char *setSize[] = { "gsettings", "set", "org.gnome.desktop.interface", "cursor-size", size, NULL };

	if (wp.headless)
		return;
	runQuietly(setTheme);
	runQuietly(setSize);
	setConfigValue("gtk-3.0/settings.ini", "[Settings]", "gtk-cursor-theme-name", theme, True);
	setConfigValue("gtk-3.0/settings.ini", "[Settings]", "gtk-cursor-theme-size", size, True);
	setConfigValue("gtk-4.0/settings.ini", "[Settings]", "gtk-cursor-theme-name", theme, True);
	setConfigValue("gtk-4.0/settings.ini", "[Settings]", "gtk-cursor-theme-size", size, True);
	setConfigValue("kcminputrc", "[Mouse]", "cursorTheme", theme, False);
	setConfigValue("kcminputrc", "[Mouse]", "cursorSize", size, False);
}

/* a font of the preferences ("Waymaker Sans:bold:pixelsize=12") taken apart: its family, its size in points, bold */
static void fontParts(const char *name, char *family, size_t size, int *points, Bool *bold)
{
	const char *colon = strchr(name, ':'), *p;
	size_t n = colon ? (size_t)(colon - name) : strlen(name);
	double pt = 10;

	snprintf(family, size, "%.*s", (int)n, name);
	*bold = False;
	for (p = colon; p && *p; p = strchr(p + 1, ':')) {
		const char *f = p + 1;
		size_t len = strcspn(f, ":");

		if (len > 10 && strncasecmp(f, "pixelsize=", 10) == 0)
			pt = atof(f + 10) * 72.0 / 96.0;	/* the points of that many pixels at 96 dots an inch */
		else if (len > 5 && strncasecmp(f, "size=", 5) == 0)
			pt = atof(f + 5);
		else if ((len == 4 && strncasecmp(f, "bold", 4) == 0) ||
			 (len == 10 && strncasecmp(f, "style=Bold", 10) == 0))
			*bold = True;
	}
	*points = pt < 1 ? 1 : (int)lround(pt);
}

/* what Qt writes of a font in kdeglobals (QFont::toString): the family, its points, the weight */
static char *kdeFont(const char *family, int points, Bool bold)
{
	return wstrprintf("%s,%d,-1,5,%d,0,0,0,0,0,0,0,0,0,0,1", family, points, bold ? 700 : 400);
}

/*
 * The fonts of the applications, those of every libwings program
 * (SystemFont, MonospaceFont): the settings (GTK through the portal),
 * GTK's settings.ini where there is one, kdeglobals (Qt and KDE ones).
 */
static void syncFonts(void)
{
	Option *sys = optionByKey("SystemFont"), *mono = optionByKey("MonospaceFont");
	const char *sysName = sys && *sys->value ? sys->value : fontDefault("SystemFont");
	const char *monoName = mono && *mono->value ? mono->value : fontDefault("MonospaceFont");
	char family[128], monoFamily[128], *pango, *monoPango, *kde;
	int points, monoPoints;
	Bool bold, monoBold;

	if (wp.headless || sysName == NULL || monoName == NULL)
		return;
	fontParts(sysName, family, sizeof(family), &points, &bold);
	fontParts(monoName, monoFamily, sizeof(monoFamily), &monoPoints, &monoBold);
	pango = wstrprintf("%s%s %d", family, bold ? " Bold" : "", points);
	monoPango = wstrprintf("%s%s %d", monoFamily, monoBold ? " Bold" : "", monoPoints);
	{
		char *setFont[] = { "gsettings", "set", "org.gnome.desktop.interface", "font-name", pango, NULL };
		char *setMono[] = { "gsettings", "set", "org.gnome.desktop.interface", "monospace-font-name", monoPango,
				    NULL };

		runQuietly(setFont);
		runQuietly(setMono);
	}
	setConfigValue("gtk-3.0/settings.ini", "[Settings]", "gtk-font-name", pango, True);
	setConfigValue("gtk-4.0/settings.ini", "[Settings]", "gtk-font-name", pango, True);
	kde = kdeFont(family, points, bold);
	setKdeValue("[General]", "font", kde);
	setKdeValue("[General]", "menuFont", kde);
	setKdeValue("[General]", "toolBarFont", kde);
	wfree(kde);
	kde = kdeFont(family, points > 2 ? points - 2 : points, False);
	setKdeValue("[General]", "smallestReadableFont", kde);
	wfree(kde);
	kde = kdeFont(monoFamily, monoPoints, monoBold);
	setKdeValue("[General]", "fixed", kde);
	wfree(kde);
	wfree(pango);
	wfree(monoPango);
}

static char *automaticIcons(int theme, Bool dark);
static void storeIcons(const char *id, Bool automatic);

/*
 * What GNOME's Settings writes: org.gnome.desktop.interface color-scheme
 * (libadwaita, GTK 4, Qt 6 and Firefox read it through the settings portal
 * and change at once) and gtk-theme (GTK 3 applications, and Qt ones with
 * the gtk3 platform theme, when the compositor sets it), then the KDE color
 * scheme (Qt ones with the kde platform theme, KDE ones always). Through the gsettings
 * program, nothing linked: without it (no GLib, so no GTK) nothing to do.
 */
static void syncDesktop(Bool dark, const char *theme)
{
	char *gtk = gtkThemeFor(theme, dark);
	char *scheme[] = { "gsettings", "set", "org.gnome.desktop.interface", "color-scheme",
			   dark ? "prefer-dark" : "default", NULL };
	char *gtkTheme[] = { "gsettings", "set", "org.gnome.desktop.interface", "gtk-theme", gtk, NULL };

	if (!wp.headless) {
		runQuietly(scheme);
		runQuietly(gtkTheme);
		/* settings.ini: read before the settings when no settings daemon runs */
		setConfigValue("gtk-3.0/settings.ini", "[Settings]", "gtk-theme-name", gtk, True);
		setConfigValue("gtk-4.0/settings.ini", "[Settings]", "gtk-theme-name", gtk, True);
		syncKde(dark, theme);
		{
			/* Automatic: those of the theme in use, in its variant (light or dark now) */
			const char *icons = chosenIcons();
			char *automatic = icons ? NULL : automaticIcons(themeInUse(), dark);

			if (automatic)
				storeIcons(automatic, True);
			syncIcons(icons ? icons : automatic);
			wfree(automatic);
		}
		/* the pointer and the fonts of the desktop: the applications as the theme applied leaves it */
		syncCursor();
		syncFonts();
	}
	wfree(gtk);
}

/* a theme is dark when its name says so, a Window Maker style when its menus are */
static Bool themeIsDark(const Theme *t, WMPropList *style)
{
	static const char *const keys[] = { "MenuTextBack", "FTitleBack", NULL };
	int i, k;

	if (styleText(style, "ThemeDark"))
		return isYes(styleText(style, "ThemeDark"));
	if (t->kind != T_FILE) {
		for (i = 0; t->name[i]; i++)
			if (strncasecmp(t->name + i, "dark", 4) == 0)
				return True;
		return False;
	}
	for (k = 0; keys[k]; k++) {
		WMPropList *tex = styleValue(style, keys[k]);

		/* the first color of the texture: (solid, c), (hgradient, c1, c2), (spixmap, file, c)... */
		for (i = 1; tex && WMIsPLArray(tex) && i < WMGetPropListItemCount(tex); i++) {
			WMPropList *e = WMGetFromPLArray(tex, i);
			RColor c;

			if (WMIsPLString(e) && RParseColor(WMGetFromPLString(e), &c))
				return c.red * 299 + c.green * 587 + c.blue * 114 < 128 * 1000;
		}
	}
	return isDark();	/* no colors to judge: as it was */
}

static const char *shownIcons(void);

/* the theme of the row chosen applied and saved */
static void loadStyle(void)
{
	int theme = themeOfRow(WMGetListSelectedItemRow(th.list));
	WMPropList *style = styleOf(theme);
	Bool dark;

	if (style == NULL)
		return;
	dark = themeIsDark(&th.themes[theme], style);
	/* with the icons the list beside shows: the theme's, or those chosen in their place */
	chooseIcons(shownIcons(), theme);
	applyStyle(style, th.themes[theme].name, th.themes[theme].kind);
	WMReleasePropList(style);
	/* light or dark as the theme: the Appearance cards, the background, the applications */
	setColorScheme(dark, False);
	WMRedisplayWidget(th.list);	/* the mark of the theme in use */
}

/* the first color of a key of a style: a color, or a texture's ((solid, c), (hgradient, c1, c2), (spixmap, file, c)) */
static Bool styleFirstColor(WMPropList *style, const char *key, RColor *out)
{
	WMPropList *v = styleValue(style, key);
	int i;

	if (v && WMIsPLString(v))
		return RParseColor(WMGetFromPLString(v), out);
	for (i = 1; v && WMIsPLArray(v) && i < WMGetPropListItemCount(v); i++) {
		WMPropList *e = WMGetFromPLArray(v, i);

		if (WMIsPLString(e) && RParseColor(WMGetFromPLString(e), out))
			return True;
	}
	return False;
}

/* the colors of a theme for its row, read once */
static void themeSwatch(Theme *t, int theme)
{
	static const char *const keys[3] = { "FTitleBack", "MenuTextBack", "HighlightColor" };
	static const char *const fallbacks[3] = { "#505050", "#aaaaaa", "#ffffff" };
	WMPropList *style;
	int k;

	if (t->swatched)
		return;
	t->swatched = True;
	style = styleOf(theme);
	for (k = 0; k < 3; k++)
		if (style == NULL || !styleFirstColor(style, keys[k], &t->swatch[k]))
			RParseColor(fallbacks[k], &t->swatch[k]);
	if (style)
		WMReleasePropList(style);
}

static void showThemeIcons(void);

/*
 * A row of the list of themes: a heading (the group, dim, a line over it), or
 * a theme: its colors in a small strip (the title bar, the menu, what is
 * chosen), its name, "In use" at the right for the one in use.
 */
static void drawThemeRow(WMList *list, int row, WMPainter *p, char *text, int state, WMRect *rect)
{
	WMScreen *scr = WMWidgetScreen(list);
	int x = rect->pos.x, y = rect->pos.y, w = (int)rect->size.width, h = (int)rect->size.height;
	int theme = themeOfRow(row);
	Bool lit = (state & WLDSSelected) != 0;
	WMFont *font = WMSystemFontOfSize(scr, 13);

	/* the row's background and selection are the list's */
	if (theme < 0) {
		WMFont *bold = WMBoldSystemFontOfSize(scr, 11);
		WMColor *dim = WMSecondaryTextColor(scr);

		if (row > 0) {
			WMColor *line = WMSeparatorColor(scr);

			WMPaintFillRect(p, line, x + 8, y + 4, (unsigned)(w - 16), 1);
			WMReleaseColor(line);
		}
		if (text)
			WMPaintString(p, bold, dim, x + 10, y + h - (int)WMFontHeight(bold) - 3, text, -1);
		WMReleaseColor(dim);
		WMReleaseFont(bold);
	} else {
		Theme *t = &th.themes[theme];
		WMColor *ink = WMListItemTextColor(scr, state & WLDSSelected);
		int k, sx = x + 14, sy = y + (h - 16) / 2, tx = sx + 3 * 12 + 2 + 10, room = w - (tx - x) - 8;

		themeSwatch(t, theme);
		{
			WMColor *edge = WMSecondaryTextColor(scr);

			WMPaintFillRect(p, edge, sx - 1, sy - 1, 3 * 12 + 2, 18);
			WMReleaseColor(edge);
		}
		for (k = 0; k < 3; k++) {
			WMColor *c = WMCreateRGBColor(scr, (unsigned short)(t->swatch[k].red * 257),
						      (unsigned short)(t->swatch[k].green * 257),
						      (unsigned short)(t->swatch[k].blue * 257), True);

			WMPaintFillRect(p, c, sx + k * 12, sy, 12, 16);
			WMReleaseColor(c);
		}
		if (theme == themeInUse()) {
			const char *used = _("In use");
			WMFont *small = WMSystemFontOfSize(scr, 11);
			WMColor *dim = lit ? WMRetainColor(ink) : WMSecondaryTextColor(scr);
			int uw = WMWidthOfString(small, used, -1);

			WMPaintString(p, small, dim, x + w - uw - 12, y + (h - (int)WMFontHeight(small)) / 2, used, -1);
			room -= uw + 12;
			WMReleaseColor(dim);
			WMReleaseFont(small);
		}
		if (text) {
			WMPainterPushClip(p, tx, y, (unsigned)(room > 0 ? room : 1), (unsigned)h);
			WMPaintString(p, font, ink, tx, y + (h - (int)WMFontHeight(font)) / 2, text, -1);
			WMPainterPopClip(p);
		}
		WMReleaseColor(ink);
	}
	WMReleaseFont(font);
}

/*
 * A theme chosen: applied and saved at once (the one in use stays as it is).
 * A heading chosen: the theme next to it, the way the choice went.
 */
static void themeClicked(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(th.list);

	if (row >= 0 && themeOfRow(row) < 0) {
		int next = row < th.lastRow && row > 0 ? row - 1 : row + 1;

		if (themeOfRow(next) < 0)
			next = th.lastRow;
		WMSelectListItem(th.list, next);
		row = next;
	}
	th.lastRow = row;
	showStyle(w, data);
	showThemeIcons();
	if (themeOfRow(row) >= 0 && themeOfRow(row) != themeInUse())
		loadStyle();
}

/* the icons of a theme: what its .style or its index.theme says, else the theme of icons of its family; new, NULL: none */
static char *iconsOfTheme(int theme)
{
	Theme *t = &th.themes[theme];
	WMArray *all;
	char *id = NULL, *key, *family;
	int i, k;

	if (t->kind == T_FILE || t->kind == T_LIVE)
		return NULL;	/* Window Maker's and the desktop's colors: the icons stay */
	if (isStyleFile(t->path)) {
		WMPropList *style = WMReadPropListFromFile(t->path);
		const char *v = style && WMIsPLDictionary(style) ? styleText(style, "IconTheme") : NULL;

		id = v ? wstrdup(v) : NULL;
		if (style)
			WMReleasePropList(style);
	} else if (t->kind == T_GTK) {
		/* themes/<name>/index.theme */
		char *rel = wstrprintf("themes/%s/index.theme", t->name), *path = wxdgfindfile(WXDGData, rel);
		WMKeyFile *kf = path ? WMReadKeyFile(path) : NULL;
		const char *v = kf ? WMKeyFileString(kf, "X-GNOME-Metatheme", "IconTheme") : NULL;

		id = v && *v ? wstrdup(v) : NULL;
		if (kf)
			WMFreeKeyFile(kf);
		wfree(path);
		wfree(rel);
	}
	if (id && iconThemeExists(id))
		return id;
	wfree(id);
	id = NULL;
	/* of the same name ("Some Dark": some-dark), else of the same family (Some) */
	all = WMListIconThemes();
	key = schemeKey(t->name);
	family = schemeKey(t->name);
	stripVariant(family);
	for (k = 0; k < 2 && id == NULL; k++)
		for (i = 0; i < WMGetArrayItemCount(all) && id == NULL; i++) {
			char *other = schemeKey(WMGetFromArray(all, i));

			if (strcmp(other, k == 0 ? key : family) == 0)
				id = wstrdup(WMGetFromArray(all, i));
			wfree(other);
		}
	wfree(key);
	wfree(family);
	WMFreeArray(all);
	return id;
}

/* the theme of icons the pop-up shows; NULL: Automatic */
static const char *shownIcons(void)
{
	int i = th.icons ? WMGetPopUpButtonSelectedItem(th.icons) - 1 : -1;

	return i >= 0 && i < WMGetArrayItemCount(th.iconIds) ? WMGetFromArray(th.iconIds, i) : NULL;
}

static void selectIcons(const char *id)
{
	int i, at = 0;

	if (th.icons == NULL)
		return;
	for (i = 0; id && i < WMGetArrayItemCount(th.iconIds); i++)
		if (strcmp(id, WMGetFromArray(th.iconIds, i)) == 0)
			at = i + 1;
	WMSetPopUpButtonSelectedItem(th.icons, at);
}

/* the icons of the theme of the row chosen: those in use when it is the theme in use (or has none of its own); Automatic
 * stays so, it follows the theme */
static void showThemeIcons(void)
{
	int theme = themeOfRow(WMGetListSelectedItemRow(th.list));
	char *icons = theme >= 0 && theme != themeInUse() && chosenIcons() ? iconsOfTheme(theme) : NULL;

	selectIcons(icons ? icons : chosenIcons());
	wfree(icons);
}

/* the themes of icons installed; the first item: Automatic, those of the theme (automaticIcons) */
static void showIconThemes(void)
{
	int i;

	if (th.icons == NULL)
		return;
	while (WMGetPopUpButtonNumberOfItems(th.icons) > 0)
		WMRemovePopUpButtonItem(th.icons, 0);
	if (th.iconIds)
		WMFreeArray(th.iconIds);
	th.iconIds = WMListIconThemes();
	WMAddPopUpButtonItem(th.icons, _("Automatic"));
	for (i = 0; i < WMGetArrayItemCount(th.iconIds); i++) {
		char *title = WMIconThemeTitle(WMGetFromArray(th.iconIds, i));

		WMAddPopUpButtonItem(th.icons, title);
		wfree(title);
	}
	showThemeIcons();
}

/*
 * Automatic: the icons of the theme (the one applied), else the toolkit's
 * own, its dark variant with a dark theme. A new string.
 */
static char *automaticIcons(int theme, Bool dark)
{
	char *icons = theme >= 0 && theme < th.count ? iconsOfTheme(theme) : NULL, *variant;

	if (icons)
		return icons;
	variant = wstrprintf("%s-Dark", WMDefaultIconThemeName());
	if (dark && iconThemeExists(variant))
		return variant;
	wfree(variant);
	return wstrdup(WMDefaultIconThemeName());
}

static Bool themeDark(int theme)
{
	WMPropList *style = styleOf(theme);
	Bool dark = style && themeIsDark(&th.themes[theme], style);

	if (style)
		WMReleasePropList(style);
	return dark;
}

/*
 * Automatic (IconThemeAutomatic in WMGLOBAL): the icons follow the theme;
 * IconTheme then says which they are now, for libwings. NULL: Automatic
 * (or nothing chosen yet), else the theme of icons chosen.
 */
static const char *chosenIcons(void)
{
	const char *v;

	if (wp.global == NULL || WMGetUDBoolForKey(wp.global, "IconThemeAutomatic"))
		return NULL;
	v = WMGetUDStringForKey(wp.global, "IconTheme");
	return v && *v ? v : NULL;
}

/* the icons of every libwings program (WMGLOBAL), drawn again at once; automatic: they follow the theme */
static void storeIcons(const char *id, Bool automatic)
{
	const char *now;

	if (wp.global == NULL)
		return;
	now = WMGetUDStringForKey(wp.global, "IconTheme");
	if (now && strcmp(now, id) == 0 && WMGetUDBoolForKey(wp.global, "IconThemeAutomatic") == automatic)
		return;
	WMSetUDStringForKey(wp.global, id, "IconTheme");
	if (automatic)
		WMSetUDStringForKey(wp.global, "YES", "IconThemeAutomatic");
	else
		WMRemoveUDObjectForKey(wp.global, "IconThemeAutomatic");
	if (!wp.headless)
		WMSaveUserDefaults(wp.global);
	WMReloadIcons(wp.scr);
	WMReloadWidgetPalette(wp.scr);
}

/* to every program at once; NULL: Automatic, those of the theme (the one applied) */
static void chooseIcons(const char *id, int theme)
{
	char *given = id ? wstrdup(id) : automaticIcons(theme, theme >= 0 && themeDark(theme));

	storeIcons(given, id == NULL);
	syncIcons(given);
	wfree(given);
}

/* applied at once, with the theme in use */
static void iconThemeChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	chooseIcons(shownIcons(), themeInUse());
}

static void selectThemeRow(int theme)
{
	int sel = rowOfTheme(theme >= 0 ? theme : 0);

	if (sel >= 0) {
		WMSelectListItem(th.list, sel);
		th.lastRow = sel;
		showStyle(NULL, NULL);
	}
}

/* themes installed or removed: the list as the folders are now, the same one chosen while it is there */
static void themesSettled(void *data)
{
	int was = themeOfRow(WMGetListSelectedItemRow(th.list)), i, now = -1;
	char *name = was >= 0 ? wstrdup(th.themes[was].name) : NULL;
	int kind = was >= 0 ? th.themes[was].kind : 0;

	(void)data;
	th.timer = NULL;
	if (th.list == NULL)
		return;
	findStyles();
	for (i = 0; name && i < th.count; i++)
		if (th.themes[i].kind == kind && strcmp(th.themes[i].name, name) == 0)
			now = i;
	wfree(name);
	selectThemeRow(now >= 0 ? now : themeInUse());
	WMForgetIconThemes();
	showIconThemes();
}

static void themesChanged(const char *dir, const char *name, int what, void *data)
{
	(void)dir;
	(void)name;
	(void)what;
	(void)data;
	if (th.timer)
		WMDeleteTimerHandler(th.timer);
	th.timer = WMAddTimerHandler(WM_ICONS_SETTLE_MS, themesSettled, NULL);	/* once, after the last file */
}

static void watchThemes(void)
{
	static const char *const folders[] = { "waymaker/Themes", "waymaker/Styles", "waymaker/DesktopThemes", "themes",
					       "color-schemes", "icons" };
	static Bool watching;
	size_t f;

	if (watching || wp.headless)
		return;
	watching = True;
	for (f = 0; f < sizeof(folders) / sizeof(folders[0]); f++) {
		WMArray *dirs = wxdgsearchpath(WXDGData, folders[f]);
		int i;

		for (i = 0; i < WMGetArrayItemCount(dirs); i++)
			WMWatchFolder(WMGetFromArray(dirs, i), themesChanged, NULL);
		WMFreeArray(dirs);
	}
}

static void createThemes(void)
{
	WMFrame *panel = wp.panels[S_THEMES];

	th.list = WMCreateList(panel);
	WMSetListUserDrawProc(th.list, drawThemeRow);
	WMSetListUserDrawItemHeight(th.list, 28);
	WMSetListAction(th.list, themeClicked, NULL);
	th.preview = WMCreateLabel(panel);
	WMSetLabelImagePosition(th.preview, WIPImageOnly);
	WMSetLabelRelief(th.preview, WRSunken);
	th.iconsLabel = WMCreateLabel(panel);
	WMSetLabelText(th.iconsLabel, _("Icons"));
	th.icons = WMCreatePopUpButton(panel);
	WMSetPopUpButtonAction(th.icons, iconThemeChosen, NULL);
	WMSetWidgetAccessibleName(th.icons, _("Icons"));
	findStyles();
	selectThemeRow(themeInUse());
	showIconThemes();
	watchThemes();
}

/* the list at the left, the preview at its right; in a narrow column one under the other */
/*
 * The list and, beside it (under it when the page is narrow), the preview
 * with the icons under it: one box that turns from a row to a column.
 */
static WMBox *thBox, *thLookBox;	/* the themes; under them Style and Interface side by side */

static void relayoutThemes(void)
{
	int pvw = 334, pvh = 194, f;
	Bool narrow;

	if (th.list == NULL)
		return;
	if (thBox == NULL) {
		WMBox *side, *row;

		thBox = WMCreateRowBox(pageBox[S_THEMES]);
		WMSetBoxSpacing(thBox, 12);
		WMMapWidget(thBox);
		WMAddBoxWidget(thBox, th.list, True, True);
		side = WMCreateColumnBox(thBox);
		WMSetBoxSpacing(side, 12);
		row = WMCreateRowBox(side);
		WMAddBoxSpace(row, 0, True);
		WMSetWidgetPreferredSize(th.preview, (unsigned)pvw, (unsigned)pvh);
		WMAddBoxWidget(row, th.preview, False, False);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(side, row, False, True);
		row = WMCreateRowBox(side);
		WMAddBoxWidget(row, th.iconsLabel, False, False);
		WMAddBoxWidget(row, th.icons, True, True);
		WMAddBoxWidget(side, row, False, True);
		WMAddBoxWidget(thBox, side, False, True);
		WMAddBoxWidget(pageBox[S_THEMES], thBox, False, True);
		thLookBox = WMCreateRowBox(pageBox[S_THEMES]);
		WMSetBoxSpacing(thLookBox, PAGE_GAP);
		WMMapWidget(thLookBox);
		WMReparentWidget(ap.styleF, thLookBox, 0, 0);
		WMAddBoxWidget(thLookBox, ap.styleF, True, True);
		for (f = 0; f < wp.nframes[S_THEMES]; f++) {
			WMReparentWidget(wp.frames[S_THEMES][f], thLookBox, 0, 0);
			WMAddBoxWidget(thLookBox, wp.frames[S_THEMES][f], True, True);
		}
		WMAddBoxWidget(pageBox[S_THEMES], thLookBox, False, True);
	}
	narrow = wp.pw < 200 + 12 + pvw;
	WMSetBoxHorizontal(thBox, !narrow);
	/* Style and Interface side by side when both have the room of their cards */
	WMSetBoxHorizontal(thLookBox, wp.pw >= 2 * (LOOK_COLUMN_W + 30) + PAGE_GAP);
	WMSetWidgetPreferredSize(th.list, 200, (unsigned)(narrow ? 200 : pvh + 50));
}

/* --- Displays: the monitors as they are arranged ------------------------------------ */

/*
 * What Waymaker shows now comes from $XDG_RUNTIME_DIR/waymaker-displays-
 * $WAYLAND_DISPLAY (src/output.c writes it with every mode of every
 * monitor). The page arranges the monitors (dragged, they snap to the edges
 * of the others), and sets for the chosen one whether it is used, its
 * orientation, resolution, refresh rate and scale. Apply writes Displays in
 * the Waymaker domain, which the compositor takes at once; a
 * panel then asks whether to keep the change, and puts the old one back
 * after 20 seconds without an answer.
 */

#define MAX_MONITORS 8
#define ARRANGE_H 220
#define ARRANGE_FILL_W 0.5	/* the monitors take at most half the width of the frame */
#define ARRANGE_FILL_H 0.55	/* and a bit more than half its height: room to drag them around */
#define KEEP_SECONDS 20

typedef struct {
	char *id, *name, *desc;
	Bool on;
	Bool primary;	/* the Dock's first monitor, the first one clients see */
	int w, h, refresh;	/* the mode, in pixels and mHz */
	double scale;
	int transform;	/* 0 normal, 1 90, 2 180, 3 270 */
	int x, y;	/* logical */
	char **modes;	/* "WxH@mHz" */
	int nmodes;
	char *preferred;
} Monitor;

static const char *const transformNames[] = { "normal", "90", "180", "270" };
static const char *const orientationTitles[] = { N_("Landscape"), N_("Portrait Left"), N_("Landscape (Flipped)"), N_("Portrait Right") };
static const double scaleSteps[] = { 1.0, 1.25, 1.5, 1.75, 2.0 };
#define NSCALES ((int)(sizeof(scaleSteps) / sizeof(scaleSteps[0])))

static struct {
	Monitor m[MAX_MONITORS];
	int n, sel;
	Bool changed;	/* differs from what the compositor shows */
	WMFrame *arrange;	/* the monitors drawn, dragged */
	WMLabel *none;	/* no Waymaker to ask */
	WMLabel *monitorL, *orientL, *resL, *rateL, *scaleL;
	WMPopUpButton *monitor, *orient, *res, *rate;
	WMButton *use, *primary, *scales[NSCALES], *apply;
	int resW[64], resH[64], nres;	/* the sizes of the resolution list */
	int rates[64], nrates;
	/* dragging */
	int drag, grabX, grabY;
	double fit;
	int ox, oy, minX, minY;
	/* keep or revert */
	WMPropList *previous;	/* Displays before Apply (NULL: none) */
	WMPropList *shown;	/* what the compositor showed when read: what Revert puts back */
	WMAlertPanel *keep;
	WMHandlerID keepTimer;
	int countdown;
	Bool filling;	/* the controls are being set: their actions do nothing */
} dp = { .drag = -1 };

static void freeMonitors(void)
{
	int i, k;

	for (i = 0; i < dp.n; i++) {
		Monitor *m = &dp.m[i];

		free(m->id);
		free(m->name);
		free(m->desc);
		free(m->preferred);
		for (k = 0; k < m->nmodes; k++)
			free(m->modes[k]);
		free(m->modes);
	}
	memset(dp.m, 0, sizeof(dp.m));
	dp.n = 0;
}

static const char *plString(WMPropList *dict, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = WMGetFromPLDictionary(dict, k);

	WMReleasePropList(k);
	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static int plInt(WMPropList *dict, const char *key)
{
	const char *v = plString(dict, key);

	return v ? atoi(v) : 0;
}

static char *displaysStatePath(void)
{
	const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	static char path[1024];

	snprintf(path, sizeof(path), "%s/waymaker-displays-%s", run && *run ? run : "/tmp",
		 display && *display ? display : "wayland-0");
	return path;
}

/* the logical size: the mode over the scale, turned when rotated */
static void logicalSize(const Monitor *m, int *w, int *h)
{
	int a = (int)(m->w / (m->scale > 0 ? m->scale : 1) + 0.5), b = (int)(m->h / (m->scale > 0 ? m->scale : 1) + 0.5);

	*w = m->transform & 1 ? b : a;
	*h = m->transform & 1 ? a : b;
}

static int byPosition(const void *a, const void *b)
{
	const Monitor *x = a, *y = b;

	if (x->on != y->on)
		return x->on ? -1 : 1;
	return x->x != y->x ? x->x - y->x : x->y - y->y;
}

/*
 * A list of monitors for key: its first fixed choices, then the monitors
 * connected now as the compositor tells them (waymaker-displays: nothing
 * written here), each by the identity its hardware tells (make, model,
 * serial: what the compositor matches, whatever connector it is plugged
 * in), shown with its connector: only the monitors there are, nothing
 * else (one the key names that is not connected shows as the primary one,
 * where the compositor puts the dock then). A monitor the key names by its
 * connector (older preferences) keeps that value, so it shows chosen.
 */
static void fillMonitorList(const char **choices, const char **titles, int first, const char *key, WMPropList *list)
{
	const char *value = NULL;
	int i, n = first;

	for (i = first; choices[i]; i++) {	/* the monitors of the last time */
		free((char *)choices[i]);
		free((char *)titles[i]);
		choices[i] = titles[i] = NULL;
	}
	for (i = 0; i < NOPTIONS; i++)
		if (strcmp(options[i].key, key) == 0)
			value = options[i].value;
	for (i = 0; list && WMIsPLArray(list) && i < WMGetPropListItemCount(list) && n < MAX_MONITOR_CHOICES; i++) {
		WMPropList *d = WMGetFromPLArray(list, i);
		const char *name, *id, *on;
		char title[160];

		if (!WMIsPLDictionary(d) || (name = plString(d, "Name")) == NULL)
			continue;
		if ((on = plString(d, "Enabled")) != NULL && strcasecmp(on, "NO") == 0)
			continue;	/* turned off in Displays: no dock goes there */
		id = plString(d, "Id");
		if (id == NULL || *id == 0)
			id = name;
		if (strcmp(id, name) != 0)
			snprintf(title, sizeof(title), "%.100s (%.40s)", id, name);
		else
			snprintf(title, sizeof(title), "%s", name);
		choices[n] = strdup(value && strcmp(value, name) == 0 ? name : id);
		titles[n] = strdup(title);
		n++;
	}
	choices[n] = titles[n] = NULL;
}

/* a popup of monitors shows its list again, the value chosen kept */
static void refillMonitorPopUp(const char *key)
{
	Option *o = optionByKey(key);
	WMPopUpButton *p;
	int k;

	if (o == NULL || o->widget == NULL)
		return;
	p = (WMPopUpButton *)o->widget;
	while (WMGetPopUpButtonNumberOfItems(p) > 0)
		WMRemovePopUpButtonItem(p, 0);
	for (k = 0; o->titles[k]; k++)
		WMAddPopUpButtonItem(p, _(o->titles[k]));
	WMSetPopUpButtonSelectedItem(p, choiceIndex(o));
}

/*
 * waymaker-displays: the monitors there are (a new array; NULL: none said)
 * and the display connectors they can be plugged in (-1: not said: no
 * Waymaker, or one without a graphics device of its own, nested)
 */
static WMPropList *readDisplaysState(int *connectors)
{
	WMPropList *state = WMReadPropListFromFile(displaysStatePath()), *list = NULL, *k, *v;

	if (connectors)
		*connectors = -1;
	if (state && WMIsPLDictionary(state)) {
		k = WMCreatePLString("Monitors");
		v = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		if (v && WMIsPLArray(v))
			list = WMRetainPropList(v);
		k = WMCreatePLString("Connectors");
		v = WMGetFromPLDictionary(state, k);
		WMReleasePropList(k);
		if (v && WMIsPLString(v) && connectors)
			*connectors = atoi(WMGetFromPLString(v));
	}
	if (state)
		WMReleasePropList(state);
	return list;
}

static long long monitorsSeen;	/* the time of the waymaker-displays read last (nanoseconds) */

static void fillMonitorChoices(void)
{
	WMPropList *list = readDisplaysState(NULL);
	struct stat st;

	monitorsSeen = stat(displaysStatePath(), &st) == 0 ? fileStamp(&st) : 0;
	fillMonitorList(dockMonitorChoices, dockMonitorTitles, 3, "DockMonitor", list);
	fillMonitorList(monitorChoices, monitorTitles, 2, "ClipMonitor", list);
	fillMonitorList(windowMonitorChoices, windowMonitorTitles, 2, "NewWindowMonitor", list);
	fillMonitorList(iconMonitorChoices, iconMonitorTitles, 0, "IconSizeMonitor", list);
	{
		/* the one chosen unplugged (or none chosen yet): the primary one; no Waymaker to ask: none */
		Option *o = optionByKey("IconSizeMonitor");
		const char *first = iconMonitorChoices[0];
		int i, k;

		for (k = 0; list && WMIsPLArray(list) && k < WMGetPropListItemCount(list); k++) {
			WMPropList *d = WMGetFromPLArray(list, k);
			const char *primary = WMIsPLDictionary(d) ? plString(d, "Primary") : NULL, *id;

			if (primary == NULL || !isYes(primary))
				continue;
			id = plString(d, "Id");
			if (id == NULL || *id == 0)
				id = plString(d, "Name");
			for (i = 0; id && iconMonitorChoices[i]; i++)
				if (strcmp(iconMonitorChoices[i], id) == 0)
					first = iconMonitorChoices[i];
		}

		for (i = 0; iconMonitorChoices[i] && strcmp(iconMonitorChoices[i], o->value) != 0; i++)
			;
		if (iconMonitorChoices[i] == NULL)
			setPageValue(o, first ? first : "");
	}
	if (list)
		WMReleasePropList(list);
	refillMonitorPopUp("DockMonitor");
	refillMonitorPopUp("ClipMonitor");
	refillMonitorPopUp("NewWindowMonitor");
	refillMonitorPopUp("IconSizeMonitor");
	showIconSizes();
}

/* a monitor plugged in or out (the compositor wrote waymaker-displays again): the lists follow */
static void watchMonitors(void *data)
{
	struct stat st;

	(void)data;
	if (stat(displaysStatePath(), &st) == 0 && fileStamp(&st) != monitorsSeen)
		fillMonitorChoices();
	watchLiveKeys();
	watchWorkspaceTile();
	watchClipWorkspaces();
}


/* one primary monitor, a used one: the first used when there is none */
static void ensurePrimary(void)
{
	int i, p = -1;

	for (i = 0; i < dp.n; i++) {
		if (dp.m[i].primary && dp.m[i].on && p < 0)
			p = i;
		dp.m[i].primary = False;
	}
	for (i = 0; p < 0 && i < dp.n; i++)
		if (dp.m[i].on)
			p = i;
	if (p >= 0)
		dp.m[p].primary = True;
}

static WMPropList *displaysValue(void);
static void modeOf(const char *mode, int *w, int *h, int *r);

static void loadMonitors(void)
{
	WMPropList *list = readDisplaysState(NULL);
	int i, k;

	freeMonitors();
	dp.changed = False;
	for (i = 0; list && WMIsPLArray(list) && i < WMGetPropListItemCount(list) && dp.n < MAX_MONITORS; i++) {
		WMPropList *d = WMGetFromPLArray(list, i), *modes, *key;
		Monitor *m = &dp.m[dp.n];
		const char *s;

		if (!WMIsPLDictionary(d))
			continue;
		m->id = strdup((s = plString(d, "Id")) ? s : "?");
		m->name = strdup((s = plString(d, "Name")) ? s : m->id);
		m->desc = strdup((s = plString(d, "Description")) ? s : m->name);
		m->on = (s = plString(d, "Enabled")) == NULL || strcasecmp(s, "NO") != 0;
		m->primary = (s = plString(d, "Primary")) != NULL && strcasecmp(s, "YES") == 0;
		m->w = plInt(d, "Width");
		m->h = plInt(d, "Height");
		m->refresh = plInt(d, "Refresh");
		m->scale = (s = plString(d, "Scale")) ? atof(s) : 1;
		for (k = 0, s = plString(d, "Transform"); s && k < 4; k++)
			if (strcmp(s, transformNames[k]) == 0)
				m->transform = k;
		m->x = plInt(d, "X");
		m->y = plInt(d, "Y");
		m->preferred = (s = plString(d, "Preferred")) ? strdup(s) : NULL;
		/* off since the start, no mode yet: the one it would come on with */
		if ((m->w <= 0 || m->h <= 0) && m->preferred)
			modeOf(m->preferred, &m->w, &m->h, &m->refresh);
		key = WMCreatePLString("Modes");
		modes = WMGetFromPLDictionary(d, key);
		WMReleasePropList(key);
		if (modes && WMIsPLArray(modes)) {
			m->modes = calloc((size_t)WMGetPropListItemCount(modes) + 1, sizeof(char *));
			for (k = 0; m->modes && k < WMGetPropListItemCount(modes); k++)
				if (WMIsPLString(WMGetFromPLArray(modes, k)))
					m->modes[m->nmodes++] = strdup(WMGetFromPLString(WMGetFromPLArray(modes, k)));
		}
		dp.n++;
	}
	if (list)
		WMReleasePropList(list);
	qsort(dp.m, (size_t)dp.n, sizeof(Monitor), byPosition);
	ensurePrimary();
	if (dp.sel >= dp.n)
		dp.sel = 0;
	if (dp.shown)
		WMReleasePropList(dp.shown);
	dp.shown = dp.n ? displaysValue() : NULL;
}

/* --- the arrangement ------------------------------------------------------------- */

static void arrangeGeometry(void)
{
	int i, maxX = 0, maxY = 0, W = (int)WMWidgetWidth(dp.arrange), H = ARRANGE_H;

	/* dragging: the scale and the origin stay, or the monitor would slip from under the pointer */
	if (dp.drag >= 0 && dp.fit > 0)
		return;
	dp.minX = dp.minY = 0;
	for (i = 0; i < dp.n; i++) {
		int w, h;

		if (!dp.m[i].on)
			continue;
		logicalSize(&dp.m[i], &w, &h);
		if (i == 0 || dp.m[i].x < dp.minX)
			dp.minX = dp.m[i].x;
		if (i == 0 || dp.m[i].y < dp.minY)
			dp.minY = dp.m[i].y;
		if (dp.m[i].x + w > maxX)
			maxX = dp.m[i].x + w;
		if (dp.m[i].y + h > maxY)
			maxY = dp.m[i].y + h;
	}
	if (maxX - dp.minX <= 0 || maxY - dp.minY <= 0) {
		dp.fit = 0;
		return;
	}
	dp.fit = W * ARRANGE_FILL_W / (maxX - dp.minX);
	if (H * ARRANGE_FILL_H / (maxY - dp.minY) < dp.fit)
		dp.fit = H * ARRANGE_FILL_H / (maxY - dp.minY);
	dp.ox = (int)((W - (maxX - dp.minX) * dp.fit) / 2);
	dp.oy = (int)((H - (maxY - dp.minY) * dp.fit) / 2);
}

static void monitorRect(int i, int *x, int *y, int *w, int *h)
{
	int lw, lh;

	logicalSize(&dp.m[i], &lw, &lh);
	*x = dp.ox + (int)((dp.m[i].x - dp.minX) * dp.fit);
	*y = dp.oy + (int)((dp.m[i].y - dp.minY) * dp.fit);
	*w = (int)(lw * dp.fit);
	*h = (int)(lh * dp.fit);
}

/* the monitors as raised panels, numbered; the chosen one in the accent */
static void paintArrange(WMView *view, WMPainter *p, void *data)
{
	WMScreen *scr = wp.scr;
	WMColor *base = WMBaseColor(scr), *sel = WMAccentColor(scr), *selText = WMCreateRGBColor(scr, 0xffff, 0xffff, 0xffff, True);
	WMColor *face = WMGrayColor(scr), *text = WMTextColor(scr);
	WMFont *big = WMBoldSystemFontOfSize(scr, 22), *small = WMSystemFontOfSize(scr, 11);
	WMSize size = WMGetViewSize(view);
	int i;

	(void)data;
	WMPaintFillRect(p, base, 0, 0, size.width, size.height);
	WMPaintRelief(p, 0, 0, size.width, size.height, WRSunken);
	arrangeGeometry();
	for (i = 0; i < dp.n; i++) {
		int x, y, w, h;
		char num[8];
		Bool chosen = i == dp.sel;

		if (!dp.m[i].on || dp.fit <= 0)
			continue;
		monitorRect(i, &x, &y, &w, &h);
		WMPaintFillRect(p, chosen ? sel : face, x, y, (unsigned)w, (unsigned)h);
		WMPaintRelief(p, x, y, (unsigned)w, (unsigned)h, WRRaised);
		/* the primary one: a bar along its top */
		if (dp.m[i].primary && w > 8 && h > 12)
			WMPaintFillRect(p, chosen ? selText : text, x + 2, y + 2, (unsigned)(w - 4), 4);
		snprintf(num, sizeof(num), "%d", i + 1);
		WMPaintString(p, big, chosen ? selText : text, x + (w - WMWidthOfString(big, num, -1)) / 2,
			      y + (h - (int)WMFontHeight(big)) / 2 - 6, num, -1);
		if (WMWidthOfString(small, dp.m[i].name, -1) < w - 8)
			WMPaintString(p, small, chosen ? selText : text, x + (w - WMWidthOfString(small, dp.m[i].name, -1)) / 2,
				      y + h - (int)WMFontHeight(small) - 6, dp.m[i].name, -1);
	}
	if (dp.n == 0) {
		const char *msg = _("No monitors to show: Waymaker does not run here");

		WMPaintString(p, small, text, ((int)size.width - WMWidthOfString(small, msg, -1)) / 2,
			      ((int)size.height - (int)WMFontHeight(small)) / 2, msg, -1);
	}
	WMReleaseColor(base);
	WMReleaseColor(sel);
	WMReleaseColor(selText);
	WMReleaseColor(face);
	WMReleaseColor(text);
	WMReleaseFont(big);
	WMReleaseFont(small);
}

static void showMonitor(void);

static void markChanged(void)
{
	dp.changed = True;
	WMSetButtonEnabled(dp.apply, True);
	WMRedisplayWidget(dp.arrange);
}

/* the dragged monitor against the edge of another, the nearest place; then all from 0,0 */
static void snapMonitor(int d)
{
	Monitor *m = &dp.m[d];
	int w, h, i, best = -1;
	long bestDist = 0;
	int bx = m->x, by = m->y;

	logicalSize(m, &w, &h);
	for (i = 0; i < dp.n; i++) {
		int ow, oh, c;

		if (i == d || !dp.m[i].on)
			continue;
		logicalSize(&dp.m[i], &ow, &oh);
		for (c = 0; c < 4; c++) {
			int x = m->x, y = m->y;
			long dist;

			if (c == 0)
				x = dp.m[i].x + ow;	/* right of it */
			else if (c == 1)
				x = dp.m[i].x - w;	/* left */
			else if (c == 2)
				y = dp.m[i].y + oh;	/* under */
			else
				y = dp.m[i].y - h;	/* over */
			if (c < 2) {
				/* along the side: overlapping it, the edges aligned when near */
				if (y > dp.m[i].y + oh - 1)
					y = dp.m[i].y + oh - 1;
				if (y < dp.m[i].y - h + 1)
					y = dp.m[i].y - h + 1;
				if (abs(y - dp.m[i].y) < oh / 10)
					y = dp.m[i].y;
			} else {
				if (x > dp.m[i].x + ow - 1)
					x = dp.m[i].x + ow - 1;
				if (x < dp.m[i].x - w + 1)
					x = dp.m[i].x - w + 1;
				if (abs(x - dp.m[i].x) < ow / 10)
					x = dp.m[i].x;
			}
			dist = (long)(x - m->x) * (x - m->x) + (long)(y - m->y) * (y - m->y);
			if (best < 0 || dist < bestDist) {
				best = i;
				bestDist = dist;
				bx = x;
				by = y;
			}
		}
	}
	m->x = bx;
	m->y = by;
	{
		int minX = 0, minY = 0, first = 1;

		for (i = 0; i < dp.n; i++)
			if (dp.m[i].on) {
				if (first || dp.m[i].x < minX)
					minX = dp.m[i].x;
				if (first || dp.m[i].y < minY)
					minY = dp.m[i].y;
				first = 0;
			}
		for (i = 0; i < dp.n; i++) {
			dp.m[i].x -= minX;
			dp.m[i].y -= minY;
		}
	}
}

static void arrangeEvent(WMEvent *ev, void *data)
{
	int i;

	(void)data;
	if (ev->type == ButtonPress && ev->button == Button1) {
		for (i = dp.n - 1; i >= 0; i--) {
			int x, y, w, h;

			if (!dp.m[i].on || dp.fit <= 0)
				continue;
			monitorRect(i, &x, &y, &w, &h);
			if (ev->x >= x && ev->x < x + w && ev->y >= y && ev->y < y + h) {
				dp.sel = i;
				dp.drag = i;
				dp.grabX = ev->x - x;
				dp.grabY = ev->y - y;
				showMonitor();
				WMRedisplayWidget(dp.arrange);
				return;
			}
		}
	} else if (ev->type == MotionNotify && dp.drag >= 0 && dp.fit > 0) {
		Monitor *m = &dp.m[dp.drag];
		int nx = dp.minX + (int)((ev->x - dp.grabX - dp.ox) / dp.fit);
		int ny = dp.minY + (int)((ev->y - dp.grabY - dp.oy) / dp.fit);

		if (nx != m->x || ny != m->y) {
			m->x = nx;
			m->y = ny;
			markChanged();
		}
	} else if (ev->type == ButtonRelease && dp.drag >= 0) {
		if (dp.changed)
			snapMonitor(dp.drag);
		dp.drag = -1;
		WMRedisplayWidget(dp.arrange);
	}
}

/* --- the controls ------------------------------------------------------------------- */

static void modeOf(const char *mode, int *w, int *h, int *r)
{
	*w = *h = *r = 0;
	if (mode)
		sscanf(mode, "%dx%d@%d", w, h, r);
}

static int gcd(int a, int b)
{
	while (b) {
		int t = a % b;

		a = b;
		b = t;
	}
	return a;
}

static void fillResolutions(Monitor *m)
{
	int k, i, pw = 0, ph = 0, pr;

	while (WMGetPopUpButtonNumberOfItems(dp.res) > 0)
		WMRemovePopUpButtonItem(dp.res, 0);
	dp.nres = 0;
	modeOf(m->preferred, &pw, &ph, &pr);
	for (k = 0; k < m->nmodes && dp.nres < 64; k++) {
		int w, h, r;

		modeOf(m->modes[k], &w, &h, &r);
		for (i = 0; i < dp.nres; i++)
			if (dp.resW[i] == w && dp.resH[i] == h)
				break;
		if (i == dp.nres) {
			dp.resW[dp.nres] = w;
			dp.resH[dp.nres] = h;
			dp.nres++;
		}
	}
	if (dp.nres == 0) {	/* a monitor without modes (nested): its size */
		dp.resW[0] = m->w;
		dp.resH[0] = m->h;
		dp.nres = 1;
	}
	/* the largest first */
	for (i = 0; i < dp.nres; i++)
		for (k = i + 1; k < dp.nres; k++)
			if ((long)dp.resW[k] * dp.resH[k] > (long)dp.resW[i] * dp.resH[i]) {
				int t = dp.resW[i];

				dp.resW[i] = dp.resW[k];
				dp.resW[k] = t;
				t = dp.resH[i];
				dp.resH[i] = dp.resH[k];
				dp.resH[k] = t;
			}
	for (i = 0; i < dp.nres; i++) {
		char title[64];
		int g = gcd(dp.resW[i], dp.resH[i]), aw = g ? dp.resW[i] / g : 0, ah = g ? dp.resH[i] / g : 0;

		if (aw == 8 && ah == 5)
			aw = 16, ah = 10;
		snprintf(title, sizeof(title), "%d \xc3\x97 %d (%d:%d)%s", dp.resW[i], dp.resH[i], aw, ah,
			 dp.resW[i] == pw && dp.resH[i] == ph ? "  *" : "");
		WMAddPopUpButtonItem(dp.res, title);
		if (dp.resW[i] == m->w && dp.resH[i] == m->h)
			WMSetPopUpButtonSelectedItem(dp.res, i);
	}
}

static void fillRates(Monitor *m)
{
	int k, i;

	while (WMGetPopUpButtonNumberOfItems(dp.rate) > 0)
		WMRemovePopUpButtonItem(dp.rate, 0);
	dp.nrates = 0;
	for (k = 0; k < m->nmodes && dp.nrates < 64; k++) {
		int w, h, r;

		modeOf(m->modes[k], &w, &h, &r);
		if (w != m->w || h != m->h)
			continue;
		for (i = 0; i < dp.nrates; i++)
			if (dp.rates[i] == r)
				break;
		if (i == dp.nrates)
			dp.rates[dp.nrates++] = r;
	}
	for (i = 0; i < dp.nrates; i++)
		for (k = i + 1; k < dp.nrates; k++)
			if (dp.rates[k] > dp.rates[i]) {
				int t = dp.rates[i];

				dp.rates[i] = dp.rates[k];
				dp.rates[k] = t;
			}
	if (dp.nrates == 0)
		WMAddPopUpButtonItem(dp.rate, m->refresh > 0 ? "" : _("As the window it is in"));
	for (i = 0; i < dp.nrates; i++) {
		char title[32];

		snprintf(title, sizeof(title), "%.2f Hz", dp.rates[i] / 1000.0);
		WMAddPopUpButtonItem(dp.rate, title);
		if (abs(dp.rates[i] - m->refresh) < 50)
			WMSetPopUpButtonSelectedItem(dp.rate, i);
	}
	if (dp.nrates == 0 && m->refresh > 0) {
		char title[32];

		WMRemovePopUpButtonItem(dp.rate, 0);
		snprintf(title, sizeof(title), "%.2f Hz", m->refresh / 1000.0);
		WMAddPopUpButtonItem(dp.rate, title);
	}
	WMSetPopUpButtonEnabled(dp.rate, dp.nrates > 1);
}

/* the controls show the chosen monitor */
static void showMonitor(void)
{
	Monitor *m;
	int i, on = 0;

	dp.filling = True;
	while (WMGetPopUpButtonNumberOfItems(dp.monitor) > 0)
		WMRemovePopUpButtonItem(dp.monitor, 0);
	for (i = 0; i < dp.n; i++) {
		char title[160];

		snprintf(title, sizeof(title), "%d  %s", i + 1, dp.m[i].desc);
		WMAddPopUpButtonItem(dp.monitor, title);
		on += dp.m[i].on;
	}
	if (dp.n == 0) {
		WMAddPopUpButtonItem(dp.monitor, _("None"));
		for (i = 0; i < NSCALES; i++)
			WMSetButtonEnabled(dp.scales[i], False);
		WMSetButtonEnabled(dp.use, False);
		WMSetButtonEnabled(dp.primary, False);
		WMSetPopUpButtonEnabled(dp.orient, False);
		WMSetPopUpButtonEnabled(dp.res, False);
		WMSetPopUpButtonEnabled(dp.rate, False);
		WMSetButtonEnabled(dp.apply, False);
		dp.filling = False;
		return;
	}
	m = &dp.m[dp.sel];
	WMSetPopUpButtonSelectedItem(dp.monitor, dp.sel);
	WMSetPopUpButtonEnabled(dp.monitor, dp.n > 1);
	WMSetButtonSelected(dp.use, m->on);
	/* the last one used cannot be turned off */
	WMSetButtonEnabled(dp.use, dp.n > 1 && !(m->on && on == 1));
	/* another one made primary takes it away: this one cannot just drop it */
	WMSetButtonSelected(dp.primary, m->primary);
	WMSetButtonEnabled(dp.primary, m->on && !m->primary);
	WMSetPopUpButtonEnabled(dp.orient, m->on);
	WMSetPopUpButtonSelectedItem(dp.orient, m->transform);
	fillResolutions(m);
	WMSetPopUpButtonEnabled(dp.res, m->on && dp.nres > 1);
	fillRates(m);
	if (!m->on)
		WMSetPopUpButtonEnabled(dp.rate, False);
	for (i = 0; i < NSCALES; i++) {
		WMSetButtonEnabled(dp.scales[i], m->on);
		WMSetButtonSelected(dp.scales[i], fabs(scaleSteps[i] - m->scale) < 0.01);
	}
	WMSetButtonEnabled(dp.apply, dp.changed);
	dp.filling = False;
	WMRedisplayWidget(dp.arrange);
}

static void monitorChosen(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (dp.filling)
		return;
	dp.sel = WMGetPopUpButtonSelectedItem(dp.monitor);
	showMonitor();
}

/* a monitor turned on goes to the right of the others */
static void useChanged(WMWidget *w, void *data)
{
	Monitor *m = &dp.m[dp.sel];
	int i;

	(void)data;
	if (dp.filling || dp.n == 0)
		return;
	m->on = WMGetButtonSelected((WMButton *)w) != 0;
	if (m->on) {
		int right = 0;

		for (i = 0; i < dp.n; i++)
			if (i != dp.sel && dp.m[i].on) {
				int lw, lh;

				logicalSize(&dp.m[i], &lw, &lh);
				if (dp.m[i].x + lw > right)
					right = dp.m[i].x + lw;
			}
		m->x = right;
		m->y = 0;
	}
	ensurePrimary();	/* a primary one turned off: the first used one is */
	markChanged();
	showMonitor();
}

/* the chosen monitor made the primary one */
static void primaryChanged(WMWidget *w, void *data)
{
	int i;

	(void)w;
	(void)data;
	if (dp.filling || dp.n == 0 || !dp.m[dp.sel].on)
		return;
	for (i = 0; i < dp.n; i++)
		dp.m[i].primary = i == dp.sel;
	markChanged();
	showMonitor();
}

static void orientChanged(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (dp.filling || dp.n == 0)
		return;
	dp.m[dp.sel].transform = WMGetPopUpButtonSelectedItem(dp.orient) & 3;
	snapMonitor(dp.sel);
	markChanged();
}

/* the best rate of a resolution */
static void resChanged(WMWidget *w, void *data)
{
	Monitor *m = &dp.m[dp.sel];
	int i = WMGetPopUpButtonSelectedItem(dp.res), k, best = 0;

	(void)w;
	(void)data;
	if (dp.filling || dp.n == 0 || i < 0 || i >= dp.nres)
		return;
	m->w = dp.resW[i];
	m->h = dp.resH[i];
	for (k = 0; k < m->nmodes; k++) {
		int mw, mh, r;

		modeOf(m->modes[k], &mw, &mh, &r);
		if (mw == m->w && mh == m->h && r > best)
			best = r;
	}
	m->refresh = best;
	snapMonitor(dp.sel);
	markChanged();
	showMonitor();
}

static void rateChanged(WMWidget *w, void *data)
{
	int i = WMGetPopUpButtonSelectedItem(dp.rate);

	(void)w;
	(void)data;
	if (dp.filling || dp.n == 0 || i < 0 || i >= dp.nrates)
		return;
	dp.m[dp.sel].refresh = dp.rates[i];
	markChanged();
}

static void scaleChanged(WMWidget *w, void *data)
{
	(void)w;
	if (dp.filling || dp.n == 0)
		return;
	dp.m[dp.sel].scale = scaleSteps[(int)(intptr_t)data];
	snapMonitor(dp.sel);
	markChanged();
}

/* --- apply, keep or revert ------------------------------------------------------------- */

static WMPropList *displaysValue(void)
{
	WMPropList *all = WMCreatePLDictionary(NULL, NULL);
	int i;

	for (i = 0; i < dp.n; i++) {
		Monitor *m = &dp.m[i];
		char mode[64], scale[16], num[16];
		WMPropList *d = WMCreatePLDictionary(NULL, NULL), *k, *v;
		const char *pairs[6][2];
		int p;

		snprintf(mode, sizeof(mode), "%dx%d@%d", m->w, m->h, m->refresh);
		snprintf(scale, sizeof(scale), "%g", m->scale);
		pairs[0][0] = "Enabled", pairs[0][1] = m->on ? "YES" : "NO";
		pairs[1][0] = "Mode", pairs[1][1] = mode;
		pairs[2][0] = "Scale", pairs[2][1] = scale;
		pairs[3][0] = "Transform", pairs[3][1] = transformNames[m->transform & 3];
		pairs[4][0] = "Primary", pairs[4][1] = m->primary ? "YES" : "NO";
		for (p = 0; p < 5; p++) {
			k = WMCreatePLString(pairs[p][0]);
			v = WMCreatePLString(pairs[p][1]);
			WMPutInPLDictionary(d, k, v);
			WMReleasePropList(k);
			WMReleasePropList(v);
		}
		snprintf(num, sizeof(num), "%d", m->x);
		k = WMCreatePLString("X");
		v = WMCreatePLString(num);
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		snprintf(num, sizeof(num), "%d", m->y);
		k = WMCreatePLString("Y");
		v = WMCreatePLString(num);
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		k = WMCreatePLString(m->id);
		WMPutInPLDictionary(all, k, d);
		WMReleasePropList(k);
		WMReleasePropList(d);
	}
	return all;
}

static void storeDisplays(WMPropList *value)
{
	readDefaults();
	if (value)
		WMSetUDObjectForKey(wp.db, value, "Displays");
	else
		WMRemoveUDObjectForKey(wp.db, "Displays");
	WMSaveUserDefaults(wp.db);
}

/* what the compositor shows, once it took the file */
static void reloadSoon(void *data)
{
	(void)data;
	if (dp.changed || dp.drag >= 0)
		return;	/* changed again meanwhile: not taken back */
	loadMonitors();
	showMonitor();
}

static void keepDone(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (dp.keepTimer)
		WMDeleteTimerHandler(dp.keepTimer);
	dp.keepTimer = NULL;
	dp.keep = NULL;
	if (result != WAPRDefault)
		storeDisplays(dp.previous);	/* back as it was */
	if (dp.previous)
		WMReleasePropList(dp.previous);
	dp.previous = NULL;
	WMAddTimerHandler(700, reloadSoon, NULL);
}

static void keepTick(void *data)
{
	char msg[128];

	(void)data;
	dp.keepTimer = NULL;
	if (dp.keep == NULL)
		return;
	if (--dp.countdown <= 0) {
		WMPerformButtonClick(dp.keep->altBtn);	/* no answer: revert */
		return;
	}
	snprintf(msg, sizeof(msg), _("Settings changes will revert in %d seconds."), dp.countdown);
	WMSetLabelText(dp.keep->mLbl, msg);
	dp.keepTimer = WMAddTimerHandler(1000, keepTick, NULL);
}

/* only the places of the monitors, or the primary one, changed: every picture stays on, nothing to ask */
static Bool sameSignals(WMPropList *a, WMPropList *b)
{
	static const char *const keys[] = { "Enabled", "Mode", "Scale", "Transform" };
	size_t k;
	int i;

	if (a == NULL || b == NULL)
		return False;
	for (i = 0; i < dp.n; i++) {
		WMPropList *id = WMCreatePLString(dp.m[i].id);
		WMPropList *da = WMGetFromPLDictionary(a, id), *db = WMGetFromPLDictionary(b, id);

		WMReleasePropList(id);
		if (da == NULL || db == NULL)
			return False;
		for (k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
			const char *va = plString(da, keys[k]), *vb = plString(db, keys[k]);

			if (va == NULL || vb == NULL || strcmp(va, vb) != 0)
				return False;
		}
	}
	return True;
}

static void applyDisplays(WMWidget *w, void *data)
{
	WMPropList *now, *old;
	Bool ask;
	char msg[128];

	(void)w;
	(void)data;
	if (dp.n == 0 || dp.keep)
		return;
	/* back to what was on the screen, not only to the file: a monitor without an entry keeps what it has */
	old = dp.shown ? dp.shown : WMGetUDObjectForKey(wp.db, "Displays");
	dp.previous = old ? WMRetainPropList(old) : NULL;
	now = displaysValue();
	ask = !sameSignals(dp.shown, now);
	storeDisplays(now);
	WMReleasePropList(now);
	dp.changed = False;
	WMSetButtonEnabled(dp.apply, False);
	if (wp.headless || !ask) {
		keepDone(NULL, WAPRDefault, NULL);
		return;
	}
	dp.countdown = KEEP_SECONDS;
	snprintf(msg, sizeof(msg), _("Settings changes will revert in %d seconds."), dp.countdown);
	dp.keep = actionIcon(WMShowAlertPanel(wp.scr, wp.win, _("Keep these display settings?"), msg, _("Keep Changes"),
				   _("Revert Settings"), NULL, keepDone, NULL), "display-choose.svg");
	dp.keepTimer = WMAddTimerHandler(1000, keepTick, NULL);
}

static WMLabel *rowLabel(WMFrame *panel, const char *text)
{
	WMLabel *l = WMCreateLabel(panel);

	WMSetLabelText(l, text);
	WMSetLabelTextAlignment(l, WALeft);	/* as the names on the other pages */
	return l;
}

/* the page shown: what the compositor shows now, unless the page holds changes not applied */
static void showDisplays(void)
{
	if (dp.arrange == NULL || (dp.changed && !wp.headless))
		return;
	loadMonitors();
	showMonitor();
}

static void createDisplays(void)
{
	WMFrame *panel = wp.panels[S_DISPLAYS];
	int i;

	dp.arrange = WMCreateFrame(panel);
	WMSetFrameRelief(dp.arrange, WRFlat);
	WMSetViewPaintProc(WMWidgetView(dp.arrange), paintArrange, NULL);
	WMCreateEventHandler(WMWidgetView(dp.arrange), ButtonPressMask | ButtonReleaseMask | ButtonMotionMask,
			     arrangeEvent, NULL);
	dp.monitorL = rowLabel(panel, _("Display"));
	dp.monitor = WMCreatePopUpButton(panel);
	WMSetPopUpButtonAction(dp.monitor, monitorChosen, NULL);
	dp.use = WMCreateButton(panel, WBTSlideSwitch);
	WMSetButtonText(dp.use, _("Use this display"));
	WMSetButtonAction(dp.use, useChanged, NULL);
	dp.primary = WMCreateButton(panel, WBTSlideSwitch);
	WMSetButtonText(dp.primary, _("Primary display (the Dock, fullscreen games)"));
	WMSetButtonAction(dp.primary, primaryChanged, NULL);
	dp.orientL = rowLabel(panel, _("Orientation"));
	dp.orient = WMCreatePopUpButton(panel);
	for (i = 0; i < 4; i++)
		WMAddPopUpButtonItem(dp.orient, _(orientationTitles[i]));
	WMSetPopUpButtonAction(dp.orient, orientChanged, NULL);
	dp.resL = rowLabel(panel, _("Resolution"));
	dp.res = WMCreatePopUpButton(panel);
	WMSetPopUpButtonAction(dp.res, resChanged, NULL);
	dp.rateL = rowLabel(panel, _("Refresh Rate"));
	dp.rate = WMCreatePopUpButton(panel);
	WMSetPopUpButtonAction(dp.rate, rateChanged, NULL);
	dp.scaleL = rowLabel(panel, _("Scale"));
	for (i = 0; i < NSCALES; i++) {
		char title[16];

		dp.scales[i] = WMCreateButton(panel, WBTOnOff);
		snprintf(title, sizeof(title), "%d %%", (int)(scaleSteps[i] * 100 + 0.5));
		WMSetButtonText(dp.scales[i], title);
		WMSetButtonAction(dp.scales[i], scaleChanged, (void *)(intptr_t)i);
		if (i > 0)
			WMGroupButtons(dp.scales[0], dp.scales[i]);
	}
	dp.apply = WMCreateButton(panel, WBTMomentaryPush);
	WMSetButtonText(dp.apply, _("Apply"));
	WMSetButtonAction(dp.apply, applyDisplays, NULL);
	loadMonitors();
	showMonitor();
}

/*
 * The page as the pages of options: the arrangement of the monitors across
 * the page, then a titled frame of rows as wide as the page (frameBox): a
 * name at the left taking the room its control leaves, the control at the
 * right edge; a switch from the left; the scales in a row of buttons as
 * wide as the controls; Apply under them at the right edge.
 */
static WMFrame *dpFrame;
static WMBox *dpBox;
static WMBox *dpRows[8];

static WMBox *dpRow(WMLabel *l, WMWidget *w)
{
	WMBox *row = WMCreateRowBox(dpBox);

	WMSetBoxSpacing(row, 10);
	if (l) {
		WMSetLabelWraps(l, True);
		WMAddBoxWidget(row, l, True, True);
		WMAddBoxWidget(row, w, False, False);
	} else {
		WMAddBoxWidget(row, w, True, True);	/* a switch: its text from the left */
	}
	WMAddBoxWidget(dpBox, row, False, True);
	return row;
}

static void relayoutDisplays(void)
{
	WMLabel *const names[] = { dp.monitorL, dp.orientL, dp.resL, dp.rateL, dp.scaleL };
	WMWidget *const controls[] = { (WMWidget *)dp.monitor, (WMWidget *)dp.orient, (WMWidget *)dp.res,
				       (WMWidget *)dp.rate };
	int fw = wp.pw - 30, cw, i, sw;	/* inside the frame */
	size_t k;

	if (dp.arrange == NULL)
		return;
	if (dpBox == NULL) {
		WMBox *row, *scales;

		WMAddBoxWidget(pageBox[S_DISPLAYS], dp.arrange, False, True);
		dpFrame = WMCreateFrame(wp.panels[S_DISPLAYS]);
		WMSetFrameTitle(dpFrame, _("Options"));	/* not "Display": the first row is named so */
		WMMapWidget(dpFrame);
		dpBox = frameBox(dpFrame, 6);
		dpRows[0] = dpRow(dp.monitorL, (WMWidget *)dp.monitor);
		dpRows[1] = dpRow(NULL, (WMWidget *)dp.use);
		dpRows[2] = dpRow(NULL, (WMWidget *)dp.primary);
		dpRows[3] = dpRow(dp.orientL, (WMWidget *)dp.orient);
		dpRows[4] = dpRow(dp.resL, (WMWidget *)dp.res);
		dpRows[5] = dpRow(dp.rateL, (WMWidget *)dp.rate);
		row = dpRows[6] = WMCreateRowBox(dpBox);
		WMSetBoxSpacing(row, 10);
		WMSetLabelWraps(dp.scaleL, True);
		WMAddBoxWidget(row, dp.scaleL, True, True);
		scales = dpRows[7] = WMCreateRowBox(row);
		WMSetBoxSpacing(scales, 4);
		for (i = 0; i < NSCALES; i++)
			WMAddBoxWidget(scales, dp.scales[i], True, True);
		WMAddBoxWidget(row, scales, False, True);
		WMAddBoxWidget(dpBox, row, False, True);
		row = WMCreateRowBox(dpBox);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(row, dp.apply, False, False);
		WMAddBoxWidget(dpBox, row, False, True);
		WMAddBoxWidget(pageBox[S_DISPLAYS], dpFrame, False, True);
	}
	/* the names wrap in the room left: they ask for little of it */
	for (k = 0; k < sizeof(names) / sizeof(names[0]); k++)
		WMSetWidgetPreferredSize(names[k], 120, 0);
	/* the controls as wide as the widest choice up to 380, a name's room left */
	cw = (int)columnWidth(controls, sizeof(controls) / sizeof(controls[0]), 240,
			      (unsigned)WMAX(1, WMIN(380, fw - 10 - 120)));
	/* the scales alike, each at least as wide as its text ("100 %" on one line) */
	sw = (int)columnWidth((WMWidget *const *)dp.scales, NSCALES, (unsigned)WMAX(0, (cw - 4 * (NSCALES - 1)) / NSCALES), 0);
	{
		/* the scales beside their name when they fit, else under it across the frame */
		int need = NSCALES * sw + 4 * (NSCALES - 1);
		Bool fits = need <= fw - 10 - 120;

		WMSetBoxHorizontal(dpRows[6], fits);
		WMSetBoxSpacing(dpRows[6], fits ? 10 : 4);
		WMSetWidgetPreferredSize(dpRows[7], fits ? (unsigned)WMAX(cw, need) : 0, 0);
	}
	WMSetWidgetPreferredSize(dp.apply, (unsigned)WMAX(100, (int)WMGetButtonPreferredWidth(dp.apply)), 30);
	WMSetWidgetPreferredSize(dp.arrange, 200, ARRANGE_H);
}

/* --- About: who made Waymaker, its version, the computer it runs on ------------------- */

#ifndef WAYMAKER_VERSION
#define WAYMAKER_VERSION "0.1"
#endif
#define ABOUT_LOGO 96
#define ABOUT_ROWS 8

static struct {
	WMLabel *logo, *name, *tagline, *version;
	WMFrame *credits, *system, *license;
	WMLabel *creditKeys[3], *creditValues[3];
	WMLabel *systemKeys[ABOUT_ROWS], *systemValues[ABOUT_ROWS];
	int ncredits, nsystem;
	WMLabel *licenseText;
} ab;

/* the processor as the BSDs name it (sysctl hw.model); Linux has /proc/cpuinfo */
static Bool sysctlModel(char *out, size_t size)
{
	const char *args[] = { "-n", "hw.model", NULL };
	int status = 1;
	char *text = cmd_have("sysctl") ? cmd_run("sysctl", args, 0, &status) : NULL;
	Bool ok = text && status == 0 && *text;

	if (ok) {
		text[strcspn(text, "\n")] = 0;
		snprintf(out, size, "%s", text);
	}
	free(text);
	return ok && *out;
}

/* the first line of a file that starts so, after it (/etc/os-release, /proc/cpuinfo) */
static Bool readField(const char *file, const char *prefix, char *out, size_t size)
{
	FILE *f = fopen(file, "r");
	char line[512];
	size_t n = strlen(prefix);
	Bool found = False;

	if (f == NULL)
		return False;
	while (!found && fgets(line, sizeof(line), f)) {
		char *v, *e;

		if (strncmp(line, prefix, n) != 0)
			continue;
		v = line + n;
		while (*v == ' ' || *v == '\t' || *v == ':' || *v == '=' || *v == '"')
			v++;
		e = v + strlen(v);
		while (e > v && (e[-1] == '\n' || e[-1] == '"' || e[-1] == ' '))
			*--e = 0;
		snprintf(out, size, "%s", v);
		found = *out != 0;
	}
	fclose(f);
	return found;
}

static void humanSize(double bytes, Bool binary, char *out, size_t size)
{
	static const char *const dec[] = { "B", "kB", "MB", "GB", "TB", "PB" };
	static const char *const bin[] = { "B", "KiB", "MiB", "GiB", "TiB", "PiB" };
	double step = binary ? 1024.0 : 1000.0;
	int u = 0;

	while (bytes >= step && u < 5) {
		bytes /= step;
		u++;
	}
	snprintf(out, size, u == 0 ? "%.0f %s" : "%.1f %s", bytes, binary ? bin[u] : dec[u]);
}

/* the graphics: who made the card (its PCI vendor) and the driver the kernel gives it */
static Bool graphicsName(char *out, size_t size)
{
	static const struct {
		unsigned id;
		const char *name;
	} vendors[] = { { 0x1002, "AMD" }, { 0x10de, "NVIDIA" }, { 0x8086, "Intel" }, { 0x1af4, "Virtio" },
			{ 0x15ad, "VMware" }, { 0x1234, "QEMU" }, { 0x80ee, "VirtualBox" }, { 0x5143, "Qualcomm" } };
	DIR *dir = opendir("/sys/class/drm");
	struct dirent *e;
	Bool found = False;

	if (dir == NULL)
		return False;
	while (!found && (e = readdir(dir)) != NULL) {
		char path[512], link[512], vendorText[32];
		const char *vendor = NULL, *driver;
		ssize_t n;
		size_t k;

		if (strncmp(e->d_name, "card", 4) != 0 || strchr(e->d_name, '-'))
			continue;
		snprintf(path, sizeof(path), "/sys/class/drm/%s/device/driver", e->d_name);
		n = readlink(path, link, sizeof(link) - 1);
		if (n <= 0)
			continue;
		link[n] = 0;
		driver = strrchr(link, '/') ? strrchr(link, '/') + 1 : link;
		snprintf(path, sizeof(path), "/sys/class/drm/%s/device/vendor", e->d_name);
		if (readField(path, "0x", vendorText, sizeof(vendorText))) {
			unsigned id = (unsigned)strtoul(vendorText, NULL, 16);

			for (k = 0; k < sizeof(vendors) / sizeof(vendors[0]); k++)
				if (vendors[k].id == id)
					vendor = vendors[k].name;
		}
		if (vendor)
			snprintf(out, size, "%s (%.64s)", vendor, driver);
		else
			snprintf(out, size, "%.64s", driver);
		found = True;
	}
	closedir(dir);
	return found;
}

static void aboutRow(WMFrame *frame, WMLabel **keys, WMLabel **values, int *n, const char *key, const char *value)
{
	WMLabel *k = WMCreateLabel(frame), *v = WMCreateLabel(frame);

	WMSetLabelText(k, key);
	WMSetLabelTextAlignment(k, WARight);
	WMSetLabelText(v, value);
	WMSetLabelWraps(v, False);
	keys[*n] = k;
	values[*n] = v;
	(*n)++;
}

static void createAbout(void)
{
	WMFrame *panel = wp.panels[S_ABOUT];
	WMPixmap *logo = WMCreatePixmapFromIconName(wp.scr, "waymaker", ABOUT_LOGO);
	WMFont *font;
	WMColor *dim = WMSecondaryTextColor(wp.scr);
	char text[512], text2[256];
	struct utsname un;
	long pages = sysconf(_SC_PHYS_PAGES), pageSize = sysconf(_SC_PAGESIZE), cpus = sysconf(_SC_NPROCESSORS_ONLN);
	struct statvfs vfs;

	memset(&ab, 0, sizeof(ab));
	ab.logo = WMCreateLabel(panel);
	WMSetLabelImagePosition(ab.logo, WIPImageOnly);
	if (logo) {
		WMSetLabelImage(ab.logo, logo);
		WMReleasePixmap(logo);
	}
	ab.name = WMCreateLabel(panel);
	font = WMBoldSystemFontOfSize(wp.scr, 26);
	WMSetLabelFont(ab.name, font);
	WMReleaseFont(font);
	WMSetLabelText(ab.name, "Waymaker");
	WMSetLabelTextAlignment(ab.name, WACenter);
	ab.tagline = WMCreateLabel(panel);
	WMSetLabelText(ab.tagline, _("A desktop environment for Wayland, in the spirit of Window Maker"));
	WMSetLabelTextAlignment(ab.tagline, WACenter);
	ab.version = WMCreateLabel(panel);
	snprintf(text, sizeof(text), _("Version %s"), WAYMAKER_VERSION);
	WMSetLabelText(ab.version, text);
	WMSetLabelTextAlignment(ab.version, WACenter);
	WMSetLabelTextColor(ab.version, dim);

	ab.credits = WMCreateFrame(panel);
	WMSetFrameTitle(ab.credits, _("Credits"));
	aboutRow(ab.credits, ab.creditKeys, ab.creditValues, &ab.ncredits, _("Created by"), "Leandro V. Catarin");
	aboutRow(ab.credits, ab.creditKeys, ab.creditValues, &ab.ncredits, _("After Window Maker, by"),
		 _("Alfredo K. Kojima, Dan Pascu and the Window Maker team"));
	aboutRow(ab.credits, ab.creditKeys, ab.creditValues, &ab.ncredits, _("Widget toolkit"),
		 _("libwings, made for Waymaker"));

	ab.system = WMCreateFrame(panel);
	WMSetFrameTitle(ab.system, _("This Computer"));
	if (readField("/etc/os-release", "PRETTY_NAME", text, sizeof(text)) ||
	    readField("/etc/os-release", "NAME", text, sizeof(text)))
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Operating system"), text);
	else if (uname(&un) == 0) {
		/* the BSDs have no os-release: their name and release are the system's */
		snprintf(text, sizeof(text), "%s %s", un.sysname, un.release);
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Operating system"), text);
	}
	if (uname(&un) == 0) {
		snprintf(text, sizeof(text), "%s %s (%s)", un.sysname, un.release, un.machine);
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Kernel"), text);
	}
	if (readField("/proc/cpuinfo", "model name", text2, sizeof(text2)) ||
	    readField("/proc/cpuinfo", "Hardware", text2, sizeof(text2)) || sysctlModel(text2, sizeof(text2))) {
		if (cpus > 1)
			snprintf(text, sizeof(text), "%s × %ld", text2, cpus);
		else
			snprintf(text, sizeof(text), "%s", text2);
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Processor"), text);
	}
	if (pages > 0 && pageSize > 0) {
		humanSize((double)pages * (double)pageSize, True, text, sizeof(text));
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Memory"), text);
	}
	if (graphicsName(text, sizeof(text)))
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Graphics"), text);
	if (statvfs("/", &vfs) == 0 && vfs.f_blocks > 0) {
		humanSize((double)vfs.f_blocks * (double)vfs.f_frsize, False, text, sizeof(text));
		aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Disk"), text);
	}
	snprintf(text, sizeof(text), _("Wayland (Waymaker %s)"), WAYMAKER_VERSION);
	aboutRow(ab.system, ab.systemKeys, ab.systemValues, &ab.nsystem, _("Windowing system"), text);

	ab.license = WMCreateFrame(panel);
	WMSetFrameTitle(ab.license, _("License"));
	ab.licenseText = WMCreateLabel(ab.license);
	WMSetLabelWraps(ab.licenseText, True);
	WMSetLabelText(ab.licenseText,
				_("Copyright © 2026 Waymaker contributors. "
					"Waymaker is free software distributed under the terms "
					"of the GNU General Public License, version 3 or later "
					"(GPL-3.0-or-later). "
					"It comes WITHOUT ANY WARRANTY."));
	WMReleaseColor(dim);
	WMMapSubwidgets(ab.credits);
	WMMapSubwidgets(ab.system);
	WMMapSubwidgets(ab.license);
}

/*
 * A frame of rows: the names at the right of a column, the values after
 * them; in a page too narrow for both, each name over its value.
 */
/* a frame of names and values: a row each, the names lined up; one over the other when they do not fit */
static WMBox *aboutRowsBox(WMFrame *frame, WMLabel **keys, WMLabel **values, int n, WMBox **rows)
{
	WMBox *box = frameBox(frame, 4);
	int i;

	for (i = 0; i < n; i++) {
		rows[i] = WMCreateRowBox(box);
		WMSetBoxSpacing(rows[i], 12);
		WMAddBoxWidget(rows[i], keys[i], False, True);
		WMSetLabelWraps(values[i], True);
		WMSetWidgetPreferredSize(values[i], 100, 0);
		WMAddBoxWidget(rows[i], values[i], True, True);
		WMAddBoxWidget(box, rows[i], False, True);
	}
	return box;
}

static void layoutAboutRows(WMLabel **keys, WMLabel **values, WMBox **rows, int n, int fw)
{
	unsigned kw = 120, vmax = 0;
	int i;
	Bool stacked;

	for (i = 0; i < n; i++) {
		WMSetWidgetPreferredSize(keys[i], 0, 0);
		kw = WMAX(kw, WMGetWidgetPreferredSize(keys[i]).width);
		vmax = WMAX(vmax, (unsigned)WMWidthOfString(WMGetLabelFont(values[i]), WMGetLabelText(values[i]), -1) + 8);
	}
	stacked = (int)kw > (fw - 30) * 2 / 5 || 15 + (int)kw + 12 + (int)vmax + 15 > fw - 30;
	for (i = 0; i < n; i++) {
		WMSetBoxHorizontal(rows[i], !stacked);
		WMSetBoxSpacing(rows[i], stacked ? 0 : 12);
		WMSetLabelTextAlignment(keys[i], stacked ? WALeft : WARight);
		WMSetWidgetPreferredSize(keys[i], stacked ? 0 : kw, 0);
	}
}

/*
 * The page in a column of boxes: the logo, the name, what it is, the
 * version, centered; the credits and the system in names and values; the
 * license wrapped at the page's width. Made with the page's first size.
 */
static WMBox *abBox, *abCreditsBox, *abSystemBox, *abLicenseBox;
static WMBox *abCreditRows[16], *abSystemRows[16];

static void relayoutAbout(void)
{
	int fw = wp.pw;

	if (ab.logo == NULL)
		return;
	if (abBox == NULL) {
		WMBox *row;

		abBox = WMCreateColumnBox(pageBox[S_ABOUT]);
		WMSetBoxSpacing(abBox, 4);
		WMMapWidget(abBox);
		row = WMCreateRowBox(abBox);
		WMAddBoxSpace(row, 0, True);
		WMSetWidgetPreferredSize(ab.logo, ABOUT_LOGO, ABOUT_LOGO);
		WMAddBoxWidget(row, ab.logo, False, False);
		WMAddBoxSpace(row, 0, True);
		WMAddBoxWidget(abBox, row, False, True);
		WMAddBoxWidget(abBox, ab.name, False, True);
		WMSetLabelWraps(ab.tagline, True);
		WMAddBoxWidget(abBox, ab.tagline, False, True);
		WMAddBoxWidget(abBox, ab.version, False, True);
		WMAddBoxSpace(abBox, 10, False);
		abCreditsBox = aboutRowsBox(ab.credits, ab.creditKeys, ab.creditValues, ab.ncredits, abCreditRows);
		WMAddBoxWidget(abBox, ab.credits, False, True);
		WMAddBoxSpace(abBox, 10, False);
		abSystemBox = aboutRowsBox(ab.system, ab.systemKeys, ab.systemValues, ab.nsystem, abSystemRows);
		WMAddBoxWidget(abBox, ab.system, False, True);
		WMAddBoxSpace(abBox, 10, False);
		abLicenseBox = frameBox(ab.license, 4);
		WMSetLabelWraps(ab.licenseText, True);
		WMSetWidgetPreferredSize(ab.licenseText, 160, 0);
		WMAddBoxWidget(abLicenseBox, ab.licenseText, False, True);
		WMAddBoxWidget(abBox, ab.license, False, True);
		WMAddBoxWidget(pageBox[S_ABOUT], abBox, False, True);
	}
	layoutAboutRows(ab.creditKeys, ab.creditValues, abCreditRows, ab.ncredits, fw);
	layoutAboutRows(ab.systemKeys, ab.systemValues, abSystemRows, ab.nsystem, fw);
}

/* --- the window ------------------------------------------------------------------ */

static void relayout(void);

/* the row of the sidebar that shows a page (a tab of Appearance: Appearance's), -1 when the search left it out */
static int rowOfSection(int section)
{
	int r;

	for (r = 0; r < wp.nrows; r++)
		if (wp.rowSection[r] == section)
			return r;
	if (tabOf(section) > 0 && !wp.filtering)
		return rowOfSection(pageGroups[groupOf(section)].tabs[0]);
	return -1;
}

/* the title over a page: its group's over each of its tabs */
static const char *pageTitle(int section)
{
	return groupOf(section) >= 0 ? _(pageGroups[groupOf(section)].title) : _(sections[section].name);
}

static void scrollToMatch(int section);

static void showSection(int section)
{
	int i, row;
	char command[96];

	if (section < 0 || section >= S_COUNT)
		return;
	row = rowOfSection(section);
	if (row < 0)
		WMUnselectAllListItems(wp.sidebar);
	else if (WMGetListSelectedItemRow(wp.sidebar) != row)
		WMSelectListItem(wp.sidebar, row);
	if (section == wp.current) {
		scrollToMatch(section);
		return;
	}
	wp.current = section;
	if (groupOf(section) >= 0)
		wp.lastTab[groupOf(section)] = tabOf(section);
	for (i = 0; i < S_COUNT; i++) {
		if (i == section)
			WMMapWidget(wp.scrolls[i]);
		else
			WMUnmapWidget(wp.scrolls[i]);
	}
	if (section == S_USERS)
		showGallery();
	if (section == S_DOCK)
		showDockLogos();
	WMSetLabelText(wp.header, pageTitle(section));
	WMSetLabelText(wp.description, _(sections[section].description));
	snprintf(command, sizeof(command), "WPrefs %s", sections[section].id);
	WMSetLabelText(wp.command, command);
	WMSetWindowTitle(wp.win, pageTitle(section));
	syncTabs();
	relayout();
	showValues(section);
	soundShown(section == S_SOUND);	/* the server listened to only while Sound shows */
	powerShown(section == S_POWER);
	dockAppsShown(section == S_DOCKAPPS);
	connectionsShown(section);
	scrollToMatch(section);
}

static void sectionClicked(WMWidget *w, void *data)
{
	int row = WMGetListSelectedItemRow(wp.sidebar);

	(void)w;
	(void)data;
	if (row < 0 || row >= wp.nrows || wp.rowSection[row] < 0) {
		if (wp.current >= 0 && rowOfSection(wp.current) >= 0)
			WMSelectListItem(wp.sidebar, rowOfSection(wp.current));	/* "No results" is not a page */
		return;
	}
	/* a group in the sidebar: the tab shown last (another of its tabs shown: it stays) */
	if (tabOf(wp.rowSection[row]) == 0 && !wp.filtering) {
		int g = groupOf(wp.rowSection[row]);

		if (groupOf(wp.current) != g)
			showSection(pageGroups[g].tabs[wp.lastTab[g]]);
		return;
	}
	showSection(wp.rowSection[row]);
}

/* --- the search over the sidebar ---------------------------------------------------- */

/*
 * What is typed found in the pages as people would say it: no matter the
 * case or the accents (a "area" finds "Área"), every word somewhere in the
 * page: its title, its description, its words, the texts of its options and
 * of their choices, their keys (FocusMode), in the language shown and in
 * English.
 */
static void foldText(const char *in, char *out, size_t size)
{
	/* Latin-1 Supplement and Latin Extended-A letters without their accents */
	static const char latin1[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts"	/* U+00C0..U+00DF */
				     "aaaaaaaceeeeiiiidnooooo/ouuuuyty";	/* U+00E0..U+00FF */
	size_t n = 0;
	const unsigned char *p = (const unsigned char *)in;

	while (*p && n + 1 < size) {
		if (*p < 0x80) {
			out[n++] = (char)tolower(*p);
			p++;
		} else if ((*p == 0xC3) && p[1] >= 0x80 && p[1] <= 0xBF) {
			out[n++] = latin1[p[1] & 0x3F];
			p += 2;
		} else if (*p == 0xC4 || *p == 0xC5) {
			/* U+0100..U+017F: pairs of a letter, its capital first */
			static const char ext[] =
				"aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiijjjkkklllllll"
				"lllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
			unsigned cp = ((unsigned)(*p & 0x1F) << 6) | (p[1] & 0x3F);

			out[n++] = cp >= 0x100 && cp < 0x180 ? ext[cp - 0x100] : '?';
			p += 2;
		} else {
			/* another script: kept as it is, whole */
			int len = *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : 2, k;

			for (k = 0; k < len && p[k] && n + 1 < size; k++)
				out[n++] = (char)p[k];
			p += k;
		}
	}
	out[n] = 0;
}

static void addHaystack(char **hay, size_t *len, size_t *cap, const char *text)
{
	char folded[1024];
	size_t n;

	if (text == NULL || *text == 0)
		return;
	foldText(text, folded, sizeof(folded));
	n = strlen(folded);
	if (*len + n + 2 > *cap) {
		*cap = (*len + n + 2) * 2;
		*hay = wrealloc(*hay, *cap);
	}
	memcpy(*hay + *len, folded, n);
	*len += n;
	(*hay)[(*len)++] = '\n';
	(*hay)[*len] = 0;
}

/* a text both as shown and in English: what a search in either finds */
static void addBoth(char **hay, size_t *len, size_t *cap, const char *english)
{
	if (english == NULL || *english == 0)
		return;
	addHaystack(hay, len, cap, _(english));
	if (strcmp(_(english), english) != 0)
		addHaystack(hay, len, cap, english);
}

/* the texts of one option: its label, its frame, its key, its choices */
static void addOptionTexts(char **hay, size_t *len, size_t *cap, const Option *o)
{
	int k;

	addBoth(hay, len, cap, o->label);
	addBoth(hay, len, cap, o->frame);
	addHaystack(hay, len, cap, o->key);
	if (o->kind == CHOICE && o->titles)
		for (k = 0; o->titles[k]; k++)
			addBoth(hay, len, cap, o->titles[k]);
}

static Bool textMatches(const char *hay, const char *query)
{
	char words[256], *word, *save = NULL;

	snprintf(words, sizeof(words), "%s", query);
	for (word = strtok_r(words, " \t", &save); word; word = strtok_r(NULL, " \t", &save))
		if (strstr(hay, word) == NULL)
			return False;
	return True;
}

/* the folded query, empty when nothing is searched; and as it was typed */
static char searchQuery[256], searchText[256];

static Bool sectionMatches(int section, const char *query)
{
	char *hay = NULL;
	size_t len = 0, cap = 0;
	Bool found;
	int i, tab;

	addHaystack(&hay, &len, &cap, sections[section].id);
	addBoth(&hay, &len, &cap, sections[section].title);
	addBoth(&hay, &len, &cap, sections[section].name);
	addBoth(&hay, &len, &cap, sections[section].description);
	addBoth(&hay, &len, &cap, sections[section].keywords);
	tab = tabOf(section);
	if (tab >= 0 && tab < MAX_TABS) {
		addBoth(&hay, &len, &cap, pageGroups[groupOf(section)].title);
		addBoth(&hay, &len, &cap, pageGroups[groupOf(section)].tabTitles[tab]);
	}
	if (section == S_ABOUT)
		addHaystack(&hay, &len, &cap, "Waymaker Leandro V. Catarin Window Maker Alfredo K. Kojima Dan Pascu libwings GPL");
	for (i = 0; i < NOPTIONS; i++)
		if (options[i].section == section && !optionHidden(&options[i]))
			addOptionTexts(&hay, &len, &cap, &options[i]);
	found = hay != NULL && textMatches(hay, query);
	wfree(hay);
	return found;
}

/*
 * Opened from a search: the page scrolled to the first frame holding an
 * option the search found, so what was looked for is in sight.
 */
static void scrollToMatch(int section)
{
	int i, f;

	if (searchQuery[0] == 0 || wp.scrolls[section] == NULL)
		return;
	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];
		char *hay = NULL;
		size_t len = 0, cap = 0;
		Bool found;

		if (o->section != section || o->widget == NULL)
			continue;
		addOptionTexts(&hay, &len, &cap, o);
		found = hay != NULL && textMatches(hay, searchQuery);
		wfree(hay);
		if (!found)
			continue;
		f = o->frameIndex;
		if (f >= 0 && f < wp.nframes[section] && wp.frames[section][f]) {
			WMPoint at = WMGetViewPosition(WMWidgetView(wp.frames[section][f]));

			WMScrollViewScrollPoint(wp.scrolls[section], wmkpoint(0, at.y > 8 ? at.y - 8 : 0));
		}
		return;
	}
	WMScrollViewScrollPoint(wp.scrolls[section], wmkpoint(0, 0));
}

/* a tab's title no other tab has (Behavior is that of Menus and of Windows: found, they go by their group's) */
static Bool tabTitleIsUnique(int g, int tab)
{
	int h, i;

	for (h = 0; h < NGROUPS; h++)
		for (i = 0; i < pageGroups[h].ntabs; i++)
			if ((h != g || i != tab) && strcmp(pageGroups[h].tabTitles[i], pageGroups[g].tabTitles[tab]) == 0)
				return False;
	return True;
}

/* the sidebar filled again: every page in its groups, or what the search found */
static void fillSidebar(void)
{
	int k, row;

	WMClearList(wp.sidebar);
	wp.nrows = 0;
	wp.filtering = searchQuery[0] != 0;
	for (k = 0; k < NSIDEBAR; k++) {
		int section = sidebarOrder[k];

		if (wp.filtering && !sectionMatches(section, searchQuery))
			continue;
		if (!wp.filtering && tabOf(section) > 0)
			continue;	/* in the tabs of its group */
		wp.rowSection[wp.nrows++] = section;
		/* a group by its title; found by the search, a page by its own (the title of its tab when it is
		 * the group's first: Background, not Appearance) */
		if (tabOf(section) == 0)
			WMAddListItem(wp.sidebar, wp.filtering && tabTitleIsUnique(groupOf(section), 0) ?
				      _(pageGroups[groupOf(section)].tabTitles[0]) : _(pageGroups[groupOf(section)].title));
		else
			WMAddListItem(wp.sidebar, _(sections[section].title));
	}
	if (wp.nrows == 0) {
		wp.rowSection[wp.nrows++] = -1;
		WMAddListItem(wp.sidebar, _("No results"));
	}
	row = wp.current >= 0 ? rowOfSection(wp.current) : -1;
	if (row >= 0)
		WMSelectListItem(wp.sidebar, row);
}

static void searchChanged(void *observer, WMNotification *n)
{
	char *text = WMGetTextFieldText(wp.search);

	(void)observer;
	(void)n;
	foldText(text ? text : "", searchQuery, sizeof(searchQuery));
	snprintf(searchText, sizeof(searchText), "%s", text ? text : "");
	wfree(text);
	/* only spaces: nothing searched */
	{
		const char *c = searchQuery;

		while (*c == ' ' || *c == '\t')
			c++;
		if (*c == 0)
			searchQuery[0] = 0;
	}
	fillSidebar();
}

/* Return in the search: the first page found opened */
static void searchEnded(void *observer, WMNotification *n)
{
	(void)observer;
	if ((intptr_t)WMGetNotificationClientData(n) != WMReturnTextMovement)
		return;
	if (wp.nrows > 0 && wp.rowSection[0] >= 0) {
		WMSelectListItem(wp.sidebar, 0);
		showSection(wp.rowSection[0]);
	}
}

static char *defaultsPath(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char *path = malloc(1024);

	if (path == NULL)
		return NULL;
	if (xdg && *xdg)
		snprintf(path, 1024, "%s/waymaker/Waymaker", xdg);
	else
		snprintf(path, 1024, "%s/.config/waymaker/Waymaker", home ? home : ".");
	return path;
}

/* one option into its defaults (not yet written to the file) */
static void storeOption(Option *o)
{
	WMPropList *v;

	if (liveKey(o->key) || pageOnlyKey(o->key))
		return;	/* saved as they changed; the compositor keeps WorkspaceCount; the page's own */
	/*
	 * Only what was changed here is written: what another changed since it
	 * was read (the Clip's menu its icon, the Dock's how it shows) stays
	 */
	if (strcmp(o->value, o->saved) == 0)
		return;
	/* emptied (a texture or a color back to the theme's, a text cleared): the key goes */
	if (*o->value == 0 && (o->kind == PLIST || o->kind == TEXT || o->kind == CUSTOM) && !isGlobalKey(o->key)) {
		if (dbFor(o->key))
			WMRemoveUDObjectForKey(dbFor(o->key), udKey(o->key));
		free(o->saved);
		o->saved = strdup(o->value);
		return;
	}
	if (isGlobalKey(o->key) && *o->value == 0) {
		/* back to the default: the key goes, as if never set */
		if (wp.global)
			WMRemoveUDObjectForKey(wp.global, o->key);
		free(o->saved);
		o->saved = strdup(o->value);
		return;
	}
	v = o->kind == PLIST ? WMCreatePropListFromDescription(o->value) : WMCreatePLString(o->value);
	if (v == NULL)
		return;
	if (dbFor(o->key))
		WMSetUDObjectForKey(dbFor(o->key), v, udKey(o->key));
	WMReleasePropList(v);
	free(o->saved);
	o->saved = strdup(o->value);
}

/* what the others wrote since (the compositor: its menus) read before our own goes in */
static void readDefaults(void)
{
	if (wp.headless)
		return;
	if (wp.global)
		WMSynchronizeUserDefaults(wp.global);
	if (wp.shot)
		WMSynchronizeUserDefaults(wp.shot);
	if (wp.user)
		WMSynchronizeUserDefaults(wp.user);
	if (wp.db)
		WMSynchronizeUserDefaults(wp.db);
}

static void writeDefaults(void)
{
	if (wp.global)
		WMSaveUserDefaults(wp.global);
	if (wp.shot)
		WMSaveUserDefaults(wp.shot);
	if (wp.user)
		WMSaveUserDefaults(wp.user);
	WMSaveUserDefaults(wp.db);
}

/*
 * One option saved at once (the background: it applies as it is chosen),
 * the others left as they are: their changes stay for Save or Revert.
 */
static void saveOne(Option *o)
{
	if (o == NULL)
		return;
	storeOption(o);
	writeDefaults();
}

/* the option of that key changed and not saved yet */
static Bool changed(const char *key)
{
	Option *o = optionByKey(key);

	return o && strcmp(o->value, o->saved) != 0;
}

static void save(WMWidget *w, void *data)
{
	int i;
	Bool cursor, fonts;

	(void)w;
	(void)data;
	/* the login screen's are the system's: asked of an administrator, kept as they were when refused */
	saveSystemLogin(AUTOLOGIN_KEY, applyAutomaticLogin);
	saveSystemLogin(LOGINMONITOR_KEY, applyLoginMonitor);
	readDefaults();
	cursor = changed("CursorTheme") || changed("CursorSize");
	fonts = changed("SystemFont") || changed("MonospaceFont");
	for (i = 0; i < NOPTIONS; i++)
		if (!isSystemLoginKey(options[i].key))
			storeOption(&options[i]);
	writeDefaults();
	saveMenu();
	/* the monitors as arranged, not applied yet: as Apply does, asking to keep them */
	if (dp.changed)
		applyDisplays(NULL, NULL);
	/* to the applications too, once the compositor and the libwings programs have them */
	if (cursor)
		syncCursor();
	if (fonts)
		syncFonts();
}

/* the applications menu as saved */
static void revertMenu(void)
{
	loadMenu();
	am.ctx = False;
	am.sel = NULL;
	refreshMenuList(NULL);
	showNode();
}

/* the page shown again after its values went back to those saved */
static void revertShown(int section)
{
	wp.capturing = False;
	WMSetWindowInhibitsShortcuts(wp.win, False);
	showValues(section);
	if (section == S_KEYS)
		keySelected(NULL, NULL);
	if (section == S_DISPLAYS) {
		dp.changed = False;
		showDisplays();
	}
	if (section == S_MENUEDIT)
		revertMenu();
}

static void revertPage(WMWidget *w, void *data)
{
	int i;

	(void)w;
	(void)data;
	for (i = 0; i < NOPTIONS; i++)
		if (options[i].section == wp.current)
			setValue(&options[i], options[i].saved);
	applyScrollers();
	revertShown(wp.current);
}

/*
 * The page's defaults (the compositor's: each row's fallback), not saved
 * yet: Save writes them, Revert Page goes back to what was saved. Left as
 * they are: the workspaces' count (saved as it changes), the page's own
 * choices and the automatic login (the system's).
 */
static void menuDefaultsConfirmed(WMAlertPanel *panel, int result, void *data)
{
	(void)panel;
	(void)data;
	if (result != WAPRDefault)
		return;
	/* the applications as the system defines them: written at once (the user's .menu and
	 * copies of system entries removed), as alacarte's restore */
	if (am.tree && !WMAppMenuRestoreSystem(am.tree))
		appFailed();
	loadDefaultMenu();
	am.ctx = False;
	am.sel = NULL;
	med.sel = NULL;
	loadApps(NULL);	/* read again, the root menu made again around it */
	am.ctx = False;
	showNode();
}

/* the menu page's defaults: the root menu of the installation, the system's applications menu */
static void menuDefaults(void)
{
	revertIcon(WMShowAlertPanel(wp.scr, wp.win, _("Default Page"),
			 _("The menu goes back to the one Waymaker is installed with (written with Save), and the "
			   "applications menu to the system's: every change to it, by WPrefs, alacarte or "
			   "menulibre, is undone now."),
			 _("Restore"), _("Cancel"), NULL, menuDefaultsConfirmed, NULL));
}

/* a key's default: the theme in use says it, when it has the key; the row's fallback otherwise. New */
static char *themeDefault(WMPropList *style, const Option *o)
{
	WMPropList *v = style && inList(styleKeys, o->key) ? styleValue(style, o->key) : NULL;

	if (v && WMIsPLString(v))
		return wstrdup(WMGetFromPLString(v));
	return v ? WMGetPropListDescription(v, False) : wstrdup(o->fallback);
}

static void defaultPage(WMWidget *w, void *data)
{
	/* a theme's keys (colors, textures, the titles' place) go back to the theme chosen, not to the compositor's own */
	WMPropList *style = styleOf(themeInUse());
	int i;

	(void)w;
	(void)data;
	for (i = 0; i < NOPTIONS; i++) {
		Option *o = &options[i];
		char *value;

		if (o->section != wp.current || liveKey(o->key) || pageOnlyKey(o->key) ||
		    isSystemLoginKey(o->key))
			continue;
		value = themeDefault(style, o);
		setValue(o, value);
		wfree(value);
		tryOptionChanged(o);
	}
	if (style)
		WMReleasePropList(style);
	if (wp.current == S_MENUEDIT) {
		menuDefaults();
		return;
	}
	if (wp.current == S_DEFAULTAPPS) {
		dfaDefaults();
		return;
	}
	/* only the rows: the monitors' arrangement stays as it is */
	wp.capturing = False;
	WMSetWindowInhibitsShortcuts(wp.win, False);
	showValues(wp.current);
	if (wp.current == S_KEYS)
		keySelected(NULL, NULL);
}

static void revertAll(WMWidget *w, void *data)
{
	int i;

	(void)w;
	(void)data;
	for (i = 0; i < NOPTIONS; i++)
		setValue(&options[i], options[i].saved);
	applyScrollers();
	/* the menu and the monitors as saved too, whichever page shows */
	if (wp.current != S_MENUEDIT)
		revertMenu();
	dp.changed = False;
	revertShown(wp.current);
}

static void quit(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	if (ap.colorTimer)
		saveOne(ap.option);	/* the background's color chosen a moment ago */
	soundShown(False);	/* pactl subscribe and parec ended with it */
	connectionsShown(-1);	/* a Bluetooth search ended */
	exit(0);
}

/* started by its name: the directory of PATH it was found in */
static void findInPath(const char *name, char *dir, size_t size)
{
	const char *path = getenv("PATH"), *p = path;

	snprintf(dir, size, ".");
	while (p && *p) {
		const char *end = strchr(p, ':');
		int n = end ? (int)(end - p) : (int)strlen(p);
		char file[1024];

		snprintf(file, sizeof(file), "%.*s/%s", n, p, name);
		if (n > 0 && access(file, X_OK) == 0) {
			snprintf(dir, size, "%.*s", n, p);
			return;
		}
		p = end ? end + 1 : NULL;
	}
}

static RColor rcolorOf(WMColor *color)
{
	RColor c = WMGetRColorFromColor(color);

	WMReleaseColor(color);
	return c;
}

/*
 * The image of a section at size x size: its icon beside the program, else
 * the installed one. Its tile is in the colors of the theme (the sheet
 * current-color-scheme): light on a light theme, dark on a dark one.
 */
static RImage *sectionImage(const char *file, int size)
{
	char path[1024];
	RIconColors colors;

	snprintf(path, sizeof(path), "%s/icons/%s", wp.programDir, file);
	if (access(path, R_OK) != 0)
		snprintf(path, sizeof(path), "%s/%s", WPREFS_DATADIR, file);
	colors.text = rcolorOf(WMTextColor(wp.scr));
	colors.background = rcolorOf(WMBaseColor(wp.scr));
	colors.highlight = rcolorOf(WMSelectedColor(wp.scr));
	colors.highlightedText = rcolorOf(WMSelectedTextColor(wp.scr));
	colors.accent = rcolorOf(WMAccentColor(wp.scr));
	return RLoadIconAtSize(path, size, size, &colors);
}

/* a section's icon at width x height: its drawing rendered at that size */
static RImage *renderSectionIcon(void *data, unsigned width, unsigned height)
{
	RImage *img = sectionImage(data, (int)WMAX(width, height)), *fit;

	if (img && ((unsigned)img->width != width || (unsigned)img->height != height)) {
		fit = RSmoothScaleImage(img, width, height);
		RReleaseImage(img);
		img = fit;
	}
	return img;
}

static WMPixmap *sectionIcon32(const char *file)
{
	RImage *img, *small;
	WMPixmap *pix = NULL;

	img = sectionImage(file, 32);

	if (img) {
		small = img->width == 32 && img->height == 32 ? img : RSmoothScaleImage(img, 32, 32);
		if (small != img)
			RReleaseImage(img);
		if (small) {
			/* drawn again at the zoom of the window: sharp, not the 32 pixels enlarged */
			pix = WMCreatePixmapWithRenderer(wp.scr, small, renderSectionIcon, wstrdup(file), wfree);
			WMSetPixmapOutlined(pix, True);
			RReleaseImage(small);
		}
	}
	return pix ? pix : WMCreatePixmapFromIconName(wp.scr, "preferences-system", 32);
}

/* the icons of the sections again, their tiles in the colors of a theme just applied */
static void reloadSectionIcons(void)
{
	int i;

	for (i = 0; i < S_COUNT; i++) {
		if (wp.icons[i])
			WMReleasePixmap(wp.icons[i]);
		wp.icons[i] = sectionIcon32(sections[i].icon);
	}
	for (i = 0; i < NGROUPS; i++) {
		if (wp.groupIcons[i])
			WMReleasePixmap(wp.groupIcons[i]);
		wp.groupIcons[i] = pageGroups[i].icon ? sectionIcon32(pageGroups[i].icon) : NULL;
	}
	reloadNotifyKindIcons();
	if (wp.sidebar)
		WMRedisplayWidget(wp.sidebar);
}

/* the sidebar and its line in the colors of the palette (again when a theme changes it) */
static void paintSidebar(void)
{
	WMColor *side = WMSidebarColor(wp.scr), *line = WMSeparatorColor(wp.scr);

	WMSetWidgetBackgroundColor(wp.sidebar, side);
	WMSetWidgetBackgroundColor(wp.sideLine, line);
	WMReleaseColor(side);
	WMReleaseColor(line);
}

/* a row of the sidebar: the section's icon and its name, the chosen one lit */
static void drawSection(WMList *list, int row, WMPainter *p, char *text, int state, WMRect *rect)
{
	int index = row >= 0 && row < wp.nrows ? wp.rowSection[row] : -1;
	WMScreen *scr = WMWidgetScreen(list);
	int x = rect->pos.x, y = rect->pos.y, w = (int)rect->size.width, h = (int)rect->size.height;
	/* the row's background and the selection are the list's (the sidebar's color, set
	 * by paintSidebar); here a faint line over each group */
	WMColor *ink = WMListItemTextColor(scr, state & WLDSSelected);
	WMFont *font = WMSystemFontOfSize(scr, 13);

	if (!wp.filtering && row > 0 && index >= 0 && startsGroup(index)) {
		WMColor *line = WMSeparatorColor(scr);

		WMPaintFillRect(p, line, x + 10, y, (unsigned)(w - 20), 1);
		WMReleaseColor(line);
	}
	if (index < 0) {
		/* the search found nothing */
		WMColor *dim = WMSecondaryTextColor(scr);

		if (text)
			WMPaintString(p, font, dim, x + (w - WMWidthOfString(font, text, -1)) / 2,
				      y + (h - (int)WMFontHeight(font)) / 2, text, -1);
		WMReleaseColor(dim);
		WMReleaseColor(ink);
		WMReleaseFont(font);
		return;
	}
	{
		/* a group: its own icon, else its page's */
		Bool group = !wp.filtering && tabOf(index) == 0;
		int icon = group ? pageGroups[groupOf(index)].iconSection : index;
		WMPixmap *own = group ? wp.groupIcons[groupOf(index)] : NULL;

		if (own == NULL && icon >= 0 && icon < S_COUNT)
			own = wp.icons[icon];
		if (own)
			WMPaintPixmap(p, own, x + 14, y + (h - 32) / 2);
	}
	if (text) {
		char *short_name = wstrdup(text), *pref = strstr(short_name, " Preferences");

		if (pref)
			*pref = 0;	/* "Window Handling Preferences": Window Handling */
		{
			/* too long for the sidebar: in two lines, broken between words; cut with an
			 * ellipsis only what two lines do not hold */
			int room = w - 56 - 16, fh = (int)WMFontHeight(font);
			size_t n = strlen(short_name);
			char *second = NULL;

			if (WMWidthOfString(font, short_name, (int)n) > room) {
				char *sp;

				for (sp = short_name + n; sp > short_name; sp--)
					if (*sp == ' ' && WMWidthOfString(font, short_name, (int)(sp - short_name)) <= room) {
						*sp = 0;
						second = sp + 1;
						break;
					}
			}
			{
				char *line = second ? second : short_name;

				n = strlen(line);
				if (WMWidthOfString(font, line, (int)n) > room) {
					size_t off = (size_t)(line - short_name);

					short_name = wrealloc(short_name, strlen(short_name) + (second ? strlen(second) + 1 : 0) + 4);
					line = short_name + off;
					if (second)
						second = line;
					while (n > 0) {
						n--;
						while (n > 0 && ((unsigned char)line[n] & 0xC0) == 0x80)
							n--;	/* whole UTF-8 characters */
						strcpy(line + n, "\xe2\x80\xa6");
						if (WMWidthOfString(font, line, -1) <= room)
							break;
					}
				}
			}
			if (second) {
				int top = y + (h - 2 * fh) / 2;

				WMPaintString(p, font, ink, x + 56, top, short_name, -1);
				WMPaintString(p, font, ink, x + 56, top + fh, second, -1);
			} else {
				WMPaintString(p, font, ink, x + 56, y + (h - fh) / 2, short_name, -1);
			}
		}
		wfree(short_name);
	}
	WMReleaseColor(ink);
	WMReleaseFont(font);
}

/* --- the tabs of a group: a tab view of the underlined kind, the pages apart (they scroll) ---- */

/* a tab chosen: its page (the identifier of each tab is its page) */
static void tabSelected(WMTabViewDelegate *self, WMTabView *tv, WMTabViewItem *item)
{
	int section = WMGetTabViewItemIdentifier(item);

	(void)self;
	(void)tv;
	if (section != wp.current)
		showSection(section);
}

static WMTabViewDelegate tabsDelegate = { NULL, NULL, tabSelected, NULL, NULL };

/* the tabs of the group of the page shown, that page's selected */
static void syncTabs(void)
{
	int g = wp.current >= 0 ? groupOf(wp.current) : -1, i;

	if (wp.tabs == NULL || g < 0)
		return;
	if (g != wp.tabsGroup) {
		/* not while filling it: the first tab added is selected */
		WMSetTabViewDelegate(wp.tabs, NULL);
		while (WMGetTabViewItemCount(wp.tabs) > 0)
			WMDestroyTabViewItem(WMGetTabViewItemAtIndex(wp.tabs, 0));
		for (i = 0; i < pageGroups[g].ntabs; i++)
			WMAddItemInTabView(wp.tabs, WMCreateTabViewItem(pageGroups[g].tabs[i], _(pageGroups[g].tabTitles[i])));
		wp.tabsGroup = g;
	}
	WMSetTabViewDelegate(wp.tabs, NULL);
	WMSelectTabViewItemAtIndex(wp.tabs, tabOf(wp.current));
	WMSetTabViewDelegate(wp.tabs, &tabsDelegate);
}

static WMButton *command(const char *title, WMAction *action)
{
	WMButton *b = WMCreateButton(wp.win, WBTMomentaryPush);

	WMSetButtonText(b, title);
	WMSetButtonAction(b, action, NULL);
	return b;
}

static void relayoutKeys(void);
static void relayoutMenuEditor(void);
static void relayoutThemes(void);
static void relayoutDisplays(void);

/*
 * Everything where the window's size puts it: the search and the
 * sidebar along the left (narrower in a narrow window), the page as a
 * column centered in the rest (as wide as the window lets it be, up to a
 * comfortable width), its title over it, scrolling when it needs more than
 * the window has, the buttons under it at its right edge.
 */
static void relayout(void)
{
	int W = (int)WMWidgetWidth(wp.win), H = (int)WMWidgetHeight(wp.win), i;
	int sw, cw, ch, pw, bh = 30, hpw;

	if (W < MIN_W)
		W = MIN_W;
	if (H < MIN_H)
		H = MIN_H;
	sw = W >= 1000 ? 260 : W >= 780 ? 220 : 180;
	cw = W - sw - 1;	/* after the sidebar and its line */
	/* every page as wide as the window lets it be, with the same margins, up to COLUMN_W */
	pw = WMIN(cw - 40, COLUMN_W);
	hpw = pw;
	/* the sidebar's width, the title and the buttons as wide as the page */
	WMSetWidgetPreferredSize(chrome.side, (unsigned)(sw - 1), 0);
	WMSetWidgetPreferredSize(chrome.head, (unsigned)hpw, 0);
	WMSetWidgetPreferredSize(chrome.bar, (unsigned)hpw, 0);
	/* WPrefs <id> at the right of the title, when the title leaves room for it */
	{
		WMFont *big = WMGetLabelFont(wp.header), *small = WMGetLabelFont(wp.command);
		const char *title = wp.current >= 0 ? pageTitle(wp.current) : "";
		char *cmd = WMGetLabelText(wp.command);
		int tw = big ? WMWidthOfString(big, title, -1) : hpw;
		int cw2 = small && cmd ? WMWidthOfString(small, cmd, -1) + 12 : 0;

		if (cw2 > 0 && tw + cw2 + 16 <= hpw)
			WMMapWidget(wp.command);
		else
			WMUnmapWidget(wp.command);
	}
	/* a group: its tabs under its title, its pages under them */
	if (wp.current >= 0 && groupOf(wp.current) >= 0) {
		syncTabs();
		WMSetWidgetPreferredSize(wp.tabs, 100, (unsigned)tabsHeight());
		WMMapWidget(wp.tabs);
	} else {
		WMUnmapWidget(wp.tabs);
	}
	/*
	 * The buttons as wide as their texts (100 pixels at least), never narrower
	 * than their texts: in one row when they fit there (at 100 pixels, else at
	 * their texts' widths), else Save and Close in a second row under the
	 * page's buttons. Only where even a row of three does not fit (a page
	 * narrower than any window lets it be) are they narrowed alike.
	 */
	{
		/* the page's three, then Save and Close */
		WMButton *const btns[5] = { wp.defaultPageBtn, wp.revertPageBtn, wp.revertAllBtn, wp.saveBtn, wp.closeBtn };
		int text[5], bws[5], k, top, low, wide = 0, own = 0;
		Bool two;

		for (k = 0; k < 5; k++) {
			WMSetWidgetPreferredSize(btns[k], 0, 0);
			text[k] = (int)WMGetWidgetPreferredSize(btns[k]).width;
			wide += WMAX(100, text[k]) + 8;	/* each after a gap (the first after the spring) */
			own += text[k] + 8;
		}
		two = own > hpw;
		for (k = 0; k < 5; k++)
			bws[k] = wide <= hpw ? WMAX(100, text[k]) : text[k];
		if (two) {
			/* each row: its buttons at 100 pixels when that fits */
			int w3 = 0, w2 = 0;

			for (k = 0; k < 3; k++)
				w3 += WMAX(100, text[k]) + 8;
			for (k = 3; k < 5; k++)
				w2 += WMAX(100, text[k]) + 8;
			for (k = 0; k < 5; k++)
				if ((k < 3 ? w3 : w2) <= hpw)
					bws[k] = WMAX(100, text[k]);
		}
		/* the last resort: a row still wider than the page, its buttons narrowed alike */
		top = low = 0;
		for (k = 0; k < 5; k++) {
			if (two && k >= 3)
				low += bws[k] + 8;
			else
				top += bws[k] + 8;
		}
		for (k = 0; k < 5; k++) {
			int row = two && k >= 3 ? low : top, n = two ? (k >= 3 ? 2 : 3) : 5;

			if (row > hpw)
				bws[k] = bws[k] * (hpw - n * 8) / (row - n * 8);
		}
		bh = WMAX(30, (int)WMGetWidgetPreferredSize(wp.closeBtn).height);
		for (k = 0; k < 5; k++)
			WMSetWidgetPreferredSize(btns[k], (unsigned)bws[k], (unsigned)bh);
		/* Save and Close to the row they belong in now */
		if (two != chrome.twoRows) {
			WMBox *from = two ? chrome.barTop : chrome.barLow, *to = two ? chrome.barLow : chrome.barTop;

			for (k = 3; k < 5; k++) {
				WMRemoveBoxSubview(from, WMWidgetView(btns[k]));
				WMAddBoxWidget(to, btns[k], False, False);
				WMMapWidget(btns[k]);
			}
			if (two)
				WMMapWidget(chrome.barLow);
			else
				WMUnmapWidget(chrome.barLow);
			chrome.twoRows = two;
		}
		WMSetWidgetPreferredSize(chrome.barTop, (unsigned)hpw, (unsigned)bh);
		WMSetWidgetPreferredSize(chrome.barLow, (unsigned)hpw, (unsigned)bh);
		/* the bar as tall as its rows and their margins */
		barHeight = (two ? 2 * bh + 8 : bh) + 22;
	}
	/* the title's part as tall as its texts at this width */
	WMSetWidgetPreferredSize(chrome.bar, (unsigned)hpw, (unsigned)barHeight);
	WMResizeWidget(chrome.box, (unsigned)W, (unsigned)H);
	WMRelayoutBox(chrome.box);
	{
		WMPoint d = WMGetViewPosition(WMWidgetView(wp.description));

		wp.headerH = d.y + (int)WMWidgetHeight(wp.description) + 2;
	}
	ch = H - HEADER_H - BAR_H;
	wp.pw = pw;
	wp.ph = ch;
	for (i = 0; i < S_COUNT; i++)
		relayoutOptions(i);
	relayoutHotCorners();
	relayoutKeys();
	relayoutMenuEditor();
	relayoutThemes();
	relayoutDisplays();
	relayoutTextures();
	relayoutAbout();
	relayoutKeyboard();
	relayoutSound();	/* after the options: its frames over theirs */
	relayoutPower();
	relayoutUsers();
	dfa.placed = True;
	relayoutDockApps();
	/*
	 * Each page: its column as wide as the page, as tall as it needs at that
	 * width (the view at least). Only the one shown: another is measured and
	 * laid out when it shows (showSection lays out again), not every page at
	 * each page chosen or each size of the window.
	 */
	for (i = 0; i < S_COUNT; i++) {
		int top = HEADER_H + (tabOf(i) >= 0 ? tabsHeight() : 0), vh = H - top - BAR_H;
		int w = pw, need = vh;

		if (i != wp.current)
			continue;
		if (pageBox[i])
			need = WMAX(vh, (int)WMGetWidgetHeightForWidth(pageBox[i], (unsigned)w) + 2 * PAGE_MARGIN);
		else
			need = WMAX(vh, CONNECTION_MIN_H);
		wp.heights[i] = need;
		/* a page of options: as wide as the column, as tall as its box; the network's and
		 * Bluetooth's (no box in it, or not yet: the panel is moved in when its tab shows) both
		 * given, or the box it is centered in would leave it at the size it was made with */
		WMSetWidgetPreferredSize(wp.panels[i], (unsigned)w, pageBox[i] ? 0 : (unsigned)need);
		WMResizeWidget(wp.pages[i], (unsigned)cw, (unsigned)need);
		if (pageCenter[i])
			WMRelayoutBox(pageCenter[i]);
	}
	placeConnections();	/* the network's and Bluetooth's settings for their pages' size */
}


static void windowResized(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	relayout();
}

/* the sidebar, the pages and the buttons, in the language of the session */
/* the window's boxes, the widgets made by createContents put in them */
/* the page's frames in its column: the page's own before or after the options as each page has them */
static void buildPageBox(int i)
{
	WMFont *font = WMDefaultSystemFont(wp.scr);
	WMBox *box;
	int f, k;

	pageCenter[i] = WMCreateRowBox(wp.pages[i]);
	WMSetBoxSpacing(pageCenter[i], 0);
	WMSetViewExpandsToParent(WMWidgetView(pageCenter[i]), 0, 0, 0, 0);
	WMMapWidget(pageCenter[i]);
	WMAddBoxSpace(pageCenter[i], 0, True);
	WMAddBoxWidget(pageCenter[i], wp.panels[i], False, True);
	WMAddBoxSpace(pageCenter[i], 0, True);
	pageBox[i] = NULL;
	if (isNetSection(i) || i == S_BLUETOOTH) {
		WMReleaseFont(font);
		return;	/* the network's and Bluetooth's settings fill the page by themselves */
	}
	box = pageBox[i] = WMCreateColumnBox(wp.panels[i]);
	WMSetBoxSpacing(box, PAGE_GAP);
	WMSetViewExpandsToParent(WMWidgetView(box), PAGE_MARGIN, 0, 0, PAGE_MARGIN);
	WMMapWidget(box);
	if (i == S_SOUND) {
		WMAddBoxWidget(box, snd.noServer, False, True);
		WMAddBoxWidget(box, snd.out.frame, False, True);
		WMAddBoxWidget(box, snd.in.frame, False, True);
	}
	if (i == S_POWER) {
		WMFrame *const own[] = { pw.bright, pw.battery, pw.mode };

		for (k = 0; k < 3; k++)
			if (own[k])
				WMAddBoxWidget(box, own[k], False, True);
	}
	if (i == S_USERS) {
		WMAddBoxWidget(box, us.accountF, False, True);
		WMAddBoxWidget(box, us.pictureF, False, True);
	}
	if (i == S_DOCK && dk.frame)
		WMAddBoxWidget(box, dk.frame, False, True);	/* the main tile first, as in the dock */
	if (i == S_KEYS && keysBox)
		WMAddBoxWidget(box, keysBox, True, True);	/* the list as tall as the page */
	for (f = 0; f < wp.nframes[i]; f++) {
		int rows = 0;

		for (k = 0; k < NOPTIONS; k++)
			rows += options[k].section == i && options[k].widget && options[k].frameIndex == f;
		if (rows > 0 && !fixedFrame[i][f] && frameBoxes[i][f] == NULL)
			buildOptionFrame(i, f, font);
		if (i != S_THEMES)	/* Interface beside Style, under the themes (relayoutThemes) */
			WMAddBoxWidget(box, wp.frames[i][f], False, True);
	}
	if (i == S_APPEARANCE)
		WMAddBoxWidget(box, ap.backF, False, True);
	if (i == S_SOUND)
		WMAddBoxWidget(box, snd.apps, False, True);
	if (i == S_USERS)
		WMAddBoxWidget(box, us.othersF, False, True);
	if (i == S_DEFAULTAPPS)
		WMAddBoxWidget(box, dfa.frame, False, True);
	WMReleaseFont(font);
}

static void createChrome(void)
{
	WMBox *row, *wrap;
	int i;

	chrome.box = WMCreateRowBox(wp.win);
	WMSetBoxSpacing(chrome.box, 0);
	WMSetViewExpandsToParent(WMWidgetView(chrome.box), 0, 0, 0, 0);
	WMMapWidget(chrome.box);

	/* the sidebar: the search with its margins, the list under it */
	chrome.side = WMCreateColumnBox(chrome.box);
	WMSetBoxSpacing(chrome.side, 0);
	WMAddBoxSpace(chrome.side, SEARCH_Y, False);
	row = WMCreateRowBox(chrome.side);
	WMSetBoxSpacing(row, 0);
	WMAddBoxSpace(row, 10, False);
	WMSetWidgetPreferredSize(wp.search, 100, SEARCH_H);
	WMAddBoxWidget(row, wp.search, True, True);
	WMAddBoxSpace(row, 11, False);
	WMAddBoxWidget(chrome.side, row, False, True);
	WMAddBoxSpace(chrome.side, 8, False);
	WMSetWidgetPreferredSize(wp.sidebar, 100, 100);
	WMAddBoxWidget(chrome.side, wp.sidebar, True, True);
	WMAddBoxWidget(chrome.box, chrome.side, False, True);
	WMMapWidget(wp.sideLine);
	WMReparentWidget(wp.sideLine, chrome.box, 0, 0);
	WMAddBoxSubview(chrome.box, WMWidgetView(wp.sideLine), False, True, 1, 1, 0);

	chrome.main = WMCreateColumnBox(chrome.box);
	WMSetBoxSpacing(chrome.main, 0);
	/* the title, its command at the right, the description, the tabs: centered, as wide as the page */
	wrap = WMCreateRowBox(chrome.main);
	WMAddBoxSpace(wrap, 0, True);
	chrome.head = WMCreateColumnBox(wrap);
	WMSetBoxSpacing(chrome.head, 0);
	WMAddBoxSpace(chrome.head, 10, False);
	row = WMCreateRowBox(chrome.head);
	WMSetBoxSpacing(row, 8);
	WMSetWidgetPreferredSize(wp.header, 100, 0);
	WMAddBoxWidget(row, wp.header, True, True);
	WMAddBoxWidget(row, wp.command, False, False);
	WMAddBoxWidget(chrome.head, row, False, True);
	WMSetLabelWraps(wp.description, True);
	WMSetWidgetPreferredSize(wp.description, 100, 0);
	WMAddBoxWidget(chrome.head, wp.description, False, True);
	WMAddBoxSpace(chrome.head, 2, False);
	WMAddBoxWidget(chrome.head, wp.tabs, False, True);
	WMAddBoxWidget(wrap, chrome.head, False, True);
	WMAddBoxSpace(wrap, 0, True);
	WMAddBoxWidget(chrome.main, wrap, False, True);
	/* the pages: one shows (showSection), taking the height left; put in the box hidden, each laid out
	 * when it shows, not every page each time one more is added */
	for (i = 0; i < S_COUNT; i++) {
		WMSetWidgetPreferredSize(wp.scrolls[i], 200, 100);
		WMReparentWidget(wp.scrolls[i], chrome.main, 0, 0);
		WMAddBoxSubview(chrome.main, WMWidgetView(wp.scrolls[i]), True, True, WMBoxNaturalSize, 0, 0);
	}
	/* the buttons at the bottom right */
	wrap = WMCreateRowBox(chrome.main);
	WMAddBoxSpace(wrap, 0, True);
	chrome.bar = WMCreateColumnBox(wrap);
	WMSetBoxSpacing(chrome.bar, 8);
	WMAddBoxSpace(chrome.bar, 0, True);
	chrome.barTop = WMCreateRowBox(chrome.bar);
	WMSetBoxSpacing(chrome.barTop, 8);
	WMAddBoxSpace(chrome.barTop, 0, True);
	WMAddBoxWidget(chrome.barTop, wp.defaultPageBtn, False, False);
	WMAddBoxWidget(chrome.barTop, wp.revertPageBtn, False, False);
	WMAddBoxWidget(chrome.barTop, wp.revertAllBtn, False, False);
	WMAddBoxWidget(chrome.barTop, wp.saveBtn, False, False);
	WMAddBoxWidget(chrome.barTop, wp.closeBtn, False, False);
	WMAddBoxWidget(chrome.bar, chrome.barTop, False, True);
	chrome.barLow = WMCreateRowBox(chrome.bar);
	WMSetBoxSpacing(chrome.barLow, 8);
	WMAddBoxSpace(chrome.barLow, 0, True);
	WMAddBoxWidget(chrome.bar, chrome.barLow, False, True);
	WMUnmapWidget(chrome.barLow);
	chrome.twoRows = False;
	WMAddBoxSpace(chrome.bar, 0, True);
	WMAddBoxWidget(wrap, chrome.bar, False, True);
	WMAddBoxSpace(wrap, 0, True);
	WMAddBoxWidget(chrome.main, wrap, False, True);
	WMAddBoxWidget(chrome.box, chrome.main, True, True);
}

static void createContents(void)
{
	WMFont *big;
	int i;

	WMSetWindowTitle(wp.win, _("Waymaker Preferences"));

	/* the search, then the pages down the left in their groups */
	wp.search = WMCreateTextField(wp.win);
	WMSetTextFieldPlaceholder(wp.search, _("Search"));
	WMSetBalloonTextForView(_("Type what you are looking for: a page, an option, a word of it."),
				WMWidgetView(wp.search));
	WMAddNotificationObserver(searchChanged, searchQuery, WMTextDidChangeNotification, wp.search);
	WMAddNotificationObserver(searchEnded, searchQuery, WMTextDidEndEditingNotification, wp.search);
	wp.sidebar = WMCreateList(wp.win);
	WMSetListUserDrawProc(wp.sidebar, drawSection);
	WMSetListUserDrawItemHeight(wp.sidebar, 44);
	for (i = 0; i < S_COUNT; i++)
		wp.icons[i] = sectionIcon32(sections[i].icon);
	for (i = 0; i < NGROUPS; i++)
		wp.groupIcons[i] = pageGroups[i].icon ? sectionIcon32(pageGroups[i].icon) : NULL;
	if (searchQuery[0]) {
		/* made again (another language): what was being searched kept */
		WMSetTextFieldText(wp.search, searchText);
	}
	fillSidebar();
	WMSetListAction(wp.sidebar, sectionClicked, NULL);
	WMSetListFlat(wp.sidebar, True);
	/* the faint line between the sidebar and the page */
	wp.sideLine = WMCreateFrame(wp.win);
	WMSetFrameRelief(wp.sideLine, WRFlat);
	paintSidebar();

	big = WMBoldSystemFontOfSize(wp.scr, 20);
	wp.header = WMCreateLabel(wp.win);
	WMSetLabelFont(wp.header, big);
	WMReleaseFont(big);
	wp.description = WMCreateLabel(wp.win);
	wp.command = WMCreateLabel(wp.win);
	{
		WMFont *mono = WMSystemFontOfSize(wp.scr, 11);
		WMColor *dim = WMSecondaryTextColor(wp.scr);

		WMSetLabelFont(wp.command, mono);
		WMSetLabelTextColor(wp.command, dim);
		WMSetLabelTextAlignment(wp.command, WARight);
		WMReleaseFont(mono);
		WMReleaseColor(dim);
	}
	WMSetBalloonTextForView(_("The command that opens this page: in a terminal, a key shortcut, a menu or the dock."),
				WMWidgetView(wp.command));
	wp.tabs = WMCreateTabView(wp.win);
	WMSetViewHandlesWheel(WMWidgetView(wp.tabs), True);
	WMSetTabViewSeparators(wp.tabs, True);	/* a line between the names: each tab read apart */
	wp.tabsGroup = -1;

	/* the pages, each in a view that scrolls */
	for (i = 0; i < S_COUNT; i++) {
		wp.scrolls[i] = WMCreateScrollView(wp.win);
		WMSetScrollViewHasVerticalScroller(wp.scrolls[i], True);
		WMSetScrollViewHasHorizontalScroller(wp.scrolls[i], False);
		WMSetScrollViewRelief(wp.scrolls[i], WRFlat);
		wp.pages[i] = WMCreateFrame(wp.win);
		WMSetFrameRelief(wp.pages[i], WRFlat);
		wp.panels[i] = WMCreateFrame(wp.pages[i]);
		WMSetFrameRelief(wp.panels[i], WRFlat);
		WMResizeWidget(wp.panels[i], (unsigned)wp.pw, (unsigned)wp.ph);
		if (i == S_KEYS)
			createKeys();
		else if (i == S_DISPLAYS)
			createDisplays();
		else if (i == S_APPEARANCE)
			createAppearance();
		else if (i == S_THEMES) {
			createStyle();
			createThemes();
			layoutSection(i);	/* Interface: the rows of the table */
		}
		else if (i == S_MENUEDIT)
			createMenuEditor();
		else if (i == S_TEXTURES)
			createTextures();
		else if (i == S_ABOUT)
			createAbout();
		else
			layoutSection(i);
		if (i == S_HOTCORNERS)
			createHotCorners();
		if (i == S_PATHS)
			createPaths();
		if (i == S_KEYBOARD)
			createKeyboard();
		if (i == S_SOUND)
			createSound();
		if (i == S_POWER)
			createPower();
		if (i == S_USERS)
			createUsers();
		if (i == S_DEFAULTAPPS)
			createDefaultApps();
		if (i == S_DOCKAPPS)
			createDockApps();
		if (i == S_DOCK)
			createDockMain();
		if (isNetSection(i) || i == S_BLUETOOTH)
			createConnection(i);
		if (i == S_MOUSE || i == S_TOUCHPAD || i == S_TOUCH)
			createTry(i);
		buildPageBox(i);
		WMMapSubwidgets(wp.panels[i]);
		WMMapSubwidgets(wp.pages[i]);
		WMRealizeWidget(wp.pages[i]);
		WMSetScrollViewContentView(wp.scrolls[i], WMWidgetView(wp.pages[i]));
	}

	wp.defaultPageBtn = command(_("Default Page"), defaultPage);
	wp.revertPageBtn = command(_("Revert Page"), revertPage);
	wp.revertAllBtn = command(_("Revert All"), revertAll);
	wp.saveBtn = command(_("Save"), save);
	wp.closeBtn = command(_("Close"), quit);
	createChrome();
	relayout();
}

/* the contents gone: their timers stopped, the lists of their widgets emptied */
/* the boxes the pages made with their first size: gone with the pages, made again with them */
static void forgetPageBoxes(void)
{
	memset(frameBoxes, 0, sizeof(frameBoxes));
	memset(optionRows, 0, sizeof(optionRows));
	dpBox = NULL;
	dpFrame = NULL;
	memset(dpRows, 0, sizeof(dpRows));
	abBox = abCreditsBox = abSystemBox = abLicenseBox = NULL;
	thBox = daBox = NULL;
	medBox = medLeft = medButtons = medRight = NULL;
	apGrid = NULL;
	hcw.box = hcw.outer = NULL;
	hcw.wide = -1;
	keysBox = NULL;
	memset(pageBox, 0, sizeof(pageBox));
	memset(pageCenter, 0, sizeof(pageCenter));
}

static void destroyContents(void)
{
	int i;

	if (ap.timer) {
		WMDeleteTimerHandler(ap.timer);
		ap.timer = NULL;
	}
	if (ap.colorTimer) {
		WMDeleteTimerHandler(ap.colorTimer);
		ap.colorTimer = NULL;
		saveOne(ap.option);
	}
	ap.none = NULL;
	ap.noneCheck = NULL;
	for (i = 0; i < ap.count; i++) {
		ap.walls[i].button = NULL;
		ap.walls[i].remove = NULL;
		ap.walls[i].check = NULL;
		ap.walls[i].thumbed = False;	/* shown again on the new buttons */
	}
	for (i = 0; i < ntryAreas; i++)
		if (tryAreas[i].timer)
			WMDeleteTimerHandler(tryAreas[i].timer);
	ntryAreas = nfontDefaults = nsliderValues = 0;
	memset(&ip, 0, sizeof(ip));	/* the look pictures: made again with the pages */
	notifyPageGone();	/* the applications' list, the rows of the system's events: made again */
	soundStop();
	powerStop();
	th.list = NULL;
	th.icons = NULL;
	dockAppsStop();
	defaultAppsStop();
	connectionsStop();	/* their widgets go with the pages */
	WMRemoveNotificationObserver(searchQuery);	/* searchChanged, searchEnded */
	/* the window's boxes: every widget of the window with them, the pages too */
	WMDestroyWidget(chrome.box);
	memset(&chrome, 0, sizeof(chrome));
	wp.tabs = NULL;
	for (i = 0; i < S_COUNT; i++) {
		WMReleasePixmap(wp.icons[i]);
		wp.icons[i] = NULL;
	}
	forgetPageBoxes();
	for (i = 0; i < NGROUPS; i++) {
		if (wp.groupIcons[i])
			WMReleasePixmap(wp.groupIcons[i]);
		wp.groupIcons[i] = NULL;
	}
	memset(wp.nframes, 0, sizeof(wp.nframes));
	memset(fixedFrame, 0, sizeof(fixedFrame));
	kb.mine = NULL;	/* made again with the page */
	kb.removeB = NULL;
	memset(wp.heights, 0, sizeof(wp.heights));
	wp.nkeyRows = 0;
	wp.capturing = False;
	wp.current = -1;
}

/*
 * Another language chosen (WPrefs itself saved it, or another program), or other
 * system fonts: libwings posted it. The same window, its contents made again in
 * the new language and sized for the new fonts; the values being edited are in
 * the options (and the menu being edited in its tree), shown again as they were.
 */
static WMHandlerID rebuildTimer;

static void rebuildContents(void *data)
{
	int section = wp.current;

	(void)data;
	rebuildTimer = NULL;
	if (dp.keepTimer) {	/* asking to keep a monitor setting: once it is answered */
		rebuildTimer = WMAddTimerHandler(500, rebuildContents, NULL);
		return;
	}
	wp.rebuilding = True;
	destroyContents();
	createContents();
	WMRealizeWidget(wp.win);
	WMMapSubwidgets(wp.win);	/* the pages stay hidden: the one shown, by showSection */
	showSection(section >= 0 ? section : S_APPEARANCE);
	wp.rebuilding = False;
}

/* the language and the fonts change together: made again once, when both are known */
static void sessionTextsChanged(void *observer, WMNotification *n)
{
	(void)observer;
	(void)n;
	if (rebuildTimer == NULL)
		rebuildTimer = WMAddTimerHandler(0, rebuildContents, NULL);
}

/* first: the page shown first (asked for, else Appearance): only it laid out before the window shows */
static void createWindow(int first)
{
	wp.win = WMCreateWindow(wp.scr, "WPrefs");
	WMResizeWidget(wp.win, WIN_W, WIN_H);
	WMSetWindowCloseAction(wp.win, quit, NULL);
	WMSetWindowMinSize(wp.win, MIN_W, MIN_H);
	wp.pw = WIN_W - SIDEBAR_W - 24;
	wp.ph = WIN_H - HEADER_H - BAR_H;
	createContents();

	WMSetViewNotifySizeChanges(WMWidgetView(wp.win), True);
	WMAddNotificationObserver(windowResized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(wp.win));
	WMAddNotificationObserver(sessionTextsChanged, &wp, WMLanguageDidChangeNotification, NULL);
	WMAddNotificationObserver(sessionTextsChanged, &wp, WMSystemFontsDidChangeNotification, NULL);
	WMRealizeWidget(wp.win);
	WMMapSubwidgets(wp.win);	/* the pages stay hidden: the one shown, by showSection */
	WMMapWidget(wp.win);
	showSection(first);
}

extern const WMCatalog WPrefsCatalogs[];

/*
 * A page by what names it: its id (mouse, display, about...), its number,
 * or the start of its name or its title, in English or in the language
 * shown ("--section Dock", as the Dock's menu says it). -1: none.
 */
static int sectionByName(const char *arg)
{
	size_t n = strlen(arg);
	char *end;
	long number;
	int i;

	if (n == 0)
		return -1;
	number = strtol(arg, &end, 10);
	if (*end == 0)
		return number >= 0 && number < S_COUNT && !sectionHidden[number] ? (int)number : -1;
	for (i = 0; i < S_COUNT; i++)
		if (strcasecmp(sections[i].id, arg) == 0)
			return sectionHidden[i] ? -1 : i;
	/* the page that was Expert: its options went to their pages, what was left of it is this one */
	if (strcasecmp(arg, "expert") == 0)
		return S_SWITCHING;
	for (i = 0; i < S_COUNT; i++)
		if (!sectionHidden[i] && (strncasecmp(sections[i].name, arg, n) == 0 || strncasecmp(sections[i].title, arg, n) == 0 ||
		    strncasecmp(_(sections[i].name), arg, n) == 0 || strncasecmp(_(sections[i].title), arg, n) == 0))
			return i;
	return -1;
}

static void listSections(FILE *f)
{
	int k;

	for (k = 0; k < NSIDEBAR; k++)
		fprintf(f, "  %-20s %s\n", sections[sidebarOrder[k]].id, _(sections[sidebarOrder[k]].title));
}

static void usage(FILE *f)
{
	fprintf(f, "%s", _("Usage: WPrefs [PAGE]\n"
			   "       WPrefs --section PAGE\n"
			   "       WPrefs --list\n"
			   "       WPrefs --find WORDS\n"
			   "Opens the preferences of Waymaker on PAGE; when they are open already, they show PAGE.\n"
			   "\n"
			   "Pages:\n"));
	listSections(f);
}

/*
 * One WPrefs: the first one listens on $XDG_RUNTIME_DIR/WPrefs-$WAYLAND_DISPLAY,
 * another one started with a page hands the page to it and ends (the Dock's
 * main tile brings the window forward and asks for About, a key shortcut
 * runs WPrefs keyboard...).
 */
static int instanceFd = -1;

static Bool instancePath(struct sockaddr_un *addr)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");

	if (dir == NULL || *dir == 0 || display == NULL || *display == 0 || strchr(display, '/'))
		return False;
	memset(addr, 0, sizeof(*addr));
	addr->sun_family = AF_UNIX;
	return snprintf(addr->sun_path, sizeof(addr->sun_path), "%s/WPrefs-%s", dir, display) <
		(int)sizeof(addr->sun_path);
}

/* True: the WPrefs running shows the page now, nothing more to do here */
static Bool handToRunning(int section, const char *what)
{
	struct sockaddr_un addr;
	char line[192];
	int fd, n;
	Bool sent;

	if (section < 0 || !instancePath(&addr))
		return False;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return False;
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return False;
	}
	/* the page, and what in it (a dockapp: WPrefs dockapps wayclock) */
	n = snprintf(line, sizeof(line), "%s%s%.100s\n", sections[section].id, what ? " " : "", what ? what : "");
	if (n >= (int)sizeof(line))
		n = (int)sizeof(line) - 1;
	sent = write(fd, line, (size_t)n) == n;
	close(fd);
	return sent;
}

static void instanceRequest(int fd, int mask, void *data)
{
	int client = accept(fd, NULL, NULL);
	char line[192], *what;
	ssize_t n;
	int section;

	(void)mask;
	(void)data;
	if (client < 0)
		return;
	n = read(client, line, sizeof(line) - 1);
	close(client);
	if (n <= 0)
		return;
	line[n] = 0;
	line[strcspn(line, "\r\n")] = 0;
	what = strchr(line, ' ');
	if (what)
		*what++ = 0;
	section = sectionByName(line);
	if (section >= 0 && wp.win) {
		if (searchQuery[0]) {
			/* asked for a page: every page in the sidebar again */
			WMSetTextFieldText(wp.search, "");
			searchQuery[0] = searchText[0] = 0;
			fillSidebar();
		}
		showSection(section);
		if (section == S_DOCKAPPS && what)
			lookOpenProgram(what);
	}
}

static void instanceListen(void)
{
	struct sockaddr_un addr;
	int fd;

	if (!instancePath(&addr))
		return;
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		return;
	unlink(addr.sun_path);	/* one left by a WPrefs that did not end well: nobody answered on it */
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 4) != 0) {
		close(fd);
		return;
	}
	fcntl(fd, F_SETFD, FD_CLOEXEC);
	instanceFd = fd;
	WMAddInputHandler(fd, WIReadMask, instanceRequest, NULL);
}

static void instanceEnd(void)
{
	struct sockaddr_un addr;

	if (instanceFd >= 0 && instancePath(&addr))
		unlink(addr.sun_path);
}

int main(int argc, char **argv)
{
	const char *snap = NULL;
	int snapW = 0, snapH = 0;
	int section = -1;
	const char *what = NULL;	/* in the page: a dockapp whose look to open */
	char *path;

	WMInitializeApplication("WPrefs", &argc, argv);
	WMAddCatalogs(WPrefsCatalogs);	/* the texts in the language of the session */
	{
		Bool snapshot = False;
		int i;

		for (i = 1; i < argc; i++)
			if (strcmp(argv[i], "-snapshot") == 0)
				snapshot = True;
		pruneSections(!snapshot);	/* only what this computer has */
	}
	if (!WMHasBattery())
		optionByKey("AutoSuspendOnAC")->label = N_("Suspend when inactive for");
	{
		const char *slash = strrchr(argv[0], '/');

		if (slash)
			snprintf(wp.programDir, sizeof(wp.programDir), "%.*s", (int)(slash - argv[0]), argv[0]);
		else
			findInPath(argv[0], wp.programDir, sizeof(wp.programDir));
	}
	if (argc > 2 && strcmp(argv[1], "-snapshot") == 0) {
		snap = argv[2];
		if (argc > 3 && (section = sectionByName(argv[3])) < 0) {
			fprintf(stderr, "WPrefs: no page \"%s\"\n", argv[3]);
			return 2;
		}
		if (argc > 4 && sscanf(argv[4], "%dx%d", &snapW, &snapH) != 2)
			snapW = snapH = 0;	/* -snapshot FILE SECTION WxH: the window at that size */
	} else if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
		usage(stdout);
		return 0;
	} else if (argc > 1 && strcmp(argv[1], "--list") == 0) {
		listSections(stdout);
		return 0;
	} else if (argc > 2 && strcmp(argv[1], "--find") == 0) {
		/* the search of the sidebar: the pages that have every word (WPrefs --find double click) */
		char words[256] = "";
		int k, found = 0;

		for (k = 2; k < argc; k++) {
			strncat(words, argv[k], sizeof(words) - strlen(words) - 2);
			strcat(words, " ");
		}
		foldText(words, searchQuery, sizeof(searchQuery));
		for (k = 0; k < NSIDEBAR; k++)
			if (sectionMatches(sidebarOrder[k], searchQuery)) {
				fprintf(stdout, "  %-20s %s\n", sections[sidebarOrder[k]].id, _(sections[sidebarOrder[k]].title));
				found++;
			}
		return found ? 0 : 1;
	} else if (argc > 1) {
		/* WPrefs mouse, WPrefs --section Dock (the Dock's menu): the page to open */
		const char *name = strcmp(argv[1], "--section") == 0 || strcmp(argv[1], "-s") == 0 ? (argc > 2 ? argv[2] : "") :
			argv[1];

		section = sectionByName(name);
		if (section < 0) {
			fprintf(stderr, _("WPrefs: no page \"%s\". The pages:\n"), name);
			listSections(stderr);
			return 2;
		}
		{
			int at = strcmp(argv[1], "--section") == 0 || strcmp(argv[1], "-s") == 0 ? 3 : 2;

			what = argc > at ? argv[at] : NULL;
		}
		if (handToRunning(section, what))
			return 0;
	}
	wp.headless = snap != NULL;
	wp.scr = snap ? WMCreateScreen(WMCreateHeadlessBackend(snapW > 0 ? snapW : WIN_W, snapH > 0 ? snapH : WIN_H)) : WMOpenScreen(NULL);
	if (wp.scr == NULL) {
		fprintf(stderr, "WPrefs: no display\n");
		return 1;
	}
	/* every tab of the preferences underlined: its own and those of the panels it embeds (Network) */
	WMSetDefaultTabViewType(wp.scr, WTTopTabsUnderline);
	path = defaultsPath();
	wp.db = path ? WMGetDefaultsFromPath(path) : NULL;
	free(path);
	path = wdefaultspathfordomain("WMGLOBAL");
	wp.global = path ? WMGetDefaultsFromPath(path) : NULL;
	wfree(path);
	path = wdefaultspathfordomain("WMShot");
	wp.shot = path ? WMGetDefaultsFromPath(path) : NULL;
	wfree(path);
	path = wdefaultspathfordomain("WDMUser");
	wp.user = path ? WMGetDefaultsFromPath(path) : NULL;
	wfree(path);
	fillUserSessions();
	findSoundThemes();
	findCursorThemes();
	findPowerChoices();
	findLidChoices();
	loadValues();
	fillMonitorChoices();	/* the monitors connected, in the lists of DockMonitor, ClipMonitor, NewWindowMonitor */
	if (!snap) {
		instanceListen();
		atexit(instanceEnd);
		WMAddPersistentTimerHandler(2000, watchMonitors, NULL);	/* monitors plugged in or out */
	}
	createWindow(section >= 0 && section < S_COUNT ? section : S_APPEARANCE);
	if (!snap)
		watchDefaults();
	if (snap && getenv("WPREFS_TEST_REBUILD")) {
		/* the tests: the contents made again (as another language or font does), the page shown in them */
		if (section >= 0 && section < S_COUNT)
			showSection(section);
		rebuildContents(NULL);
	}
	if (snapW > 0 && snapH > 0) {
		WMResizeWidget(wp.win, (unsigned)snapW, (unsigned)snapH);
		relayout();
	}
	if (snap && argc > 5) {
		/* -snapshot FILE SECTION WxH WORDS: the sidebar as the search leaves it */
		WMSetTextFieldText(wp.search, argv[5]);
		searchChanged(NULL, NULL);
	}
	if (section >= 0 && section < S_COUNT)
		showSection(section);
	if (snap && getenv("WPREFS_TEST_LOOK"))
		what = getenv("WPREFS_TEST_LOOK");	/* the tests: the look of a dockapp opened over the page */
	if (section == S_DOCKAPPS && what)
		lookOpenProgram(what);
	if (snap && what) {
		WMFlushScreen(wp.scr);	/* painted once: the scale of its painters known */
		lookWaitDrawn();
	}
	if (snap) {
		RImage *img;

		WMFlushScreen(wp.scr);
		img = WMHeadlessSnapshotScreen(WMScreenBackend(wp.scr));
		if (img) {
			RSaveImage(img, snap, "PNG");
			RReleaseImage(img);
		}
		return img ? 0 : 1;
	}
	WMScreenMainLoop(wp.scr);
	return 0;
}
