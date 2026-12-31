/*
 * audioface.c -- the pictures of wayaudio (audioface.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "audioface.h"
#include "clockface.h"
#include "monface.h"
#include "look.h"

#include <WINGs/WUtil.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define WINDOW_BACK look_window()
#define DIM LOOK_DIM
#define AMBER LOOK_ACCENT
#define RED LOOK_ALERT
#define RED_DIM 0xff4a1712u


static void panel(Canvas *cv, double x, double y, double w, double h)
{
	canvas_fill_rect(cv, x + 1, y + 1, w - 2, h - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, x, y, w, h, 1, 0);
}

/* a rectangle with round ends (a pill), filled */
static void pill(Canvas *cv, double x, double y, double w, double h, uint32_t color)
{
	double r = h / 2;

	if (w < h)
		w = h;
	canvas_clear_path(cv);
	canvas_rectangle(cv, x + r, y, w - 2 * r, h);
	canvas_ellipse(cv, x + r, y + r, r, r, 0);
	canvas_ellipse(cv, x + w - r, y + r, r, r, 0);
	canvas_fill(cv, color);
}

/* a rectangle with rounded corners of radius r, filled */
static void rounded(Canvas *cv, double x, double y, double w, double h, double r, uint32_t color)
{
	canvas_clear_path(cv);
	canvas_rectangle(cv, x + r, y, w - 2 * r, h);
	canvas_rectangle(cv, x, y + r, r, h - 2 * r);
	canvas_rectangle(cv, x + w - r, y + r, r, h - 2 * r);
	canvas_ellipse(cv, x + r, y + r, r, r, 0);
	canvas_ellipse(cv, x + w - r, y + r, r, r, 0);
	canvas_ellipse(cv, x + r, y + h - r, r, r, 0);
	canvas_ellipse(cv, x + w - r, y + h - r, r, r, 0);
	canvas_fill(cv, color);
}

/*
 * A volume of AUDIO_BAR_MAX, at the scale k. In segments a VU meter, brighter
 * towards the level, the last block amber above 100%; in a font's style a slider as the system's: a groove, the level
 * in the selection color (red muted, the part above 100% the alert's) and a
 * knob at its end.
 */
static void volume_bar(Canvas *cv, double x, double y, double w, double h, double k, int volume, int mute)
{
	double pitch = floor(3 * k + 0.5) < 3 ? 3 : floor(3 * k + 0.5), gap = floor(k + 0.5) < 1 ? 1 : floor(k + 0.5);
	int blocks = (int)((w + gap) / pitch), i;

	if (!look_segments()) {
		double cy = y + h / 2, gh = h * 0.42, r = h * 0.62;
		double v = volume < 0 ? 0 : volume > AUDIO_BAR_MAX ? AUDIO_BAR_MAX : volume;
		double end = x + r + (w - 2 * r) * v / AUDIO_BAR_MAX, full = x + r + (w - 2 * r) * 100.0 / AUDIO_BAR_MAX;
		uint32_t on = mute ? look_mix(CLOCK_COLOR_BACKGROUND, RED, 0.55) : look_select();

		pill(cv, x, cy - gh / 2, w, gh, look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.14));
		if (v > 0)
			pill(cv, x, cy - gh / 2, end - x, gh, on);
		if (!mute && v > 100)
			pill(cv, full, cy - gh / 2, end - full, gh, RED);
		/* the knob: a ring of the background around it, clear of the groove */
		canvas_clear_path(cv);
		canvas_ellipse(cv, end, cy, r, r, 0);
		canvas_fill(cv, CLOCK_COLOR_BACKGROUND);
		canvas_clear_path(cv);
		canvas_ellipse(cv, end, cy, r - 1.2 * (r / 6), r - 1.2 * (r / 6), 0);
		canvas_fill(cv, on);
		return;
	}
	for (i = 0; i < blocks; i++) {
		double at = (double)AUDIO_BAR_MAX * (i + 0.5) / blocks;
		uint32_t lit = mute ? RED_DIM : volume > AUDIO_BAR_MAX && i == blocks - 1 ? AMBER :
			look_mix(CLOCK_COLOR_BACKGROUND, look_select(), volume > 0 ? 0.45 + 0.55 * at / (volume < 100 ? volume : 100) : 1);

		canvas_fill_rect(cv, floor(x + 0.5) + i * pitch, y, pitch - gap, h, at <= volume ? lit : CLOCK_COLOR_OFF);
	}
}

static void speaker(Canvas *cv, double x, double y, double s, uint32_t color)
{
	canvas_fill_rect(cv, x, y + 3 * s, 3 * s, 4 * s, color);
	canvas_clear_path(cv);
	canvas_move_to(cv, x + 3 * s, y + 3 * s);
	canvas_line_to(cv, x + 7 * s, y);
	canvas_line_to(cv, x + 7 * s, y + 10 * s);
	canvas_line_to(cv, x + 3 * s, y + 7 * s);
	canvas_close_path(cv);
	canvas_fill(cv, color);
}

static void microphone(Canvas *cv, double x, double y, double s, uint32_t color)
{
	canvas_clear_path(cv);
	canvas_ellipse(cv, x + 3.5 * s, y + 2 * s, 2 * s, 2 * s, 0);
	canvas_ellipse(cv, x + 3.5 * s, y + 4.5 * s, 2 * s, 2 * s, 0);
	canvas_rectangle(cv, x + 1.5 * s, y + 2 * s, 4 * s, 2.5 * s);
	canvas_fill(cv, color);
	canvas_line(cv, x + 0.5 * s, y + 5 * s, x + 3.5 * s, y + 8 * s, 1.0 * s, color);
	canvas_line(cv, x + 3.5 * s, y + 8 * s, x + 6.5 * s, y + 5 * s, 1.0 * s, color);
	canvas_line(cv, x + 3.5 * s, y + 8 * s, x + 3.5 * s, y + 10 * s, 1.0 * s, color);
}

/* a red cross over an icon: muted */
static void cross(Canvas *cv, double x, double y, double s)
{
	canvas_line(cv, x, y, x + 8 * s, y + 10 * s, 1.5 * s, RED);
	canvas_line(cv, x + 8 * s, y, x, y + 10 * s, 1.5 * s, RED);
}

/* --- the tile ---------------------------------------------------------------- */

void audioface_tile(Canvas *cv, const AudioState *s)
{
	double w = cv->width < cv->height ? cv->width : cv->height, k = w / 56.0, top = 34 * k, h = w - top;
	const AudioDevice *out = audio_default(s, AUDIO_OUTPUT), *in = audio_default(s, AUDIO_INPUT);
	SegmentParam p;
	char text[8];
	double adv, total;
	uint32_t color;
	size_t n;

	canvas_clear(cv, WINDOW_BACK);
	panel(cv, 0, 0, w, top);
	speaker(cv, 4 * k, 5 * k, k, out ? CLOCK_COLOR_LED : DIM);
	if (out == NULL || out->mute)
		cross(cv, 4 * k, 5 * k, k);
	volume_bar(cv, 15 * k, 7 * k, w - 18 * k, 6 * k, k, out ? out->volume : 0, out == NULL || out->mute);
	microphone(cv, 4 * k, 19 * k, k, in ? CLOCK_COLOR_LED : DIM);
	if (in == NULL || in->mute)
		cross(cv, 3 * k, 19 * k, k);
	volume_bar(cv, 15 * k, 21 * k, w - 18 * k, 6 * k, k, in ? in->volume : 0, in == NULL || in->mute);

	/* the display: the output's volume, MUTE, or --- without sound */
	canvas_fill_rect(cv, 1, top + 1, w - 2, h - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, 0, top, w, h, 1.0, 0);
	if (out == NULL) {
		snprintf(text, sizeof(text), "---");
		color = DIM;
	} else if (out->mute) {
		snprintf(text, sizeof(text), "MUTE");
		color = RED;
	} else {
		snprintf(text, sizeof(text), "%d%%", out->volume);
		color = out->volume > 100 ? AMBER : CLOCK_COLOR_LED;
	}
	n = strlen(text);
	for (k = 1.45 * w / 56.0;; k -= 0.02) {
		p = segment_param_scaled(&segment_param_8x12, k);
		p.width *= 1.35;
		adv = p.hlength + p.width + 2.2 * k;
		total = adv * (double)n - 2.2 * k;
		if ((total <= w - 6 && 2 * p.vlength + p.width <= h - 5) || k <= 0.7)
			break;
	}
	mon_text_aligned(cv, &p, (w - total) / 2, top + (h + 2 * p.vlength + p.width) / 2 - 0.5, adv, 0, color, text);
}

/* --- the window ---------------------------------------------------------------- */

/*
 * The layout follows the window. Everything is made for a scale of 1 and
 * drawn at the largest that fits, laid out in one of two ways: a line for
 * each row (the name, then its controls), or, where the window is narrow and
 * tall, two (the name over its bar, as wide as the panel): the one that
 * makes the text larger. The height left over goes to the rows, their bars
 * thicker, and to the graph of the sound. The zoom is the text's: the rows,
 * the bars and the graph keep their share of the window.
 */
typedef struct {
	double width, minWidth;	/* what a row needs, and zoomed in */
	double row, minRow;
} Arrangement;

static const Arrangement arrangements[2] = {
	/* a line: a program's device keeps 4 characters beside its name and the
	 * controls: 0.66 w - 125.2 k >= 166 k, w >= 441.2 k */
	{ AUDIO_WINDOW_WIDTH, 442, 22, 17 },
	/* two lines: 14 characters of a program and 11 of its device, the percentage */
	{ 360, 300, 36, 31 },
};

static struct {
	double k, w;	/* k: the scale of the text, with the zoom */
	double fit;	/* the scale without the zoom: the blocks of the bars and of the graph */
	double f;	/* the scale of the frames: the text's when that is larger, else as without the zoom */
	int two;	/* a row in two lines */
	double margin, gap, row, head, wave;
	SegmentParam body, big;
	double adv, bigAdv;
	double muteW, barX, barW, barH, pctW;
	double nameRoom;	/* what is left for a device's name */
	double plotX, plotY, plotW, plotH;	/* the graph of the sound */
} L;

#define BASE_MARGIN 10
#define BASE_GAP 8
#define BASE_HEAD 30
#define BASE_EMPTY 18	/* the line of a section with nothing in it */
#define SECTION_TOP 22
#define SECTION_BOTTOM 6
#define BASE_WAVE 112	/* the panel of the graph */
#define MIN_WAVE 56
#define MIN_WAVE_SHARE 0.16	/* of the window, zoomed in */
#define MAX_WAVE_SHARE 0.32	/* of a tall window */
#define WAVE_TOP 25
#define WAVE_BOTTOM 8
#define MIN_SCALE 0.5

static int row_count(const AudioState *s)
{
	return s->nsinks + s->nsources + s->nplays + s->nrecs;
}

/* all but the rows and the graph, at scale 1 */
static double fixed_height(const AudioState *s)
{
	int empty = (s->nsinks == 0) + (s->nsources == 0) + (s->nplays == 0) + (s->nrecs == 0);

	return 2 * BASE_MARGIN + BASE_HEAD + 5 * BASE_GAP + 4 * (SECTION_TOP + SECTION_BOTTOM) + empty * BASE_EMPTY;
}

unsigned audioface_height(const AudioState *s)
{
	return (unsigned)(fixed_height(s) + row_count(s) * arrangements[0].row + BASE_WAVE);
}

/* the largest scale of an arrangement in w x h; tight: with the least room it can do with */
static double scale_of(const Arrangement *a, const AudioState *s, double w, double h, int tight)
{
	double kw = w / (tight ? a->minWidth : a->width), kh;

	if (tight)
		kh = h * (1 - MIN_WAVE_SHARE) / (fixed_height(s) + row_count(s) * a->minRow);
	else
		kh = h / (fixed_height(s) + row_count(s) * a->row + BASE_WAVE);
	return kw < kh ? kw : kh;
}

static double best_scale(const AudioState *s, double w, double h, int tight)
{
	double a = scale_of(&arrangements[0], s, w, h, tight), b = scale_of(&arrangements[1], s, w, h, tight);

	return a > b ? a : b;
}

double audioface_max_zoom(const AudioState *s, double full_w, double full_h)
{
	double fit = best_scale(s, full_w, full_h, 0), max = fit > 0 ? best_scale(s, full_w, full_h, 1) / fit : 1;

	return max > 1 ? max : 1;
}

/* the scale from the window around the canvas and its zoom; then the room left over shared */
static void layout(const Canvas *cv, const AudioState *s)
{
	double fw = canvas_frame_width(cv), fh = canvas_frame_height(cv), zoom = canvas_zoom(cv), left, part, right, row, wave;
	const Arrangement *a;
	int n = row_count(s);

	L.fit = best_scale(s, fw, fh, 0);
	if (L.fit < MIN_SCALE)
		L.fit = MIN_SCALE;
	L.k = L.fit * (zoom > 0 ? zoom : 1);
	if (L.k < MIN_SCALE)
		L.k = MIN_SCALE;
	L.two = scale_of(&arrangements[1], s, fw, fh, 0) > scale_of(&arrangements[0], s, fw, fh, 0);
	/* zoomed in past what it can do, the other way when that one still can */
	if (scale_of(&arrangements[L.two], s, fw, fh, 1) < L.k &&
	    scale_of(&arrangements[!L.two], s, fw, fh, 1) > scale_of(&arrangements[L.two], s, fw, fh, 1))
		L.two = !L.two;
	a = &arrangements[L.two];

	L.w = cv->width;
	L.f = L.k > L.fit ? L.k : L.fit;
	L.margin = BASE_MARGIN * L.f;
	L.gap = BASE_GAP * L.f;
	L.head = BASE_HEAD * L.f;
	/* without the zoom: what is over goes half to the rows, while they are not half as tall
	 * again, half to the graph, up to its share; then to the rows */
	row = a->row * L.fit;
	wave = BASE_WAVE * L.fit;
	left = cv->height - fixed_height(s) * L.fit - n * row - wave;
	if (left > 0) {
		part = n * a->row * 0.5 * L.fit;
		part = part > left / 2 ? left / 2 : part;
		if (n > 0 && wave + left - part > MAX_WAVE_SHARE * cv->height)
			part = wave + left - MAX_WAVE_SHARE * cv->height;
		part = part > left ? left : part;
		if (n > 0)
			row += part / n;
		wave += left - part;
	}
	/* the bars: thicker in taller rows */
	L.barH = 10 * L.fit + (row - a->row * L.fit) * 0.4;
	L.barH = L.barH > 18 * L.fit ? 18 * L.fit : L.barH;
	/* zoomed in, the frames around the text take more: both give it by the same part, the rows
	 * no shorter than their text */
	left = cv->height - fixed_height(s) * L.f;
	part = left / (n * row + wave);
	L.row = row * part;
	if (L.row < a->minRow * L.k)
		L.row = a->minRow * L.k;
	L.wave = left - n * L.row;
	L.barH *= part < 1 ? L.row / row : 1;

	L.body = segment_param_scaled(&segment_param_7x10, L.k);
	L.big = segment_param_scaled(&segment_param_8x12, L.k);
	L.adv = 8.0 * L.k;
	L.bigAdv = 9.0 * L.k;
	L.muteW = 16 * L.k;
	L.pctW = 4 * L.adv;
	right = L.w - L.margin - 8 * L.k;
	if (L.two) {
		L.barX = L.margin + 8 * L.k + L.muteW + 8 * L.k;
		L.barW = right - L.barX;
		L.nameRoom = right - L.pctW - 8 * L.k - (L.margin + 26 * L.k);
	} else {
		/* the bar: what the text leaves, a third of the width at least */
		L.barW = (L.w - 2 * L.margin) * 0.34;
		L.barX = right - L.pctW - 8 * L.k - L.barW;
		L.nameRoom = L.barX - 10 * L.k - L.muteW - L.margin - 38 * L.k;
	}
}

static void add(AudioHits *hits, AudioHitKind kind, AudioKind dir, int stream, int item, double x, double y, double w,
		double h)
{
	AudioHit *t;

	if (hits->n >= AUDIO_MAX_HITS)
		return;
	t = &hits->hit[hits->n++];
	t->kind = kind;
	t->dir = dir;
	t->stream = stream;
	t->item = item;
	t->x = x;
	t->y = y;
	t->w = w;
	t->h = h;
}

const AudioHit *audioface_hit(const AudioHits *hits, double x, double y)
{
	int i;

	for (i = 0; i < hits->n; i++) {
		const AudioHit *t = &hits->hit[i];

		if (x >= t->x && x < t->x + t->w && y >= t->y && y < t->y + t->h)
			return t;
	}
	return NULL;
}

/* a panel of the mixer: rounded, a fine line around it */
static void frame(Canvas *cv, double y, double h)
{
	double x = L.margin, w = L.w - 2 * L.margin, line = L.k < 1 ? 1 : floor(L.k + 0.5), r = 5 * L.k;

	y = floor(y);
	h = floor(h);
	rounded(cv, x, y, w, h, r, look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.2));
	rounded(cv, x + line, y + line, w - 2 * line, h - 2 * line, r - line, CLOCK_COLOR_BACKGROUND);
}

/* what can be read but is not chosen: between the labels and what is lit */
static uint32_t soft(void)
{
	return look_mix(DIM, CLOCK_COLOR_LED, 0.4);
}

/* the text's height: the segments' body */
static double text_height(void)
{
	return 2 * L.body.vlength + L.body.width;
}

/*
 * A name in n characters of the segments, upper case without accents, its
 * end cut with a dot; in a font's style as it is, its end cut with an ellipsis
 * where it would pass n segments' characters.
 */
static void cut(char *out, size_t size, const char *text, int n)
{
	char s[256];
	int i;

	if (!look_segments()) {
		double room = L.adv * n;
		size_t len;

		snprintf(out, size, "%s", text ? text : "");
		if (WMDockLookCellsWidth(LOOK_SCREEN, LOOK_DIGITS, text_height(), out) <= room)
			return;
		for (len = strlen(out); len > 0;) {
			do
				len--;
			while (len > 0 && (out[len] & 0xc0) == 0x80);
			while (len > 0 && out[len - 1] == ' ')
				len--;
			if (len + 4 > size)
				continue;
			memcpy(out + len, "\xe2\x80\xa6", 4);	/* … */
			if (WMDockLookCellsWidth(LOOK_SCREEN, LOOK_DIGITS, text_height(), out) <= room)
				return;
		}
		return;
	}
	/* the segment font has no accents */
	audio_ascii(s, sizeof(s), text);

	for (i = 0; s[i] && i < n && (size_t)i + 1 < size; i++)
		out[i] = s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 'a' + 'A') : s[i];
	if (s[i] && i > 1)
		out[i - 1] = '.';
	out[i] = 0;
}

/* the text's baseline in a row whose middle is y */
static double baseline(double y)
{
	return y + text_height() / 2;
}

/*
 * The middles of the name and of the bar in the row whose middle is y, and
 * where one gives way to the other; in two lines both together in the middle
 * of the row, however tall it is.
 */
static double name_gap(void)
{
	double bar = L.barH > 16 * L.k ? L.barH : 16 * L.k, gap = (L.row - text_height() - bar) * 0.4;

	return gap > 6 * L.k ? 6 * L.k : gap;
}

static double bar_line(double y)
{
	return L.two ? y + (text_height() + name_gap()) / 2 : y;
}

static double name_line(double y)
{
	double bar = L.barH > 16 * L.k ? L.barH : 16 * L.k;

	return L.two ? y - (bar + name_gap()) / 2 : y;
}

static double split(double y)
{
	double bar = L.barH > 16 * L.k ? L.barH : 16 * L.k;

	return bar_line(y) - (bar + name_gap()) / 2;
}

/* the mute box, the bar and the percentage of a row; its middle at y */
static void controls(Canvas *cv, AudioHits *hits, AudioKind dir, int stream, int item, double y, int volume, int mute)
{
	double right = L.w - L.margin - 8 * L.k, by = bar_line(y);
	double mx = L.barX - (L.two ? 8 : 10) * L.k - L.muteW;
	double top = L.two ? split(y) : y - L.row / 2, h = y + L.row / 2 - top;
	char pct[16];

	if (look_segments()) {
		/* the mute box: an M, red when muted */
		rounded(cv, mx, by - 8 * L.k, L.muteW, 16 * L.k, 3 * L.k,
			mute ? RED_DIM : look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.14));
		mon_text_aligned(cv, &L.body, mx + 4.5 * L.k, baseline(by), L.adv, 0, mute ? RED : soft(), "M");
	} else {
		/* a round button with a speaker, struck out and red when muted */
		double s = 0.95 * L.k, sx = mx + L.muteW / 2 - 4.5 * s, sy = by - 5 * s;

		rounded(cv, mx, by - 8 * L.k, L.muteW, 16 * L.k, 4 * L.k,
			mute ? look_mix(CLOCK_COLOR_BACKGROUND, RED, 0.22) : look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.08));
		speaker(cv, sx, sy, s, mute ? RED : DIM);
		if (mute)
			canvas_line(cv, mx + 3 * L.k, by + 6 * L.k, mx + L.muteW - 3 * L.k, by - 6 * L.k, 1.4 * L.k, RED);
	}
	add(hits, AUDIO_HIT_MUTE, dir, stream, item, mx, top, L.muteW, h);
	volume_bar(cv, L.barX, floor(by - L.barH / 2 + 0.5), L.barW, floor(L.barH + 0.5), L.fit, volume, mute);
	add(hits, AUDIO_HIT_VOLUME, dir, stream, item, L.barX, top, L.barW, h);
	snprintf(pct, sizeof(pct), "%d%%", volume);
	mon_text_aligned(cv, &L.body, right - L.adv * (double)strlen(pct), baseline(name_line(y)), L.adv, 1,
			 mute ? RED : volume > 100 ? AMBER : look_segments() ? CLOCK_COLOR_LED : soft(), pct);
}

/* the rows of a section, or the line that says there are none */
static double rows_height(int n)
{
	return n > 0 ? n * L.row : BASE_EMPTY * L.f;
}

/* a section's panel, its title and a line from it to the edge; where its rows start */
static double heading(Canvas *cv, double y, int n, const char *text)
{
	double x = L.margin + 8 * L.k, end;

	frame(cv, y, (SECTION_TOP + SECTION_BOTTOM) * L.f + rows_height(n));
	mon_text(cv, &L.body, x, baseline(y + 11 * L.f), L.adv, soft(), text);
	end = x + L.adv * ((double)strlen(text) + 0.5);
	canvas_fill_rect(cv, end, floor(y + 11 * L.f), L.w - L.margin - 8 * L.k - end, 1,
			 look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.14));
	if (n == 0)
		mon_text(cv, &L.body, x, baseline(y + (SECTION_TOP + BASE_EMPTY / 2) * L.f), L.adv, DIM, _("NONE"));
	return y + SECTION_TOP * L.f;
}

static double device_section(Canvas *cv, AudioHits *hits, double y, const AudioDevice *d, int n, AudioKind dir,
			     const char *title)
{
	double x = L.margin + 8 * L.k;
	char name[160];
	int i;

	y = heading(cv, y, n, title);
	for (i = 0; i < n; i++) {
		double my = y + i * L.row + L.row / 2, ny = name_line(my);

		/* the default chosen as in a list: its row in a tint of the selection */
		if (d[i].isDefault)
			rounded(cv, x - 4 * L.k, my - L.row / 2 + L.k, L.w - 2 * L.margin - 8 * L.k, L.row - 2 * L.k, 4 * L.k,
				look_mix(CLOCK_COLOR_BACKGROUND, look_select(), 0.1));
		/* its mark: a lit dot in a ring; the others an empty ring to click */
		canvas_ellipse_ring(cv, x + 5 * L.k, ny, 4.6 * L.k, 4.6 * L.k, 1.2 * L.k, 1.2 * L.k,
				    d[i].isDefault ? look_select() : DIM);
		if (d[i].isDefault) {
			canvas_clear_path(cv);
			canvas_ellipse(cv, x + 5 * L.k, ny, 2.6 * L.k, 2.6 * L.k, 0);
			canvas_fill(cv, look_select());
		}
		cut(name, sizeof(name), d[i].desc, (int)(L.nameRoom / L.adv));
		add(hits, AUDIO_HIT_DEFAULT, dir, 0, i, x - 2, my - L.row / 2, 18 * L.k + L.adv * (double)strlen(name),
		    L.two ? split(my) - my + L.row / 2 : L.row);
		mon_text(cv, &L.body, x + 18 * L.k, baseline(ny), L.adv,
			 d[i].isDefault || !look_segments() ? CLOCK_COLOR_LED : soft(), name);
		controls(cv, hits, dir, 0, i, my, d[i].volume, d[i].mute);
	}
	return y + rows_height(n) + SECTION_BOTTOM * L.f + L.gap;
}

/* the short name of the device a program goes to */
static void device_name(char *out, size_t size, const AudioDevice *d, int n, int index, int chars)
{
	int i;

	for (i = 0; i < n; i++)
		if (d[i].index == index) {
			cut(out, size, d[i].desc, chars);
			return;
		}
	snprintf(out, size, "?");
}

static double stream_section(Canvas *cv, AudioHits *hits, double y, const AudioStream *st, int n,
			     const AudioDevice *d, int nd, AudioKind dir, const char *title)
{
	int room = (int)((L.nameRoom + 18 * L.k) / L.adv), nameChars = L.two ? room / 2 : 16;
	int devChars;
	double x = L.margin + 8 * L.k, devx;
	char name[64], dev[160];
	int i;

	nameChars = nameChars > 24 ? 24 : nameChars;
	devx = x + (nameChars + 1) * L.adv;
	devChars = room - nameChars - 3;
	if (devChars < 4)
		devChars = 4;
	y = heading(cv, y, n, title);
	for (i = 0; i < n; i++) {
		double my = y + i * L.row + L.row / 2, ny = name_line(my);
		double aw = L.adv * 0.9, ah = 3 * L.k;
		uint32_t a = nd <= 1 ? DIM : look_segments() ? AMBER : look_select();

		cut(name, sizeof(name), st[i].app, nameChars);
		mon_text(cv, &L.body, x, baseline(ny), L.adv, CLOCK_COLOR_LED, name);
		/* where it goes: an arrow (its color says that a click moves it to the next one) and the device */
		device_name(dev, sizeof(dev), d, nd, st[i].device, devChars);
		canvas_line(cv, devx, ny, devx + aw, ny, 1.3 * L.k, a);
		canvas_line(cv, devx + aw - ah, ny - ah, devx + aw + 0.4 * L.k, ny + 0.4 * L.k, 1.3 * L.k, a);
		canvas_line(cv, devx + aw - ah, ny + ah, devx + aw + 0.4 * L.k, ny - 0.4 * L.k, 1.3 * L.k, a);
		mon_text(cv, &L.body, devx + L.adv * 1.7, baseline(ny), L.adv, soft(), dev);
		if (nd > 1)
			add(hits, AUDIO_HIT_MOVE, dir, 1, i, devx - 2, my - L.row / 2, L.adv * (1.7 + (double)strlen(dev)),
			    L.two ? split(my) - my + L.row / 2 : L.row);
		controls(cv, hits, dir, 1, i, my, st[i].volume, st[i].mute);
	}
	return y + rows_height(n) + SECTION_BOTTOM * L.f + L.gap;
}

/* --- the graph of the sound -------------------------------------------------------- */

/* a square with an arrow: the graph before (dir -1) or after */
static void arrow_box(Canvas *cv, double x, double y, double size, int dir)
{
	double cx = x + size / 2, cy = y + size / 2, a = size * 0.22;

	rounded(cv, x, y, size, size, 3 * L.k, look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.16));
	canvas_clear_path(cv);
	canvas_move_to(cv, cx + dir * a, cy);
	canvas_line_to(cv, cx - dir * a * 0.8, cy - a * 1.2);
	canvas_line_to(cv, cx - dir * a * 0.8, cy + a * 1.2);
	canvas_close_path(cv);
	canvas_fill(cv, look_select());
}

int audioface_wave_rect(double *x, double *y, double *w, double *h)
{
	*x = L.plotX;
	*y = L.plotY;
	*w = L.plotW;
	*h = L.plotH;
	return L.plotW > 0 && L.plotH > 0;
}

void audioface_wave(Canvas *cv, const AudioState *s, const AudioWave *wave, WaveStyle style)
{
	const AudioDevice *out = audio_default(s, AUDIO_OUTPUT);

	if (L.plotW <= 0 || L.plotH <= 0)
		return;
	canvas_fill_rect(cv, L.plotX, L.plotY, L.plotW, L.plotH, CLOCK_COLOR_BACKGROUND);
	audiowave_draw(cv, wave, style, L.plotX, L.plotY, L.plotW, L.plotH, L.fit, out && out->mute);
}

static void wave_section(Canvas *cv, AudioHits *hits, double y, const AudioState *s, const AudioWave *wave,
			 WaveStyle style)
{
	double x = L.margin + 8 * L.k, right = L.w - L.margin - 8 * L.k, box = 16 * L.k, by = y + 13 * L.f - box / 2;
	double next = right - box, prev = next - 4 * L.k - box, text = baseline(by + box / 2);
	char name[64];

	L.plotW = L.plotH = 0;
	if (L.wave < (WAVE_TOP + WAVE_BOTTOM + 8) * L.f)
		return;
	frame(cv, y, L.wave);
	mon_text(cv, &L.body, x, text, L.adv, soft(), _("WAVES"));
	snprintf(name, sizeof(name), "%s %d/%d", _(audiowave_title(style)), (int)style + 1, (int)WAVE_COUNT);
	mon_text_aligned(cv, &L.body, prev - 6 * L.k - L.adv * (double)strlen(name), text, L.adv, 1, CLOCK_COLOR_LED, name);
	arrow_box(cv, prev, by, box, -1);
	arrow_box(cv, next, by, box, 1);
	add(hits, AUDIO_HIT_WAVE_PREV, AUDIO_OUTPUT, 0, 0, prev, by, box, box);
	add(hits, AUDIO_HIT_WAVE_NEXT, AUDIO_OUTPUT, 0, 0, next, by, box, box);
	add(hits, AUDIO_HIT_WAVE, AUDIO_OUTPUT, 0, 0, L.margin, y, L.w - 2 * L.margin, L.wave);
	/* whole pixels: it is drawn alone, over itself */
	L.plotX = ceil(x);
	L.plotY = ceil(y + WAVE_TOP * L.f);
	L.plotW = floor(right) - L.plotX;
	L.plotH = floor(y + L.wave - WAVE_BOTTOM * L.f) - L.plotY;
	audioface_wave(cv, s, wave, style);
}

void audioface_window(Canvas *cv, const AudioState *s, const AudioWave *wave, WaveStyle style, AudioHits *hits)
{
	double y;

	layout(cv, s);
	y = L.margin;
	hits->n = 0;
	canvas_clear(cv, WINDOW_BACK);
	frame(cv, y, L.head);
	speaker(cv, L.margin + 8 * L.k, y + L.head / 2 - 6 * L.k, 1.2 * L.k, look_select());
	mon_text(cv, &L.big, L.margin + 26 * L.k, y + L.head / 2 + 6 * L.k, L.bigAdv, CLOCK_COLOR_LED,
		 s->ok ? _("AUDIO MIXER") : _("NO SOUND SERVER"));
	y += L.head + L.gap;
	y = device_section(cv, hits, y, s->sinks, s->nsinks, AUDIO_OUTPUT, _("OUTPUT"));
	y = device_section(cv, hits, y, s->sources, s->nsources, AUDIO_INPUT, _("INPUT"));
	y = stream_section(cv, hits, y, s->plays, s->nplays, s->sinks, s->nsinks, AUDIO_OUTPUT, _("PLAYING"));
	y = stream_section(cv, hits, y, s->recs, s->nrecs, s->sources, s->nsources, AUDIO_INPUT, _("RECORDING"));
	wave_section(cv, hits, y, s, wave, style);
}
