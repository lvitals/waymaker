/*
 * segment.c -- seven segment digits, as on a VFD or LED display
 *
 * The segment display.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WSegment.h>

#include <math.h>

/*
 *  <- 0 ->
 * ^       ^
 * 5       1
 * v       v
 *  <- 6 ->
 * ^       ^
 * 4       2
 * v       v
 *  <- 3 ->
 */
static const unsigned char encoding[10] = {
	0x3f,	/* 0 */
	0x06,	/* 1 */
	0x5b,	/* 2 */
	0x4f,	/* 3 */
	0x66,	/* 4 */
	0x6d,	/* 5 */
	0x7d,	/* 6 */
	0x07,	/* 7 */
	0x7f,	/* 8 */
	0x6f	/* 9 */
};

const SegmentParam segment_param_6x8 = { 0.6, 1.0, 4.0, 3.0 };
const SegmentParam segment_param_7x10 = { 0.6, 1.0, 5.0, 4.0 };
const SegmentParam segment_param_8x12 = { 0.8, 1.0, 6.0, 5.0 };
const SegmentParam segment_param_16x24 = { 1.2, 2.0, 12.0, 10.0 };

unsigned segment_encoding(unsigned digit)
{
	return digit < 10 ? encoding[digit] : 0;
}

/* the letters a seven segment display can show, either case alike */
unsigned segment_char_encoding(char c)
{
	switch (c) {
	case 'A': case 'a': return 0x77;
	case 'B': case 'b': return 0x7c;
	case 'C': case 'c': return 0x39;
	case 'D': case 'd': return 0x5e;
	case 'E': case 'e': return 0x79;
	case 'F': case 'f': return 0x71;
	case 'G': case 'g': return 0x3d;
	case 'H': case 'h': return 0x76;
	case 'I': case 'i': return 0x06;
	case 'L': case 'l': return 0x38;
	case 'N': case 'n': return 0x54;
	case 'O': case 'o': return 0x5c;
	case 'P': case 'p': return 0x73;
	case 'R': case 'r': return 0x50;
	case 'S': case 's': return 0x6d;
	case 'T': case 't': return 0x78;
	case 'U': case 'u': return 0x3e;
	case 'Y': case 'y': return 0x6e;
	case '-': return 0x40;
	case '_': return 0x08;
	default:
		return c >= '0' && c <= '9' ? encoding[c - '0'] : 0;
	}
}

/*
 *      +---------------------+
 *     /                       \
 * +--+ +                     + +--+  ^
 *     \                       /      | width/2
 *      +---------------------+       v
 *
 * <----> offset              <----> offset
 *    <-> width/2             <->    width/2
 * <-------------------------------> length
 *
 * (lx, ly) runs along the segment, (tx, ty) across it.
 */
static void draw_segment(Canvas *cv, double ox, double oy, double lx, double ly,
			 double tx, double ty, const SegmentParam *p, double length,
			 uint32_t color)
{
	double hw = p->width / 2;

	if (color == 0)
		return;	/* an unlit segment not drawn at all */
#define AT(l, t) ox + (l) * lx + (t) * tx, oy + (l) * ly + (t) * ty
	canvas_clear_path(cv);
	canvas_move_to(cv, AT(p->offset - hw, 0));
	canvas_line_to(cv, AT(p->offset, hw));
	canvas_line_to(cv, AT(length - p->offset, hw));
	canvas_line_to(cv, AT(length - p->offset + hw, 0));
	canvas_line_to(cv, AT(length - p->offset, -hw));
	canvas_line_to(cv, AT(p->offset, -hw));
	canvas_fill(cv, color);
#undef AT
}

static void segments(Canvas *cv, const SegmentParam *p, double x, double y,
		     uint32_t on, uint32_t off, unsigned seg)
{
	double ox = x + p->width / 2.0;
	double oy = y - 2 * p->vlength - p->width / 2.0;

#define C(n) ((seg & (1u << (n))) ? on : off)
	draw_segment(cv, ox, oy, 1, 0, 0, 1, p, p->hlength, C(0));
	draw_segment(cv, ox + p->hlength, oy, 0, 1, 1, 0, p, p->vlength, C(1));
	draw_segment(cv, ox + p->hlength, oy + p->vlength, 0, 1, 1, 0, p, p->vlength, C(2));
	draw_segment(cv, ox, oy + 2 * p->vlength, 1, 0, 0, 1, p, p->hlength, C(3));
	draw_segment(cv, ox, oy + p->vlength, 0, 1, 1, 0, p, p->vlength, C(4));
	draw_segment(cv, ox, oy, 0, 1, 1, 0, p, p->vlength, C(5));
	draw_segment(cv, ox, oy + p->vlength, 1, 0, 0, 1, p, p->hlength, C(6));
#undef C
}

void segment_digit(Canvas *cv, const SegmentParam *p, double x, double y,
		   uint32_t on, uint32_t off, unsigned digit)
{
	segments(cv, p, x, y, on, off, segment_encoding(digit));
}

void segment_char(Canvas *cv, const SegmentParam *p, double x, double y,
		  uint32_t on, uint32_t off, char c)
{
	segments(cv, p, x, y, on, off, segment_char_encoding(c));
}

/*
 * The fourteen segment display: the six outer segments of the seven
 * segment one, the middle split in two halves, a vertical through the
 * middle above and below, and four diagonals from the corners to the
 * centre, for the letters seven segments cannot show (M, W, K, X...).
 *
 *  <---- 0 ---->
 * |\    |    /|
 * 5 8   9  10 1
 * |   \ | /   |
 *  <-6-> <-7->
 * |   / | \   |
 * 4 13 12  11 2
 * |/    |    \|
 *  <---- 3 ---->
 */
#define S(n) (1u << (n))
static const unsigned short alpha_letters[26] = {
	S(0) | S(1) | S(2) | S(4) | S(5) | S(6) | S(7),		/* A */
	S(0) | S(1) | S(2) | S(3) | S(7) | S(9) | S(12),	/* B */
	S(0) | S(3) | S(4) | S(5),				/* C */
	S(0) | S(1) | S(2) | S(3) | S(9) | S(12),		/* D */
	S(0) | S(3) | S(4) | S(5) | S(6) | S(7),		/* E */
	S(0) | S(4) | S(5) | S(6),				/* F */
	S(0) | S(2) | S(3) | S(4) | S(5) | S(7),		/* G */
	S(1) | S(2) | S(4) | S(5) | S(6) | S(7),		/* H */
	S(0) | S(3) | S(9) | S(12),				/* I */
	S(1) | S(2) | S(3) | S(4),				/* J */
	S(4) | S(5) | S(6) | S(10) | S(11),			/* K */
	S(3) | S(4) | S(5),					/* L */
	S(1) | S(2) | S(4) | S(5) | S(8) | S(10),		/* M */
	S(1) | S(2) | S(4) | S(5) | S(8) | S(11),		/* N */
	S(0) | S(1) | S(2) | S(3) | S(4) | S(5),		/* O */
	S(0) | S(1) | S(4) | S(5) | S(6) | S(7),		/* P */
	S(0) | S(1) | S(2) | S(3) | S(4) | S(5) | S(11),	/* Q */
	S(0) | S(1) | S(4) | S(5) | S(6) | S(7) | S(11),	/* R */
	S(0) | S(2) | S(3) | S(5) | S(6) | S(7),		/* S */
	S(0) | S(9) | S(12),					/* T */
	S(1) | S(2) | S(3) | S(4) | S(5),			/* U */
	S(4) | S(5) | S(10) | S(13),				/* V */
	S(1) | S(2) | S(4) | S(5) | S(11) | S(13),		/* W */
	S(8) | S(10) | S(11) | S(13),				/* X */
	S(8) | S(10) | S(12),					/* Y */
	S(0) | S(3) | S(10) | S(13),				/* Z */
};

unsigned segment_alpha_encoding(char c)
{
	unsigned seven;

	if (c >= 'a' && c <= 'z')
		c = (char)(c - 'a' + 'A');
	if (c >= 'A' && c <= 'Z')
		return alpha_letters[c - 'A'];
	switch (c) {
	case '-': return S(6) | S(7);
	case '+': return S(6) | S(7) | S(9) | S(12);
	case '/': return S(10) | S(13);
	case '<': return S(10) | S(11);
	case '>': return S(8) | S(13);
	case '_': return S(3);
	default:
		break;
	}
	if (c < '0' || c > '9')
		return 0;
	/* the digits as on seven segments, the middle in its two halves */
	seven = encoding[c - '0'];
	return (seven & 0x3f) | ((seven & 0x40) ? S(6) | S(7) : 0);
}
#undef S

/* a segment between two points, shortened by gap at both ends */
static void segment_between(Canvas *cv, const SegmentParam *p, double x0, double y0, double x1,
			    double y1, double gap, uint32_t color)
{
	double dx = x1 - x0, dy = y1 - y0, len = sqrt(dx * dx + dy * dy);
	SegmentParam q = *p;

	if (len <= 2 * gap)
		return;
	q.offset = gap;
	draw_segment(cv, x0, y0, dx / len, dy / len, -dy / len, dx / len, &q, len, color);
}

void segment_alpha(Canvas *cv, const SegmentParam *p, double x, double y,
		   uint32_t on, uint32_t off, char c)
{
	unsigned seg = segment_alpha_encoding(c);
	double ox = x + p->width / 2.0;
	double oy = y - 2 * p->vlength - p->width / 2.0;
	double h = p->hlength, v = p->vlength, cx = ox + h / 2, cy = oy + v;
	double gap = p->offset + p->width * 0.6;	/* the diagonals keep clear of the others */

#define C(n) ((seg & (1u << (n))) ? on : off)
	draw_segment(cv, ox, oy, 1, 0, 0, 1, p, h, C(0));
	draw_segment(cv, ox + h, oy, 0, 1, 1, 0, p, v, C(1));
	draw_segment(cv, ox + h, cy, 0, 1, 1, 0, p, v, C(2));
	draw_segment(cv, ox, oy + 2 * v, 1, 0, 0, 1, p, h, C(3));
	draw_segment(cv, ox, cy, 0, 1, 1, 0, p, v, C(4));
	draw_segment(cv, ox, oy, 0, 1, 1, 0, p, v, C(5));
	draw_segment(cv, ox, cy, 1, 0, 0, 1, p, h / 2, C(6));
	draw_segment(cv, cx, cy, 1, 0, 0, 1, p, h / 2, C(7));
	segment_between(cv, p, ox, oy, cx, cy, gap, C(8));
	draw_segment(cv, cx, oy, 0, 1, 1, 0, p, v, C(9));
	segment_between(cv, p, ox + h, oy, cx, cy, gap, C(10));
	segment_between(cv, p, cx, cy, ox + h, oy + 2 * v, gap, C(11));
	draw_segment(cv, cx, cy, 0, 1, 1, 0, p, v, C(12));
	segment_between(cv, p, cx, cy, ox, oy + 2 * v, gap, C(13));
#undef C
}

void segment_alpha_string(Canvas *cv, const SegmentParam *p, double x, double y, double advance,
			  uint32_t on, uint32_t off, const char *s)
{
	for (; *s; s++, x += advance)
		segment_alpha(cv, p, x, y, on, off, *s);
}

SegmentParam segment_param_scaled(const SegmentParam *p, double k)
{
	SegmentParam q;

	q.offset = p->offset * k;
	q.width = p->width * k;
	q.hlength = p->hlength * k;
	q.vlength = p->vlength * k;
	return q;
}
