/*
 * builtinicons.c -- icons libwings draws itself, for names a theme may lack
 *
 * The session's icons (system-log-out, system-shutdown, system-suspend,
 * system-hibernate, system-reboot), list-remove-user (WPrefs removing an
 * account), image-remove (WPrefs taking a background picture away) and document-revert (WPrefs restoring
 * the system menu) under their freedesktop names, so that a
 * menu of the session has every icon whatever the theme: the theme's own
 * comes first (WMCreatePixmapFromIconName), these when it has none under
 * that exact name, never a look-alike of another name. SVG documents,
 * drawn sharp at any size and output scale: the actions as the theme of
 * Waymaker draws them, WPrefs' own on a light plate in relief.
 * And the file manager's own (wmfiles), for a session not installed yet
 * (make run) or a theme without it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <string.h>

/* the plate: light, a soft gradient, a gray edge and a bright inner line */
#define PLATE_DEFS \
	"<linearGradient id='p' gradientUnits='userSpaceOnUse' x1='0' y1='4' x2='0' y2='44'>" \
	"<stop offset='0' stop-color='#ffffff'/><stop offset='1' stop-color='#d4d4d4'/></linearGradient>"
#define PLATE \
	"<rect x='5.5' y='2.5' width='37' height='43' rx='4' fill='url(#p)' stroke='#8a8a8a'/>" \
	"<rect x='6.5' y='3.5' width='35' height='41' rx='3' fill='none' stroke='#ffffff' stroke-opacity='0.8'/>"
#define SVG_START "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 48 48'><defs>" PLATE_DEFS
#define SVG_END "</svg>"
/* the actions: no plate, a shape of its own in color, a dark contour around it */
#define ACTION_START "<svg xmlns='http://www.w3.org/2000/svg' viewBox='-0.5 -0.5 17 17'>"

/* a ring nearly closed, its arrowhead at the end: reboot */
static const char rebootSVG[] =
	ACTION_START
	"<circle cx='8' cy='8' r='7' fill='#ff9a3c' stroke='#8a3a00' stroke-width='0.62'/>"
	"<path d='M11.6 6.2A4 4 0 1 0 12 9' fill='none' stroke='#ffffff' stroke-width='1.6'"
	" stroke-linecap='round' stroke-linejoin='round'/>"
	"<path d='M12.8 3.2V7.6H8.4Z' fill='#ffffff'/>"
	SVG_END;

/* a crescent moon and a star: suspend (asleep, back in a moment) */
static const char suspendSVG[] =
	ACTION_START
	"<path d='M5.5 1C2.8 2.2 1 4.8 1 8C1 12 4 15.2 8 15.2C11.2 15.2 13.8 13.2 14.8 10.2C10 12 4 7.5 5.5"
	" 1Z' fill='#8fbcf2' stroke='#1a4480' stroke-width='0.62' stroke-linejoin='round'/>"
	"<path d='M12 1.5L12.9 3.6L15 4.5L12.9 5.4L12 7.5L11.1 5.4L9 4.5L11.1 3.6Z' fill='#f8d04a'"
	" stroke='#7a5200' stroke-width='0.496' stroke-linejoin='round'/>"
	SVG_END;

/* a snowflake: hibernate (all of it kept on the disk, the power off) */
static const char hibernateSVG[] =
	ACTION_START
	"<g transform='rotate(0 8 8)'>"
	"<path d='M8 1.5V14.5M6 2.4L8 4.4L10 2.4M6 13.6L8 11.6L10 13.6' fill='none' stroke='#0f4c81'"
	" stroke-width='2.106' stroke-linecap='round' stroke-linejoin='round'/>"
	"</g>"
	"<g transform='rotate(60 8 8)'>"
	"<path d='M8 1.5V14.5M6 2.4L8 4.4L10 2.4M6 13.6L8 11.6L10 13.6' fill='none' stroke='#0f4c81'"
	" stroke-width='2.106' stroke-linecap='round' stroke-linejoin='round'/>"
	"</g>"
	"<g transform='rotate(120 8 8)'>"
	"<path d='M8 1.5V14.5M6 2.4L8 4.4L10 2.4M6 13.6L8 11.6L10 13.6' fill='none' stroke='#0f4c81'"
	" stroke-width='2.106' stroke-linecap='round' stroke-linejoin='round'/>"
	"</g>"
	"<g transform='rotate(0 8 8)'>"
	"<path d='M8 1.5V14.5M6 2.4L8 4.4L10 2.4M6 13.6L8 11.6L10 13.6' fill='none' stroke='#8fdcff'"
	" stroke-width='1.3' stroke-linecap='round' stroke-linejoin='round'/>"
	"</g>"
	"<g transform='rotate(60 8 8)'>"
	"<path d='M8 1.5V14.5M6 2.4L8 4.4L10 2.4M6 13.6L8 11.6L10 13.6' fill='none' stroke='#8fdcff'"
	" stroke-width='1.3' stroke-linecap='round' stroke-linejoin='round'/>"
	"</g>"
	"<g transform='rotate(120 8 8)'>"
	"<path d='M8 1.5V14.5M6 2.4L8 4.4L10 2.4M6 13.6L8 11.6L10 13.6' fill='none' stroke='#8fdcff'"
	" stroke-width='1.3' stroke-linecap='round' stroke-linejoin='round'/>"
	"</g>"
	SVG_END;

/* the power sign on a red disc: power off */
static const char shutdownSVG[] =
	ACTION_START
	"<circle cx='8' cy='8' r='7' fill='#f0564a' stroke='#7d101a' stroke-width='0.62'/>"
	"<path d='M5.4 5.2A4 4 0 1 0 10.6 5.2' fill='none' stroke='#ffffff' stroke-width='1.7'"
	" stroke-linecap='round' stroke-linejoin='round'/>"
	"<path d='M8 3.2V7.5' fill='none' stroke='#ffffff' stroke-width='1.7' stroke-linecap='round'"
	" stroke-linejoin='round'/>"
	SVG_END;

/* an arrow leaving through a door: log out */
static const char logoutSVG[] =
	ACTION_START
	"<path d='M1.5 .5H9.5V15.5H1.5Z' fill='#cda06c' stroke='#553a1e' stroke-width='0.62'"
	" stroke-linejoin='round'/>"
	"<path d='M5.5 6H9.5V3L15.5 8L9.5 13V10H5.5Z' fill='#3fcf86' stroke='#14603a' stroke-width='0.62'"
	" stroke-linejoin='round'/>"
	SVG_END;

/* a sheet of entries and an arrow turning back over it: restore, the changes undone */
static const char revertSVG[] =
	ACTION_START
	"<path d='M2.5 .5H9.5L13.5 4.5V15.5H2.5Z' fill='#ffffff' stroke='#2e2b36' stroke-width='0.62'"
	" stroke-linejoin='round'/>"
	"<path d='M9.5 .5V4.5H13.5Z' fill='#deddda' stroke='#2e2b36' stroke-width='0.62'"
	" stroke-linejoin='round'/>"
	"<path d='M1 11L5.5 7V9H11V13H5.5V15Z' fill='#f8d04a' stroke='#7a5200' stroke-width='0.62'"
	" stroke-linejoin='round'/>"
	SVG_END;

/*
 * The symbolic ones: a line drawing without a plate, its background
 * transparent, in the ink of the text beside it (.ColorScheme-Text, as
 * symbolic icons of the themes take it). The eye of a password field:
 * open, the password shown; struck through, hidden. A monitor (the
 * desktop session), a globe (the language), a person with open arms
 * (accessibility), a keyboard, the power sign.
 */
#define SYMBOLIC_START "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'>" \
	"<style id='current-color-scheme' type='text/css'>.ColorScheme-Text{color:#2e3436;}</style>" \
	"<g class='ColorScheme-Text' fill='none' stroke='currentColor' stroke-width='1.3'" \
	" stroke-linecap='round' stroke-linejoin='round'>"
#define SYMBOLIC_END "</g></svg>"
#define EYE "<path d='M1.5 8C3.2 5 5.4 3.6 8 3.6C10.6 3.6 12.8 5 14.5 8C12.8 11 10.6 12.4 8 12.4C5.4 12.4 3.2 11 1.5 8Z'/>"

static const char revealSVG[] =
	SYMBOLIC_START EYE "<circle cx='8' cy='8' r='2.2'/>"
	"<circle cx='8' cy='8' r='0.6' fill='currentColor'/>" SYMBOLIC_END;

static const char concealSVG[] =
	SYMBOLIC_START EYE "<circle cx='8' cy='8' r='2.2'/><path d='M2.5 13.5L13.5 2.5'/>" SYMBOLIC_END;

/* a monitor: the desktop session to start */
static const char desktopSVG[] =
	SYMBOLIC_START "<rect x='1.5' y='2.5' width='13' height='9' rx='1'/><path d='M8 11.5V14M5.5 14H10.5'/>"
	SYMBOLIC_END;

/* a globe: the language */
static const char localeSVG[] =
	SYMBOLIC_START "<circle cx='8' cy='8' r='6.5'/><path d='M1.5 8H14.5M2.6 4.6H13.4M2.6 11.4H13.4'/>"
	"<path d='M8 1.5C5.6 4 5.6 12 8 14.5M8 1.5C10.4 4 10.4 12 8 14.5'/>" SYMBOLIC_END;

/* a person, arms open: accessibility (its menu, its settings) */
static const char accessibilitySVG[] =
	SYMBOLIC_START "<circle cx='8' cy='2.9' r='1.45' fill='currentColor' stroke='none'/>"
	"<path d='M2.8 5.6C4.9 6.4 6.5 6.7 8 6.7C9.5 6.7 11.1 6.4 13.2 5.6'/>"
	"<path d='M8 6.7V9.7M8 9.7L5.7 14.2M8 9.7L10.3 14.2'/>" SYMBOLIC_END;

/* a keyboard: its keys and the space bar (the keyboard on the screen) */
static const char keyboardSVG[] =
	SYMBOLIC_START "<rect x='1.2' y='3.7' width='13.6' height='8.6' rx='1.4'/>"
	"<g fill='currentColor' stroke='none'>"
	"<rect x='3.2' y='5.8' width='1.6' height='1.6' rx='0.3'/><rect x='5.8' y='5.8' width='1.6' height='1.6' rx='0.3'/>"
	"<rect x='8.6' y='5.8' width='1.6' height='1.6' rx='0.3'/><rect x='11.2' y='5.8' width='1.6' height='1.6' rx='0.3'/>"
	"</g><path d='M4.8 9.9H11.2'/>" SYMBOLIC_END;

/* the power sign: power off (the menu of suspend, restart, power off) */
static const char shutdownSymbolicSVG[] =
	SYMBOLIC_START "<path d='M11.2 4.1A5.6 5.6 0 1 1 4.8 4.1'/><path d='M8 1.6V7.6'/>" SYMBOLIC_END;

/*
 * Someone not known yet (a name typed at a login screen): a person's
 * outline, light on a gray square, as the pictures of the people are
 * squares (their initials on a color when they have no picture).
 */
static const char avatarSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 48 48'><defs>"
	"<linearGradient id='a' gradientUnits='userSpaceOnUse' x1='0' y1='0' x2='0' y2='48'>"
	"<stop offset='0' stop-color='#a4a9b0'/><stop offset='1' stop-color='#7b818a'/></linearGradient>"
	"</defs><rect width='48' height='48' fill='url(#a)'/>"
	"<circle cx='24' cy='18.5' r='8.5' fill='#f4f5f6'/>"
	"<path d='M8 48C8 36 15 30.5 24 30.5C33 30.5 40 36 40 48Z' fill='#f4f5f6'/></svg>";

/*
 * A person and a red minus over the corner: an account removed (WPrefs'
 * Remove User). The person in the plate's dark sign, the minus on a red
 * disc with a light edge, so that it reads on the plate.
 */
static const char removeUserSVG[] =
	SVG_START
	"<linearGradient id='r' gradientUnits='userSpaceOnUse' x1='0' y1='26' x2='0' y2='44'>"
	"<stop offset='0' stop-color='#e35d5b'/><stop offset='1' stop-color='#b42a28'/></linearGradient>"
	"</defs>" PLATE
	"<circle cx='21' cy='16.5' r='6.5' fill='#3c3c3c'/>"
	"<path d='M9.5 38C9.5 29.5 14.5 25.5 21 25.5C27.5 25.5 32.5 29.5 32.5 38Z' fill='#3c3c3c'/>"
	"<circle cx='33' cy='34' r='8.5' fill='url(#r)' stroke='#ffffff' stroke-width='1.6'/>"
	"<path d='M28.5 34H37.5' stroke='#ffffff' stroke-width='3' stroke-linecap='round'/>"
	SVG_END;

/* a picture (a sky, a sun, hills) with the red disc of a bin over its corner */
static const char removeImageSVG[] =
	SVG_START
	"<linearGradient id='s' gradientUnits='userSpaceOnUse' x1='0' y1='10' x2='0' y2='34'>"
	"<stop offset='0' stop-color='#62a0ea'/><stop offset='1' stop-color='#c0dcf8'/></linearGradient>"
	"<linearGradient id='r' gradientUnits='userSpaceOnUse' x1='0' y1='26' x2='0' y2='44'>"
	"<stop offset='0' stop-color='#e35d5b'/><stop offset='1' stop-color='#b42a28'/></linearGradient>"
	"</defs>" PLATE
	"<rect x='9.5' y='9.5' width='29' height='25' rx='1.5' fill='url(#s)' stroke='#3c3c3c'/>"
	"<circle cx='30' cy='16' r='3' fill='#f8e45c'/>"
	"<path d='M10 34L19 22L25 29L29 25L38 34Z' fill='#33a852'/>"
	"<path d='M10 34L19 22L24 28' fill='none' stroke='#26843f' stroke-width='1'/>"
	"<circle cx='33' cy='35' r='9' fill='url(#r)' stroke='#ffffff' stroke-width='1.6'/>"
	"<path d='M28.6 31.2H37.4M31.4 31.2V29.8H34.6V31.2' fill='none' stroke='#ffffff' stroke-width='1.5' "
	"stroke-linecap='round' stroke-linejoin='round'/>"
	"<path d='M29.8 32.8H36.2L35.5 40.2H30.5Z' fill='#ffffff'/>"
	"<path d='M32 34.4V38.6M34 34.4V38.6' stroke='#c0302e' stroke-width='0.9' stroke-linecap='round'/>"
	SVG_END;

/* a folder, a sheet in it: wmfiles, the file manager (apps/wmfiles/data/wmfiles.svg) */
static const char filesSVG[] =
	"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 48 48'><defs>"
	"<linearGradient id='b' gradientUnits='userSpaceOnUse' x1='0' y1='8' x2='0' y2='40'>"
	"<stop offset='0' stop-color='#5d8fd0'/><stop offset='1' stop-color='#33609e'/></linearGradient>"
	"<linearGradient id='f' gradientUnits='userSpaceOnUse' x1='0' y1='19' x2='0' y2='41'>"
	"<stop offset='0' stop-color='#a4c8f2'/><stop offset='1' stop-color='#5c90d2'/></linearGradient>"
	"<linearGradient id='s' gradientUnits='userSpaceOnUse' x1='0' y1='13' x2='0' y2='28'>"
	"<stop offset='0' stop-color='#ffffff'/><stop offset='1' stop-color='#dcdcdc'/></linearGradient>"
	"</defs>"
	/* the back, its tab on the left */
	"<path d='M7 8.5H17.5L21.5 12.5H41A2.5 2.5 0 0 1 43.5 15V38A2.5 2.5 0 0 1 41 40.5H7"
	"A2.5 2.5 0 0 1 4.5 38V11A2.5 2.5 0 0 1 7 8.5Z' fill='url(#b)' stroke='#28518a'/>"
	/* a sheet of paper inside */
	"<rect x='9.5' y='14.5' width='29' height='16' rx='1' fill='url(#s)' stroke='#9a9a9a'/>"
	"<path d='M13 19H35M13 22.5H35M13 26H28' stroke='#b8b8b8' stroke-width='1.2'/>"
	/* the front, a bright line along its top */
	"<path d='M6.5 19.5H41.5A2 2 0 0 1 43.5 21.5V38A2.5 2.5 0 0 1 41 40.5H7A2.5 2.5 0 0 1 4.5 38V21.5"
	"A2 2 0 0 1 6.5 19.5Z' fill='url(#f)' stroke='#28518a'/>"
	"<path d='M6.5 20.6H41.5' stroke='#ffffff' stroke-opacity='0.6'/>"
	"</svg>";

/*
 * wmshot's tools and actions, symbolic: line drawings as the ones above,
 * with a margin of 1 around the 16, so that they stand clear of the edge
 * of a button and of its text.
 */
#define SHOT_START "<svg xmlns='http://www.w3.org/2000/svg' viewBox='-1 -1 18 18'>" \
	"<style id='current-color-scheme' type='text/css'>.ColorScheme-Text{color:#2e3436;}</style>" \
	"<g class='ColorScheme-Text' fill='none' stroke='currentColor' stroke-width='1.3'" \
	" stroke-linecap='round' stroke-linejoin='round'>"

/* a pointer */
static const char shotSelectSVG[] =
	SHOT_START
	"<path d='M4 1.8V12.6L6.8 10L8.8 14.2L10.7 13.3L8.7 9.2H12.4Z'/>"
	SYMBOLIC_END;

/* two corners crossing */
static const char shotCropSVG[] =
	SHOT_START
	"<path d='M4.2 1.2V11.8H14.8M1.2 4.2H11.8V14.8'/>"
	SYMBOLIC_END;

/* a brush and its stroke */
static const char shotBrushSVG[] =
	SHOT_START
	"<path d='M14 2L7.2 8.2L8.6 9.6Z'/><path d='M6.4 8.8C3.6 8.8 4.4 12 1.8 13.2C4.8 14.6 8.4 13.4"
	" 7.8 10.2Z' fill='currentColor'/>"
	SYMBOLIC_END;

/* a marker over a line */
static const char shotHighlightSVG[] =
	SHOT_START
	"<path d='M10.4 1.8L13.8 5.2L8 11L4.6 7.6ZM4.6 7.6L3.6 11.8L8 11'/><path d='M1.8 14.2H14.2'"
	" stroke-width='2'/>"
	SYMBOLIC_END;

/* a line */
static const char shotLineSVG[] =
	SHOT_START
	"<path d='M2.4 13.6L13.6 2.4'/>"
	SYMBOLIC_END;

/* an arrow */
static const char shotArrowSVG[] =
	SHOT_START
	"<path d='M2.4 13.6L13.4 2.6M6.8 2.4H13.6V9.2'/>"
	SYMBOLIC_END;

/* a rectangle */
static const char shotRectangleSVG[] =
	SHOT_START
	"<rect x='1.8' y='3.2' width='12.4' height='9.6'/>"
	SYMBOLIC_END;

/* an ellipse */
static const char shotEllipseSVG[] =
	SHOT_START
	"<ellipse cx='8' cy='8' rx='6.4' ry='4.8'/>"
	SYMBOLIC_END;

/* a letter */
static const char shotTextSVG[] =
	SHOT_START
	"<path d='M2.6 4.4V2.4H13.4V4.4M8 2.4V13.6M5.8 13.6H10.2'/>"
	SYMBOLIC_END;

/* a numbered disc */
static const char shotStepSVG[] =
	SHOT_START
	"<circle cx='8' cy='8' r='6.4'/><path d='M6.4 6.2L8.4 4.8V11.2'/>"
	SYMBOLIC_END;

/* a drop */
static const char shotBlurSVG[] =
	SHOT_START
	"<path d='M8 1.6C10.4 4.8 12.4 7 12.4 9.8A4.4 4.4 0 0 1 3.6 9.8C3.6 7 5.6 4.8 8 1.6Z'/><path"
	" d='M8 12A2.2 2.2 0 0 0 10.2 9.8'/>"
	SYMBOLIC_END;

/* a checkered square */
static const char shotPixelateSVG[] =
	SHOT_START
	"<rect x='1.8' y='1.8' width='12.4' height='12.4'/><g fill='currentColor' stroke='none'><rect"
	" x='1.8' y='1.8' width='4.1' height='4.1'/><rect x='10.1' y='1.8' width='4.1' height='4.1'/>"
	"<rect x='5.9' y='5.9' width='4.2' height='4.2'/><rect x='1.8' y='10.1' width='4.1'"
	" height='4.1'/><rect x='10.1' y='10.1' width='4.1' height='4.1'/></g>"
	SYMBOLIC_END;

/* an arrow turning back */
static const char shotUndoSVG[] =
	SHOT_START
	"<path d='M5.6 2.4L2 6L5.6 9.6M2 6H9.8A3.9 3.9 0 0 1 9.8 13.8H6'/>"
	SYMBOLIC_END;

/* an arrow turning forward */
static const char shotRedoSVG[] =
	SHOT_START
	"<path d='M10.4 2.4L14 6L10.4 9.6M14 6H6.2A3.9 3.9 0 0 0 6.2 13.8H10'/>"
	SYMBOLIC_END;

/* a bin */
static const char shotClearSVG[] =
	SHOT_START
	"<path d='M2.4 4.2H13.6M6 4V2H10V4M3.8 4.4L4.6 14H11.4L12.2 4.4M6.6 6.8V11.4M9.4 6.8V11.4'/>"
	SYMBOLIC_END;

/* lines of text in a frame */
static const char shotReadTextSVG[] =
	SHOT_START
	"<path d='M1.8 5V1.8H5M11 1.8H14.2V5M14.2 11V14.2H11M5 14.2H1.8V11M4.6 5.6H11.4M4.6 8H11.4M4.6"
	" 10.4H8.6'/>"
	SYMBOLIC_END;

/* a pin */
static const char shotPinSVG[] =
	SHOT_START
	"<path d='M5.2 1.8H10.8M6.2 1.8V6.4L3.6 9.6H12.4L9.8 6.4V1.8M8 9.6V14.4'/>"
	SYMBOLIC_END;

/* three points joined */
static const char shotShareSVG[] =
	SHOT_START
	"<path d='M5.6 7L10.4 4.2M5.6 9L10.4 11.8'/><circle cx='3.9' cy='8' r='2'/><circle cx='12.1'"
	" cy='3.4' r='2'/><circle cx='12.1' cy='12.6' r='2'/>"
	SYMBOLIC_END;

/* two sheets */
static const char shotCopySVG[] =
	SHOT_START
	"<rect x='5.6' y='5.6' width='8.6' height='8.6' rx='1'/><path d='M3.4 10.4H2.8A1 1 0 0 1 1.8"
	" 9.4V2.8A1 1 0 0 1 2.8 1.8H9.4A1 1 0 0 1 10.4 2.8V3.4'/>"
	SYMBOLIC_END;

/* an arrow into a tray */
static const char shotSaveSVG[] =
	SHOT_START
	"<path d='M8 1.6V9.8M4.6 6.6L8 10L11.4 6.6M1.8 10.4V14.2H14.2V10.4'/>"
	SYMBOLIC_END;

/* a sheet and a pencil */
static const char shotSaveAsSVG[] =
	SHOT_START
	"<path d='M7 14.2H2.4V1.8H8.6L11.6 4.8V6M8.4 1.8V5H11.6'/><path d='M13.2 7.4L14.8 9L10 13.8L8"
	" 14.2L8.4 12.2Z'/>"
	SYMBOLIC_END;

/* a letter A */
static const char shotFontSVG[] =
	SHOT_START
	"<path d='M2 13.8L7.2 2.2H8.8L14 13.8M4 9.6H12'/>"
	SYMBOLIC_END;

/* a filled square */
static const char shotFillSVG[] =
	SHOT_START
	"<rect x='2' y='2' width='12' height='12' fill='currentColor'/>"
	SYMBOLIC_END;

/* a disc, half of it see-through */
static const char shotTranslucentSVG[] =
	SHOT_START
	"<circle cx='8' cy='8' r='6.2'/><path d='M8 1.8A6.2 6.2 0 0 1 8 14.2Z' fill='currentColor'/>"
	SYMBOLIC_END;

/* a letter and its edge */
static const char shotOutlineSVG[] =
	SHOT_START
	"<path d='M1.6 14L6.4 2H9.6L14.4 14H11L10 11.2H6L5 14ZM7 8.4H9L8 5.4Z'/>"
	SYMBOLIC_END;

/* a pencil, a plus, a minus: what edits, adds and removes the rows of a list */
static const char editSymbolicSVG[] =
	SYMBOLIC_START "<path d='M2.5 13.5L3.4 10.2L11 2.6A1.2 1.2 0 0 1 12.7 2.6L13.4 3.3A1.2 1.2 0 0 1 13.4 5L5.8"
	" 12.6ZM9.6 4L12 6.4'/>" SYMBOLIC_END;

static const char addSymbolicSVG[] = SYMBOLIC_START "<path d='M8 2.5V13.5M2.5 8H13.5' stroke-width='1.8'/>" SYMBOLIC_END;

static const char removeSymbolicSVG[] = SYMBOLIC_START "<path d='M2.5 8H13.5' stroke-width='1.8'/>" SYMBOLIC_END;

static const struct {
	const char *name, *svg;
	size_t length;
} builtins[] = {
#define ICON(name, svg) { name, svg, sizeof(svg) - 1 }
	ICON("system-reboot", rebootSVG),
	ICON("system-suspend", suspendSVG),
	ICON("system-hibernate", hibernateSVG),
	ICON("system-shutdown", shutdownSVG),
	ICON("system-log-out", logoutSVG),
	ICON("document-revert", revertSVG),
	ICON("view-reveal-symbolic", revealSVG),
	ICON("view-conceal-symbolic", concealSVG),
	ICON("user-desktop-symbolic", desktopSVG),
	ICON("preferences-desktop-locale-symbolic", localeSVG),
	ICON("preferences-desktop-accessibility-symbolic", accessibilitySVG),
	ICON("input-keyboard-symbolic", keyboardSVG),
	ICON("system-shutdown-symbolic", shutdownSymbolicSVG),
	ICON("document-edit-symbolic", editSymbolicSVG),
	ICON("list-add-symbolic", addSymbolicSVG),
	ICON("list-remove-symbolic", removeSymbolicSVG),
	ICON("avatar-default", avatarSVG),
	ICON("list-remove-user", removeUserSVG),
	ICON("image-remove", removeImageSVG),
	ICON("wmfiles", filesSVG),
	ICON("wmshot-select-symbolic", shotSelectSVG),
	ICON("wmshot-crop-symbolic", shotCropSVG),
	ICON("wmshot-brush-symbolic", shotBrushSVG),
	ICON("wmshot-highlight-symbolic", shotHighlightSVG),
	ICON("wmshot-line-symbolic", shotLineSVG),
	ICON("wmshot-arrow-symbolic", shotArrowSVG),
	ICON("wmshot-rectangle-symbolic", shotRectangleSVG),
	ICON("wmshot-ellipse-symbolic", shotEllipseSVG),
	ICON("wmshot-text-symbolic", shotTextSVG),
	ICON("wmshot-step-symbolic", shotStepSVG),
	ICON("wmshot-blur-symbolic", shotBlurSVG),
	ICON("wmshot-pixelate-symbolic", shotPixelateSVG),
	ICON("wmshot-undo-symbolic", shotUndoSVG),
	ICON("wmshot-redo-symbolic", shotRedoSVG),
	ICON("wmshot-clear-symbolic", shotClearSVG),
	ICON("wmshot-read-text-symbolic", shotReadTextSVG),
	ICON("wmshot-pin-symbolic", shotPinSVG),
	ICON("wmshot-share-symbolic", shotShareSVG),
	ICON("wmshot-copy-symbolic", shotCopySVG),
	ICON("wmshot-save-symbolic", shotSaveSVG),
	ICON("wmshot-save-as-symbolic", shotSaveAsSVG),
	ICON("wmshot-font-symbolic", shotFontSVG),
	ICON("wmshot-fill-symbolic", shotFillSVG),
	ICON("wmshot-translucent-symbolic", shotTranslucentSVG),
	ICON("wmshot-outline-symbolic", shotOutlineSVG),
#undef ICON
};

Bool WMHasBuiltinIcon(const char *name)
{
	size_t i;

	for (i = 0; name && i < sizeof(builtins) / sizeof(builtins[0]); i++)
		if (strcmp(builtins[i].name, name) == 0)
			return True;
	return False;
}

RImage *WMRenderBuiltinIcon(const char *name, int size)
{
	return WMRenderBuiltinIconInColors(name, size, NULL);
}

RImage *WMRenderBuiltinIconInColors(const char *name, int size, const RIconColors *colors)
{
	size_t i;

	if (name == NULL || size <= 0)
		return NULL;
	for (i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++)
		if (strcmp(builtins[i].name, name) == 0)
			return colors ? RRenderSVGWithColors(builtins[i].svg, builtins[i].length, size, size, colors) :
				RRenderSVG(builtins[i].svg, builtins[i].length, size, size);
	return NULL;
}
