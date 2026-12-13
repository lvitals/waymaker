/*
 * WDockLook.h -- the look of a dockapp: its colors and the style of its digits
 *
 * A dockapp's display has a palette (what is lit, the faint trace of what
 * is not, the background, a second color for what stands apart: Sundays,
 * sent traffic, a loud volume) and draws its digits in one of a few styles:
 * segments as on a VFD, dots as on an LED matrix, the system font of the
 * theme, or fine rounded strokes. The palettes are chosen among those made
 * here, or made from three colors of the user's own.
 *
 * The look is kept in the dockapp's defaults domain
 * ($XDG_CONFIG_HOME/waymaker/<Domain>, the domain its DockAppSpec names):
 *
 *   Palette = Cyan;              (a palette's name, or Custom)
 *   Digits = Segments;           (Segments, Dots, Text, Fine)
 *   LitColor = "#55ffff";        (Custom only: what is lit, the background,
 *   BackColor = "#111111";        the second color)
 *   AccentColor = "#ffaa22";
 *
 * WPrefs › Desktop › Dockapps chooses it (and the Dock's menu of the
 * dockapp: Appearance...); the dockapp host (WDockApp.h) reads it and
 * follows the file as it changes: dockapp_look().
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WDOCKLOOK_H_
#define _WDOCKLOOK_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WCanvas.h>
#include <WINGs/WINGs.h>

#include <stdint.h>

/* colors as the Canvas takes them, 0xAARRGGBB */
typedef struct {
	uint32_t lit;	/* what is shown */
	uint32_t unlit;	/* an element turned off: a faint trace of it */
	uint32_t back;	/* the display's background */
	uint32_t accent;	/* a second color: what stands apart */
	uint32_t dim;	/* labels, what is off: between lit and back */
	uint32_t faint;	/* what is there but out of the way (the days of other months) */
} WMDockPalette;

typedef enum {
	WMDockDigitsSegments,	/* seven and fourteen segments, as on a VFD */
	WMDockDigitsDots,	/* a 5 x 7 matrix of round dots, as on an LED board */
	WMDockDigitsText,	/* the bold system font of the theme */
	WMDockDigitsFine,	/* thin rounded strokes, as on a watch */
	WMDockDigitsCount
} WMDockDigits;

#define WMDockPaletteCustom (-1)

typedef struct {
	int palette;	/* index of a palette made here, WMDockPaletteCustom: colors are the user's */
	WMDockPalette colors;
	WMDockDigits digits;
} WMDockLook;

/* the palettes made here: the first is the default (Cyan) */
int WMDockPaletteCount(void);
const char *WMDockPaletteName(int index);	/* the key kept: "Cyan" */
const char *WMDockPaletteTitle(int index);	/* N_(): translated where shown */
int WMDockPaletteByName(const char *name);	/* -1 (Custom) when none */
/* one of the theme's palettes (Theme, Theme light, Theme dark): it follows the theme, its font fits it */
Bool WMDockPaletteIsTheme(int index);
/* its colors; scr: the theme's palette follows the theme of the screen (NULL: its default) */
void WMGetDockPalette(WMScreen *scr, int index, WMDockPalette *colors);
/* a whole palette from three colors (0xRRGGBB or 0xAARRGGBB): the traces and labels mixed from them */
void WMMakeDockPalette(uint32_t lit, uint32_t back, uint32_t accent, WMDockPalette *colors);

const char *WMDockDigitsName(WMDockDigits digits);	/* "Segments" */
const char *WMDockDigitsTitle(WMDockDigits digits);	/* N_() */

void WMDefaultDockLook(WMDockLook *look);
/* from a dockapp's domain; what it lacks is the default */
void WMReadDockLook(WMScreen *scr, WMUserDefaults *db, WMDockLook *look);
/* into it (WMSaveUserDefaults saves it): a palette made here keeps no colors of the user's */
void WMWriteDockLook(WMUserDefaults *db, const WMDockLook *look);

/*
 * text in the look's digits: height is that of a digit, (x, baseline) its
 * bottom left; on what is lit, off the trace of what is not (0: none; only
 * segments and dots have one). Digits, : . - / % and space in every style;
 * letters as segments show them (fourteen), as dots and in the system font;
 * fine strokes write letters in the system font. scr NULL: no system font
 * (Text draws as Fine). Returns the width; draw false: only measured.
 */
double WMDockLookString(Canvas *cv, WMScreen *scr, WMDockDigits digits, double x, double baseline, double height,
			uint32_t on, uint32_t off, const char *text, Bool draw);
/* the same, centred on cx */
void WMDockLookStringCentred(Canvas *cv, WMScreen *scr, WMDockDigits digits, double cx, double baseline,
			     double height, uint32_t on, uint32_t off, const char *text);
/*
 * text laid out as the segments' windows lay it: a character every advance,
 * each in the middle of a cell cell wide (smaller when it would not fit
 * there), so their columns and the room they take stay as they were. In a
 * font's style (Text, Fine) the text keeps the font's own widths, in its
 * regular weight, in the room the cells take: at its left (align < 0), its
 * middle (0) or its right (> 0), smaller when wider than it
 */
void WMDockLookCells(Canvas *cv, WMScreen *scr, WMDockDigits digits, double x, double baseline, double height,
		     double cell, double advance, int align, uint32_t on, uint32_t off, const char *text);
/* the width WMDockLookCells gives text in a font's style before it fits it in the cells' room; -1 in the
 * other styles (their width is the cells') or without a screen */
double WMDockLookCellsWidth(WMScreen *scr, WMDockDigits digits, double height, const char *text);
/* the largest height text fits in width x height (as WMDockLookString draws it) */
double WMDockLookFitHeight(WMScreen *scr, WMDockDigits digits, const char *text, double width, double height);

/* a sample of the look on the whole canvas: its display with text (12:45) in its digits, as a choice shows it */
void WMDrawDockLookSample(Canvas *cv, WMScreen *scr, const WMDockLook *look, const char *text);

/*
 * A dockapp's domain followed: changed (WPrefs saved it, or the dockapp
 * itself) calls back, when it happens, not by looking again and again.
 */
typedef struct W_DomainWatch WMDomainWatch;
WMDomainWatch *WMWatchDefaultsDomain(const char *domain, void (*changed)(void *data), void *data);
void WMUnwatchDefaultsDomain(WMDomainWatch *watch);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
