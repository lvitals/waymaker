/*
 * audiowave.c -- the sound being played, drawn (audiowave.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "audiowave.h"
#include "look.h"

#include <WINGs/WAudio.h>
#include <WINGs/WUtil.h>

#include <math.h>
#include <string.h>

#define PI 3.14159265358979323846
#define HEARD 0.0005f	/* a sample louder than this is not silence */
#define LOWEST 50.0	/* Hz: the first band */
#define HIGHEST 11000.0	/* the end of the last */
#define FLOOR_DB (-66.0)	/* what a band shows as nothing */
#define TILT_DB 3.0	/* an octave: music has less in its highs, shown level */
#define RISE 0.03	/* seconds: up at once */
#define FALL 0.22	/* down slower */
#define SPECTRUM_ROWS 28	/* the most blocks of a column */
#define PEAK_HOLD 0.5
#define PEAK_FALL 0.7	/* of the height, a second */

/* --- the sound ------------------------------------------------------------------- */

static void feed_one(AudioWave *w, float v)
{
	float a = v < 0 ? -v : v;

	w->ring[w->pos] = v;
	w->pos = (w->pos + 1) % WAVE_SAMPLES;
	if (a > HEARD) {
		w->quiet = 0;
		w->still = 0;
	} else {
		w->quiet++;
	}
	if (a > w->blockPeak)
		w->blockPeak = a;
	if (++w->blockLen >= WAVE_BLOCK) {
		w->history[w->hpos] = w->blockPeak > HEARD ? w->blockPeak : 0;
		w->hpos = (w->hpos + 1) % WAVE_HISTORY;
		w->blockPeak = 0;
		w->blockLen = 0;
	}
}

void audiowave_feed(AudioWave *w, const short *samples, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		feed_one(w, samples[i] / 32768.0f);
}

void audiowave_silence(AudioWave *w, size_t n)
{
	while (n-- > 0)
		feed_one(w, 0);
}

/* the transform of re + i im in place, n a power of two */
static void fft(double *re, double *im, int n)
{
	int i, j = 0, len;

	for (i = 1; i < n; i++) {
		int bit = n >> 1;

		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			double t = re[i];

			re[i] = re[j];
			re[j] = t;
			t = im[i];
			im[i] = im[j];
			im[j] = t;
		}
	}
	for (len = 2; len <= n; len <<= 1) {
		double wr = cos(2 * PI / len), wi = -sin(2 * PI / len);

		for (i = 0; i < n; i += len) {
			double cr = 1, ci = 0;

			for (j = 0; j < len / 2; j++) {
				int a = i + j, b = a + len / 2;
				double tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr, t;

				re[b] = re[a] - tr;
				im[b] = im[a] - ti;
				re[a] += tr;
				im[a] += ti;
				t = cr * wr - ci * wi;
				ci = cr * wi + ci * wr;
				cr = t;
			}
		}
	}
}

/* the level of each band now, 0 to 1 */
static void spectrum(const AudioWave *w, double *level)
{
	static double re[WAVE_SAMPLES], im[WAVE_SAMPLES], amp[WAVE_SAMPLES / 2 + 1];
	const double bin = (double)AUDIO_WAVE_RATE / WAVE_SAMPLES;
	int i, b;

	for (i = 0; i < WAVE_SAMPLES; i++) {
		re[i] = w->ring[(w->pos + i) % WAVE_SAMPLES] * (0.5 - 0.5 * cos(2 * PI * i / WAVE_SAMPLES));
		im[i] = 0;
	}
	fft(re, im, WAVE_SAMPLES);
	for (i = 0; i <= WAVE_SAMPLES / 2; i++)
		amp[i] = sqrt(re[i] * re[i] + im[i] * im[i]) * 4 / WAVE_SAMPLES;	/* the loudest tone: 1 */
	for (b = 0; b < WAVE_BANDS; b++) {
		double f0 = LOWEST * pow(HIGHEST / LOWEST, (double)b / WAVE_BANDS);
		double f1 = LOWEST * pow(HIGHEST / LOWEST, (double)(b + 1) / WAVE_BANDS);
		double at = (f0 + f1) / 2 / bin, a, db;
		int lo = (int)ceil(f0 / bin), hi = (int)floor(f1 / bin);

		/* between two bins where the bands are narrower than one; the loudest of those in it */
		i = (int)at;
		a = amp[i] + (amp[i + 1] - amp[i]) * (at - i);
		for (i = lo; i <= hi && i <= WAVE_SAMPLES / 2; i++)
			if (amp[i] > a)
				a = amp[i];
		db = a > 1e-7 ? 20 * log10(a) + TILT_DB * log2((f0 + f1) / 2 / 1000) : -200;
		level[b] = (db - FLOOR_DB) / -FLOOR_DB;
		level[b] = level[b] < 0 ? 0 : level[b] > 1 ? 1 : level[b];
	}
}

int audiowave_step(AudioWave *w, double dt)
{
	double level[WAVE_BANDS];
	int b, moving = 0;

	if (w->still || dt <= 0)
		return 0;
	if (w->quiet >= WAVE_SAMPLES)
		memset(level, 0, sizeof(level));
	else
		spectrum(w, level);
	for (b = 0; b < WAVE_BANDS; b++) {
		w->band[b] += (level[b] - w->band[b]) * (1 - exp(-dt / (level[b] > w->band[b] ? RISE : FALL)));
		if (w->band[b] < 0.002)
			w->band[b] = 0;
		if (w->band[b] >= w->peak[b]) {
			w->peak[b] = w->band[b];
			w->hold[b] = PEAK_HOLD;
		} else if (w->hold[b] > 0) {
			w->hold[b] -= dt;
		} else {
			w->peak[b] -= PEAK_FALL * dt;
			if (w->peak[b] < w->band[b])
				w->peak[b] = w->band[b];
		}
		moving = moving || w->band[b] > 0 || w->peak[b] > 0;
	}
	/* this step is drawn; the next ones not, once all of it is gone */
	w->still = !moving && w->quiet >= (size_t)(WAVE_HISTORY + 1) * WAVE_BLOCK;
	return 1;
}

/* --- the graphs ------------------------------------------------------------------ */

static const struct {
	const char *key, *title;
} styles[WAVE_COUNT] = {
	{ "Spectrum", N_("SPECTRUM") },
	{ "Oscilloscope", N_("OSCILLOSCOPE") },
	{ "Wave", N_("WAVE") },
	{ "Mirror", N_("MIRROR") },
	{ "Curve", N_("CURVE") },
};

const char *audiowave_key(WaveStyle style)
{
	return styles[style].key;
}

const char *audiowave_title(WaveStyle style)
{
	return styles[style].title;
}

WaveStyle audiowave_by_key(const char *key)
{
	int i;

	for (i = 0; key && i < WAVE_COUNT; i++)
		if (strcmp(key, styles[i].key) == 0)
			return (WaveStyle)i;
	return WAVE_SPECTRUM;
}

/* whole pixels, one at least: the blocks and the gaps between them all alike */
static double whole(double v)
{
	v = floor(v + 0.5);
	return v < 1 ? 1 : v;
}

/* bars across width, pitch apart: how many, no more than max (wider then) */
static int columns(double width, double *pitch, int max)
{
	int n = (int)(width / *pitch);

	if (n > max) {
		*pitch = floor(width / max);
		n = max;
	}
	return n < 1 ? 1 : n;
}

/* the value of the bands at t (0 to 1) of the way along them */
static double along(const double *band, double t)
{
	double at = t * (WAVE_BANDS - 1), f, a, b;
	int i = (int)at;

	if (i >= WAVE_BANDS - 1)
		return band[WAVE_BANDS - 1];
	f = at - i;
	f = f * f * (3 - 2 * f);	/* rounded at each band */
	a = band[i];
	b = band[i + 1];
	return a + (b - a) * f;
}

typedef struct {
	uint32_t on, mid, low, off, hot;
} Inks;

static void draw_spectrum(Canvas *cv, const AudioWave *w, double x, double y, double width, double height, double k,
			  const Inks *ink)
{
	double pitch = whole(9 * k), gap = whole(2 * k), step = whole(4 * k), block;
	int n = columns(width, &pitch, WAVE_BANDS), rows, i, r;
	double left = floor(x + (width - (n * pitch - gap)) / 2), bottom = floor(y + height);

	/* a tall graph has larger blocks, not many more */
	if (height / step > SPECTRUM_ROWS)
		step = ceil(height / SPECTRUM_ROWS);
	rows = (int)(height / step);
	block = step - (step > 4 * k ? gap : whole(k));
	if (block < 1)
		block = 1;
	for (i = 0; i < n; i++) {
		double t = n > 1 ? (double)i / (n - 1) : 0;
		int lit = (int)(along(w->band, t) * rows + 0.5), top = (int)(along(w->peak, t) * rows + 0.5);

		for (r = 0; r < rows; r++) {
			double at = (r + 0.5) / rows;
			uint32_t c = ink->off;

			if (r < lit)
				c = at > 0.85 ? ink->hot : look_mix(ink->mid, ink->on, at / 0.85);
			else if (top > 0 && r == top - 1)
				c = at > 0.85 ? ink->hot : ink->on;
			canvas_fill_rect(cv, left + i * pitch, bottom - (r + 1) * step, pitch - gap, block, c);
		}
	}
}

/* the lines behind the oscilloscope: its middle, quarters, tenths across */
static void graticule(Canvas *cv, double x, double y, double width, double height, const Inks *ink)
{
	int i;

	for (i = 1; i < 10; i++)
		canvas_fill_rect(cv, floor(x + width * i / 10), y, 1, height, ink->off);
	for (i = 1; i < 4; i++)
		canvas_fill_rect(cv, x, floor(y + height * i / 4), width, 1, i == 2 ? ink->low : ink->off);
}

static void draw_scope(Canvas *cv, const AudioWave *w, double x, double y, double width, double height, double k,
		       const Inks *ink)
{
	const int shown = WAVE_SAMPLES / 2;	/* 43 ms */
	double cy = y + height / 2, half = height / 2 - 2 * k, thick = 1.6 * k < 1.5 ? 1.5 : 1.6 * k, gain, top = 0;
	int i, start = 0, pass, cols = (int)width;

	graticule(cv, x, y, width, height, ink);
	for (i = 0; i < WAVE_SAMPLES; i++)
		top = fabs(w->ring[i]) > top ? fabs(w->ring[i]) : top;
	/* a soft sound is drawn larger, up to 4 times */
	gain = top > 0.225 ? 0.9 / top : 4;
	/* from where the wave rises through the middle: it stands still */
	for (i = 1; i < WAVE_SAMPLES - shown; i++)
		if (w->ring[(w->pos + i - 1) % WAVE_SAMPLES] < 0 && w->ring[(w->pos + i) % WAVE_SAMPLES] >= 0) {
			start = i;
			break;
		}
	/* a glow, then the line: each column from the wave at its left to that at its right */
	for (pass = 0; pass < 2; pass++) {
		double t = pass ? thick : thick * 3, before = 0;

		for (i = 0; i <= cols; i++) {
			double at = (double)i * (shown - 2) / cols;
			int s = (int)at;
			double a = w->ring[(w->pos + start + s) % WAVE_SAMPLES];
			double b = w->ring[(w->pos + start + s + 1) % WAVE_SAMPLES];
			double v = cy - (a + (b - a) * (at - s)) * gain * half;

			if (i > 0) {
				double y0 = (v < before ? v : before) - t / 2, y1 = (v > before ? v : before) + t / 2;

				y0 = y0 < y ? y : y0;
				y1 = y1 > y + height ? y + height : y1;
				canvas_fill_rect(cv, floor(x) + i - 1, y0, 1, y1 - y0,
						 pass ? ink->on : (ink->on & 0xffffffu) | 0x30000000u);
			}
			before = v;
		}
	}
}

static void draw_flow(Canvas *cv, const AudioWave *w, double x, double y, double width, double height, double k,
		      const Inks *ink)
{
	double pitch = whole(4 * k), bar = pitch - whole(1.4 * k), cy = floor(y + height / 2);
	int n = columns(width, &pitch, WAVE_HISTORY), i;

	if (bar < 1)
		bar = 1;
	canvas_fill_rect(cv, x, cy, width, 1, ink->low);
	/* the newest at the right */
	for (i = 0; i < n; i++) {
		double v = sqrt(w->history[(w->hpos + WAVE_HISTORY - 1 - i) % WAVE_HISTORY]);
		double h = floor(v * (height / 2 - 1) + 0.5), age = (double)i / n;

		if (h < 1)
			continue;
		canvas_fill_rect(cv, floor(x + width) - i * pitch - bar, cy - h, bar, 2 * h + 1,
				 v > 0.97 ? ink->hot : look_mix(ink->on, ink->low, age));
	}
}

static void draw_mirror(Canvas *cv, const AudioWave *w, double x, double y, double width, double height, double k,
			const Inks *ink)
{
	double pitch = whole(6 * k), bar = pitch - whole(2 * k), cy = floor(y + height / 2);
	int n = columns(width, &pitch, 2 * WAVE_BANDS), i, j;
	double left = floor(x + (width - n * pitch + pitch - bar) / 2);

	if (bar < 1)
		bar = 1;
	/* the lows in the middle, the highs at both sides */
	for (i = 0; i < n; i++) {
		double t = n > 1 ? fabs(2.0 * i / (n - 1) - 1) : 0, v = along(w->band, t);
		double h = floor(v * (height / 2 - bar / 2) + 0.5), bx = left + i * pitch, r = bar / 2;
		uint32_t c = look_mix(ink->mid, ink->on, v > 0.7 ? 1 : v / 0.7);

		if (v <= 0)
			c = ink->low;
		/* round ends, a row at a time: a path for each bar would cost most of the frame */
		canvas_fill_rect(cv, bx, cy - h, bar, 2 * h, c);
		for (j = 0; j < r; j++) {
			double row = r - j < 1 ? r - j : 1, d = j + row / 2, half = sqrt(r * r - d * d);

			canvas_fill_rect(cv, bx + r - half, cy - h - j - row, 2 * half, row, c);
			canvas_fill_rect(cv, bx + r - half, cy + h + j, 2 * half, row, c);
		}
	}
}

static void draw_curve(Canvas *cv, const AudioWave *w, double x, double y, double width, double height, double k,
		       const Inks *ink)
{
	double thick = 1.6 * k < 1.5 ? 1.5 : 1.6 * k, room = height - thick, bottom = y + height, before = 0;
	int cols = (int)width, i, r;

	for (i = 1; i < 4; i++)
		canvas_fill_rect(cv, x, floor(y + height * i / 4), width, 1, ink->off);
	for (i = 0; i <= cols; i++) {
		double t = (double)i / cols, top = bottom - thick / 2 - along(w->band, t) * room, y0, y1;
		double px = floor(x) + i - 1, h;

		if (i > 0) {
			y0 = (top < before ? top : before) - thick / 2;
			y1 = (top > before ? top : before) + thick / 2;
			/* below the line, fading down */
			h = (bottom - y1) / 6;
			for (r = 0; r < 6 && h > 0; r++)
				canvas_fill_rect(cv, px, y1 + r * h, 1, h, (ink->on & 0xffffffu) | (uint32_t)(0x68 - r * 0x10) << 24);
			canvas_fill_rect(cv, px, y0, 1, y1 - y0, ink->on);
			/* the peaks: a thin line over it */
			h = bottom - thick / 2 - along(w->peak, t) * room;
			if (h < y0 - 1)
				canvas_fill_rect(cv, px, h, 1, whole(k), ink->low);
		}
		before = top;
	}
}

void audiowave_draw(Canvas *cv, const AudioWave *w, WaveStyle style, double x, double y, double width, double height,
		    double k, int muted)
{
	static void (*const draw[WAVE_COUNT])(Canvas *, const AudioWave *, double, double, double, double, double,
					      const Inks *) = {
		draw_spectrum, draw_scope, draw_flow, draw_mirror, draw_curve
	};
	Inks ink;

	if (width < 8 || height < 8)
		return;
	ink.on = muted ? look_mix(LOOK_BACK, LOOK_ALERT, 0.55) : look_select();
	ink.mid = look_mix(LOOK_BACK, ink.on, 0.5);
	ink.low = look_mix(LOOK_BACK, ink.on, 0.3);
	ink.off = look_mix(LOOK_BACK, ink.on, 0.1);
	ink.hot = muted ? ink.on : look_select() == LOOK_ACCENT ? LOOK_ALERT : LOOK_ACCENT;
	draw[style](cv, w, x, y, width, height, k, &ink);
}
