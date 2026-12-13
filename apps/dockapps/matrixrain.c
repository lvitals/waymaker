/*
 * matrixrain.c -- the rain of waymatrix: cmatrix's, in wayclock's glyphs
 *
 * See matrixrain.h for where it comes from.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "matrixrain.h"
#include "clockface.h"

#include <stdlib.h>
#include <string.h>

/* cmatrix draws ASCII 33 to 123; these are those fourteen segments show */
static const char charset[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-+/<>_";
#define NCHARS ((int)sizeof(charset) - 1)

static unsigned rnd(MatrixRain *m)
{
	/* xorshift32 */
	uint32_t x = m->seed;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	m->seed = x;
	return x >> 1;
}

static int random_char(MatrixRain *m)
{
	return charset[rnd(m) % NCHARS];
}

#define CELL(m, i, j) ((m)->cells[(size_t)(i) * (size_t)(m)->cols + (size_t)(j)])

MatrixRain *matrix_create(unsigned width, unsigned height, double scale, uint32_t seed)
{
	MatrixRain *m = calloc(1, sizeof(*m));
	int i, j;

	if (m == NULL)
		return NULL;
	m->width = width;
	m->height = height;
	m->glyph = segment_param_scaled(&segment_param_6x8, scale);
	m->char_width = 12 * scale;	/* a gap between the columns, as cmatrix uses every other one */
	m->char_height = 10 * scale;
	m->cols = (int)(width / m->char_width);
	m->lines = (int)(height / m->char_height) + 1;
	if (m->cols < 1)
		m->cols = 1;
	if (m->lines < 4)
		m->lines = 4;	/* cmatrix's lengths need three lines at least */
	m->cells = calloc((size_t)(m->lines + 1) * (size_t)m->cols, sizeof(MatrixCell));
	m->length = calloc((size_t)m->cols, sizeof(int));
	m->spaces = calloc((size_t)m->cols, sizeof(int));
	m->updates = calloc((size_t)m->cols, sizeof(int));
	if (m->cells == NULL || m->length == NULL || m->spaces == NULL || m->updates == NULL) {
		matrix_destroy(m);
		return NULL;
	}
	m->bezel = 1;
	m->seed = seed ? seed : 0x9e3779b9u;
	/* cmatrix's var_init() */
	for (i = 0; i <= m->lines; i++)
		for (j = 0; j < m->cols; j++)
			CELL(m, i, j).val = MATRIX_EMPTY;
	for (j = 0; j < m->cols; j++) {
		m->spaces[j] = (int)(rnd(m) % (unsigned)m->lines) + 1;	/* the gap to skip */
		m->length[j] = (int)(rnd(m) % (unsigned)(m->lines - 3)) + 3;
		CELL(m, 1, j).val = ' ';	/* the sentinel a new stream starts from */
		m->updates[j] = (int)(rnd(m) % 3) + 1;
	}
	return m;
}

void matrix_destroy(MatrixRain *m)
{
	if (m == NULL)
		return;
	free(m->cells);
	free(m->length);
	free(m->spaces);
	free(m->updates);
	free(m);
}

static int blank(int val)
{
	return val == ' ' || val == MATRIX_EMPTY;
}

/* one column one step down: cmatrix's new style scrolling */
static void step_column(MatrixRain *m, int j)
{
	int lines = m->lines, i, y, z, first_done = 0;

	if (CELL(m, 0, j).val == MATRIX_EMPTY && CELL(m, 1, j).val == ' ' && m->spaces[j] > 0) {
		m->spaces[j]--;
	} else if (CELL(m, 0, j).val == MATRIX_EMPTY && CELL(m, 1, j).val == ' ') {
		/* a new stream */
		m->length[j] = (int)(rnd(m) % (unsigned)(lines - 3)) + 3;
		CELL(m, 0, j).val = random_char(m);
		m->spaces[j] = (int)(rnd(m) % (unsigned)lines) + 1;
	}
	i = 0;
	while (i <= lines) {
		while (i <= lines && blank(CELL(m, i, j).val))	/* over the gap */
			i++;
		if (i > lines)
			break;
		/* down the stream to its head */
		z = i;
		y = 0;
		while (i <= lines && !blank(CELL(m, i, j).val)) {
			CELL(m, i, j).is_head = 0;
			if (m->changes && rnd(m) % 8 == 0)
				CELL(m, i, j).val = random_char(m);
			i++;
			y++;
		}
		if (i > lines) {
			CELL(m, z, j).val = ' ';	/* its tail goes off the bottom */
			continue;
		}
		CELL(m, i, j).val = random_char(m);	/* a new head */
		CELL(m, i, j).is_head = 1;
		/* long enough, or not the first stream: the tail follows the head */
		if (y > m->length[j] || first_done) {
			CELL(m, z, j).val = ' ';
			CELL(m, 0, j).val = MATRIX_EMPTY;
		}
		first_done = 1;
		i++;
	}
}

void matrix_step(MatrixRain *m)
{
	int j;

	if (++m->count > 4)
		m->count = 1;
	for (j = 0; j < m->cols; j++)
		if (!m->asynch || m->count > m->updates[j])
			step_column(m, j);
}

void matrix_draw(const MatrixRain *m, Canvas *cv)
{
	double x0 = (cv->width - m->cols * m->char_width) / 2 + (m->char_width - 4 * m->glyph.width - m->glyph.hlength) / 2;
	int i, j;

	if (m->bezel)
		canvas_fill_rect(cv, 1, 1, cv->width - 2, cv->height - 2, CLOCK_COLOR_BACKGROUND);
	else
		canvas_fill_rect(cv, 0, 0, cv->width, cv->height, look_mix(LOOK_BACK, look_light() ? LOOK_BACK : 0xff000000u, 0.5));
	/* cmatrix shows the lines 1 to LINES; line 0 is where streams begin */
	for (i = 1; i <= m->lines; i++)
		for (j = 0; j < m->cols; j++) {
			const MatrixCell *c = &CELL(m, i, j);

			if (blank(c->val))
				continue;
			segment_alpha(cv, &m->glyph, x0 + j * m->char_width, (m->bezel ? 2 : 0) + i * m->char_height,
				      c->is_head ? MATRIX_COLOR_HEAD : MATRIX_COLOR, 0, (char)c->val);
		}
	if (m->bezel)
		canvas_bezel(cv, 0, 0, cv->width, cv->height, 1, 0);
}

/* fourteen segment text centred on cx, its baseline at y, k times the 8x12 letters */
static void centred_text(Canvas *cv, const char *text, double cx, double y, double k, uint32_t on)
{
	SegmentParam p = segment_param_scaled(&segment_param_8x12, k);
	double advance = 9 * k;

	segment_alpha_string(cv, &p, cx - advance * (double)strlen(text) / 2 + k, y, advance, on, 0, text);
}

void matrix_draw_hint(Canvas *cv, const char *text, double alpha)
{
	double k = cv->height / 900.0;
	unsigned a;

	if (alpha <= 0)
		return;
	if (k < 1)
		k = 1;
	a = (unsigned)(alpha * 0x90);	/* discreet even at its brightest */
	centred_text(cv, text, cv->width / 2.0, cv->height - 24 * k, k, (a << 24) | (MATRIX_COLOR & 0xffffff));
}

void matrix_draw_failure(Canvas *cv)
{
	const char *text = "SYSTEM FAILURE";
	double k = cv->width / (9.0 * 14 * 4.5);	/* the text about a quarter of the width */
	double tw, th, bw, bh, bx, by, t;

	if (k > cv->height / 120.0)
		k = cv->height / 120.0;
	if (k < 1)
		k = 1;
	tw = 9 * k * (double)strlen(text);
	th = 12 * k;
	bw = tw + 16 * k;
	bh = th + 16 * k;
	bx = (cv->width - bw) / 2;
	by = (cv->height - bh) / 2;
	t = k < 2 ? 1 : (int)(k / 1.5);	/* the border */
	/* the rain dimmed behind it */
	canvas_fill_rect(cv, 0, 0, cv->width, cv->height, 0x99000000u);
	canvas_fill_rect(cv, bx, by, bw, bh, CLOCK_COLOR_BACKGROUND);
	canvas_fill_rect(cv, bx, by, bw, t, MATRIX_COLOR);
	canvas_fill_rect(cv, bx, by + bh - t, bw, t, MATRIX_COLOR);
	canvas_fill_rect(cv, bx, by, t, bh, MATRIX_COLOR);
	canvas_fill_rect(cv, bx + bw - t, by, t, bh, MATRIX_COLOR);
	centred_text(cv, text, cv->width / 2.0, by + (bh + th) / 2, k, MATRIX_COLOR_HEAD);
}
