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
 * A volume of AUDIO_BAR_MAX. In segments a VU meter, the last block amber
 * above 100%; in a font's style a slider as the system's: a groove, the level
 * in the selection color (red muted, the part above 100% the alert's) and a
 * knob at its end.
 */
static void volume_bar(Canvas *cv, double x, double y, double w, double h, int volume, int mute)
{
	int blocks = (int)(w / 3), i;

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
		uint32_t lit = mute ? RED_DIM : volume > AUDIO_BAR_MAX && i == blocks - 1 ? AMBER : look_select();

		canvas_fill_rect(cv, x + i * 3, y, 2, h, at <= volume ? lit : CLOCK_COLOR_OFF);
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
	volume_bar(cv, 15 * k, 7 * k, w - 18 * k, 6 * k, out ? out->volume : 0, out == NULL || out->mute);
	microphone(cv, 4 * k, 19 * k, k, in ? CLOCK_COLOR_LED : DIM);
	if (in == NULL || in->mute)
		cross(cv, 3 * k, 19 * k, k);
	volume_bar(cv, 15 * k, 21 * k, w - 18 * k, 6 * k, in ? in->volume : 0, in == NULL || in->mute);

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
 * The layout follows the window, as waycalendar's month: made for
 * AUDIO_WINDOW_WIDTH and the height of what it lists, everything grows
 * with the smaller of the two ratios (text, rows, controls); the bars take
 * the width left over. More rows than the window holds: all of it smaller.
 */
static struct {
	double k, w;
	double margin, gap, row, head;
	SegmentParam body, big;
	double adv, bigAdv;
	double muteW, barW, pctW;
	double nameRoom;	/* what is left for a device's name */
} L;

#define BASE_MARGIN 10
#define BASE_GAP 8
#define BASE_ROW 20

static int rows(int n)
{
	return n > 0 ? n : 1;
}

/* a section's height at scale 1 */
static double section_height(int n)
{
	return 14 + 8 + rows(n) * BASE_ROW + 6;
}

unsigned audioface_height(const AudioState *s)
{
	return (unsigned)(BASE_MARGIN + 30 + BASE_GAP + section_height(s->nsinks) + BASE_GAP + section_height(s->nsources) +
			  BASE_GAP + section_height(s->nplays) + BASE_GAP + section_height(s->nrecs) + BASE_MARGIN);
}

/*
 * Zoomed in, the rows give up their room first, down to the mute box; across,
 * a program's device keeps 4 characters beside its name and the controls:
 * the layout below needs 0.66 w - 125.2 k >= 166 k, w >= 441.2 k.
 */
#define MIN_ROW 17
#define AUDIO_MIN_WIDTH 442.0

static double fit_scale(const AudioState *s, double full_w, double full_h)
{
	double kw = full_w / (double)AUDIO_WINDOW_WIDTH, kh = full_h / (double)audioface_height(s);

	return kw < kh ? kw : kh;
}

/* the scale of the mixer in a window of full_w x full_h, at a zoom of its content */
static double window_scale(const AudioState *s, double full_w, double full_h, double zoom)
{
	double k = fit_scale(s, full_w, full_h) * (zoom > 0 ? zoom : 1);

	return k < 0.5 ? 0.5 : k;
}

double audioface_max_zoom(const AudioState *s, double full_w, double full_h)
{
	int n = rows(s->nsinks) + rows(s->nsources) + rows(s->nplays) + rows(s->nrecs);
	double low = audioface_height(s) - n * (BASE_ROW - MIN_ROW), kw = full_w / AUDIO_MIN_WIDTH, kh = full_h / low;
	double fit = fit_scale(s, full_w, full_h), max = fit > 0 ? (kw < kh ? kw : kh) / fit : 1;

	return max > 1 ? max : 1;
}

/*
 * k from the window around the canvas (the zoom in it); the panels fill
 * the canvas: across, and down with taller rows, so that a smaller zoom
 * makes the text smaller, not the frames.
 */
static void layout(const Canvas *cv, const AudioState *s)
{
	int n = rows(s->nsinks) + rows(s->nsources) + rows(s->nplays) + rows(s->nrecs);
	double extra;

	L.k = window_scale(s, canvas_frame_width(cv), canvas_frame_height(cv), canvas_zoom(cv));
	L.w = cv->width;
	L.margin = BASE_MARGIN * L.k;
	L.gap = BASE_GAP * L.k;
	L.row = BASE_ROW * L.k;
	/* taller rows fill the window; zoomed in, shorter ones make room for the text */
	extra = cv->height - audioface_height(s) * L.k;
	L.row += extra / n;
	if (L.row < MIN_ROW * L.k)
		L.row = MIN_ROW * L.k;
	L.head = 30 * L.k;
	L.body = segment_param_scaled(&segment_param_7x10, L.k);
	L.big = segment_param_scaled(&segment_param_8x12, L.k);
	L.adv = 8.0 * L.k;
	L.bigAdv = 9.0 * L.k;
	L.muteW = 16 * L.k;
	L.pctW = 4 * L.adv;
	/* the bar: what the text leaves, a third of the width at least */
	L.barW = (L.w - 2 * L.margin) * 0.34;
	L.nameRoom = L.w - 2 * L.margin - 16 * L.k - (L.muteW + 10 * L.k + L.barW + 8 * L.k + L.pctW) - 30 * L.k;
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
	return y + (2 * L.body.vlength + L.body.width) / 2;
}

/* the mute box, the bar and the percentage at the right of a row; its middle at y */
static void controls(Canvas *cv, AudioHits *hits, AudioKind dir, int stream, int item, double y, int volume, int mute)
{
	double right = L.w - L.margin - 8 * L.k, px = right - L.pctW, bx = px - 8 * L.k - L.barW;
	double mx = bx - 10 * L.k - L.muteW, half = L.row / 2;
	char pct[16];

	if (look_segments()) {
		/* the mute box: an M, red when muted */
		canvas_fill_rect(cv, mx, y - 8 * L.k, L.muteW, 16 * L.k, mute ? RED_DIM : CLOCK_COLOR_OFF);
		mon_text_aligned(cv, &L.body, mx + 4 * L.k, baseline(y), L.adv, 0, mute ? RED : DIM, "M");
	} else {
		/* a round button with a speaker, struck out and red when muted */
		double s = 0.95 * L.k, sx = mx + L.muteW / 2 - 4.5 * s, sy = y - 5 * s;

		rounded(cv, mx, y - 8 * L.k, L.muteW, 16 * L.k, 4 * L.k,
			mute ? look_mix(CLOCK_COLOR_BACKGROUND, RED, 0.22) : look_mix(CLOCK_COLOR_BACKGROUND, CLOCK_COLOR_LED, 0.08));
		speaker(cv, sx, sy, s, mute ? RED : DIM);
		if (mute)
			canvas_line(cv, mx + 3 * L.k, y + 6 * L.k, mx + L.muteW - 3 * L.k, y - 6 * L.k, 1.4 * L.k, RED);
	}
	add(hits, AUDIO_HIT_MUTE, dir, stream, item, mx, y - half, L.muteW, L.row);
	volume_bar(cv, bx, y - 5 * L.k, L.barW, 10 * L.k, volume, mute);
	add(hits, AUDIO_HIT_VOLUME, dir, stream, item, bx, y - half, L.barW, L.row);
	snprintf(pct, sizeof(pct), "%d%%", volume);
	mon_text_aligned(cv, &L.body, right - L.adv * (double)strlen(pct), baseline(y), L.adv, 1,
			 mute ? RED : volume > 100 ? AMBER : look_segments() ? CLOCK_COLOR_LED : DIM, pct);
}

static double heading(Canvas *cv, double y, int n, const char *text)
{
	panel(cv, L.margin, y, L.w - 2 * L.margin, (section_height(n) - rows(n) * BASE_ROW) * L.k + rows(n) * L.row);
	mon_text(cv, &L.body, L.margin + 8 * L.k, y + 14 * L.k, L.adv, DIM, text);
	return y + 22 * L.k;
}

static double device_section(Canvas *cv, AudioHits *hits, double y, const AudioDevice *d, int n, AudioKind dir,
			     const char *title)
{
	double x = L.margin + 8 * L.k;
	char name[96];
	int i;

	y = heading(cv, y, n, title);
	for (i = 0; i < n; i++) {
		double my = y + i * L.row + L.row / 2;

		if (look_segments()) {
			/* the default's mark: a lit dot; others a dark one to click */
			canvas_clear_path(cv);
			canvas_ellipse(cv, x + 5 * L.k, my, 4.5 * L.k, 4.5 * L.k, 0);
			canvas_fill(cv, d[i].isDefault ? CLOCK_COLOR_LED : CLOCK_COLOR_OFF);
		} else {
			/* the default chosen as in a list: its row in a tint of the selection, a radio button */
			if (d[i].isDefault)
				rounded(cv, x - 4 * L.k, my - L.row / 2 + 1.5 * L.k, L.nameRoom + 26 * L.k, L.row - 3 * L.k, 4 * L.k,
					look_mix(CLOCK_COLOR_BACKGROUND, look_select(), 0.16));
			canvas_ellipse_ring(cv, x + 5 * L.k, my, 5 * L.k, 5 * L.k, 1.3 * L.k, 1.3 * L.k,
					    d[i].isDefault ? look_select() : DIM);
			if (d[i].isDefault) {
				canvas_clear_path(cv);
				canvas_ellipse(cv, x + 5 * L.k, my, 2.6 * L.k, 2.6 * L.k, 0);
				canvas_fill(cv, look_select());
			}
		}
		cut(name, sizeof(name), d[i].desc, (int)(L.nameRoom / L.adv));
		add(hits, AUDIO_HIT_DEFAULT, dir, 0, i, x - 2, my - L.row / 2, 18 * L.k + L.adv * (double)strlen(name),
		    L.row);
		mon_text(cv, &L.body, x + 18 * L.k, baseline(my), L.adv,
			 d[i].isDefault || !look_segments() ? CLOCK_COLOR_LED : DIM, name);
		controls(cv, hits, dir, 0, i, my, d[i].volume, d[i].mute);
	}
	if (n == 0)
		mon_text(cv, &L.body, x + 18 * L.k, baseline(y + L.row / 2), L.adv, DIM, _("NONE"));
	return y + rows(n) * L.row + 6 * L.k + L.gap;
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
	double x = L.margin + 8 * L.k, devx = x + 17 * L.adv;
	int devChars = (int)((L.nameRoom + 18 * L.k - 17 * L.adv) / L.adv) - 2;
	char name[64], dev[96];
	int i;

	if (devChars < 4)
		devChars = 4;
	y = heading(cv, y, n, title);
	for (i = 0; i < n; i++) {
		double my = y + i * L.row + L.row / 2;

		cut(name, sizeof(name), st[i].app, 16);
		mon_text(cv, &L.body, x, baseline(my), L.adv, CLOCK_COLOR_LED, name);
		/* where it goes: > and the device, a click sends it to the next one */
		device_name(dev, sizeof(dev), d, nd, st[i].device, devChars);
		if (look_segments()) {
			mon_text(cv, &L.body, devx, baseline(my), L.adv, nd > 1 ? AMBER : DIM, ">");
		} else {
			/* an arrow to the device, in the selection color when a click moves it */
			uint32_t a = nd > 1 ? look_select() : DIM;
			double ax = devx, aw = L.adv * 0.9, ah = 3 * L.k;

			canvas_line(cv, ax, my, ax + aw, my, 1.3 * L.k, a);
			canvas_line(cv, ax + aw - ah, my - ah, ax + aw + 0.4 * L.k, my + 0.4 * L.k, 1.3 * L.k, a);
			canvas_line(cv, ax + aw - ah, my + ah, ax + aw + 0.4 * L.k, my - 0.4 * L.k, 1.3 * L.k, a);
		}
		mon_text(cv, &L.body, devx + L.adv * 1.5, baseline(my), L.adv, DIM, dev);
		if (nd > 1)
			add(hits, AUDIO_HIT_MOVE, dir, 1, i, devx - 2, my - L.row / 2, L.adv * (1.5 + (double)strlen(dev)),
			    L.row);
		controls(cv, hits, dir, 1, i, my, st[i].volume, st[i].mute);
	}
	if (n == 0)
		mon_text(cv, &L.body, x, baseline(y + L.row / 2), L.adv, DIM, _("NONE"));
	return y + rows(n) * L.row + 6 * L.k + L.gap;
}

void audioface_window(Canvas *cv, const AudioState *s, AudioHits *hits)
{
	double y;

	layout(cv, s);
	y = L.margin;
	hits->n = 0;
	canvas_clear(cv, WINDOW_BACK);
	panel(cv, L.margin, y, L.w - 2 * L.margin, L.head);
	speaker(cv, L.margin + 8 * L.k, y + 9 * L.k, 1.2 * L.k, CLOCK_COLOR_LED);
	mon_text(cv, &L.big, L.margin + 26 * L.k, y + 21 * L.k, L.bigAdv, CLOCK_COLOR_LED,
		 s->ok ? _("AUDIO MIXER") : _("NO SOUND SERVER"));
	y += L.head + L.gap;
	y = device_section(cv, hits, y, s->sinks, s->nsinks, AUDIO_OUTPUT, _("OUTPUT"));
	y = device_section(cv, hits, y, s->sources, s->nsources, AUDIO_INPUT, _("INPUT"));
	y = stream_section(cv, hits, y, s->plays, s->nplays, s->sinks, s->nsinks, AUDIO_OUTPUT, _("PLAYING"));
	stream_section(cv, hits, y, s->recs, s->nrecs, s->sources, s->nsources, AUDIO_INPUT, _("RECORDING"));
}
