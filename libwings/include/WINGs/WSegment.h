/*
 * WSegment.h -- seven and fourteen segment characters, as on a VFD or LED
 * display, drawn on a Canvas (the dockapps; their looks, WDockLook.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WSEGMENT_H_
#define _WSEGMENT_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WCanvas.h>

#include <stdint.h>

/* the shape of the segments */
typedef struct {
	double offset;	/* from the origin to the start of a segment */
	double width;	/* full width of a segment, across it */
	double hlength;	/* length of a horizontal segment */
	double vlength;	/* length of a vertical segment */
} SegmentParam;

extern const SegmentParam segment_param_6x8;
extern const SegmentParam segment_param_7x10;
extern const SegmentParam segment_param_8x12;
extern const SegmentParam segment_param_16x24;

/*
 * Draws digit (0-9) with its bottom left corner at (x, y): the segments
 * that are lit in color_on, the others in color_off.
 */
void segment_digit(Canvas *cv, const SegmentParam *param, double x, double y,
		   uint32_t color_on, uint32_t color_off, unsigned digit);

/* the segments lit for a digit: bit n is segment n (0 top, clockwise, 6 middle) */
unsigned segment_encoding(unsigned digit);

/* letters too (the ones seven segments can show), - and _; others are blank */
void segment_char(Canvas *cv, const SegmentParam *param, double x, double y,
		  uint32_t color_on, uint32_t color_off, char c);
unsigned segment_char_encoding(char c);

/* fourteen segments: every letter, the digits, - + / < > _ (segment.c draws the map) */
void segment_alpha(Canvas *cv, const SegmentParam *param, double x, double y,
		   uint32_t color_on, uint32_t color_off, char c);
unsigned segment_alpha_encoding(char c);
/* a string, one character every advance pixels */
void segment_alpha_string(Canvas *cv, const SegmentParam *param, double x, double y, double advance,
			  uint32_t color_on, uint32_t color_off, const char *s);
/* the same shapes k times larger */
SegmentParam segment_param_scaled(const SegmentParam *param, double k);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
