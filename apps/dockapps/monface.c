/*
 * monface.c -- the pictures of waycpugraph, waymemgraph and waynetwork
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "monface.h"
#include "clockface.h"

#include <WINGs/WUtil.h>
#include <stdio.h>
#include <string.h>

#define WINDOW_BACK look_window()	/* around the panels, as waycalendar's month */
#define DIM LOOK_DIM	/* labels: between the lit and the unlit segments */
#define AMBER LOOK_ACCENT
#define RED LOOK_ALERT
#define TX_COLOR LOOK_ACCENT	/* sent traffic: amber beside the cyan received */
#define TX_FILL (0x99000000u | (look_mix(LOOK_BACK, LOOK_ACCENT, 0.35) & 0xffffffu))	/* sent over received in a graph: received still shows through */
#define CHOSEN_BACK look_mix(LOOK_BACK, LOOK_LIT, 0.2)	/* behind a chosen address or program, as a text field shows a selection */

#define MARGIN 10
#define GAP 8
#define LINE 15	/* a line of the body text */

/* body text, headings, the tiles' small text */
#define BODY (&segment_param_7x10)
#define BODY_ADV 8.0
#define HEAD (&segment_param_8x12)
#define HEAD_ADV 9.0
#define SMALL (&segment_param_6x8)
#define SMALL_ADV 6.5

/* --- pieces ---------------------------------------------------------------- */

double mon_text_aligned(Canvas *cv, const SegmentParam *p, double x, double y, double advance, int align,
			uint32_t color, const char *s)
{
	double gw = p->hlength + p->width, gh = 2 * p->vlength + p->width, d = p->width * 1.2;

	if (!look_segments()) {
		/* the look's style, in the same cells */
		look_string_aligned(cv, p, x, y, advance, align, color, 0, s);
		return x + advance * (double)strlen(s);
	}
	for (; *s; s++, x += advance) {
		switch (*s) {
		case ' ':
			break;
		case '.':
		case ',':
			canvas_fill_rect(cv, x + gw / 2 - d / 2, y - d, d, d, color);
			break;
		case ':':
			canvas_fill_rect(cv, x + gw / 2 - d / 2, y - gh * 0.3 - d / 2, d, d, color);
			canvas_fill_rect(cv, x + gw / 2 - d / 2, y - gh * 0.75 - d / 2, d, d, color);
			break;
		case '%':
			canvas_fill_rect(cv, x, y - gh, d, d, color);
			canvas_fill_rect(cv, x + gw - d, y - d, d, d, color);
			canvas_line(cv, x + gw, y - gh, x, y, p->width * 0.9, color);
			break;
		case '=':
			segment_alpha(cv, p, x, y, color, 0, '-');
			break;
		case '(':
		case ')': {
			double out = *s == '(' ? x + gw * 0.7 : x + gw * 0.3, in = *s == '(' ? x + gw * 0.35 : x + gw * 0.65;

			canvas_line(cv, out, y - gh, in, y - gh * 0.75, p->width * 0.9, color);
			canvas_line(cv, in, y - gh * 0.75, in, y - gh * 0.25, p->width * 0.9, color);
			canvas_line(cv, in, y - gh * 0.25, out, y, p->width * 0.9, color);
			break;
		}
		default:
			segment_alpha(cv, p, x, y, color, 0, *s);
			break;
		}
	}
	return x;
}

double mon_text(Canvas *cv, const SegmentParam *p, double x, double y, double advance, uint32_t color, const char *s)
{
	return mon_text_aligned(cv, p, x, y, advance, -1, color, s);
}

/* text centred on x */
static void text_center(Canvas *cv, const SegmentParam *p, double x, double y, double advance, uint32_t color,
			const char *s)
{
	mon_text_aligned(cv, p, x - (advance * (double)strlen(s) - (advance - p->hlength - p->width)) / 2, y, advance, 0,
			 color, s);
}

/* text ending at x */
static void text_right(Canvas *cv, const SegmentParam *p, double x, double y, double advance, uint32_t color,
		       const char *s)
{
	mon_text_aligned(cv, p, x - advance * (double)strlen(s), y, advance, 1, color, s);
}

uint32_t mon_level_color(double percent)
{
	return percent >= 85 ? RED : percent >= 60 ? AMBER : CLOCK_COLOR_LED;
}

static void panel(Canvas *cv, double x, double y, double w, double h)
{
	canvas_fill_rect(cv, x + 1, y + 1, w - 2, h - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, x, y, w, h, 1, 0);
}

/* a VU meter: blocks lit up to percent, each in the color of its level */
static void bar(Canvas *cv, double x, double y, double w, double h, double percent)
{
	int blocks = (int)(w / 3), i;

	if (blocks < 1)
		return;
	for (i = 0; i < blocks; i++) {
		double at = 100.0 * (i + 0.5) / blocks;

		canvas_fill_rect(cv, x + i * 3, y, 2, h, at <= percent ? mon_level_color(at) : CLOCK_COLOR_OFF);
	}
}

/* a vertical one, for the cores of the tile */
static void vbar(Canvas *cv, double x, double y, double w, double h, double percent)
{
	double lit = h * (percent < 0 ? 0 : percent > 100 ? 100 : percent) / 100;

	canvas_fill_rect(cv, x, y, w, h, CLOCK_COLOR_OFF);
	if (lit >= 0.5)
		canvas_fill_rect(cv, x, y + h - lit, w, lit, mon_level_color(percent));
}

/* parts side by side in one bar: values and their colors */
static void stacked(Canvas *cv, double x, double y, double w, double h, const double *part, const uint32_t *color,
		    int n, double total)
{
	int i;

	canvas_fill_rect(cv, x, y, w, h, CLOCK_COLOR_OFF);
	for (i = 0; i < n && total > 0; i++) {
		double pw = w * part[i] / total;

		if (pw >= 0.5)
			canvas_fill_rect(cv, x, y, pw, h, color[i]);
		x += pw;
	}
}

/* a history as an area from the bottom, its top lit; the newest at the right */
static void history(Canvas *cv, double x, double y, double w, double h, const double *v, double max, uint32_t line,
		    uint32_t fill)
{
	int cols = (int)w, i;

	if (max <= 0)
		max = 1;
	for (i = 0; i < cols; i++) {
		int k = SYS_HISTORY - cols + i;
		double val = k >= 0 ? v[k] : 0, hh = h * (val > max ? max : val) / max;

		if (hh < 0.5)
			continue;
		canvas_fill_rect(cv, x + i, y + h - hh, 1, hh, fill);
		canvas_fill_rect(cv, x + i, y + h - hh, 1, hh < 1 ? hh : 1, line);
	}
}

#define GUIDE look_mix(LOOK_BACK, LOOK_LIT, 0.13)	/* the guides of the windows' graphs: a shade above the panel */

/*
 * A history across the whole of w (the windows' graphs: wider than the
 * samples kept, which the tiles show one a pixel): an area from the bottom
 * (none when fill is transparent), a line along its top, faint dashed
 * guides at a quarter, half and three quarters of max.
 */
static void graph(Canvas *cv, double x, double y, double w, double h, const double *v, double max, uint32_t line,
		  uint32_t fill, int guides)
{
	double step = w / (SYS_HISTORY - 1), px, py, lx = x, ly = y + h;
	int i, q;

	if (max <= 0)
		max = 1;
	if (guides) {
		for (q = 1; q < 4; q++)
			for (px = x; px < x + w; px += 6)
				canvas_fill_rect(cv, px, y + h * q / 4.0, x + w - px < 3 ? x + w - px : 3, 1, GUIDE);
	}
	if (fill >> 24) {
		canvas_clear_path(cv);
		canvas_move_to(cv, x, y + h);
		for (i = 0; i < SYS_HISTORY; i++)
			canvas_line_to(cv, x + i * step, y + h - h * (v[i] < 0 ? 0 : v[i] > max ? max : v[i]) / max);
		canvas_line_to(cv, x + w, y + h);
		canvas_close_path(cv);
		canvas_fill(cv, fill);
	}
	for (i = 0; i < SYS_HISTORY; i++) {
		px = x + i * step;
		py = y + h - h * (v[i] < 0 ? 0 : v[i] > max ? max : v[i]) / max;
		if (i > 0)
			canvas_line(cv, lx, ly, px, py, 1.5, line);
		lx = px;
		ly = py;
	}
}

static double peak(const double *v, int n)
{
	double m = 0;
	int i;

	for (i = SYS_HISTORY - n; i < SYS_HISTORY; i++)
		if (i >= 0 && v[i] > m)
			m = v[i];
	return m;
}

/*
 * The tiles: little to read, large enough to read in the Dock. A panel
 * above (TILE_TOP pixels) and a display below with one value in digits
 * half again as large as wayclock's old ones, their strokes thicker; no
 * text smaller than the 8 x 12 cells.
 */
#define TILE_TOP 34

/*
 * The tiles are laid out for the content of a 64 pixel tile (TILE_SIZE
 * square); the Dock configures them as IconSize goes (45 for 48, 225 for
 * 240): the whole layout scaled by the same factor both ways, centred, so
 * a smaller tile is the same picture smaller, never squeezed.
 */
#define TILE_SIZE 60.0

typedef struct {
	double scale, offsetX, offsetY;
} TileScale;

static double tile_begin(Canvas *cv, TileScale *saved)
{
	double pw = cv->width < cv->height ? cv->width : cv->height;

	saved->scale = cv->scale;
	saved->offsetX = cv->offsetX;
	saved->offsetY = cv->offsetY;
	if (pw > 0)
		canvas_set_scale(cv, pw / TILE_SIZE, (cv->width - pw) / 2.0, (cv->height - pw) / 2.0);
	return TILE_SIZE;
}

static void tile_end(Canvas *cv, const TileScale *saved)
{
	cv->scale = saved->scale;
	cv->offsetX = saved->offsetX;
	cv->offsetY = saved->offsetY;
}

/* the display's font: 8 x 12 cells k times larger, strokes heavier for the Dock */
static SegmentParam tile_font(double k)
{
	SegmentParam p = segment_param_scaled(&segment_param_8x12, k);

	p.width *= 1.35;
	return p;
}

/* the display at the bottom of a tile, a text centred in it */
static void tile_display(Canvas *cv, double w, const char *text, uint32_t color)
{
	double h = w - TILE_TOP, k = 1.45, adv;
	SegmentParam p;

	canvas_fill_rect(cv, 1, TILE_TOP + 1, w - 2, h - 2, CLOCK_COLOR_BACKGROUND);
	canvas_bezel(cv, 0, TILE_TOP, w, h, 1.0, 0);
	/* as large as fits the width */
	for (;; k -= 0.05) {
		p = tile_font(k);
		adv = p.hlength + p.width + 2.2 * k;
		if (adv * (double)strlen(text) - 2 * k <= w - 6 || k <= 0.8)
			break;
	}
	mon_text_aligned(cv, &p, (w - (adv * (double)strlen(text) - 2 * k)) / 2, w - (h - (2 * p.vlength + p.width)) / 2 - 1,
			 adv, 0, color, text);
}

/* a percentage in the display */
static void tile_percent(Canvas *cv, double w, double value)
{
	char text[8];
	int v = (int)(value + 0.5);

	snprintf(text, sizeof(text), "%d%%", v < 0 ? 0 : v > 100 ? 100 : v);
	tile_display(cv, w, text, mon_level_color(value));
}

/* --- tiles ------------------------------------------------------------------- */

/* CPU: the total's history, a bar for each core (cores merged when too many), the total */
void monface_cpu_tile(Canvas *cv, const SysCpu *c)
{
	TileScale saved;
	double w = tile_begin(cv, &saved), top = TILE_TOP;
	int n = c->ncpu > 0 ? c->ncpu : 1, group = 1, bars, i;
	double bw;

	canvas_clear(cv, WINDOW_BACK);
	panel(cv, 0, 0, w, top);
	history(cv, 2, 2, w - 4, 12, c->history, 100, CLOCK_COLOR_LED, DIM);
	while ((w - 4) / ((n + group - 1) / group) < 2)
		group++;
	bars = (n + group - 1) / group;
	bw = (w - 4) / bars;
	for (i = 0; i < bars; i++) {
		double sum = 0;
		int k, m = 0;

		for (k = i * group; k < (i + 1) * group && k < n; k++, m++)
			sum += c->core[k];
		vbar(cv, 2 + i * bw, 16, bw >= 3 ? bw - 1 : bw, top - 18, m ? sum / m : 0);
	}
	tile_percent(cv, w, c->total);
	tile_end(cv, &saved);
}

/* memory: what programs hold in large digits, RAM and swap as bars, the use */
void monface_mem_tile(Canvas *cv, const SysMem *m)
{
	TileScale saved;
	double w = tile_begin(cv, &saved);
	double parts[3], pct = m->total ? 100.0 * (double)m->used / (double)m->total : 0;
	uint32_t colors[3] = { CLOCK_COLOR_LED, DIM, LOOK_FAINT };
	SegmentParam p = tile_font(1.0);
	char used[16];

	canvas_clear(cv, WINDOW_BACK);
	panel(cv, 0, 0, w, TILE_TOP);
	sys_format_kb(used, sizeof(used), m->used);
	text_center(cv, &p, w / 2, 16, 9.0, CLOCK_COLOR_LED, used);
	parts[0] = (double)m->used;
	parts[1] = (double)m->buffers;
	parts[2] = (double)m->cached;
	colors[0] = mon_level_color(pct);
	stacked(cv, 3, 20, w - 6, 5, parts, colors, 3, (double)m->total);
	if (m->swapTotal) {
		double sp = 100.0 * (double)(m->swapTotal - m->swapFree) / (double)m->swapTotal;

		parts[0] = (double)(m->swapTotal - m->swapFree);
		colors[0] = mon_level_color(sp);
		stacked(cv, 3, 27, w - 6, 4, parts, colors, 1, (double)m->swapTotal);
	} else {
		canvas_fill_rect(cv, 3, 27, w - 6, 4, CLOCK_COLOR_OFF);
	}
	tile_percent(cv, w, pct);
	tile_end(cv, &saved);
}

/* an arrow down (received) or up (sent) in a cell of h pixels, its bottom at y */
static void arrow(Canvas *cv, double x, double y, double h, int down, uint32_t color)
{
	double s = h * 0.55;

	canvas_clear_path(cv);
	if (down) {
		canvas_move_to(cv, x, y - s);
		canvas_line_to(cv, x + s, y - s);
		canvas_line_to(cv, x + s / 2, y);
	} else {
		canvas_move_to(cv, x, y);
		canvas_line_to(cv, x + s, y);
		canvas_line_to(cv, x + s / 2, y - s);
	}
	canvas_close_path(cv);
	canvas_fill(cv, color);
	canvas_fill_rect(cv, x + s / 2 - 0.75, down ? y - h + 1 : y - s, 1.5, h - s - 1 > 0 ? h - s : 0, color);
}

/* network: received and sent each second on the main interface, its name */
void monface_net_tile(Canvas *cv, const SysNet *n)
{
	TileScale saved;
	double w = tile_begin(cv, &saved);
	const SysNetIf *nif = sys_net_main(n);
	SegmentParam p = tile_font(1.0);
	double gh = 2 * p.vlength + p.width;
	char rate[16], name[8];

	canvas_clear(cv, WINDOW_BACK);
	panel(cv, 0, 0, w, TILE_TOP);
	arrow(cv, 4, 15, gh, 1, CLOCK_COLOR_LED);
	sys_format_bytes(rate, sizeof(rate), nif ? nif->rxRate : 0);
	text_right(cv, &p, w - 2, 15, 9.0, CLOCK_COLOR_LED, rate);
	arrow(cv, 4, 30, gh, 0, TX_COLOR);
	sys_format_bytes(rate, sizeof(rate), nif ? nif->txRate : 0);
	text_right(cv, &p, w - 2, 30, 9.0, TX_COLOR, rate);
	snprintf(name, sizeof(name), "%.6s", nif ? nif->name : "----");
	tile_display(cv, w, name, nif && strcmp(nif->state, "down") != 0 ? CLOCK_COLOR_LED : DIM);
	tile_end(cv, &saved);
}

/*
 * Bluetooth: the rune and the device connected (its name, cut) above; in
 * the display its battery, or the state: ON, OFF, LINK (connected, no
 * battery told), ---- (no adapter). Searching, the rune is amber.
 */
void monface_bt_tile(Canvas *cv, int present, int powered, int searching, int connected, int shownIndex,
		     const char *name, int battery)
{
	TileScale saved;
	double w = tile_begin(cv, &saved);
	uint32_t rune = !present || !powered ? DIM : searching ? AMBER : CLOCK_COLOR_LED;
	double x = 11, top = 5, h = 24, r = 5.5, lw = 2.2;
	SegmentParam p = tile_font(0.9);
	char shown[16];
	int i;

	canvas_clear(cv, WINDOW_BACK);
	panel(cv, 0, 0, w, TILE_TOP);
	/* the rune: a stem and two arrow heads to its right */
	canvas_line(cv, x, top, x, top + h, lw, rune);
	canvas_line(cv, x, top, x + r, top + h / 4, lw, rune);
	canvas_line(cv, x + r, top + h / 4, x - r, top + 3 * h / 4, lw, rune);
	canvas_line(cv, x, top + h, x + r, top + 3 * h / 4, lw, rune);
	canvas_line(cv, x + r, top + 3 * h / 4, x - r, top + h / 4, lw, rune);
	if (present && powered && connected > 0 && name) {
		int k;

		/* its first four letters, the spaces left out: "MX Master 3S" and "MX Mechanical" differ */
		for (i = k = 0; name[k] && i < 4; k++)
			if (name[k] != ' ')
				shown[i++] = name[k] >= 'a' && name[k] <= 'z' ? (char)(name[k] - 'a' + 'A') : name[k];
		shown[i] = 0;
		text_right(cv, &p, w - 2, 23, 8.5, CLOCK_COLOR_LED, shown);
	}
	/* several connected: a dot each over the name, the one shown lit (the wheel goes through them) */
	if (present && powered && connected > 1) {
		int n = connected < 6 ? connected : 6;

		for (i = 0; i < n; i++) {
			int lit = i == (shownIndex < n ? shownIndex : n - 1);

			canvas_ellipse(cv, w - 5 - (n - 1 - i) * 5.5, 7, lit ? 2.2 : 1.4, lit ? 2.2 : 1.4, 0);
			canvas_fill(cv, lit ? CLOCK_COLOR_LED : DIM);
		}
	}
	if (!present)
		snprintf(shown, sizeof(shown), "----");
	else if (!powered)
		snprintf(shown, sizeof(shown), "OFF");
	else if (connected > 0 && battery >= 0)
		snprintf(shown, sizeof(shown), "%d%%", battery);
	else
		snprintf(shown, sizeof(shown), connected > 0 ? "LINK" : "ON");
	tile_display(cv, w, shown, !present || !powered ? DIM : battery >= 0 && battery < 20 ? AMBER : CLOCK_COLOR_LED);
	tile_end(cv, &saved);
}

/* --- windows ------------------------------------------------------------------- */

static int core_columns(const SysCpu *c)
{
	return c->ncpu > 8 ? 2 : 1;
}

static double programs_height(void)
{
	return LINE * (MON_PROGRAM_ROWS + 1) + 18;
}

unsigned monface_cpu_height(const SysCpu *c)
{
	int rows = (c->ncpu + core_columns(c) - 1) / core_columns(c);

	return (unsigned)(MARGIN + 46 + GAP + (rows * LINE + 14) + GAP + 76 + GAP + programs_height() + MARGIN);
}

unsigned monface_mem_height(void)
{
	return (unsigned)(MARGIN + 30 + GAP + 118 + GAP + 76 + GAP + programs_height() + MARGIN);
}

unsigned monface_net_height(int interfaces)
{
	if (interfaces < 1)
		interfaces = 1;
	return (unsigned)(MARGIN + 30 + GAP + interfaces * (3 * LINE + 14) + GAP + programs_height() + MARGIN);
}

/* the room the programs need at least: their heading and a few of them (more fill a taller window) */
static double programs_min_height(void)
{
	return LINE * 4 + 18;
}

unsigned monface_net_min_height(int interfaces)
{
	if (interfaces < 1)
		interfaces = 1;
	return (unsigned)(MARGIN + 30 + GAP + interfaces * (3 * LINE + 14) + GAP + programs_min_height() + MARGIN);
}

/* the width the windows are laid out in: the window's, never narrower than they can be
 * (the zoom of the window stops before) */
static double window_width(const Canvas *cv)
{
	return canvas_width(cv) > MON_MIN_WIDTH ? canvas_width(cv) : MON_MIN_WIDTH;
}

unsigned monface_cpu_min_height(const SysCpu *c)
{
	int rows = (c->ncpu + core_columns(c) - 1) / core_columns(c);

	return (unsigned)(MARGIN + 46 + GAP + (rows * LINE + 14) + GAP + 76 + GAP + programs_min_height() + MARGIN);
}

unsigned monface_mem_min_height(void)
{
	return (unsigned)(MARGIN + 30 + GAP + 118 + GAP + 76 + GAP + programs_min_height() + MARGIN);
}

/* a panel with a heading in its top left; returns the y of its first line */
static double section(Canvas *cv, double y, double h, const char *heading)
{
	double w = window_width(cv);

	panel(cv, MARGIN, y, w - 2 * MARGIN, h);
	if (heading)
		mon_text(cv, BODY, MARGIN + 8, y + 14, BODY_ADV, DIM, heading);
	return y + (heading ? 14 + LINE : 14);
}

/* text cut to n characters, upper case as the display shows it */
static void cut(char *out, size_t size, const char *s, int n)
{
	int i;

	for (i = 0; s[i] && i < n && (size_t)i + 1 < size; i++)
		out[i] = s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 'a' + 'A') : s[i];
	out[i] = 0;
}

typedef enum { COL_CPU, COL_MEM, COL_NET } Column;

static void to_pixels(const Canvas *cv, double x, double y, double *px, double *py);

static int programsFirst;	/* the first program listed: the list scrolled */
static double programsRoom;	/* pixels of the canvas its scroller takes at its side */
static int programsRoomLeft;	/* that side is the left */
static MonList programsShown;
static char programChosen[32];
/* the rows drawn, in pixels of the canvas: their left and right, the top of the first, the height of one */
static double rowsX0, rowsX1, rowsY0, rowsHeight;
static int rowsShown;

void monface_programs_choose(const char *name)
{
	snprintf(programChosen, sizeof(programChosen), "%s", name ? name : "");
}

const char *monface_programs_chosen(void)
{
	return programChosen;
}

int monface_program_at(double x, double y)
{
	if (rowsShown <= 0 || rowsHeight <= 0 || x < rowsX0 || x >= rowsX1 || y < rowsY0 ||
	    y >= rowsY0 + rowsShown * rowsHeight)
		return -1;
	return programsShown.first + (int)((y - rowsY0) / rowsHeight);
}

void monface_programs_scroll(int first)
{
	programsFirst = first < 0 ? 0 : first;
}

void monface_programs_room(double pixels, int left)
{
	programsRoom = pixels > 0 ? pixels : 0;
	programsRoomLeft = left;
}

const MonList *monface_programs(void)
{
	return &programsShown;
}

/* the programs that use the most, sorted already; from programsFirst on, as many as the panel holds */
static void programs(Canvas *cv, double y, const SysProcs *p, Column first, double memTotalKb)
{
	if (memTotalKb <= 0)
		memTotalKb = (double)p->memTotal;
	double w = window_width(cv), x = MARGIN + 8, right, column, panel_h, top = y, room, lroom;
	int i, rows, total, chars;

	/* the panel takes the rest of the window: a taller one lists more */
	panel_h = canvas_height(cv) - MARGIN - y;
	if (panel_h < 2 * LINE + 18)
		panel_h = 2 * LINE + 18;
	rows = (int)((panel_h - 18) / LINE) - 1;
	if (rows < 1)
		rows = 1;
	/* the network lists the programs with connections: sorted, they come first */
	total = p->n;
	if (first == COL_NET)
		for (total = 0; total < p->n && p->progs[total].tcp + p->progs[total].udp + p->progs[total].listen > 0;
		     total++)
			;
	if (programsFirst > total - rows)
		programsFirst = total - rows > 0 ? total - rows : 0;
	/* the columns keep out of the scroller when there is one: they end before it, or start after it */
	room = total > rows ? programsRoom / (cv->scale > 0 ? cv->scale : 1) : 0;
	lroom = programsRoomLeft ? room : 0;
	if (programsRoomLeft)
		room = 0;
	x += lroom;
	right = w - MARGIN - (room > 8 ? room : 8);
	/* the name up to the first column (TCP or PROC), a space before it: 30 characters at most */
	column = first == COL_NET ? right - 160 - 3 * BODY_ADV : right - 176 - 4 * BODY_ADV;
	chars = (int)((column - x) / BODY_ADV) - 1;
	if (chars > 30)
		chars = 30;
	programsShown.first = programsFirst;
	programsShown.visible = rows;
	programsShown.total = total;
	to_pixels(cv, MARGIN, top, &programsShown.x, &programsShown.y);
	to_pixels(cv, w - MARGIN, top + panel_h, &programsShown.width, &programsShown.height);
	programsShown.width -= programsShown.x;
	programsShown.height -= programsShown.y;
	y = section(cv, y, panel_h, NULL);
	mon_text(cv, BODY, x, y, BODY_ADV, DIM, _("PROGRAM"));
	if (first == COL_NET) {
		text_right(cv, BODY, right - 160, y, BODY_ADV, DIM, "TCP");
		text_right(cv, BODY, right - 104, y, BODY_ADV, DIM, "UDP");
		text_right(cv, BODY, right - 40, y, BODY_ADV, DIM, _("LISTEN"));
		text_right(cv, BODY, right, y, BODY_ADV, DIM, _("PROC"));
	} else {
		text_right(cv, BODY, right - 176, y, BODY_ADV, DIM, _("PROC"));
		text_right(cv, BODY, right - 112, y, BODY_ADV, DIM, "CPU%");
		text_right(cv, BODY, right - 48, y, BODY_ADV, DIM, "MEM");
		text_right(cv, BODY, right, y, BODY_ADV, DIM, "MEM%");
	}
	/* a row from 12 above its baseline to 3 below: the rows touch */
	to_pixels(cv, MARGIN + 3 + lroom, y + 3, &rowsX0, &rowsY0);
	to_pixels(cv, right + 5, y + 3 + LINE, &rowsX1, &rowsHeight);
	rowsHeight -= rowsY0;
	rowsShown = 0;
	for (i = 0; programsFirst + i < total && i < rows; i++, rowsShown++) {
		const SysProg *g = &p->progs[programsFirst + i];
		char name[40], v[24];
		double ly = y + LINE * (i + 1);
		uint32_t color = CLOCK_COLOR_LED;

		if (programChosen[0] && strcmp(programChosen, g->name) == 0)
			canvas_fill_rect(cv, MARGIN + 3 + lroom, ly - 12, right + 2 - MARGIN - lroom, LINE, CHOSEN_BACK);
		cut(name, sizeof(name), g->name, chars);
		if (first == COL_NET) {
			mon_text(cv, BODY, x, ly, BODY_ADV, color, name);
			snprintf(v, sizeof(v), "%d", g->tcp);
			text_right(cv, BODY, right - 160, ly, BODY_ADV, color, v);
			snprintf(v, sizeof(v), "%d", g->udp);
			text_right(cv, BODY, right - 104, ly, BODY_ADV, color, v);
			snprintf(v, sizeof(v), "%d", g->listen);
			text_right(cv, BODY, right - 40, ly, BODY_ADV, color, v);
			snprintf(v, sizeof(v), "%d", g->count);
			text_right(cv, BODY, right, ly, BODY_ADV, DIM, v);
			continue;
		}
		if (first == COL_CPU)
			color = mon_level_color(g->cpu);
		mon_text(cv, BODY, x, ly, BODY_ADV, color, name);
		snprintf(v, sizeof(v), "%d", g->count);
		text_right(cv, BODY, right - 176, ly, BODY_ADV, DIM, v);
		snprintf(v, sizeof(v), "%.1f", g->cpu);
		text_right(cv, BODY, right - 112, ly, BODY_ADV, first == COL_CPU ? color : CLOCK_COLOR_LED, v);
		sys_format_kb(v, sizeof(v), g->rss);
		text_right(cv, BODY, right - 48, ly, BODY_ADV, CLOCK_COLOR_LED, v);
		snprintf(v, sizeof(v), "%.1f", memTotalKb > 0 ? 100.0 * (double)g->rss / memTotalKb : 0);
		text_right(cv, BODY, right, ly, BODY_ADV, CLOCK_COLOR_LED, v);
	}
	if (p->n == 0 || (first == COL_NET && (p->progs[0].tcp + p->progs[0].udp + p->progs[0].listen) == 0))
		mon_text(cv, BODY, x, y + LINE, BODY_ADV, DIM, first == COL_NET ? _("NO OPEN CONNECTIONS") : "-");
}

void monface_cpu_window(Canvas *cv, const SysCpu *c, const SysProcs *p)
{
	double w = window_width(cv), x = MARGIN + 8, y = MARGIN, ly, colw, inner;
	int cols = core_columns(c), rows = (c->ncpu + cols - 1) / cols, i;
	char line[96], up[24], model[64];

	canvas_clear(cv, WINDOW_BACK);
	/* what the CPU is, how loaded the system is */
	panel(cv, MARGIN, y, w - 2 * MARGIN, 46);
	cut(model, sizeof(model), c->model[0] ? c->model : "CPU", (int)((w - 2 * MARGIN - 16) / HEAD_ADV));
	mon_text(cv, HEAD, x, y + 17, HEAD_ADV, CLOCK_COLOR_LED, model);
	sys_format_uptime(up, sizeof(up), c->uptime);
	snprintf(line, sizeof(line), _("LOAD %.2f %.2f %.2f"), c->load[0], c->load[1], c->load[2]);
	mon_text(cv, BODY, x, y + 37, BODY_ADV, c->load[0] > c->ncpu ? AMBER : CLOCK_COLOR_LED, line);
	/* at 25 and 41 of the 63 characters of a window as wide as it was made, nearer in a narrower one */
	inner = w - 2 * MARGIN - 16;
	snprintf(line, sizeof(line), _("TASKS %d/%d"), c->running, c->tasks);
	mon_text(cv, BODY, x + inner * 25 / 63, y + 37, BODY_ADV, CLOCK_COLOR_LED, line);
	snprintf(line, sizeof(line), _("UP %s"), up);
	mon_text(cv, BODY, x + inner * 41 / 63, y + 37, BODY_ADV, CLOCK_COLOR_LED, line);
	if (c->temp >= 0) {
		snprintf(line, sizeof(line), "%dC", c->temp);
		text_right(cv, BODY, w - MARGIN - 8, y + 17, BODY_ADV, c->temp >= 85 ? RED : c->temp >= 70 ? AMBER : CLOCK_COLOR_LED,
			   line);
	}
	y += 46 + GAP;

	/* every core: its use and its clock */
	panel(cv, MARGIN, y, w - 2 * MARGIN, rows * LINE + 14);
	colw = (w - 2 * MARGIN - 16 - (cols - 1) * 16) / cols;
	for (i = 0; i < c->ncpu; i++) {
		double cx = x + (i / rows) * (colw + 16), bx, bw;

		ly = y + 7 + LINE * (i % rows + 1) - 3;
		snprintf(line, sizeof(line), "%d", i);
		text_right(cv, BODY, cx + 3 * BODY_ADV, ly, BODY_ADV, DIM, line);
		bx = cx + 3 * BODY_ADV + 6;
		bw = colw - 3 * BODY_ADV - 6 - 9 * BODY_ADV - 12;
		bar(cv, bx, ly - 9, bw, 9, c->core[i]);
		snprintf(line, sizeof(line), "%3.0f%%", c->core[i]);
		text_right(cv, BODY, bx + bw + 6 + 4 * BODY_ADV, ly, BODY_ADV, mon_level_color(c->core[i]), line);
		if (c->mhz[i] > 0) {
			snprintf(line, sizeof(line), "%.1fG", c->mhz[i] / 1000.0);
			text_right(cv, BODY, cx + colw, ly, BODY_ADV, DIM, line);
		}
	}
	y += rows * LINE + 14 + GAP;

	/* the total, a while back */
	panel(cv, MARGIN, y, w - 2 * MARGIN, 76);
	snprintf(line, sizeof(line), _("TOTAL %.0f%%"), c->total);
	mon_text(cv, BODY, x, y + 14, BODY_ADV, mon_level_color(c->total), line);
	graph(cv, MARGIN + 5, y + 21, w - 2 * MARGIN - 10, 50, c->history, 100, CLOCK_COLOR_LED, DIM, 1);
	y += 76 + GAP;

	programs(cv, y, p, COL_CPU, 0);
}

void monface_mem_window(Canvas *cv, const SysMem *m, const SysProcs *p)
{
	double w = window_width(cv), x = MARGIN + 8, y = MARGIN, ly, pct = m->total ? 100.0 * (double)m->used / (double)m->total : 0;
	double parts[3];
	uint32_t colors[3];
	char line[96], v[24];
	int i;
	static const char *const names[] = { N_("USED"), N_("BUFFERS"), N_("CACHE"), N_("FREE"), N_("AVAILABLE"), N_("SHARED") };
	unsigned long long values[6];

	canvas_clear(cv, WINDOW_BACK);
	panel(cv, MARGIN, y, w - 2 * MARGIN, 30);
	sys_format_kb(v, sizeof(v), m->total);
	snprintf(line, sizeof(line), _("MEMORY %s"), v);
	mon_text(cv, HEAD, x, y + 20, HEAD_ADV, CLOCK_COLOR_LED, line);
	snprintf(line, sizeof(line), "%.0f%% USED", pct);
	text_right(cv, HEAD, w - MARGIN - 8, y + 20, HEAD_ADV, mon_level_color(pct), line);
	y += 30 + GAP;

	/* RAM in its parts, swap */
	panel(cv, MARGIN, y, w - 2 * MARGIN, 118);
	parts[0] = (double)m->used;
	parts[1] = (double)m->buffers;
	parts[2] = (double)m->cached;
	colors[0] = mon_level_color(pct);
	colors[1] = DIM;
	colors[2] = LOOK_FAINT;
	mon_text(cv, BODY, x, y + 18, BODY_ADV, DIM, "RAM");
	stacked(cv, x + 6 * BODY_ADV, y + 8, w - 2 * MARGIN - 16 - 6 * BODY_ADV, 11, parts, colors, 3, (double)m->total);
	values[0] = m->used;
	values[1] = m->buffers;
	values[2] = m->cached;
	values[3] = m->free;
	values[4] = m->available;
	values[5] = m->shmem;
	for (i = 0; i < 6; i++) {
		double cx = x + (i % 3) * (w - 2 * MARGIN - 16) / 3;

		ly = y + 18 + LINE * (1 + i / 3) + 4;
		mon_text(cv, BODY, cx, ly, BODY_ADV, i == 1 || i == 2 ? DIM : i == 0 ? mon_level_color(pct) : CLOCK_COLOR_LED,
			 _(names[i]));
		sys_format_kb(v, sizeof(v), values[i]);
		text_right(cv, BODY, cx + (w - 2 * MARGIN - 16) / 3 - 12, ly, BODY_ADV, CLOCK_COLOR_LED, v);
	}
	ly = y + 18 + LINE * 3 + 12;
	mon_text(cv, BODY, x, ly, BODY_ADV, DIM, "SWAP");
	if (m->swapTotal) {
		double sp = 100.0 * (double)(m->swapTotal - m->swapFree) / (double)m->swapTotal;
		char u[16], t[16];

		parts[0] = (double)(m->swapTotal - m->swapFree);
		colors[0] = mon_level_color(sp);
		stacked(cv, x + 6 * BODY_ADV, ly - 10, w - 2 * MARGIN - 16 - 6 * BODY_ADV, 11, parts, colors, 1,
			(double)m->swapTotal);
		sys_format_kb(u, sizeof(u), m->swapTotal - m->swapFree);
		sys_format_kb(t, sizeof(t), m->swapTotal);
		snprintf(line, sizeof(line), "%s OF %s  %.0f%%", u, t, sp);
		mon_text(cv, BODY, x + 6 * BODY_ADV, ly + LINE + 2, BODY_ADV, mon_level_color(sp), line);
	} else {
		mon_text(cv, BODY, x + 6 * BODY_ADV, ly, BODY_ADV, DIM, _("NONE"));
	}
	y += 118 + GAP;

	panel(cv, MARGIN, y, w - 2 * MARGIN, 76);
	snprintf(line, sizeof(line), _("USED %.0f%%"), pct);
	mon_text(cv, BODY, x, y + 14, BODY_ADV, mon_level_color(pct), line);
	graph(cv, MARGIN + 5, y + 21, w - 2 * MARGIN - 10, 50, m->history, 100, CLOCK_COLOR_LED, DIM, 1);
	y += 76 + GAP;

	programs(cv, y, p, COL_MEM, (double)m->total);
}


/* --- the addresses of the network window: chosen with the pointer, copied --------- */
typedef struct {
	char text[48];
	double x0, y0, x1, y1;	/* in pixels of the canvas */
} Address;

static Address addresses[MON_NET_ADDRESSES];
static int addressesShown;
static char chosen[48];

/* layout coordinates to pixels of the canvas (canvas_set_scale) */
static void to_pixels(const Canvas *cv, double x, double y, double *px, double *py)
{
	*px = cv->scale > 0 ? x * cv->scale + cv->offsetX : x;
	*py = cv->scale > 0 ? y * cv->scale + cv->offsetY : y;
}

const char *monface_net_address_at(double x, double y)
{
	int i;

	for (i = 0; i < addressesShown; i++)
		if (x >= addresses[i].x0 && x < addresses[i].x1 && y >= addresses[i].y0 && y < addresses[i].y1)
			return addresses[i].text;
	return NULL;
}

void monface_net_choose(const char *address)
{
	snprintf(chosen, sizeof(chosen), "%s", address ? address : "");
}
/* the interfaces in the order that matters: the default route's, the ones up, the rest */
static int rank(const SysNet *n, const SysNetIf *f)
{
	if (n->route[0] && strcmp(f->name, n->route) == 0)
		return 0;
	return strcmp(f->state, "up") == 0 ? 1 : 2;
}

static const SysNetIf *by_rank(const SysNet *n, int k)
{
	int r, i;

	for (r = 0; r < 3; r++)
		for (i = 0; i < n->n; i++)
			if (rank(n, &n->ifs[i]) == r && k-- == 0)
				return &n->ifs[i];
	return &n->ifs[0];
}

void monface_net_window(Canvas *cv, const SysNet *n, const SysProcs *p)
{
	double w = window_width(cv), x = MARGIN + 8, y = MARGIN, block = 3 * LINE + 14, gx;
	/* the graphs: right of the text (the Wi-Fi network and TOTAL end by 44 characters) */
	double gw = w - MARGIN - 6 - 4 - (x + 44 * BODY_ADV);
	char line[128], a[24], b[24], name[40];
	int i, shown = 0, fit = (int)((canvas_height(cv) - (MARGIN + 30 + GAP + GAP + programs_min_height() + MARGIN)) / block);

	canvas_clear(cv, WINDOW_BACK);
	addressesShown = 0;
	if (fit < 1)
		fit = 1;	/* zoomed in: one interface at least, the programs under it */
	panel(cv, MARGIN, y, w - 2 * MARGIN, 30);
	sys_format_bytes(a, sizeof(a), n->rxRate);
	sys_format_bytes(b, sizeof(b), n->txRate);
	mon_text(cv, HEAD, x, y + 20, HEAD_ADV, CLOCK_COLOR_LED, _("NETWORK"));
	snprintf(line, sizeof(line), "RX %s/S", a);
	mon_text(cv, HEAD, w / 2 - 40, y + 20, HEAD_ADV, CLOCK_COLOR_LED, line);
	snprintf(line, sizeof(line), "TX %s/S", b);
	text_right(cv, HEAD, w - MARGIN - 8, y + 20, HEAD_ADV, TX_COLOR, line);
	y += 30 + GAP;

	for (i = 0; i < n->n && shown < fit; i++, shown++) {
		const SysNetIf *f = by_rank(n, i);
		int up = strcmp(f->state, "up") == 0;
		double max;

		panel(cv, MARGIN, y, w - 2 * MARGIN, block - 4);
		/* the interface, its state, the Wi-Fi network */
		cut(name, sizeof(name), f->name, 12);
		mon_text(cv, BODY, x, y + 16, BODY_ADV, up ? CLOCK_COLOR_LED : DIM, name);
		cut(name, sizeof(name), f->state, 8);
		mon_text(cv, BODY, x + 13 * BODY_ADV, y + 16, BODY_ADV, up ? CLOCK_COLOR_LED : AMBER, name);
		if (strcmp(f->name, n->route) == 0)
			mon_text(cv, BODY, x + 19 * BODY_ADV, y + 16, BODY_ADV, DIM, _("ROUTE"));
		if (f->wireless) {
			cut(name, sizeof(name), f->ssid[0] ? f->ssid : "WIFI", 14);
			snprintf(line, sizeof(line), "%s", name);
			if (f->quality >= 0)
				snprintf(line + strlen(line), sizeof(line) - strlen(line), " %d%%", f->quality);
			mon_text(cv, BODY, x + 25 * BODY_ADV, y + 16, BODY_ADV,
				 f->quality >= 0 && f->quality < 40 ? AMBER : CLOCK_COLOR_LED, line);
		}
		/* its address and link */
		snprintf(line, sizeof(line), "%s", f->addr[0] ? f->addr : _("NO ADDRESS"));
		if (f->addr[0] && addressesShown < MON_NET_ADDRESSES) {
			/* where the address is, to choose it and copy it; behind it when chosen */
			Address *a = &addresses[addressesShown++];
			double ax = x - 3, ay = y + 16 + LINE - 12, aw = BODY_ADV * (double)strlen(line) + 6, ah = 16;

			snprintf(a->text, sizeof(a->text), "%s", f->addr);
			to_pixels(cv, ax, ay, &a->x0, &a->y0);
			to_pixels(cv, ax + aw, ay + ah, &a->x1, &a->y1);
			if (chosen[0] && strcmp(chosen, f->addr) == 0)
				canvas_fill_rect(cv, ax, ay, aw, ah, CHOSEN_BACK);
		}
		mon_text(cv, BODY, x, y + 16 + LINE, BODY_ADV, f->addr[0] ? CLOCK_COLOR_LED : DIM, line);
		if (f->speed > 0) {
			snprintf(line, sizeof(line), _("LINK %dM"), f->speed);
			mon_text(cv, BODY, x + 25 * BODY_ADV, y + 16 + LINE, BODY_ADV, DIM, line);
		}
		/* its traffic now and since boot */
		sys_format_bytes(a, sizeof(a), f->rxRate);
		sys_format_bytes(b, sizeof(b), f->txRate);
		snprintf(line, sizeof(line), "RX %s/S", a);
		mon_text(cv, BODY, x, y + 16 + 2 * LINE, BODY_ADV, CLOCK_COLOR_LED, line);
		snprintf(line, sizeof(line), "TX %s/S", b);
		mon_text(cv, BODY, x + 12 * BODY_ADV, y + 16 + 2 * LINE, BODY_ADV, TX_COLOR, line);
		sys_format_bytes(a, sizeof(a), (double)f->rx);
		sys_format_bytes(b, sizeof(b), (double)f->tx);
		snprintf(line, sizeof(line), _("TOTAL %s/%s"), a, b);
		mon_text(cv, BODY, x + 25 * BODY_ADV, y + 16 + 2 * LINE, BODY_ADV, DIM, line);
		/* and a while back, in the room the text leaves at the right */
		gx = w - MARGIN - 6 - gw;
		max = peak(f->rxHistory, SYS_HISTORY);
		if (peak(f->txHistory, SYS_HISTORY) > max)
			max = peak(f->txHistory, SYS_HISTORY);
		if (max < 1024)
			max = 1024;
		canvas_fill_rect(cv, gx, y + 5, gw, block - 14, look_mix(LOOK_BACK, 0xff000000u, 0.3));
		graph(cv, gx + 1, y + 6, gw - 2, block - 16, f->rxHistory, max, CLOCK_COLOR_LED, DIM, 1);
		graph(cv, gx + 1, y + 6, gw - 2, block - 16, f->txHistory, max, TX_COLOR, TX_FILL, 0);
		y += block;
	}
	if (n->n == 0) {
		panel(cv, MARGIN, y, w - 2 * MARGIN, block - 4);
		mon_text(cv, BODY, x, y + 16, BODY_ADV, DIM, _("NO NETWORK INTERFACES"));
		y += block;
	}
	y += GAP;
	programs(cv, y, p, COL_NET, 0);
}

/* --- the question before a program is killed ----------------------------------- */

#define KILL_EDGE 0xff8a3434u	/* the dialog's frame, a dark red */
#define BUTTON_EDGE 0xff3a3a3au
#define BUTTON_BACK 0xff181818u

/* the buttons of the last dialog, in pixels of the canvas */
static struct {
	double x0, y0, x1, y1;
} killButtons[2];

/* a frame of one pixel inside x, y, w, h */
static void frame(Canvas *cv, double x, double y, double w, double h, uint32_t color)
{
	canvas_fill_rect(cv, x, y, w, 1, color);
	canvas_fill_rect(cv, x, y + h - 1, w, 1, color);
	canvas_fill_rect(cv, x, y + 1, 1, h - 2, color);
	canvas_fill_rect(cv, x + w - 1, y + 1, 1, h - 2, color);
}

/* a label and its value after it, together centred on x */
static void label_value(Canvas *cv, double x, double y, const char *label, const char *value)
{
	double width = BODY_ADV * (double)(strlen(label) + strlen(value)) - (BODY_ADV - BODY->hlength - BODY->width);

	x = mon_text(cv, BODY, x - width / 2, y, BODY_ADV, CLOCK_COLOR_LED, label);
	mon_text(cv, BODY, x, y, BODY_ADV, RED, value);
}

void monface_kill_dialog(Canvas *cv, const char *name, int pid, int count, int focus, const char *error)
{
	double w = window_width(cv), h = canvas_height(cv), bw = 380, bh = 136, bx = (w - bw) / 2, by = (h - bh) / 2;
	double cx = bx + bw / 2, tw = HEAD_ADV * 7 + 12;
	static const char *const labels[2] = { N_("YES"), N_("NO") };
	char shown[24], value[64];
	int i;

	canvas_fill_rect(cv, 0, 0, w, h, 0xa0000000u);
	canvas_fill_rect(cv, bx, by, bw, bh, CLOCK_COLOR_BACKGROUND);
	frame(cv, bx, by, bw, bh, KILL_EDGE);
	/* the title in a tab over the top edge */
	canvas_fill_rect(cv, bx + 12, by - 9, tw, 18, CLOCK_COLOR_BACKGROUND);
	frame(cv, bx + 12, by - 9, tw, 18, KILL_EDGE);
	mon_text(cv, HEAD, bx + 18, by + 5, HEAD_ADV, CLOCK_COLOR_LED, "SIGKILL");

	cut(shown, sizeof(shown), name, 20);
	label_value(cv, cx, by + 40, _("SEND SIGNAL: "), "9 (SIGKILL)");
	if (count > 1)
		snprintf(value, sizeof(value), "%d +%d (%s)", pid, count - 1, shown);
	else
		snprintf(value, sizeof(value), "%d (%s)", pid, shown);
	label_value(cv, cx, by + 58, _("TO PID: "), value);
	if (error && error[0]) {
		cut(value, sizeof(value), error, 44);
		text_center(cv, BODY, cx, by + 80, BODY_ADV, AMBER, value);
	}
	for (i = 0; i < 2; i++) {
		double x = i == 0 ? cx - 120 : cx + 10, y = by + bh - 44;

		canvas_fill_rect(cv, x, y, 110, 30, BUTTON_BACK);
		frame(cv, x, y, 110, 30, i == focus ? RED : BUTTON_EDGE);
		text_center(cv, HEAD, x + 55, y + 21, HEAD_ADV, i == focus ? CLOCK_COLOR_LED : DIM, _(labels[i]));
		to_pixels(cv, x, y, &killButtons[i].x0, &killButtons[i].y0);
		to_pixels(cv, x + 110, y + 30, &killButtons[i].x1, &killButtons[i].y1);
	}
}

int monface_kill_button_at(double x, double y)
{
	int i;

	for (i = 0; i < 2; i++)
		if (x >= killButtons[i].x0 && x < killButtons[i].x1 && y >= killButtons[i].y0 && y < killButtons[i].y1)
			return i;
	return -1;
}
