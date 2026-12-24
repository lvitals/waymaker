/*
 * cursors.c -- the pointer's images of Waymaker (WCursors.h)
 *
 * Each cursor is its shape on a 32 x 32 grid, the hot spot on that grid,
 * and what is drawn over it in color. The shape is drawn three times: a
 * soft shadow under it, its dark edge, its white body (one outline around
 * the whole, however many parts make it); the details follow. A cursor
 * that turns is drawn again for each frame, its turning part rotated.
 *
 * The Xcursor files: "Xcur", the table of contents, then each image (a
 * size and a frame) as premultiplied ARGB, little-endian, its hot spot
 * and the delay of the frame; libXcursor and wlroots pick the size
 * nearest the one asked.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGs/WCursors.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GRID 32
#define SVG_MAX 8192
#define EDGE "#1d2126"	/* the outline */
#define EDGE_DARK "#f2f4f7"	/* the dark cursors' outline */
#define BODY "url(#body)"	/* white (dark), a little cooler at the bottom */
#define EDGE_WIDTH "2.3"

/* the parts the cursors share */
#define ARROW "<path d=\"M4 3V24.6L9.3 19.7L12.7 27.4L16.4 25.8L13 18.2H20.1Z\"/>"
#define ARROW_SMALL "<path d=\"M3 2V18.6L7.1 14.8L9.7 20.8L12.6 19.5L10 13.7H15.5Z\"/>"
#define BADGE_AT "23.5\" cy=\"23.5"
#define BADGE_SHAPE "<circle cx=\"" BADGE_AT "\" r=\"6.6\"/>"
/* a double arrow across the middle, 24 long: the resize cursors turn it */
#define DOUBLE "<path d=\"M4 16L10.2 9.8V13.9H21.8V9.8L28 16L21.8 22.2V18.1H10.2V22.2Z\"/>"
#define ROT(a, body) "<g transform=\"rotate(" #a " 16 16)\">" body "</g>"
/* arrows to the four sides: move, all-scroll */
#define FOUR_WAY "<path d=\"M16 2.5L20.8 7.6H17.7V14.3H24.4V11.2L29.5 16L24.4 20.8V17.7H17.7V24.4H20.8L16 29.5L11.2 24.4H14.3V17.7H7.6V20.8L2.5 16L7.6 11.2V14.3H14.3V7.6H11.2Z\"/>"
/* an arrow to the right edge and the edge itself: e-resize, the others turn it */
#define TO_EDGE "<path d=\"M4 14.4H15.2V9.6L22.4 16L15.2 22.4V17.6H4Z\"/><rect x=\"24\" y=\"6\" width=\"2.8\" height=\"20\" rx=\"1\"/>"
/* an arrow toward the bottom right corner and the corner: se-resize */
#define TO_CORNER ROT(45, "<path d=\"M6.5 14.4H15.5V10L21.3 16L15.5 22V17.6H6.5Z\"/>") \
	"<path d=\"M27 11.5V27H11.5V24.3H24.3V11.5Z\"/>"

typedef struct {
	const char *name;	/* the cursor-shape protocol's */
	double hotX, hotY;	/* on the grid */
	const char *shape;	/* the silhouette: outlined, white */
	const char *detail;	/* over it, in its own colors; %s in it: the turning part's rotation, once */
	int frames, delay;
} Cursor;

/* badges: a disc of a color, a white sign on it */
#define BADGE(color, sign) "<circle cx=\"" BADGE_AT "\" r=\"5.4\" fill=\"" color "\"/>" sign
#define PLUS "<path d=\"M22.3 19.8H24.7V22.3H27.2V24.7H24.7V27.2H22.3V24.7H19.8V22.3H22.3Z\" fill=\"#fff\"/>"
#define QUESTION "<path d=\"M21.2 21.7C21.2 20.3 22.2 19.3 23.6 19.3C25 19.3 26 20.2 26 21.4C26 22.4 25.4 22.9 24.7 23.4C24.3 23.7 24.1 23.9 24.1 24.4V24.8H22.9V24.2C22.9 23.4 23.3 23 23.9 22.6C24.4 22.2 24.7 21.9 24.7 21.4C24.7 20.9 24.3 20.5 23.6 20.5C22.9 20.5 22.5 21 22.5 21.7ZM22.8 25.8H24.2V27.2H22.8Z\" fill=\"#fff\"/>"
#define NO_SIGN "<circle cx=\"" BADGE_AT "\" r=\"3.2\" fill=\"none\" stroke=\"#fff\" stroke-width=\"1.4\"/><path d=\"M21.3 21.3L25.7 25.7\" stroke=\"#fff\" stroke-width=\"1.4\"/>"
#define LINK "<path d=\"M20.5 26.3C20.6 23 22.4 21.4 25 21.4V19.6L28 22.5L25 25.4V23.6C23.3 23.6 21.9 24.4 20.5 26.3Z\" fill=\"#fff\"/>"
/* a ring of dots, the brightest leading: its rotation per frame */
#define SPINNER(cx, cy, r, d, top, right, bottom) \
	"<g transform=\"rotate(%s " cx " " cy ")\">" \
	"<circle cx=\"" cx "\" cy=\"" cy "\" r=\"" r "\" fill=\"none\" stroke=\"#d5e6fb\" stroke-width=\"" d "\"/>" \
	"<path d=\"M" cx " " top "A" r " " r " 0 0 1 " right " " cy "\" fill=\"none\" stroke=\"#3584e4\" " \
	"stroke-width=\"" d "\" stroke-linecap=\"round\"/>" \
	"<path d=\"M" right " " cy "A" r " " r " 0 0 1 " cx " " bottom "\" fill=\"none\" stroke=\"#2ec27e\" " \
	"stroke-width=\"" d "\" stroke-linecap=\"round\" opacity=\"0.85\"/></g>"

/* the hands: the fingers, the palm, the thumb (one outline round them all) */
#define HAND_POINT "<rect x=\"9.6\" y=\"1.6\" width=\"4.6\" height=\"16\" rx=\"2.3\"/>" \
	"<rect x=\"13.8\" y=\"9.4\" width=\"4.2\" height=\"9\" rx=\"2.1\"/>" \
	"<rect x=\"17.6\" y=\"10.6\" width=\"4.2\" height=\"8.4\" rx=\"2.1\"/>" \
	"<rect x=\"21.4\" y=\"12.2\" width=\"4\" height=\"8\" rx=\"2\"/>" \
	"<path d=\"M9.6 14.5H25.4V20.6C25.4 25.6 22.4 29 17.8 29H15.6C13 29 11.4 27.9 10 25.8L5.6 19.4C4.9 18.3 5.2 17 6.2 16.5C7.1 16 8.2 16.3 8.9 17.2L9.6 18.2Z\"/>"
#define HAND_POINT_LINES "<path d=\"M14 15.6V12.4M17.8 16V13.6M21.6 16.6V15\" stroke=\"#7b8794\" stroke-width=\"0.9\" stroke-linecap=\"round\" fill=\"none\"/>"
#define HAND_OPEN "<rect x=\"9.4\" y=\"5.2\" width=\"4\" height=\"13\" rx=\"2\"/>" \
	"<rect x=\"13.2\" y=\"3\" width=\"4\" height=\"14\" rx=\"2\"/>" \
	"<rect x=\"17\" y=\"4\" width=\"4\" height=\"13.5\" rx=\"2\"/>" \
	"<rect x=\"20.8\" y=\"7\" width=\"3.8\" height=\"11.5\" rx=\"1.9\"/>" \
	"<path d=\"M9.4 13H24.6V21C24.6 25.8 21.7 29 17.2 29H15.4C12.8 29 11.3 28 9.9 26L5.4 19.6C4.7 18.6 4.9 17.3 5.9 16.8C6.8 16.3 7.9 16.6 8.6 17.4L9.4 18.4Z\"/>"
#define HAND_OPEN_LINES "<path d=\"M13.3 14.6V9.2M17.1 14.4V7.2M20.9 14.8V9.6\" stroke=\"#7b8794\" stroke-width=\"0.9\" stroke-linecap=\"round\" fill=\"none\"/>"
#define HAND_CLOSED "<rect x=\"9.6\" y=\"9.4\" width=\"4\" height=\"7\" rx=\"2\"/>" \
	"<rect x=\"13.4\" y=\"8.6\" width=\"4\" height=\"7.6\" rx=\"2\"/>" \
	"<rect x=\"17.2\" y=\"9\" width=\"4\" height=\"7.4\" rx=\"2\"/>" \
	"<rect x=\"21\" y=\"10.2\" width=\"3.6\" height=\"6.6\" rx=\"1.8\"/>" \
	"<path d=\"M9.6 13H24.6V20.4C24.6 25.2 21.7 28.4 17.2 28.4H15.6C13 28.4 11.5 27.4 10.3 25.6L7.4 21.2C6.8 20.2 7 19 8 18.5C8.8 18 9.6 18.2 9.6 18.2Z\"/>"
#define HAND_CLOSED_LINES "<path d=\"M13.5 12.4V14.6M17.3 12.2V14.6M21.1 12.6V14.8\" stroke=\"#7b8794\" stroke-width=\"0.9\" stroke-linecap=\"round\" fill=\"none\"/>"
/* the magnifier: its lens (tinted) and handle */
#define LENS "<circle cx=\"13\" cy=\"13\" r=\"9.6\"/><path d=\"M19.3 21.6L22 18.9L29.4 26.3C30.1 27 30.1 28.1 29.4 28.8L28.8 29.4C28.1 30.1 27 30.1 26.3 29.4Z\"/>"
#define LENS_GLASS "<circle cx=\"13\" cy=\"13\" r=\"7.1\" fill=\"#e3efff\" stroke=\"#3584e4\" stroke-width=\"1.4\"/>"

static const Cursor cursors[] = {
	{ "default", 4, 3, ARROW, NULL, 1, 0 },
	{ "context-menu", 4, 3, ARROW "<rect x=\"17.5\" y=\"15.5\" width=\"12\" height=\"13\" rx=\"1.6\"/>",
	  "<path d=\"M20 19.4H27M20 22.4H27M20 25.4H25\" stroke=\"#3584e4\" stroke-width=\"1.4\" stroke-linecap=\"round\"/>", 1, 0 },
	{ "help", 4, 3, ARROW BADGE_SHAPE, BADGE("#3584e4", QUESTION), 1, 0 },
	{ "pointer", 11.9, 2.2, HAND_POINT, HAND_POINT_LINES, 1, 0 },
	{ "progress", 4, 3, ARROW BADGE_SHAPE, SPINNER("23.5", "23.5", "3.6", "2", "19.9", "27.1", "27.1"), 24, 40 },
	{ "wait", 16, 16, "<circle cx=\"16\" cy=\"16\" r=\"12\"/>", SPINNER("16", "16", "8", "3.4", "8", "24", "24"), 24, 40 },
	{ "cell", 16, 16, "<path d=\"M13 5.5C13 4.7 13.7 4 14.5 4H17.5C18.3 4 19 4.7 19 5.5V13H26.5C27.3 13 28 13.7 28 14.5V17.5C28 18.3 27.3 19 26.5 19H19V26.5C19 27.3 18.3 28 17.5 28H14.5C13.7 28 13 27.3 13 26.5V19H5.5C4.7 19 4 18.3 4 17.5V14.5C4 13.7 4.7 13 5.5 13H13Z\"/>",
	  NULL, 1, 0 },
	{ "crosshair", 16, 16, "<rect x=\"15\" y=\"3\" width=\"2\" height=\"10\"/><rect x=\"15\" y=\"19\" width=\"2\" height=\"10\"/>"
	  "<rect x=\"3\" y=\"15\" width=\"10\" height=\"2\"/><rect x=\"19\" y=\"15\" width=\"10\" height=\"2\"/>",
	  "<circle cx=\"16\" cy=\"16\" r=\"1.3\" fill=\"#e01b24\"/>", 1, 0 },
	{ "text", 16, 16, "<path d=\"M11 4.3H14C15 4.3 15.6 4.7 16 5.3C16.4 4.7 17 4.3 18 4.3H21V6.5H18.5C17.6 6.5 17.1 7 17.1 7.9V15H19V17H17.1V24.1C17.1 25 17.6 25.5 18.5 25.5H21V27.7H18C17 27.7 16.4 27.3 16 26.7C15.6 27.3 15 27.7 14 27.7H11V25.5H13.5C14.4 25.5 14.9 25 14.9 24.1V17H13V15H14.9V7.9C14.9 7 14.4 6.5 13.5 6.5H11Z\"/>",
	  NULL, 1, 0 },
	{ "vertical-text", 16, 16, ROT(90, "<path d=\"M11 4.3H14C15 4.3 15.6 4.7 16 5.3C16.4 4.7 17 4.3 18 4.3H21V6.5H18.5C17.6 6.5 17.1 7 17.1 7.9V15H19V17H17.1V24.1C17.1 25 17.6 25.5 18.5 25.5H21V27.7H18C17 27.7 16.4 27.3 16 26.7C15.6 27.3 15 27.7 14 27.7H11V25.5H13.5C14.4 25.5 14.9 25 14.9 24.1V17H13V15H14.9V7.9C14.9 7 14.4 6.5 13.5 6.5H11Z\"/>"),
	  NULL, 1, 0 },
	{ "alias", 4, 3, ARROW BADGE_SHAPE, BADGE("#9141ac", LINK), 1, 0 },
	{ "copy", 4, 3, ARROW BADGE_SHAPE, BADGE("#26a269", PLUS), 1, 0 },
	{ "move", 16, 16, FOUR_WAY, NULL, 1, 0 },
	{ "no-drop", 4, 3, ARROW BADGE_SHAPE, BADGE("#e01b24", NO_SIGN), 1, 0 },
	{ "not-allowed", 16, 16, "<circle cx=\"16\" cy=\"16\" r=\"11.6\"/>",
	  "<circle cx=\"16\" cy=\"16\" r=\"8.6\" fill=\"none\" stroke=\"#e01b24\" stroke-width=\"3\"/>"
	  "<path d=\"M9.9 9.9L22.1 22.1\" stroke=\"#e01b24\" stroke-width=\"3\"/>", 1, 0 },
	{ "grab", 15, 15, HAND_OPEN, HAND_OPEN_LINES, 1, 0 },
	{ "grabbing", 16, 17, HAND_CLOSED, HAND_CLOSED_LINES, 1, 0 },
	{ "all-scroll", 16, 16, FOUR_WAY "<circle cx=\"16\" cy=\"16\" r=\"4.6\"/>",
	  "<circle cx=\"16\" cy=\"16\" r=\"2.6\" fill=\"#3584e4\"/>", 1, 0 },
	{ "e-resize", 16, 16, TO_EDGE, NULL, 1, 0 },
	{ "n-resize", 16, 16, ROT(-90, TO_EDGE), NULL, 1, 0 },
	{ "w-resize", 16, 16, ROT(180, TO_EDGE), NULL, 1, 0 },
	{ "s-resize", 16, 16, ROT(90, TO_EDGE), NULL, 1, 0 },
	{ "se-resize", 16, 16, TO_CORNER, NULL, 1, 0 },
	{ "ne-resize", 16, 16, ROT(-90, TO_CORNER), NULL, 1, 0 },
	{ "nw-resize", 16, 16, ROT(180, TO_CORNER), NULL, 1, 0 },
	{ "sw-resize", 16, 16, ROT(90, TO_CORNER), NULL, 1, 0 },
	{ "ew-resize", 16, 16, DOUBLE, NULL, 1, 0 },
	{ "ns-resize", 16, 16, ROT(90, DOUBLE), NULL, 1, 0 },
	{ "nwse-resize", 16, 16, ROT(45, DOUBLE), NULL, 1, 0 },
	{ "nesw-resize", 16, 16, ROT(-45, DOUBLE), NULL, 1, 0 },
	{ "col-resize", 16, 16, "<rect x=\"14.6\" y=\"4\" width=\"2.8\" height=\"24\" rx=\"1\"/>"
	  "<path d=\"M2.5 16L8.5 10.2V14H13V18H8.5V21.8Z\"/><path d=\"M29.5 16L23.5 10.2V14H19V18H23.5V21.8Z\"/>",
	  NULL, 1, 0 },
	{ "row-resize", 16, 16, ROT(90, "<rect x=\"14.6\" y=\"4\" width=\"2.8\" height=\"24\" rx=\"1\"/>"
	  "<path d=\"M2.5 16L8.5 10.2V14H13V18H8.5V21.8Z\"/><path d=\"M29.5 16L23.5 10.2V14H19V18H23.5V21.8Z\"/>"),
	  NULL, 1, 0 },
	{ "zoom-in", 13, 13, LENS, LENS_GLASS "<path d=\"M12.1 9.2H13.9V12.1H16.8V13.9H13.9V16.8H12.1V13.9H9.2V12.1H12.1Z\" fill=\"#1c71d8\"/>", 1, 0 },
	{ "zoom-out", 13, 13, LENS, LENS_GLASS "<path d=\"M9.2 12.1H16.8V13.9H9.2Z\" fill=\"#1c71d8\"/>", 1, 0 },
	{ "dnd-ask", 4, 3, ARROW BADGE_SHAPE, BADGE("#e66100", QUESTION), 1, 0 },
	{ "pencil", 3.5, 28.5, "<path d=\"M3 29L4.6 22.4L21.4 5.6C22.6 4.4 24.4 4.4 25.6 5.6L26.4 6.4C27.6 7.6 27.6 9.4 26.4 10.6L9.6 27.4Z\"/>",
	  "<path d=\"M6.2 22.8L21.4 7.6L24.4 10.6L9.2 25.8Z\" fill=\"#f6d32d\"/>"
	  "<path d=\"M21.4 7.6L22.6 6.4C23.2 5.8 24.2 5.8 24.8 6.4L25.6 7.2C26.2 7.8 26.2 8.8 25.6 9.4L24.4 10.6Z\" fill=\"#f66151\"/>"
	  "<path d=\"M4.3 27.7L5 24.6L7.4 27Z\" fill=\"" EDGE "\"/>", 1, 0 },
	{ "X_cursor", 16, 16, ROT(45, "<rect x=\"14\" y=\"4\" width=\"4\" height=\"24\" rx=\"1\"/><rect x=\"4\" y=\"14\" width=\"24\" height=\"4\" rx=\"1\"/>"),
	  NULL, 1, 0 },
	{ "right_ptr", 28, 3, "<g transform=\"translate(32 0) scale(-1 1)\">" ARROW "</g>", NULL, 1, 0 },
	{ "center_ptr", 16, 3, "<path d=\"M16 3L26 23.5L18.4 20.8V28H13.6V20.8L6 23.5Z\"/>", NULL, 1, 0 },
};
#define NCURSORS ((int)(sizeof(cursors) / sizeof(cursors[0])))

/* the older names of each, and those of the cursors of a drag */
static const struct {
	const char *alias, *name;
} aliases[] = {
	{ "left_ptr", "default" }, { "arrow", "default" }, { "top_left_arrow", "default" }, { "left_arrow", "default" },
	{ "dnd-move", "default" }, { "draft_large", "default" }, { "draft_small", "default" },
	{ "question_arrow", "help" }, { "whats_this", "help" }, { "left_ptr_help", "help" },
	{ "d9ce0ab605698f320427677b458ad60b", "help" }, { "5c6cd98b3f3ebcb1f9c7f1c204630408", "help" },
	{ "hand", "pointer" }, { "hand1", "pointer" }, { "hand2", "pointer" }, { "pointing_hand", "pointer" },
	{ "9d800788f1b08800ae810202380a0822", "pointer" }, { "e29285e634086352946a0e7090d73106", "pointer" },
	{ "left_ptr_watch", "progress" }, { "half-busy", "progress" }, { "3ecb610c1bf2410f44200f48c40d3599", "progress" },
	{ "00000000000000020006000e7e9ffc3f", "progress" }, { "08e8e1c95fe2fc01f976f1e063a24ccd", "progress" },
	{ "watch", "wait" }, { "0426c94ea35c87780ff01dc239897213", "wait" },
	{ "plus", "cell" },
	{ "cross", "crosshair" }, { "tcross", "crosshair" }, { "cross_reverse", "crosshair" }, { "diamond_cross", "crosshair" },
	{ "xterm", "text" }, { "ibeam", "text" },
	{ "link", "alias" }, { "dnd-link", "alias" }, { "640fb0e74195791501fd1ed57b41487f", "alias" },
	{ "3085a0e285430894940527032f8b26df", "alias" }, { "a2a266d0498c3104214a47bd64ab0fc8", "alias" },
	{ "dnd-copy", "copy" }, { "1081e37283d90000800003c07f3ef6bf", "copy" }, { "6407b0e94181790501fd1e167b474872", "copy" },
	{ "b66166c04f8c3109214a4fbd64a50fc8", "copy" },
	{ "all-resize", "move" }, { "4498f0e0c1937ffe01fd06f973665830", "move" }, { "9081237383d90e509aa00f00170e968f", "move" },
	{ "dnd-no-drop", "no-drop" },
	{ "crossed_circle", "not-allowed" }, { "forbidden", "not-allowed" }, { "circle", "not-allowed" },
	{ "03b6e0fcb3499374a867c041f52298f0", "not-allowed" },
	{ "openhand", "grab" }, { "closedhand", "grabbing" }, { "dnd-none", "grabbing" },
	{ "fcf21c00b30f7e3f83fe0dfd12e71cff", "grabbing" },
	{ "fleur", "all-scroll" }, { "size_all", "all-scroll" },
	{ "right_side", "e-resize" }, { "top_side", "n-resize" }, { "left_side", "w-resize" }, { "bottom_side", "s-resize" },
	{ "bottom_right_corner", "se-resize" }, { "top_right_corner", "ne-resize" }, { "top_left_corner", "nw-resize" },
	{ "bottom_left_corner", "sw-resize" },
	{ "sb_h_double_arrow", "ew-resize" }, { "h_double_arrow", "ew-resize" }, { "size_hor", "ew-resize" },
	{ "028006030e0e7ebffc7f7070c0600140", "ew-resize" },
	{ "sb_v_double_arrow", "ns-resize" }, { "v_double_arrow", "ns-resize" }, { "size_ver", "ns-resize" },
	{ "00008160000006810000408080010102", "ns-resize" },
	{ "bd_double_arrow", "nwse-resize" }, { "size_fdiag", "nwse-resize" }, { "c7088f0f3e6c8088236ef8e1e3e70000", "nwse-resize" },
	{ "fd_double_arrow", "nesw-resize" }, { "size_bdiag", "nesw-resize" }, { "fcf1c3c7cd4491d801f1e1c78f100000", "nesw-resize" },
	{ "split_h", "col-resize" }, { "14fef782d02440884392942c11205230", "col-resize" },
	{ "split_v", "row-resize" }, { "2870a09082c103050810ffdffffe0204", "row-resize" },
	{ "zoom_in", "zoom-in" }, { "zoom_out", "zoom-out" },
	{ "pirate", "X_cursor" }, { "kill", "X_cursor" },
};
#define NALIASES ((int)(sizeof(aliases) / sizeof(aliases[0])))

int WMCursorCount(void)
{
	return NCURSORS;
}

const char *WMCursorName(int index)
{
	return index >= 0 && index < NCURSORS ? cursors[index].name : NULL;
}

const char *WMCursorCanonicalName(const char *name)
{
	int i;

	for (i = 0; name && i < NALIASES; i++)
		if (strcmp(aliases[i].alias, name) == 0)
			return aliases[i].name;
	return name;
}

static const Cursor *find(const char *name)
{
	int i;

	name = WMCursorCanonicalName(name);
	for (i = 0; name && i < NCURSORS; i++)
		if (strcmp(cursors[i].name, name) == 0)
			return &cursors[i];
	return NULL;
}

int WMCursorFrames(const char *name, int *delay)
{
	const Cursor *c = find(name);

	if (delay)
		*delay = c ? c->delay : 0;
	return c ? c->frames : 0;
}

/* the colors of the dark cursors in the details: lighter lines, darker glass and track */
static const char *const darkColors[][2] = {
	{ "#7b8794", "#aeb8c3" },	/* the hands' fingers */
	{ "#e3efff", "#0e1a2b" },	/* the magnifier's glass */
	{ "#d5e6fb", "#2b2b2b" },	/* the spinner's track */
};

/* the details in the colors of a style (dark: darkColors swapped) */
static void styled(const char *in, int dark, char *out, size_t size)
{
	size_t n = 0, k;

	while (*in && n + 8 < size) {
		for (k = 0; dark && k < sizeof(darkColors) / sizeof(darkColors[0]); k++)
			if (strncmp(in, darkColors[k][0], 7) == 0)
				break;
		if (dark && k < sizeof(darkColors) / sizeof(darkColors[0])) {
			memcpy(out + n, darkColors[k][1], 7);
			n += 7;
			in += 7;
		} else {
			out[n++] = *in++;
		}
	}
	out[n] = 0;
}

/*
 * The document of a frame: the shadow, the edge and the body of the shape,
 * then the details. Light: a white body edged in dark; dark (for dark
 * themes): a black body edged in light, the colors the same.
 */
static int document(const Cursor *c, int frame, int dark, char *out, size_t size)
{
	char detail[4096] = "", turned[4096] = "", angle[16];
	const char *edge = dark ? EDGE_DARK : EDGE, *top = dark ? "#1e1e1e" : "#ffffff", *bottom = dark ? "#000000" : "#e8edf3";
	int n;

	if (c->detail) {
		snprintf(angle, sizeof(angle), "%g", 360.0 * frame / (c->frames > 0 ? c->frames : 1));
		if (strstr(c->detail, "%s"))
			snprintf(turned, sizeof(turned), c->detail, angle);
		else
			snprintf(turned, sizeof(turned), "%s", c->detail);
		styled(turned, dark, detail, sizeof(detail));
	}
	n = snprintf(out, size,
		     "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
		     "width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\"><defs>"
		     "<filter id=\"soft\" x=\"-30%%\" y=\"-30%%\" width=\"160%%\" height=\"160%%\">"
		     "<feGaussianBlur stdDeviation=\"0.9\"/></filter>"
		     "<linearGradient id=\"body\" x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\">"
		     "<stop offset=\"0\" stop-color=\"%s\"/><stop offset=\"1\" stop-color=\"%s\"/></linearGradient>"
		     "<g id=\"shape\">%s</g></defs>"
		     "<use xlink:href=\"#shape\" href=\"#shape\" transform=\"translate(0.5 1.1)\" fill=\"#000\" stroke=\"#000\" "
		     "stroke-width=\"" EDGE_WIDTH "\" stroke-linejoin=\"round\" opacity=\"%s\" filter=\"url(#soft)\"/>"
		     "<use xlink:href=\"#shape\" href=\"#shape\" fill=\"%s\" stroke=\"%s\" stroke-width=\"" EDGE_WIDTH "\" "
		     "stroke-linejoin=\"round\"/>"
		     "<use xlink:href=\"#shape\" href=\"#shape\" fill=\"" BODY "\"/>%s</svg>",
		     GRID, GRID, GRID, GRID, top, bottom, c->shape, dark ? "0.45" : "0.32", edge, edge, detail);
	return n > 0 && (size_t)n < size;
}

RImage *WMRenderCursor(const char *name, int size, int frame, int dark, int *hotX, int *hotY)
{
	const Cursor *c = find(name);
	char *svg;
	RImage *img = NULL;

	if (c == NULL || size <= 0 || (svg = malloc(SVG_MAX)) == NULL)
		return NULL;
	if (document(c, c->frames > 0 ? frame % c->frames : 0, dark, svg, SVG_MAX))
		img = RRenderSVG(svg, strlen(svg), size, size);
	free(svg);
	if (img && img->format != RRGBAFormat) {
		RReleaseImage(img);
		img = NULL;
	}
	if (hotX)
		*hotX = (int)floor(c->hotX * size / GRID);
	if (hotY)
		*hotY = (int)floor(c->hotY * size / GRID);
	return img;
}

/* --- Xcursor files ---------------------------------------------------------- */

#define XCURSOR_MAGIC 0x72756358u	/* "Xcur" */
#define XCURSOR_IMAGE 0xfffd0002u
#define XCURSOR_FILE_HEADER 16
#define XCURSOR_TOC_ENTRY 12
#define XCURSOR_IMAGE_HEADER 36

static int put32(FILE *f, uint32_t v)
{
	unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) };

	return fwrite(b, 1, 4, f) == 4;
}

/* the cursor at each size, each frame: the table, then the images */
static int writeCursor(const Cursor *c, const char *path, const int *sizes, int nsizes, int dark)
{
	int frames = c->frames > 0 ? c->frames : 1, n = frames * nsizes, s, k, ok = 1;
	uint32_t at = XCURSOR_FILE_HEADER + (uint32_t)n * XCURSOR_TOC_ENTRY;
	char *tmp = malloc(strlen(path) + 8);
	FILE *f;

	if (tmp == NULL)
		return 0;
	sprintf(tmp, "%s.new", path);
	if ((f = fopen(tmp, "wb")) == NULL) {
		free(tmp);
		return 0;
	}
	ok = put32(f, XCURSOR_MAGIC) && put32(f, XCURSOR_FILE_HEADER) && put32(f, 0x10000) && put32(f, (uint32_t)n);
	for (s = 0; s < nsizes && ok; s++)
		for (k = 0; k < frames && ok; k++) {
			ok = put32(f, XCURSOR_IMAGE) && put32(f, (uint32_t)sizes[s]) && put32(f, at);
			at += XCURSOR_IMAGE_HEADER + (uint32_t)sizes[s] * (uint32_t)sizes[s] * 4;
		}
	for (s = 0; s < nsizes && ok; s++)
		for (k = 0; k < frames && ok; k++) {
			int hx = 0, hy = 0, size = sizes[s], p;
			RImage *img = WMRenderCursor(c->name, size, k, dark, &hx, &hy);

			if (img == NULL || img->width != size || img->height != size) {
				ok = 0;
				if (img)
					RReleaseImage(img);
				break;
			}
			ok = put32(f, XCURSOR_IMAGE_HEADER) && put32(f, XCURSOR_IMAGE) && put32(f, (uint32_t)size) &&
			     put32(f, 1) && put32(f, (uint32_t)size) && put32(f, (uint32_t)size) && put32(f, (uint32_t)hx) &&
			     put32(f, (uint32_t)hy) && put32(f, (uint32_t)(frames > 1 ? c->delay : 0));
			for (p = 0; p < size * size && ok; p++) {
				const unsigned char *px = img->data + (size_t)p * 4;
				unsigned a = px[3];

				/* premultiplied ARGB */
				ok = put32(f, (uint32_t)a << 24 | (uint32_t)(px[0] * a / 255) << 16 |
						      (uint32_t)(px[1] * a / 255) << 8 | (uint32_t)(px[2] * a / 255));
			}
			RReleaseImage(img);
		}
	if (fclose(f) != 0)
		ok = 0;
	if (ok && rename(tmp, path) != 0)
		ok = 0;
	if (!ok)
		remove(tmp);
	free(tmp);
	return ok;
}

int WMWriteCursorTheme(const char *dir, const int *sizes, int nsizes, int dark)
{
	char path[4096];
	int i, ok = 1;

	if (dir == NULL || sizes == NULL || nsizes <= 0 || (mkdir(dir, 0755) != 0 && errno != EEXIST))
		return 0;
	for (i = 0; i < NCURSORS && ok; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, cursors[i].name);
		ok = writeCursor(&cursors[i], path, sizes, nsizes, dark);
	}
	/* the other names: links beside them */
	for (i = 0; i < NALIASES && ok; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, aliases[i].alias);
		unlink(path);
		ok = symlink(aliases[i].name, path) == 0;
	}
	return ok;
}
