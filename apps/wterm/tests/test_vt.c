/*
 * test_vt.c -- the terminal emulation core
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../vt.h"
#include "test.h"

#include <stdlib.h>
#include <unistd.h>

static char answer[256];
static char titleSeen[256];
static int bells;
static char clipSeen[256];
static char clipWhich[8];
static size_t clipLen;

static void onWrite(void *d, const char *bytes, size_t len)
{
	(void)d;
	strncat(answer, bytes, len < sizeof(answer) - strlen(answer) - 1 ? len : 0);
}

static void onTitle(void *d, const char *t)
{
	(void)d;
	strncpy(titleSeen, t, sizeof(titleSeen) - 1);
}

static void onBell(void *d)
{
	(void)d;
	bells++;
}

static void onClipboard(void *d, char which, const char *text, size_t len)
{
	size_t n = strlen(clipWhich);

	(void)d;
	if (n < sizeof(clipWhich) - 1)
		clipWhich[n] = which;
	strncpy(clipSeen, text, sizeof(clipSeen) - 1);
	clipLen = len;
}

/* the colors as the view keeps them: 0-255, then the text, background, cursor */
static unsigned short colors[259][3];
static int colorSets;

static int colorIndex(int which, int index)
{
	return which == VT_COLOR_PALETTE ? index : 256 + which - VT_COLOR_FG;
}

static int onGetColor(void *d, int which, int index, unsigned short rgb[3])
{
	(void)d;
	memcpy(rgb, colors[colorIndex(which, index)], sizeof(colors[0]));
	return 1;
}

/* "#rrggbb" set, NULL back to 0 (as configured here) */
static void onSetColor(void *d, int which, int index, const char *spec)
{
	unsigned short *c = colors[colorIndex(which, index)];
	unsigned r = 0, g = 0, b = 0;

	(void)d;
	colorSets++;
	if (spec && sscanf(spec, "#%2x%2x%2x", &r, &g, &b) != 3)
		return;
	c[0] = (unsigned short)(r * 257);
	c[1] = (unsigned short)(g * 257);
	c[2] = (unsigned short)(b * 257);
}

static void onPixelSize(void *d, int *w, int *h, int *cw, int *ch)
{
	(void)d;
	*cw = 9;
	*ch = 17;
	*w = 90;
	*h = 85;
}

static char notified[256];

static void onNotify(void *d, const char *title, const char *body)
{
	(void)d;
	snprintf(notified, sizeof(notified), "%s|%s", title ? title : "(none)", body);
}

static VT *make(int cols, int rows)
{
	VTCallbacks cb;

	memset(&cb, 0, sizeof(cb));
	cb.write = onWrite;
	cb.title = onTitle;
	cb.bell = onBell;
	cb.clipboard = onClipboard;
	cb.getColor = onGetColor;
	cb.setColor = onSetColor;
	cb.pixelSize = onPixelSize;
	cb.notify = onNotify;
	answer[0] = 0;
	return vt_new(cols, rows, 100, &cb);
}

static void feed(VT *vt, const char *s)
{
	vt_write(vt, s, strlen(s));
}

/* the text of a row, empty cells as spaces, trailing spaces cut */
static const char *row(VT *vt, int r)
{
	static char buf[512];
	VTLine *l = vt_line(vt, r);
	int x, n = 0;

	for (x = 0; l && x < vt_cols(vt) && n < 500; x++) {
		uint32_t c = l->cells[x].ch;

		if (l->cells[x].attr & VT_WIDE_CONT)
			continue;
		if (c == 0)
			c = ' ';
		if (c < 0x80) {
			buf[n++] = (char)c;
		} else if (c < 0x800) {
			buf[n++] = (char)(0xc0 | (c >> 6));
			buf[n++] = (char)(0x80 | (c & 0x3f));
		} else if (c < 0x10000) {
			buf[n++] = (char)(0xe0 | (c >> 12));
			buf[n++] = (char)(0x80 | ((c >> 6) & 0x3f));
			buf[n++] = (char)(0x80 | (c & 0x3f));
		} else {
			buf[n++] = (char)(0xf0 | (c >> 18));
			buf[n++] = (char)(0x80 | ((c >> 12) & 0x3f));
			buf[n++] = (char)(0x80 | ((c >> 6) & 0x3f));
			buf[n++] = (char)(0x80 | (c & 0x3f));
		}
	}
	while (n > 0 && buf[n - 1] == ' ')
		n--;
	buf[n] = 0;
	return buf;
}

static void testText(void)
{
	VT *vt = make(10, 3);
	int x, y, vis;

	feed(vt, "hello\r\nação");
	CHECK_STR(row(vt, 0), "hello");
	CHECK_STR(row(vt, 1), "ação");
	vt_cursor(vt, &x, &y, &vis);
	CHECK_INT(x, 4);
	CHECK_INT(y, 1);
	/* autowrap */
	feed(vt, "\r\n0123456789AB");
	CHECK_STR(row(vt, 1), "0123456789");
	CHECK_STR(row(vt, 2), "AB");
	CHECK_STR(row(vt, 0), "ação");
	CHECK(vt_line(vt, 1)->wrapped);
	/* scrolled into the scrollback */
	CHECK_INT(vt_scrollback_count(vt), 1);
	CHECK_STR(row(vt, -1), "hello");
	vt_free(vt);
}

static void testCursorAndErase(void)
{
	VT *vt = make(10, 5);

	feed(vt, "\033[2J\033[3;4HX\033[1;1HA\033[5;10HZ");
	CHECK_STR(row(vt, 2), "   X");
	CHECK_STR(row(vt, 0), "A");
	CHECK_STR(row(vt, 4), "         Z");
	feed(vt, "\033[3;1Habcdefghij\033[3;5H\033[K");
	CHECK_STR(row(vt, 2), "abcd");
	feed(vt, "\033[3;3H\033[1K");
	CHECK_STR(row(vt, 2), "   d");
	feed(vt, "\033[3;1H123\033[1;1H\033[2P");
	CHECK_STR(row(vt, 0), "");
	feed(vt, "\033[3;1H\033[2@");
	CHECK_STR(row(vt, 2), "  123d");
	feed(vt, "\033[3;1H\033[3X");
	CHECK_STR(row(vt, 2), "   23d");
	vt_free(vt);
}

static void testScrollRegion(void)
{
	VT *vt = make(5, 5);

	feed(vt, "1\r\n2\r\n3\r\n4\r\n5");
	feed(vt, "\033[2;4r\033[4;1H\n");
	CHECK_STR(row(vt, 0), "1");
	CHECK_STR(row(vt, 1), "3");
	CHECK_STR(row(vt, 2), "4");
	CHECK_STR(row(vt, 3), "");
	CHECK_STR(row(vt, 4), "5");
	/* inside a region nothing goes to the scrollback */
	CHECK_INT(vt_scrollback_count(vt), 0);
	feed(vt, "\033[2;1H\033M");
	CHECK_STR(row(vt, 1), "");
	CHECK_STR(row(vt, 2), "3");
	feed(vt, "\033[r\033[1;1H\033[L");
	CHECK_STR(row(vt, 0), "");
	CHECK_STR(row(vt, 1), "1");
	feed(vt, "\033[M");
	CHECK_STR(row(vt, 0), "1");
	vt_free(vt);
}

static void testSGR(void)
{
	VT *vt = make(20, 2);
	VTCell *c;

	feed(vt, "\033[1;31;44mA\033[0m\033[38;5;200mB\033[38;2;10;20;30;48:2::1:2:3mC\033[7;4mD\033[mE");
	c = vt_line(vt, 0)->cells;
	CHECK(c[0].attr & VT_BOLD);
	CHECK_INT(c[0].fg, 1);
	CHECK_INT(c[0].bg, 4);
	CHECK_INT(c[1].fg, 200);
	CHECK_INT(c[1].attr, 0);
	CHECK_INT(c[2].fg, VT_RGB(10, 20, 30));
	CHECK_INT(c[2].bg, VT_RGB(1, 2, 3));
	CHECK(c[3].attr & VT_REVERSE);
	CHECK(c[3].attr & VT_UNDERLINE);
	CHECK_INT(c[4].attr, 0);
	CHECK_INT(c[4].fg, VT_DEFAULT_FG);
	feed(vt, "\033[92;103mF");
	CHECK_INT(c[5].fg, 10);
	CHECK_INT(c[5].bg, 11);
	vt_free(vt);
}

/* SGR 4:n, 21, 24 and the underline's color, 58 and 59 */
static void testUnderlines(void)
{
	VT *vt = make(20, 2);
	VTCell *c;

	feed(vt, "\033[4:3;58;2;1;2;3mA\033[58:2::4:5:6;4:4mB\033[59;21mC\033[4:5;58;5;9mD"
		 "\033[4:0mE\033[4mF\033[24mG\033[4:2m\033[0mH");
	c = vt_line(vt, 0)->cells;
	CHECK(c[0].attr & VT_UNDERLINE);
	CHECK_INT(VT_UL_STYLE(c[0].attr), VT_UL_CURLY);
	CHECK_INT(c[0].ul, VT_RGB(1, 2, 3));
	CHECK_INT(VT_UL_STYLE(c[1].attr), VT_UL_DOTTED);
	CHECK_INT(c[1].ul, VT_RGB(4, 5, 6));
	CHECK_INT(VT_UL_STYLE(c[2].attr), VT_UL_DOUBLE);
	CHECK_INT(c[2].ul, VT_DEFAULT_FG);
	CHECK_INT(VT_UL_STYLE(c[3].attr), VT_UL_DASHED);
	CHECK_INT(c[3].ul, 9);
	CHECK_INT(c[4].attr, 0);
	CHECK(c[5].attr & VT_UNDERLINE);
	CHECK_INT(VT_UL_STYLE(c[5].attr), VT_UL_SINGLE);
	CHECK_INT(c[6].attr, 0);
	CHECK_INT(c[7].attr, 0);
	CHECK_INT(c[7].ul, VT_DEFAULT_FG);
	vt_free(vt);
}

/* OSC 8: the cells of a link, the same id found again, the addresses refused */
static void testLinks(void)
{
	VT *vt = make(20, 2);
	VTCell *c;
	char buf[64];
	int i;

	feed(vt, "\033]8;;https://example.org/a\033\\ab\033]8;;\033\\c"
		 "\033]8;id=x:k=v;https://example.org/b\007d\033]8;;\007e"
		 "\033]8;id=x;https://example.org/b\007f\033]8;;javascript:alert(1)\007g"
		 "\033]8;;file://elsewhere/etc/passwd\007h\033]8;;file:///tmp/x\007i\033]8;;\007");
	c = vt_line(vt, 0)->cells;
	CHECK(c[0].link != 0);
	CHECK_INT(c[1].link, c[0].link);
	CHECK_STR(vt_link_uri(vt, c[0].link), "https://example.org/a");
	CHECK_INT(c[2].link, 0);
	CHECK_STR(vt_link_uri(vt, c[3].link), "https://example.org/b");
	CHECK_INT(c[4].link, 0);
	CHECK_INT(c[5].link, c[3].link);	/* the same id and address: the same link */
	CHECK_INT(c[6].link, 0);		/* not an address a click opens */
	CHECK_INT(c[7].link, 0);		/* a file of another computer */
	CHECK_STR(vt_link_uri(vt, c[8].link), "file:///tmp/x");
	CHECK(vt_link_uri(vt, 0) == NULL);
	/* more links than a cell can number: those no cell shows are dropped */
	for (i = 0; i < 70000; i++) {
		snprintf(buf, sizeof(buf), "\033]8;;https://example.org/%d\007x\033]8;;\007\r\n", i);
		feed(vt, buf);
	}
	c = vt_line(vt, 0)->cells;
	CHECK(c[0].link != 0);
	CHECK_STR(vt_link_uri(vt, c[0].link), "https://example.org/69999");
	vt_free(vt);
}

/* OSC 22: the pointer's shape a program asks for, replaced, pushed, popped, reset */
static void testPointerShape(void)
{
	VT *vt = make(10, 3);

	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_NONE);
	feed(vt, "\033]22;text\033\\");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_TEXT);
	feed(vt, "\033]22;left_ptr\007");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_DEFAULT);
	feed(vt, "\033]22;>pointer,hand2\033\\");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_HAND);
	feed(vt, "\033]22;<\033\\");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_DEFAULT);
	feed(vt, "\033]22;no-such-shape\033\\");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_DEFAULT);
	feed(vt, "\033]22;ew-resize\033\\");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_RESIZE_H);
	feed(vt, "\033]22;\033\\");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_NONE);
	feed(vt, "\033]22;text\033\\\033c");
	CHECK_INT(vt_pointer_shape(vt), VT_POINTER_NONE);
	vt_free(vt);
}

static void testAltScreenAndModes(void)
{
	VT *vt = make(10, 3);

	feed(vt, "main");
	feed(vt, "\033[?1049h");
	CHECK(vt_alt_screen(vt));
	CHECK_STR(row(vt, 0), "");
	feed(vt, "alt");
	feed(vt, "\033[?1049l");
	CHECK(!vt_alt_screen(vt));
	CHECK_STR(row(vt, 0), "main");
	feed(vt, "\033[?1h\033[?2004h\033[?1002h\033[?1006h\033[?25l");
	CHECK(vt_app_cursor(vt));
	CHECK(vt_bracketed_paste(vt));
	CHECK_INT(vt_mouse_mode(vt), VT_MOUSE_BUTTON);
	CHECK(vt_mouse_sgr(vt));
	{
		int x, y, vis;

		vt_cursor(vt, &x, &y, &vis);
		CHECK(!vis);
	}
	feed(vt, "\033[4 q");
	CHECK_INT(vt_cursor_style(vt), 4);
	vt_free(vt);
}

static void testReplies(void)
{
	VT *vt = make(10, 5);

	feed(vt, "\033[3;4H\033[6n");
	CHECK_STR(answer, "\033[3;4R");
	answer[0] = 0;
	feed(vt, "\033[c");
	CHECK_STR(answer, "\033[?62;4;22c");
	answer[0] = 0;
	feed(vt, "\033]2;my title\007\033]0;other\033\\");
	CHECK_STR(titleSeen, "other");
	CHECK_STR(vt_title(vt), "other");
	feed(vt, "\007");
	CHECK_INT(bells, 1);
	vt_free(vt);
}

/* mode 2026 and DECRQM */
static void testSyncAndModes(void)
{
	VT *vt = make(10, 5);

	CHECK_INT(vt_synchronized(vt), 0);
	feed(vt, "\033[?2026h");
	CHECK_INT(vt_synchronized(vt), 1);
	feed(vt, "\033[?2026$p");
	CHECK_STR(answer, "\033[?2026;1$y");
	answer[0] = 0;
	feed(vt, "\033[?2026l\033[?2026$p");
	CHECK_INT(vt_synchronized(vt), 0);
	CHECK_STR(answer, "\033[?2026;2$y");
	answer[0] = 0;
	feed(vt, "\033[?2004h\033[?2004$p\033[4$p\033[?9999$p");
	CHECK_STR(answer, "\033[?2004;1$y\033[4;2$y\033[?9999;0$y");
	vt_free(vt);
}

/* XTVERSION, DECRQSS, XTGETTCAP; a DCS not known, or cut, answered nothing */
static void testCapabilities(void)
{
	VT *vt = make(10, 5);

	feed(vt, "\033[>q");
	CHECK_STR(answer, "\033P>|wterm " WTERM_VERSION "\033\\");
	answer[0] = 0;
	feed(vt, "\033[1;4:3;38;5;200;41;58;2;1;2;3m\033P$qm\033\\");
	CHECK_STR(answer, "\033P1$r0;1;4:3;38:5:200;41;58:2::1:2:3m\033\\");
	answer[0] = 0;
	feed(vt, "\033[0;93;48;2;9;8;7m\033P$qm\033\\");
	CHECK_STR(answer, "\033P1$r0;93;48:2::9:8:7m\033\\");
	answer[0] = 0;
	feed(vt, "\033[2;4r\033[5 q\033P$qr\033\\\033P$q q\033\\\033P$qx\033\\");
	CHECK_STR(answer, "\033P1$r2;4r\033\\\033P1$r5 q\033\\\033P0$r\033\\");
	answer[0] = 0;
	vt_set_term_name(vt, "xterm-256color");
	/* TN, Co, a name not known */
	feed(vt, "\033P+q544E;436F;5A5A\033\\");
	CHECK_STR(answer, "\033P1+r544E=787465726D2D323536636F6C6F72\033\\"
		  "\033P1+r436F=323536\033\\\033P0+r5A5A\033\\");
	answer[0] = 0;
	feed(vt, "\033Pzz\033\\\033P$qm\030x");	/* not known; cancelled by CAN */
	CHECK_STR(answer, "");
	CHECK_STR(row(vt, 0), "x");
	vt_free(vt);
}

/* CSI 22 t, 23 t: the titles pushed and brought back; 14, 16, 18 t: the sizes */
static void testWindowOps(void)
{
	VT *vt = make(10, 5);
	int i;

	feed(vt, "\033]2;first\007\033[22;0t\033]2;second\007\033[22t\033]2;third\007");
	CHECK_STR(vt_title(vt), "third");
	/* the bytes of a picture (cat of a JPEG): valid UTF-8, no controls, for the window and the session */
	feed(vt, "\033]2;a\xff\xc3" "b\x01" "c\xc3\xa7\xed\xa0\x80\007");
	CHECK_STR(vt_title(vt), "a\xef\xbf\xbd\xef\xbf\xbd" "bc\xc3\xa7\xef\xbf\xbd");
	feed(vt, "\033]2;third\007");
	feed(vt, "\033[23;0t");
	CHECK_STR(vt_title(vt), "second");
	CHECK_STR(titleSeen, "second");
	feed(vt, "\033[23t\033[23t");	/* the last pop: nothing left */
	CHECK_STR(vt_title(vt), "first");
	/* more than the stack holds: the oldest dropped */
	for (i = 0; i < 12; i++) {
		char buf[32];

		snprintf(buf, sizeof(buf), "\033]2;t%d\007\033[22t", i);
		feed(vt, buf);
	}
	for (i = 0; i < 12; i++)
		feed(vt, "\033[23t");
	CHECK_STR(vt_title(vt), "t2");
	answer[0] = 0;
	feed(vt, "\033[14t\033[16t\033[18t\033[9t");	/* 9: maximize, left to the window manager */
	CHECK_STR(answer, "\033[4;85;90t\033[6;17;9t\033[8;5;10t");
	vt_free(vt);
}

/* OSC 7 the folder, OSC 133 the marks on the next cell, OSC 9 and 777 the notifications */
static void testShellIntegration(void)
{
	VT *vt = make(20, 4);
	char host[256], buf[600];
	VTCell *c;

	CHECK(vt_cwd(vt) == NULL);
	feed(vt, "\033]7;file:///home/me/a%20b\007");
	CHECK_STR(vt_cwd(vt) ? vt_cwd(vt) : "", "/home/me/a b");
	feed(vt, "\033]7;file://elsewhere.example/tmp\007");	/* another computer's: not taken */
	CHECK_STR(vt_cwd(vt) ? vt_cwd(vt) : "", "/home/me/a b");
	if (gethostname(host, sizeof(host)) == 0) {
		host[sizeof(host) - 1] = 0;
		snprintf(buf, sizeof(buf), "\033]7;file://%s/tmp\007", host);
		feed(vt, buf);
		CHECK_STR(vt_cwd(vt) ? vt_cwd(vt) : "", "/tmp");
	}
	feed(vt, "\033]133;A\007$ \033]133;B\007ls\r\n\033]133;C\007out\r\n\033]133;D;0\007");
	c = vt_line(vt, 0)->cells;
	CHECK(c[0].attr & VT_PROMPT_START);
	CHECK(!(c[1].attr & VT_PROMPT_START));
	c = vt_line(vt, 1)->cells;
	CHECK(c[0].attr & VT_OUTPUT_START);
	feed(vt, "\033[1mX\033[0m");	/* the marks are not graphic renditions */
	CHECK_INT(vt_line(vt, 2)->cells[0].attr, VT_BOLD);
	feed(vt, "\033]9;done\007");
	CHECK_STR(notified, "(none)|done");
	notified[0] = 0;
	feed(vt, "\033]9;4;1;50\007");	/* a progress, not a message */
	CHECK_STR(notified, "");
	feed(vt, "\033]777;notify;Build;finished\033\\");
	CHECK_STR(notified, "Build|finished");
	vt_free(vt);
}

/* sixel: colors (RGB, HLS), repeats, the size given, transparency; held by cells, gone under text */
static void testSixel(void)
{
	VT *vt = make(10, 5);	/* cells of 9 x 17 pixels (onPixelSize) */
	const uint32_t *px;
	int w, h, cw, ch;
	VTCell *c;

	/* red, 4 x 12 (two bands of 6): one cell; the cursor on the row after it */
	feed(vt, "ab\r\n\033Pq#1;2;100;0;0#1~~~~-~~~~\033\\");
	c = vt_line(vt, 1)->cells;
	CHECK(c[0].image != 0);
	CHECK_INT(c[0].tile, 0);
	CHECK_INT(c[1].image, 0);
	px = vt_image(vt, c[0].image, &w, &h, &cw, &ch);
	CHECK(px != NULL);
	CHECK_INT(w, 4);
	CHECK_INT(h, 12);
	CHECK_INT(cw, 9);
	CHECK_INT(ch, 17);
	CHECK_INT(px ? px[0] : 0, 0xffff0000);
	CHECK_INT(px ? px[11 * 4 + 3] : 0, 0xffff0000);
	{
		int x, y, vis;

		vt_cursor(vt, &x, &y, &vis);
		CHECK_INT(y, 2);
		CHECK_INT(x, 0);
	}
	/* 20 x 40 given ("), green by HLS (hue 240), a run of 10 (!): 3 x 3 cells from column 2 */
	feed(vt, "\033[1;3H\033P0;1;0q\"1;1;20;40#2;1;240;50;100#2!10~\033\\");
	c = vt_line(vt, 0)->cells;
	CHECK(c[2].image != 0);
	CHECK_INT(c[4].tile, 2);
	CHECK_INT(vt_line(vt, 2)->cells[3].tile, 2 << 16 | 1);
	px = vt_image(vt, c[2].image, &w, &h, &cw, &ch);
	CHECK_INT(w, 20);
	CHECK_INT(h, 40);
	CHECK_INT(px ? px[0] : 0, 0xff00ff00);
	CHECK_INT(px ? px[10] : 1, 0);	/* not drawn, P2 = 1: transparent */
	CHECK_STR(row(vt, 0), "ab");	/* the text before it kept */
	/* text written over a cell: its part of the picture gone */
	feed(vt, "\033[1;3Hx");
	CHECK_INT(vt_line(vt, 0)->cells[2].image, 0);
	CHECK(vt_line(vt, 0)->cells[3].image != 0);
	/* the width changed (a zoom): the rows joined and cut again keep their pictures */
	vt_resize(vt, 9, 5);
	CHECK(vt_line(vt, 0)->cells[3].image != 0);
	CHECK(vt_line(vt, 2)->cells[3].image != 0);
	vt_resize(vt, 10, 5);
	/* cancelled by CAN: nothing */
	feed(vt, "\033[5;1H\033Pq#1~~\030z");
	CHECK_INT(vt_line(vt, 4)->cells[0].image, 0);
	CHECK_STR(row(vt, 4), "z");
	answer[0] = 0;
	feed(vt, "\033[?1;1;0S\033[?2;1;0S\033[?3;1;0S");
	CHECK_STR(answer, "\033[?1;0;1024S\033[?2;0;90;85S\033[?3;1S");
	vt_free(vt);
}

static void base64(const unsigned char *in, size_t n, char *out)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i;

	for (i = 0; i < n; i += 3) {
		unsigned v = (unsigned)in[i] << 16 | (i + 1 < n ? (unsigned)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);

		*out++ = t[v >> 18 & 63];
		*out++ = t[v >> 12 & 63];
		*out++ = i + 1 < n ? t[v >> 6 & 63] : '=';
		*out++ = i + 2 < n ? t[v & 63] : '=';
	}
	*out = 0;
}

/* the kitty graphics protocol: query, transmit and show, chunks, put, files, delete, the answers */
static void testKittyGraphics(void)
{
	VT *vt = make(10, 5);	/* cells of 9 x 17 */
	const char *red4 = "/wAA//8AAP//AAD//wAA/w==";	/* 2 x 2 RGBA, red */
	char buf[512], path[] = "/tmp/wterm-tty-graphics-protocol-XXXXXX", b64[128];
	const uint32_t *px;
	int w, h, cw, ch, x, y, vis, fd;
	VTCell *c;

	feed(vt, "\033_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\033\\");
	CHECK_STR(answer, "\033_Gi=31;OK\033\\");
	answer[0] = 0;
	snprintf(buf, sizeof(buf), "\033_Ga=T,i=5,s=2,v=2,f=32;%s\033\\", red4);
	feed(vt, buf);
	CHECK_STR(answer, "\033_Gi=5;OK\033\\");
	c = vt_line(vt, 0)->cells;
	CHECK(c[0].image != 0);
	px = vt_image(vt, c[0].image, &w, &h, &cw, &ch);
	CHECK_INT(w, 2);
	CHECK_INT(px ? px[3] : 0, 0xffff0000);
	vt_cursor(vt, &x, &y, &vis);
	CHECK_INT(x, 1);	/* after its column, on its row */
	CHECK_INT(y, 0);
	/* in two chunks, the keys in the first; quiet (q=1): no OK */
	answer[0] = 0;
	feed(vt, "\033_Ga=T,i=6,q=1,s=2,v=2,f=32,m=1;/wAA//8A\033\\\033_Gm=0;AP//AAD//wAA/w==\033\\");
	CHECK_STR(answer, "");
	CHECK(vt_line(vt, 0)->cells[1].image != 0);
	/* the first put again, 2 x 1 cells: scaled to 18 x 17 */
	feed(vt, "\033[2;3H\033_Ga=p,i=5,c=2,r=1\033\\");
	c = vt_line(vt, 1)->cells;
	CHECK(c[2].image != 0 && c[3].image != 0);
	px = vt_image(vt, c[2].image, &w, &h, &cw, &ch);
	CHECK_INT(w, 18);
	CHECK_INT(h, 17);
	/* C=1: the cursor stays */
	feed(vt, "\033[3;1H\033_Ga=p,i=5,C=1\033\\");
	vt_cursor(vt, &x, &y, &vis);
	CHECK_INT(x, 0);
	CHECK_INT(y, 2);
	/* errors, and q=2 for none */
	answer[0] = 0;
	feed(vt, "\033_Ga=p,i=99\033\\\033_Ga=T,i=7,f=24;AAAA\033\\\033_Ga=p,i=98,q=2\033\\");
	CHECK_STR(answer, "\033_Gi=99;ENOENT:no such image\033\\\033_Gi=7;EINVAL:no size\033\\");
	/* a temporary file of the protocol: read, then removed */
	fd = mkstemp(path);
	if (fd >= 0) {
		static const unsigned char blue[12] = { 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255 };

		CHECK(write(fd, blue, sizeof(blue)) == (ssize_t)sizeof(blue));
		close(fd);
		base64((const unsigned char *)path, strlen(path), b64);
		answer[0] = 0;
		snprintf(buf, sizeof(buf), "\033[4;1H\033_Ga=T,i=8,t=t,f=24,s=2,v=2;%s\033\\", b64);
		feed(vt, buf);
		CHECK_STR(answer, "\033_Gi=8;OK\033\\");
		px = vt_image(vt, vt_line(vt, 3)->cells[0].image, &w, &h, &cw, &ch);
		CHECK_INT(px ? px[0] : 0, 0xff0000ff);
		CHECK(access(path, F_OK) != 0);
	}
	/* taken off by id (5: its three placements), then all of them and their data */
	feed(vt, "\033_Ga=d,d=i,i=5\033\\");
	CHECK_INT(vt_line(vt, 0)->cells[0].image, 0);
	CHECK_INT(vt_line(vt, 1)->cells[2].image, 0);
	CHECK(vt_line(vt, 0)->cells[1].image != 0);	/* 6 stays */
	feed(vt, "\033_Ga=d,d=A\033\\");
	CHECK_INT(vt_line(vt, 0)->cells[1].image, 0);
	answer[0] = 0;
	feed(vt, "\033_Ga=p,i=6\033\\");
	CHECK_STR(answer, "\033_Gi=6;ENOENT:no such image\033\\");
	vt_free(vt);
}

/* OSC 4, 10, 11, 12 asked and set; 104, 110... back */
static void testColors(void)
{
	VT *vt = make(10, 5);

	memset(colors, 0, sizeof(colors));
	colors[256][0] = colors[256][1] = colors[256][2] = 0xe5e5;
	feed(vt, "\033]10;?\007");
	CHECK_STR(answer, "\033]10;rgb:e5e5/e5e5/e5e5\007");
	answer[0] = 0;
	feed(vt, "\033]4;1;#ff0000;2;?\033\\");	/* set one, ask another; ST answered with ST */
	CHECK_INT(colors[1][0], 0xffff);
	CHECK_STR(answer, "\033]4;2;rgb:0000/0000/0000\033\\");
	answer[0] = 0;
	feed(vt, "\033]11;#102030;#405060\007\033]12;?\007");	/* 11, then 12 */
	CHECK_INT(colors[257][0], 0x1010);
	CHECK_STR(answer, "\033]12;rgb:4040/5050/6060\007");
	colorSets = 0;
	feed(vt, "\033]104;1\007");
	CHECK_INT(colors[1][0], 0);
	CHECK_INT(colorSets, 1);
	feed(vt, "\033]4\007\033]10\007\033]4;\007");	/* nothing: ignored */
	feed(vt, "\033]111\007\033]104\007");
	CHECK_INT(colors[257][0], 0);
	CHECK_INT(colorSets, 1 + 1 + 256);
	vt_free(vt);
}

static void clipReset(void)
{
	clipSeen[0] = 0;
	clipWhich[0] = 0;
	clipLen = 0;
}

static void testClipboard(void)
{
	VT *vt = make(10, 5);
	char *big;
	size_t i, n;

	clipReset();
	feed(vt, "\033]52;c;aGVsbG8gd29ybGQ=\007");	/* "hello world", BEL */
	CHECK_STR(clipSeen, "hello world");
	CHECK_STR(clipWhich, "c");
	CHECK_INT((int)clipLen, 11);

	clipReset();
	feed(vt, "\033]52;p;w6k=\033\\");	/* UTF-8 "é", ST */
	CHECK_STR(clipSeen, "\xc3\xa9");
	CHECK_STR(clipWhich, "p");

	clipReset();
	feed(vt, "\033]52;;YQ\007");	/* no selection named, no padding */
	CHECK_STR(clipSeen, "a");
	CHECK_STR(clipWhich, "c");

	clipReset();
	feed(vt, "\033]52;pc;Yg==\007");	/* both */
	CHECK_STR(clipWhich, "cp");

	clipReset();
	feed(vt, "\033]52;c;?\007");	/* a read: never answered */
	feed(vt, "\033]52;c;not base64!\007");
	feed(vt, "\033]52;0;YQ==\007");	/* a cut buffer */
	CHECK_STR(clipWhich, "");
	CHECK_STR(answer, "");
	CHECK_STR(row(vt, 0), "");

	/* longer than the titles' 4096 bytes */
	n = 100000;
	big = malloc(n + 32);
	strcpy(big, "\033]52;c;");
	for (i = strlen(big); i < n; i++)
		big[i] = 'Q';	/* QQQQ: three bytes 0x41 'A'... */
	big[n] = 7;
	clipReset();
	vt_write(vt, big, n + 1);
	CHECK_INT((int)clipLen, (int)((n - 7) / 4 * 3));
	CHECK_INT(clipSeen[0], 'A');

	/* too long: dropped, not cut */
	clipReset();
	free(big);
	n = (1u << 20) + 100;
	big = malloc(n + 1);
	strcpy(big, "\033]52;c;");
	for (i = strlen(big); i < n; i++)
		big[i] = 'Q';
	big[n] = 7;
	vt_write(vt, big, n + 1);
	free(big);
	CHECK_STR(clipWhich, "");

	/* titles after it as before */
	feed(vt, "\033]2;after\007");
	CHECK_STR(titleSeen, "after");
	feed(vt, "ok");
	CHECK_STR(row(vt, 0), "ok");
	vt_free(vt);
}

static void testCharsetsAndWide(void)
{
	VT *vt = make(10, 2);

	feed(vt, "\033(0lqk\033(B");
	CHECK_STR(row(vt, 0), "┌─┐");
	feed(vt, "\r\n界a");
	CHECK(vt_line(vt, 1)->cells[0].attr & VT_WIDE);
	CHECK(vt_line(vt, 1)->cells[1].attr & VT_WIDE_CONT);
	CHECK_INT(vt_line(vt, 1)->cells[2].ch, 'a');
	/* a wide character at the last column wraps */
	feed(vt, "\033[2;10H界");
	CHECK_INT(vt_line(vt, 1)->cells[9].ch, 0);
	/* combining marks keep the base character */
	feed(vt, "\033[1;1He\xcc\x81x");
	CHECK_INT(vt_line(vt, 0)->cells[0].comb, 0x301);
	/* the wrap above scrolled "界a" to row 0; e and x replace the wide char */
	CHECK_STR(row(vt, 0), "exa");
	CHECK_INT(vt_wcwidth(0x301), 0);
	CHECK_INT(vt_wcwidth(0x754c), 2);
	vt_free(vt);
}

static void testResize(void)
{
	VT *vt = make(10, 4);
	int x, y, vis;

	feed(vt, "a\r\nb\r\nc\r\nd");
	vt_resize(vt, 5, 2);
	CHECK_STR(row(vt, 0), "c");
	CHECK_STR(row(vt, 1), "d");
	CHECK_INT(vt_scrollback_count(vt), 2);
	vt_cursor(vt, &x, &y, &vis);
	CHECK_INT(y, 1);
	/* growing brings the lines back */
	vt_resize(vt, 20, 4);
	CHECK_STR(row(vt, 0), "a");
	CHECK_STR(row(vt, 3), "d");
	CHECK_INT(vt_scrollback_count(vt), 0);
	feed(vt, "\033[4;1H0123456789012345678");
	CHECK_STR(row(vt, 3), "0123456789012345678");
	vt_free(vt);
}

static void testReflow(void)
{
	VT *vt = make(10, 4);
	int x, y, vis;

	/* a 15 column line wraps at 10 */
	feed(vt, "$ 0123456789ABC");
	CHECK_STR(row(vt, 0), "$ 01234567");
	CHECK_STR(row(vt, 1), "89ABC");
	/* wider: one line again, the cursor right after it */
	vt_resize(vt, 20, 4);
	CHECK_STR(row(vt, 0), "$ 0123456789ABC");
	CHECK_STR(row(vt, 1), "");
	vt_cursor(vt, &x, &y, &vis);
	CHECK_INT(x, 15);
	CHECK_INT(y, 0);
	/* narrower: three rows of 6 */
	vt_resize(vt, 6, 4);
	CHECK_STR(row(vt, 0), "$ 0123");
	CHECK_STR(row(vt, 1), "456789");
	CHECK_STR(row(vt, 2), "ABC");
	vt_cursor(vt, &x, &y, &vis);
	CHECK_INT(x, 3);
	CHECK_INT(y, 2);
	/* typing continues the same line; a real line break stays a break */
	feed(vt, "D\r\nnext");
	vt_resize(vt, 30, 4);
	CHECK_STR(row(vt, 0), "$ 0123456789ABCD");
	CHECK_STR(row(vt, 1), "next");
	/* a wide character does not split at the edge */
	feed(vt, "\r\n1234\xe7\x95\x8c");	/* 1234界 */
	vt_resize(vt, 5, 6);
	CHECK_STR(row(vt, 4), "1234");
	CHECK_STR(row(vt, 5), "界");
	vt_free(vt);
}

static void testReflowScrollback(void)
{
	VT *vt = make(8, 2);
	int i;

	/* long lines pushed into the scrollback come back joined */
	for (i = 0; i < 3; i++)
		feed(vt, "abcdefghijkl\r\n");
	feed(vt, "$");
	vt_resize(vt, 12, 2);
	CHECK_STR(row(vt, -1), "abcdefghijkl");
	CHECK_STR(row(vt, 0), "abcdefghijkl");
	CHECK_STR(row(vt, 1), "$");
	CHECK_INT(vt_scrollback_count(vt), 2);
	vt_free(vt);
}

/* the cell of a picture: its tile (row, column), -1 when none */
static int tileAt(VT *vt, int r, int c)
{
	VTLine *l = vt_line(vt, r);

	if (l == NULL || c >= l->width || !l->cells[c].image)
		return -1;
	return (int)(l->cells[c].tile >> 16) * 100 + (int)(l->cells[c].tile & 0xffff);
}

/* a picture is not cut in strips by a narrower window: its rows stay whole, the part past
 * the right side hidden, and shown again wider, from the scrollback too; erased all of it */
static void testReflowPicture(void)
{
	VT *vt = make(20, 4);	/* cells of 9 x 17 */
	const char *red4 = "/wAA//8AAP//AAD//wAA/w==";	/* 2 x 2 RGBA, red */
	char buf[256];
	int c;

	/* 10 x 2 cells, then text below it */
	snprintf(buf, sizeof(buf), "\033_Ga=t,i=5,s=2,v=2,f=32,q=2;%s\033\\\033_Ga=p,i=5,c=10,r=2,q=2\033\\\r\nok", red4);
	feed(vt, buf);
	CHECK_INT(tileAt(vt, 1, 9), 109);
	vt_resize(vt, 6, 4);
	for (c = 0; c < 10; c++) {
		CHECK_INT(tileAt(vt, 0, c), c);
		CHECK_INT(tileAt(vt, 1, c), 100 + c);
	}
	CHECK_INT(tileAt(vt, 2, 0), -1);
	CHECK_STR(row(vt, 2), "ok");
	/* to the scrollback while narrow, and back wide */
	feed(vt, "\r\n1\r\n2\r\n3");
	vt_resize(vt, 20, 4);
	CHECK_INT(tileAt(vt, -2, 9), 9);
	CHECK_INT(tileAt(vt, -1, 9), 109);
	CHECK_INT(tileAt(vt, -1, 10), -1);
	CHECK_STR(row(vt, 0), "ok");
	vt_free(vt);

	/* cleared while narrow: nothing of it left past the side */
	vt = make(20, 4);
	snprintf(buf, sizeof(buf), "\033_Ga=T,s=2,v=2,f=32,q=2;%s\033\\\033_Ga=t,i=5,s=2,v=2,f=32,q=2;%s\033\\"
		 "\033[H\033_Ga=p,i=5,c=10,r=1,q=2\033\\", red4, red4);
	feed(vt, buf);
	CHECK_INT(tileAt(vt, 0, 9), 9);
	vt_resize(vt, 6, 4);
	feed(vt, "\033[2J");
	vt_resize(vt, 20, 4);
	CHECK_INT(vt_scrollback_count(vt), 0);
	for (c = 0; c < 20; c++)
		CHECK_INT(tileAt(vt, 0, c), -1);
	vt_free(vt);
}

/* what a line editor does once told of the new size: its row cleared, the prompt written again */
static void promptAgain(VT *vt)
{
	feed(vt, "\r\033[K[me@host dir]$ ");
}

/* a file without a line break at its end, then the prompt; narrow and wide again: all of the text stays */
static void testReflowPrompt(void)
{
	static const int widths[] = { 12, 5, 2, 3, 9, 14, 7, 20, 40 };
	VT *vt = make(40, 6);
	unsigned i;

	feed(vt, "first line of the file\r\nthe end of it");
	feed(vt, "\033[?2004h");
	feed(vt, "[me@host dir]$ ");
	for (i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
		vt_resize(vt, widths[i], 6);
		promptAgain(vt);
	}
	CHECK_INT(vt_scrollback_count(vt), 0);
	CHECK_STR(row(vt, 0), "first line of the file");
	CHECK_STR(row(vt, 1), "the end of it");
	CHECK_STR(row(vt, 2), "[me@host dir]$");
	CHECK_STR(row(vt, 3), "");
	vt_free(vt);

	/* one that marks after its prompt, then reads, is left alone */
	vt = make(20, 4);
	feed(vt, "host% \033[?2004h");
	vt_user_input(vt);
	feed(vt, "echo one two");
	vt_resize(vt, 9, 4);
	vt_resize(vt, 20, 4);
	CHECK_STR(row(vt, 0), "host% echo one two");
	vt_free(vt);

	/* the main screen keeps its text while a program has the alternate one */
	vt = make(10, 4);
	feed(vt, "0123456789abc\r\nx\r\ny\033[?1049h");
	vt_resize(vt, 4, 2);
	vt_resize(vt, 20, 4);
	feed(vt, "\033[?1049l");
	CHECK_STR(row(vt, 0), "0123456789abc");
	CHECK_STR(row(vt, 1), "x");
	CHECK_STR(row(vt, 2), "y");
	vt_free(vt);

	/* wide characters cut at an odd width get no space between them */
	vt = make(8, 4);
	feed(vt, "\xe7\x95\x8c\xe7\x95\x8c\xe7\x95\x8c");
	vt_resize(vt, 3, 4);
	vt_resize(vt, 5, 4);
	vt_resize(vt, 8, 4);
	CHECK_STR(row(vt, 0), "\xe7\x95\x8c\xe7\x95\x8c\xe7\x95\x8c");
	vt_free(vt);
}

/* unlimited: every line kept past the first room, the oldest first, through a reflow too */
static void testUnlimitedScrollback(void)
{
	VT *vt = vt_new(20, 4, -1, NULL);
	char line[32];
	int i;

	for (i = 0; i < 5000; i++) {
		snprintf(line, sizeof(line), "line %d\r\n", i);
		feed(vt, line);
	}
	CHECK_INT(vt_scrollback_count(vt), 5000 - 3);
	CHECK_STR(row(vt, -vt_scrollback_count(vt)), "line 0");
	CHECK_STR(row(vt, -1), "line 4996");
	vt_resize(vt, 30, 4);
	CHECK_STR(row(vt, -vt_scrollback_count(vt)), "line 0");
	feed(vt, "more\r\n");
	CHECK_STR(row(vt, -vt_scrollback_count(vt)), "line 0");
	vt_free(vt);
}

static void testGarbage(void)
{
	VT *vt = make(30, 10);
	unsigned seed = 12345;
	int i;
	char buf[4096];

	/* random bytes must never crash or corrupt the state */
	for (i = 0; i < 200; i++) {
		size_t k;

		for (k = 0; k < sizeof(buf); k++) {
			seed = seed * 1103515245u + 12345u;
			buf[k] = (char)(seed >> 16);
		}
		vt_write(vt, buf, sizeof(buf));
		if (i % 50 == 0)
			vt_resize(vt, 10 + i % 40, 3 + i % 20);
	}
	feed(vt, "\033c");
	feed(vt, "ok");
	CHECK_STR(row(vt, 0), "ok");
	vt_free(vt);
}

int main(void)
{
	RUN(testText);
	RUN(testCursorAndErase);
	RUN(testScrollRegion);
	RUN(testSGR);
	RUN(testUnderlines);
	RUN(testLinks);
	RUN(testAltScreenAndModes);
	RUN(testPointerShape);
	RUN(testReplies);
	RUN(testSyncAndModes);
	RUN(testColors);
	RUN(testCapabilities);
	RUN(testWindowOps);
	RUN(testShellIntegration);
	RUN(testSixel);
	RUN(testKittyGraphics);
	RUN(testClipboard);
	RUN(testCharsetsAndWide);
	RUN(testResize);
	RUN(testReflow);
	RUN(testReflowScrollback);
	RUN(testReflowPicture);
	RUN(testReflowPrompt);
	RUN(testGarbage);
	RUN(testUnlimitedScrollback);
	return testsDone();
}
