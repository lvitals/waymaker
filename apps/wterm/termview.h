/*
 * termview.h -- the terminal widget of wterm
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WTERM_TERMVIEW_H
#define WTERM_TERMVIEW_H

#include <WINGs/WINGs.h>

typedef struct TermView TermView;

/* actions that keys can be bound to; the keys of the configuration file */
enum {
	TV_COPY, TV_PASTE, TV_PASTE_PRIMARY, TV_ZOOM_IN, TV_ZOOM_OUT, TV_ZOOM_RESET,
	TV_SCROLL_PAGE_UP, TV_SCROLL_PAGE_DOWN, TV_SCROLL_LINE_UP, TV_SCROLL_LINE_DOWN, TV_SELECT_ALL,
	TV_FIND, TV_NEW_WINDOW, TV_PREVIOUS_PROMPT, TV_NEXT_PROMPT,
	TV_ACTION_COUNT
};
#define TV_MAX_KEYS 4
/* the characters that end a word for selections (rxvt-unicode's cutchars) */
#define TV_DEFAULT_CUTCHARS "\"&'()*,;<=>?@[\\]^`{|}"
extern const char *const TVActionNames[TV_ACTION_COUNT];	/* "keyCopy", ... */
extern const char *const TVDefaultKeys[TV_ACTION_COUNT];	/* "Ctrl+Shift+C Ctrl+Alt+C", ... */
extern const char *const TVDefaultColors[16];	/* the rxvt-unicode palette */

typedef struct {
	const char *font;	/* fontconfig style name */
	const char *colors[16];	/* palette 0-15 */
	const char *foreground, *background, *cursorColor;
	int saveLines;
	Bool unlimitedScrollback;	/* saveLines ignored: every line kept */
	Bool scrollBar, scrollBarRight;
	Bool scrollBarSystem;	/* the side, style and showing of the system's (WPrefs): scrollBarRight, scrollBarPinned
				 * and scrollStyle ignored */
	Bool scrollBarAutoHide;	/* pinned: shown only when there is scrollback to scroll */
	Bool scrollBarPinned;	/* takes its own space; otherwise drawn over the text, faded in */
	int scrollBarWidth;	/* pixels; 0: 14 over the text (10 macos), 20 pinned; nextstep needs 14 */
	int scrollBarFadeTime, scrollBarHideDelay;	/* ms; 0: 150 and 800 */
	const char *troughColor;	/* behind the knob; NULL: #555555, darker than the knob */
	const char *scrollColor;	/* the knob; NULL: the NeXTSTEP gray */
	const char *scrollStyle;	/* "nextstep" or "macos"; NULL: ScrollerStyle default */
	Bool visualBell, cursorBlink;
	Bool scrollTtyOutput, scrollTtyKeypress;
	Bool hold;	/* keep the window after the program exits */
	Bool loginShell;
	const char *termName;
	const char *cwd;
	char **command;	/* NULL: $SHELL */
	int cols, rows;
	int border;	/* internal border in pixels */
	int cursorShape;	/* 0 block, 1 underline, 2 bar */
	int cursorBlinkTime;	/* milliseconds */
	Bool boldIsBright;	/* bold text in colors 0-7 uses 8-15 */
	int wheelScrollLines;
	int opacity;	/* the background, in percent: 100 opaque; less, what is behind the window shows through */
	const char *cutChars;	/* characters that end a word for double click selection */
	const char *highlightColor, *highlightTextColor;	/* selection; NULL: reverse video */
	const char *keys[TV_ACTION_COUNT];	/* bindings; NULL: TVDefaultKeys */
} TermConfig;

TermView *TVCreate(WMWidget *parent, const TermConfig *cfg);
/* the rows the view is scrolled back by: 0 at the bottom */
int TVScrolledBack(TermView *tv);
/* the output of the command (OSC 133) at a row of the screen as shown, selected: the menu's
 * Select Command Output; False when the row is on no output */
Bool TVSelectCommandOutput(TermView *tv, int row);
/* the search bar is shown (Ctrl+Shift+F) */
Bool TVFindShown(TermView *tv);
/* starts the program; returns False if no pty could be made */
Bool TVStart(TermView *tv);
/* pixel size of the whole widget for cols x rows */
void TVSizeForCells(TermView *tv, int cols, int rows, unsigned *width, unsigned *height);
void TVCellSize(TermView *tv, int *width, int *height);
/*
 * The address of the link at a cell of the screen (row 0 its top as
 * shown): an OSC 8 one, or one found in the text (http, https, ftp,
 * file, mailto). A new string, NULL if none.
 */
char *TVLinkAtCell(TermView *tv, int row, int col);
/* the cell (a row of vt_line(), not of the view) highlighted by the selection */
Bool TVCellSelected(TermView *tv, int row, int col);
/* zooming: the pixel size of the font; the widget keeps its size, the cells change */
void TVSetFontSize(TermView *tv, int pixelSize);
int TVFontSize(TermView *tv);
/* called after a zoom with the size the current cells would need (for size hints) */
void TVSetResizeAction(TermView *tv, void (*action)(TermView *tv, unsigned width, unsigned height,
						    void *data), void *data);
/* receives title changes */
void TVSetTitleAction(TermView *tv, void (*action)(TermView *tv, const char *title, void *data),
		      void *data);
/* another configuration while it runs: font, colors, cursor, bell, scroll bar (the window keeps its size) */
void TVApplyConfig(TermView *tv, const TermConfig *cfg);
/* adds Preferences... at the end of the right button's menu, after a separator */
/* New Window (Ctrl+Shift+N, the menu): dir the folder the shell said it is in (OSC 7), NULL if not said */
void TVSetNewWindowAction(TermView *tv, void (*action)(TermView *tv, const char *dir, void *data), void *data);
void TVSetPreferencesAction(TermView *tv, void (*action)(TermView *tv, void *data), void *data);
WMView *TVView(TermView *tv);
/* the emulator (for inspection) */
struct VT *TVTerminal(TermView *tv);

#endif
