/*
 * matrixrain.h -- the rain of waymatrix, apart from the window so the
 * tests can run it
 *
 * cmatrix's rain (its "new style" scrolling): in each column a stream of
 * random characters falls from the top, its head bright, its length and
 * the gap before the next one random. The characters are wayclock's
 * fourteen segment ones (letters, digits, - + / < > _), in its colours.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_MATRIXRAIN_H
#define WAYMAKER_APPS_MATRIXRAIN_H

#include <WINGs/WCanvas.h>
#include "look.h"

#include <stdint.h>

#define MATRIX_EMPTY (-1)	/* cmatrix's -1: nothing, a stream may start above it */

typedef struct {
	int val;	/* a character, ' ' (a gap) or MATRIX_EMPTY */
	int is_head;
} MatrixCell;

typedef struct {
	unsigned width, height;	/* the size it was made for */
	int lines, cols;	/* the rows shown; the grid has one more above (row 0) */
	double char_width, char_height;
	SegmentParam glyph;
	MatrixCell *cells;	/* (lines + 1) x cols */
	int *length;	/* of the stream of each column */
	int *spaces;	/* the gap before the next stream */
	int *updates;	/* asynchronous: every how many frames the column moves (1-3) */
	int asynch;	/* cmatrix -a: columns at their own speeds */
	int changes;	/* characters change inside the streams (cmatrix -k) */
	int bezel;	/* the sunken border (the tile); none full screen */
	int count;	/* frames, for the asynchronous columns */
	uint32_t seed;
} MatrixRain;

/* a rain over width x height pixels, characters scale times the 6x8 digits */
MatrixRain *matrix_create(unsigned width, unsigned height, double scale, uint32_t seed);
void matrix_destroy(MatrixRain *m);
/* one frame */
void matrix_step(MatrixRain *m);
void matrix_draw(const MatrixRain *m, Canvas *cv);

/*
 * Full screen: a hint at the bottom, alpha 0-1 (it fades), and the box
 * the film ends a run with, "SYSTEM FAILURE", in the middle.
 */
void matrix_draw_hint(Canvas *cv, const char *text, double alpha);
void matrix_draw_failure(Canvas *cv);

#include "look.h"

#define MATRIX_COLOR LOOK_LIT	/* wayclock's lit segment */
/* the head of a stream (cmatrix's white): the lit color brighter, or darker on a light display */
#define MATRIX_COLOR_HEAD look_mix(LOOK_LIT, look_light() ? 0xff000000u : 0xffffffffu, 0.75)

#endif
