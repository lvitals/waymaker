/*
 * effects.c -- the animations of Window Maker, without a display (WEffects.h)
 *
 * Ports of Window Maker's animateResizeZoom, animateResizeTwist,
 * animateResizeFlip (actions.c), DoWindowBirth, DoKaboom, wAppBounce
 * (superfluous.c) and the speeds of wconfig.h. Window Maker draws each
 * frame on the root window and sleeps; here a frame is computed and the
 * caller shows it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WEffects.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PI_F 3.14159265358979f

/* wconfig.h */
#define ZOOM_TRAIL 7	/* MINIATURIZE_ANIMATION_FRAMES_Z */
#define ZOOM_STEPS 16	/* MINIATURIZE_ANIMATION_STEPS_Z */
#define ZOOM_DELAY 10	/* MINIATURIZE_ANIMATION_DELAY_Z, in ms */
#define TURN_FRAMES 12	/* MINIATURIZE_ANIMATION_FRAMES_T, _F */
#define TURN_DELAY 20	/* MINIATURIZE_ANIMATION_DELAY_T, _F, in ms */
#define TURN 0.5f	/* MINIATURIZE_ANIMATION_TWIST_T, _F: half a turn */

#define KAB_PRECISION 4
#define KAB_ONE (1 << KAB_PRECISION)	/* a pixel in fixed point: multiplied by, as a negative value cannot be shifted */
#define BOUNCE_HZ 25
#define BOUNCE_HEIGHT 24
#define BOUNCE_LENGTH 0.3
#define BOUNCE_DAMP 0.6

/* a rand_r of our own: the same sequence everywhere */
static unsigned next_random(unsigned *seed)
{
	static unsigned shared = 1;
	unsigned *s = seed ? seed : &shared;

	*s = *s * 1103515245u + 12345u;
	return (*s >> 16) & 0x7fff;
}

/* --- shapes ------------------------------------------------------------------ */

void WMEffectShapeBounds(const WMEffectShape *shape, WMRect *bounds)
{
	int i, j, x0 = 0, y0 = 0, x1 = 0, y1 = 0;

	for (i = 0; i < shape->count; i++)
		for (j = 0; j < 4; j++) {
			const WMPoint *p = &shape->corners[i][j];

			if ((i == 0 && j == 0) || p->x < x0)
				x0 = p->x;
			if ((i == 0 && j == 0) || p->y < y0)
				y0 = p->y;
			if ((i == 0 && j == 0) || p->x > x1)
				x1 = p->x;
			if ((i == 0 && j == 0) || p->y > y1)
				y1 = p->y;
		}
	bounds->pos.x = x0;
	bounds->pos.y = y0;
	bounds->size.width = shape->count ? (unsigned)(x1 - x0 + 1) : 0;
	bounds->size.height = shape->count ? (unsigned)(y1 - y0 + 1) : 0;
}

static void plot(uint32_t *pixels, int width, int height, size_t stride, int x, int y, uint32_t color)
{
	if (x >= 0 && y >= 0 && x < width && y < height)
		((uint32_t *)((unsigned char *)pixels + (size_t)y * stride))[x] = color;
}

/* Bresenham, both ends drawn */
static void line(uint32_t *pixels, int width, int height, size_t stride, int x0, int y0, int x1, int y1,
		 uint32_t color)
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
	int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
	int err = dx + dy, e2;

	for (;;) {
		plot(pixels, width, height, stride, x0, y0, color);
		if (x0 == x1 && y0 == y1)
			break;
		e2 = 2 * err;
		if (e2 >= dy) {
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			err += dx;
			y0 += sy;
		}
	}
}

static void outlines(const WMEffectShape *shape, uint32_t *pixels, int width, int height, size_t stride, int ox,
		     int oy, uint32_t color)
{
	int i, j;

	for (i = 0; i < shape->count; i++)
		for (j = 0; j < 4; j++) {
			const WMPoint *a = &shape->corners[i][j], *b = &shape->corners[i][(j + 1) % 4];

			line(pixels, width, height, stride, a->x - ox, a->y - oy, b->x - ox, b->y - oy, color);
		}
}

void WMEffectDrawShape(const WMEffectShape *shape, uint32_t *pixels, int width, int height, size_t stride,
		       int originX, int originY, uint32_t color, uint32_t shadow)
{
	if (shape == NULL || pixels == NULL)
		return;
	if (shadow)
		outlines(shape, pixels, width, height, stride, originX - 1, originY - 1, shadow);
	outlines(shape, pixels, width, height, stride, originX, originY, color);
}

/* --- iconification ----------------------------------------------------------- */

static const char *const style_names[] = { "Zoom", "Twist", "Flip", "None", "random" };

WMIconifyStyle WMIconifyStyleFromName(const char *name)
{
	int i;

	for (i = 0; name && i < (int)(sizeof(style_names) / sizeof(style_names[0])); i++)
		if (strcasecmp(name, style_names[i]) == 0)
			return (WMIconifyStyle)i;
	return WMIconifyZoom;
}

const char *WMIconifyStyleName(WMIconifyStyle style)
{
	return (unsigned)style < sizeof(style_names) / sizeof(style_names[0]) ? style_names[style] : "Zoom";
}

static void rect_corners(WMPoint c[4], float x, float y, float w, float h)
{
	c[0].x = (int)x;
	c[0].y = (int)y;
	c[1].x = (int)(x + w);
	c[1].y = (int)y;
	c[2].x = (int)(x + w);
	c[2].y = (int)(y + h);
	c[3].x = (int)x;
	c[3].y = (int)(y + h);
}

Bool WMIconifyAnimationStart(WMIconifyAnimation *anim, WMIconifyStyle style, WMRect from, WMRect to,
			     unsigned *seed)
{
	float fx = (float)from.pos.x, fy = (float)from.pos.y, fw = (float)from.size.width,
	      fh = (float)from.size.height;
	float tx = (float)to.pos.x, ty = (float)to.pos.y, tw = (float)to.size.width, th = (float)to.size.height;
	int steps, j;

	memset(anim, 0, sizeof(*anim));
	if (style == WMIconifyRandom)
		style = seed ? (WMIconifyStyle)(next_random(seed) % 3) : WMIconifyZoom;
	anim->style = style;
	switch (style) {
	case WMIconifyZoom:
		steps = ZOOM_STEPS;
		anim->frames = steps + 1;	/* the steps, and the trail come to rest */
		anim->delay = ZOOM_DELAY;
		for (j = 0; j < ZOOM_TRAIL; j++) {
			anim->trail[j][0] = fx;
			anim->trail[j][1] = fy;
			anim->trail[j][2] = fw;
			anim->trail[j][3] = fh;
		}
		break;
	case WMIconifyTwist:
		/* around the middle */
		fx += fw / 2;
		fy += fh / 2;
		tx += tw / 2;
		ty += th / 2;
		/* fall through */
	case WMIconifyFlip:
		/* Window Maker stops 12 steps of 16 along the way; here the
		 * half turn ends on the icon */
		steps = TURN_FRAMES;
		anim->frames = TURN_FRAMES + 1;
		anim->delay = TURN_DELAY;
		anim->delta = 2 * PI_F * TURN / TURN_FRAMES;
		break;
	default:
		anim->style = WMIconifyNone;
		return False;
	}
	anim->x = fx;
	anim->y = fy;
	anim->w = fw;
	anim->h = fh;
	anim->dx = (tx - fx) / steps;
	anim->dy = (ty - fy) / steps;
	anim->dw = (tw - fw) / steps;
	anim->dh = (th - fh) / steps;
	return True;
}

static void zoom_frame(WMIconifyAnimation *a, WMEffectShape *shape)
{
	int j;

	shape->count = ZOOM_TRAIL;
	for (j = 0; j < ZOOM_TRAIL; j++)
		rect_corners(shape->corners[j], a->trail[j][0], a->trail[j][1], a->trail[j][2], a->trail[j][3]);
	if (a->frame + 1 >= a->frames)
		return;
	/* the trail follows its head, which goes a step on */
	memmove(a->trail[0], a->trail[1], sizeof(a->trail[0]) * (ZOOM_TRAIL - 1));
	a->trail[ZOOM_TRAIL - 1][0] += a->dx;
	a->trail[ZOOM_TRAIL - 1][1] += a->dy;
	a->trail[ZOOM_TRAIL - 1][2] += a->dw;
	a->trail[ZOOM_TRAIL - 1][3] += a->dh;
}

static void twist_frame(WMIconifyAnimation *a, WMEffectShape *shape)
{
	float angle = a->angle, cx = a->x, cy = a->y;
	float r = atan2f(a->h, a->w), d = sqrtf((a->w / 2) * (a->w / 2) + (a->h / 2) * (a->h / 2));
	WMPoint *p = shape->corners[0];

	shape->count = 1;
	p[0].x = (int)(cx + cosf(angle - r) * d);
	p[0].y = (int)(cy + sinf(angle - r) * d);
	p[1].x = (int)(cx + cosf(angle + r) * d);
	p[1].y = (int)(cy + sinf(angle + r) * d);
	p[2].x = (int)(cx + cosf(angle - r + PI_F) * d);
	p[2].y = (int)(cy + sinf(angle - r + PI_F) * d);
	p[3].x = (int)(cx + cosf(angle + r + PI_F) * d);
	p[3].y = (int)(cy + sinf(angle + r + PI_F) * d);
}

static void flip_frame(WMIconifyAnimation *a, WMEffectShape *shape)
{
	float dx = a->w / 10 - (a->w / 5) * sinf(a->angle);
	float dch = (a->h / 2) * cosf(a->angle);
	float midy = a->y + a->h / 2;
	WMPoint *p = shape->corners[0];

	shape->count = 1;
	p[0].x = (int)(a->x + dx);
	p[0].y = (int)(midy - dch);
	p[1].x = (int)(a->x + a->w - dx);
	p[1].y = p[0].y;
	p[2].x = (int)(a->x + a->w + dx);
	p[2].y = (int)(midy + dch);
	p[3].x = (int)(a->x - dx);
	p[3].y = p[2].y;
}

Bool WMIconifyAnimationStep(WMIconifyAnimation *anim, WMEffectShape *shape)
{
	shape->count = 0;
	if (anim->style == WMIconifyNone || anim->frame >= anim->frames)
		return False;
	switch (anim->style) {
	case WMIconifyZoom:
		zoom_frame(anim, shape);
		break;
	case WMIconifyTwist:
	case WMIconifyFlip:
		if (anim->style == WMIconifyTwist)
			twist_frame(anim, shape);
		else
			flip_frame(anim, shape);
		anim->angle += anim->delta;
		anim->x += anim->dx;
		anim->y += anim->dy;
		anim->w += anim->dw;
		anim->h += anim->dh;
		break;
	default:
		return False;
	}
	anim->frame++;
	return True;
}

WMRect WMWindowBirthBox(WMRect frame)
{
	WMRect box;
	unsigned w = frame.size.width < 20 ? frame.size.width : 20;
	unsigned h = frame.size.height < 20 ? frame.size.height : 20;

	box.pos.x = frame.pos.x + (int)(frame.size.width - w) / 2;
	box.pos.y = frame.pos.y + (int)(frame.size.height - h) / 2;
	box.size.width = 1;
	box.size.height = 1;
	return box;
}

/* --- kaboom ------------------------------------------------------------------- */

#define KABOOM_STYLES 8
#define TWIST_FRAMES 12	/* TURN_FRAMES: as a window twisting to its icon */
#define DISSOLVE_FRAMES 20	/* the last piece starts fading after 0.4 s */
#define DISSOLVE_FADE 3	/* frames a piece takes to fade */
#define ZOOM_FRAMES 12	/* the icon shrinks in 0.24 s */
#define FADE_FRAMES 15	/* the icon fades in 0.3 s */

static const char *const kaboom_names[KABOOM_STYLES] = { "Explode", "Spread", "Bounce", "Dissolve", "Zoom", "Fall",
							  "Fade", "Twist" };

WMKaboomStyle WMKaboomStyleFromName(const char *name)
{
	int i;

	for (i = 0; name && i < KABOOM_STYLES; i++)
		if (strcasecmp(name, kaboom_names[i]) == 0)
			return (WMKaboomStyle)i;
	return WMKaboomExplode;
}

void WMKaboomStart(WMKaboom *kaboom, int x, int y, int iconSize, unsigned *seed)
{
	WMKaboomStartStyle(kaboom, x, y, iconSize, WMKaboomExplode, seed);
}

static WMKaboomPiece *add_piece(WMKaboom *kaboom, int x, int y, int srcX, int srcY, int size)
{
	WMKaboomPiece *p = &kaboom->pieces[kaboom->count++];

	p->srcX = srcX;
	p->srcY = srcY;
	p->srcSize = p->size = size;
	p->x = (x + srcX) * KAB_ONE;
	p->y = y + srcY;
	p->vx = p->vy = 0;
	p->alpha = 255;
	p->life = p->angle = 0;
	p->scale = 1000;
	p->alive = True;
	return p;
}

void WMKaboomStartStyle(WMKaboom *kaboom, int x, int y, int iconSize, WMKaboomStyle style, unsigned *seed)
{
	int i, j, n = iconSize / WMKABOOM_PIECE;

	kaboom->count = kaboom->live = 0;
	kaboom->iconSize = iconSize;
	kaboom->style = style;
	if (style == WMKaboomTwist) {
		/* the icon as one piece, turning in a box wide enough for its corners */
		int box = iconSize * 3 / 2;
		WMKaboomPiece *p = add_piece(kaboom, x - (box - iconSize) / 2, y - (box - iconSize) / 2, 0, 0, iconSize);

		p->size = box;
		p->life = TWIST_FRAMES;
		kaboom->live = 1;
		return;
	}
	if (style == WMKaboomZoom || style == WMKaboomFall || style == WMKaboomFade) {
		/* the icon as one piece */
		WMKaboomPiece *p = add_piece(kaboom, x, y, 0, 0, iconSize);

		if (style == WMKaboomZoom) {
			/* its middle, and the frames left */
			p->vx = x + iconSize / 2;
			p->vy = y + iconSize / 2;
			p->life = ZOOM_FRAMES;
		} else if (style == WMKaboomFall) {
			/* a little hop, a little to one side */
			p->vx = ((int)(next_random(seed) % 5) - 2) * KAB_ONE;
			p->vy = -6;
		}
		kaboom->live = 1;
		return;
	}
	for (i = 0; i < n; i++)
		for (j = 0; j < n; j++) {
			WMKaboomPiece *p;

			if (kaboom->count >= WMKABOOM_MAX_PIECES)
				continue;
			if (style == WMKaboomDissolve) {
				/* every piece, each waiting its turn */
				p = add_piece(kaboom, x, y, i * WMKABOOM_PIECE, j * WMKABOOM_PIECE, WMKABOOM_PIECE);
				p->life = (int)(next_random(seed) % DISSOLVE_FRAMES);
				continue;
			}
			if (next_random(seed) % 2 == 0)
				continue;
			p = add_piece(kaboom, x, y, i * WMKABOOM_PIECE, j * WMKABOOM_PIECE, WMKABOOM_PIECE);
			if (style == WMKaboomSpread) {
				/* SPREAD_ICON (Window Maker 0.20): a few pixels a frame each way at first */
				p->vx = ((int)(next_random(seed) % 7) - 3) * KAB_ONE;
				p->vy = (int)(next_random(seed) % 7) - 3;
			} else {
				p->vx = (int)(next_random(seed) % (1 << (KAB_PRECISION + 3))) - (1 << (KAB_PRECISION + 3)) / 2;
				p->vy = -15 - (int)(next_random(seed) % 7);
			}
		}
	kaboom->live = kaboom->count;
}

/* the pieces that do not fly: true when the piece is gone */
static Bool step_in_place(WMKaboom *kaboom, WMKaboomPiece *p)
{
	int size;

	switch (kaboom->style) {
	case WMKaboomDissolve:
		if (p->life > 0) {
			p->life--;
			return False;
		}
		p->alpha -= 255 / DISSOLVE_FADE + 1;
		break;
	case WMKaboomTwist:
		/* half a turn (TURN), smaller and smaller, in its box */
		if (--p->life <= 0)
			return True;
		p->scale = 1000 * p->life / TWIST_FRAMES;
		p->angle = (int)(360 * TURN) * (TWIST_FRAMES - p->life) / TWIST_FRAMES;
		return False;
	case WMKaboomZoom:
		/* smaller around the same middle (vx, vy) */
		size = kaboom->iconSize * --p->life / ZOOM_FRAMES;
		if (size <= 0)
			return True;
		p->x = (p->vx - size / 2) * KAB_ONE;
		p->y = p->vy - size / 2;
		p->size = size;
		return False;
	default:	/* Fade */
		p->alpha -= 255 / FADE_FRAMES + 1;
		break;
	}
	if (p->alpha <= 0) {
		p->alpha = 0;
		return True;
	}
	return False;
}

int WMKaboomStep(WMKaboom *kaboom, WMRect area)
{
	int i, bottom = area.pos.y + (int)area.size.height;
	Bool inPlace = kaboom->style == WMKaboomDissolve || kaboom->style == WMKaboomZoom ||
		       kaboom->style == WMKaboomFade || kaboom->style == WMKaboomTwist;

	for (i = 0; i < kaboom->count; i++) {
		WMKaboomPiece *p = &kaboom->pieces[i];
		Bool out;
		int px;

		if (!p->alive)
			continue;
		if (inPlace) {
			out = step_in_place(kaboom, p);
		} else {
			p->x += p->vx;
			p->y += p->vy;
			if (kaboom->style == WMKaboomSpread) {
				/* faster and faster, away from where they started */
				p->vx += p->vx > 0 ? 2 << KAB_PRECISION : -(2 << KAB_PRECISION);
				p->vy += p->vy > 0 ? 2 : -2;
			} else {
				p->vy++;
			}
			px = p->x >> KAB_PRECISION;
			out = px < area.pos.x - kaboom->iconSize || px > area.pos.x + (int)area.size.width || p->y >= bottom;
			if (kaboom->style == WMKaboomSpread)
				out = out || px < area.pos.x || p->y < area.pos.y;
			if (out && kaboom->style == WMKaboomBounce && p->y >= bottom && px > area.pos.x &&
			    px < area.pos.x + (int)area.size.width) {
				/* ICON_KABOOM_EXTRA (Window Maker 0.92): half the speed back up, till it is spent */
				p->vy = -(p->vy / 2);
				if (abs(p->vy) > 3) {
					p->y = bottom - WMKABOOM_PIECE;
					out = False;
				}
			}
		}
		if (out) {
			p->alive = False;
			kaboom->live--;
		}
	}
	return kaboom->live;
}

int WMKaboomPieceX(const WMKaboomPiece *piece)
{
	return piece->x >> KAB_PRECISION;
}

void WMKaboomDrawTwist(const WMKaboomPiece *piece, const uint32_t *icon, int iconSize, size_t iconStride,
		       uint32_t *out, size_t outStride)
{
	float a = (float)piece->angle * PI_F / 180.0f, s = (float)piece->scale / 1000.0f;
	float c = cosf(a), n = sinf(a), mid = (float)piece->size / 2.0f, half = (float)iconSize / 2.0f;
	int x, y;

	for (y = 0; y < piece->size; y++) {
		uint32_t *row = (uint32_t *)((unsigned char *)out + (size_t)y * outStride);

		for (x = 0; x < piece->size; x++) {
			/* back from the box to the icon: turned the other way, unscaled */
			float u = (float)x + 0.5f - mid, v = (float)y + 0.5f - mid;
			int sx, sy;

			row[x] = 0;
			if (s <= 0.0f)
				continue;
			sx = (int)floorf((u * c + v * n) / s + half);
			sy = (int)floorf((-u * n + v * c) / s + half);
			if (sx >= 0 && sy >= 0 && sx < iconSize && sy < iconSize)
				row[x] = ((const uint32_t *)((const unsigned char *)icon + (size_t)sy * iconStride))[sx];
		}
	}
}

/* --- bounce ------------------------------------------------------------------- */

WMBounceDirection WMBounceDirectionFor(WMRect icon, WMRect screen, int dockVertical)
{
	int l = icon.pos.x - screen.pos.x;
	int r = screen.pos.x + (int)screen.size.width - icon.pos.x - (int)icon.size.width;
	int t = icon.pos.y - screen.pos.y;
	int b = screen.pos.y + (int)screen.size.height - icon.pos.y - (int)icon.size.height;
	int h = l < r ? l : r, v = t < b ? t : b;
	Bool sideways = dockVertical > 0 || (dockVertical < 0 && h < v);

	if (sideways)
		return l < r ? WMBounceRight : WMBounceLeft;
	return t < b ? WMBounceDown : WMBounceUp;
}

void WMBounceStart(WMBounce *bounce, WMBounceDirection direction)
{
	bounce->direction = direction;
	bounce->count = bounce->power = 0;
}

Bool WMBounceStep(WMBounce *bounce, int *dx, int *dy)
{
	const double ticks = BOUNCE_HZ * BOUNCE_LENGTH;
	const double s = sqrt(BOUNCE_HEIGHT) / (ticks / 2);
	int offset;

	*dx = *dy = 0;
	for (;;) {
		double h = BOUNCE_HEIGHT * pow(BOUNCE_DAMP, bounce->power), root = sqrt(h), x;

		if (h <= 3)
			return False;
		x = s * bounce->count - root;
		if (x > root) {
			/* down again: the next jump, lower */
			bounce->power++;
			bounce->count = 0;
			continue;
		}
		bounce->count++;
		offset = (int)(h - x * x);
		break;
	}
	switch (bounce->direction) {
	case WMBounceRight:
		*dx = offset;
		break;
	case WMBounceLeft:
		*dx = -offset;
		break;
	case WMBounceDown:
		*dy = offset;
		break;
	case WMBounceUp:
		*dy = -offset;
		break;
	}
	return True;
}

/* --- a mark coming in and going out ---------------------------------------------- */

static const char *const markEffectNames[] = { "Slide", "Fade", "Pulse", "Nudge", "None" };

WMMarkEffect WMMarkEffectFromName(const char *name)
{
	int i;

	for (i = 0; name && i < (int)(sizeof(markEffectNames) / sizeof(markEffectNames[0])); i++)
		if (strcasecmp(name, markEffectNames[i]) == 0)
			return (WMMarkEffect)i;
	return WMMarkSlide;
}

const char *WMMarkEffectName(WMMarkEffect effect)
{
	if ((int)effect < 0 || (int)effect >= (int)(sizeof(markEffectNames) / sizeof(markEffectNames[0])))
		return markEffectNames[0];
	return markEffectNames[effect];
}

#define MARK_FADE_IN 200
#define MARK_FADE_OUT 200
#define MARK_SLIDE_IN 250
#define MARK_SLIDE_OUT 200
#define MARK_PULSE_MS 450	/* after the fade in */
#define MARK_PULSE_DIM 0.6
#define MARK_NUDGE_MS 350	/* after the fade in */

int WMMarkEffectDuration(WMMarkEffect effect, Bool in)
{
	switch (effect) {
	case WMMarkNone:
		return 0;
	case WMMarkSlide:
		return in ? MARK_SLIDE_IN : MARK_SLIDE_OUT;
	case WMMarkPulse:
		return in ? MARK_FADE_IN + MARK_PULSE_MS : MARK_FADE_OUT;
	case WMMarkNudge:
		return in ? MARK_FADE_IN + MARK_NUDGE_MS : MARK_FADE_OUT;
	default:
		return in ? MARK_FADE_IN : MARK_FADE_OUT;
	}
}

/* quick, then gently (coming in); gently, then quick (going out) */
static double mark_ease_out(double q)
{
	double r = 1.0 - q;

	return 1.0 - r * r * r;
}

Bool WMMarkEffectAt(WMMarkEffect effect, Bool in, long ms, float *opacity, int *offset)
{
	int total = WMMarkEffectDuration(effect, in);
	double q, e, s;

	*opacity = in ? 1.0f : 0.0f;
	*offset = 0;
	if (ms < 0)
		ms = 0;
	if (ms >= total)
		return False;
	if (!in) {
		q = (double)ms / total;
		e = q * q;
		*opacity = (float)(1.0 - e);
		if (effect == WMMarkSlide)
			*offset = -(int)lround(WMMARK_SLIDE * e);	/* back in, as it fades */
		return True;
	}
	if (effect == WMMarkSlide) {
		e = mark_ease_out((double)ms / MARK_SLIDE_IN);
		*opacity = (float)e;
		*offset = -(int)lround(WMMARK_SLIDE * (1.0 - e));	/* from further back to its place */
		return True;
	}
	if (ms < MARK_FADE_IN) {
		*opacity = (float)mark_ease_out((double)ms / MARK_FADE_IN);
		return True;
	}
	q = (double)(ms - MARK_FADE_IN) / (total - MARK_FADE_IN);
	s = sin(q * 3.14159265358979323846);
	if (effect == WMMarkPulse)
		*opacity = (float)(1.0 - MARK_PULSE_DIM * s * s);
	else if (effect == WMMarkNudge)
		*offset = -(int)lround(WMMARK_SLIDE * s * s);	/* back and in again, smooth at both ends */
	return True;
}

/* --- a panel coming in and going out ------------------------------------------------ */

static const char *const revealNames[] = { "SlideUp", "SlideDown", "Fade", "None" };

WMRevealStyle WMRevealStyleFromName(const char *name)
{
	int i;

	for (i = 0; name && i < (int)(sizeof(revealNames) / sizeof(revealNames[0])); i++)
		if (strcasecmp(name, revealNames[i]) == 0)
			return (WMRevealStyle)i;
	return WMRevealSlideUp;
}

const char *WMRevealStyleName(WMRevealStyle style)
{
	if ((int)style < 0 || (int)style >= (int)(sizeof(revealNames) / sizeof(revealNames[0])))
		return revealNames[0];
	return revealNames[style];
}

int WMRevealDuration(WMRevealStyle style, Bool in)
{
	if (style == WMRevealNone)
		return 0;
	if (style == WMRevealFade)
		return in ? 180 : 150;
	return in ? 240 : 200;
}

Bool WMRevealAt(WMRevealStyle style, Bool in, long ms, int distance, float *opacity, int *dx, int *dy)
{
	int total = WMRevealDuration(style, in);
	double q, away;

	*dx = *dy = 0;
	*opacity = in ? 1.0f : 0.0f;
	if (ms < 0)
		ms = 0;
	if (ms >= total)
		return False;
	q = (double)ms / total;
	/* how far from its place: coming in, quick then gently into it; going out, gently then quick */
	away = in ? 1.0 - mark_ease_out(q) : q * q;
	if (style == WMRevealFade) {
		*opacity = (float)(1.0 - away);
		return True;
	}
	*opacity = 1.0f;
	if (style == WMRevealSlideUp)
		*dy = (int)lround(distance * away);
	else
		*dy = -(int)lround(distance * away);
	return True;
}

/* --- icon slide and shade ------------------------------------------------------- */

int WMIconSlideDuration(const char *speed)
{
	static const struct {
		const char *name;
		int ms;
	} speeds[] = { { "ultrafast", 80 }, { "fast", 150 }, { "medium", 250 }, { "slow", 400 }, { "ultraslow", 700 } };
	size_t i;

	for (i = 0; speed && i < sizeof(speeds) / sizeof(speeds[0]); i++)
		if (strcasecmp(speed, speeds[i].name) == 0)
			return speeds[i].ms;
	return 150;
}

int WMIconSlideAt(int a, int b, int step, int steps)
{
	long long s, n;

	if (steps <= 0 || step >= steps)
		return b;
	if (step <= 0)
		return a;
	/* (in ms, the products go past an int) */
	s = (long long)steps * steps - (long long)(steps - step) * (steps - step);
	n = (long long)steps * steps;
	return a + (int)((b - a) * s / n);
}

int WMShadeDuration(const char *speed)
{
	static const struct {
		const char *name;
		int ms;
	} speeds[] = { { "ultrafast", 60 }, { "fast", 120 }, { "medium", 180 }, { "slow", 300 }, { "ultraslow", 500 } };
	size_t i;

	for (i = 0; speed && i < sizeof(speeds) / sizeof(speeds[0]); i++)
		if (strcasecmp(speed, speeds[i].name) == 0)
			return speeds[i].ms;
	return 120;
}

float WMAnimationSpeedScale(const char *speed)
{
	if (speed == NULL)
		return 1.0f;
	if (strcasecmp(speed, "ultraslow") == 0)
		return 4.0f;
	if (strcasecmp(speed, "slow") == 0)
		return 2.5f;
	if (strcasecmp(speed, "medium") == 0)
		return 1.6f;
	if (strcasecmp(speed, "ultrafast") == 0)
		return 0.5f;
	return 1.0f;
}

/* --- pieces of a frame ----------------------------------------------------------- */

int WMEffectShapePieces(const WMEffectShape *shape, WMEffectPiece *pieces, int max)
{
	int i, j, k, n = 0;

	for (i = 0; i < shape->count; i++)
		for (j = 0; j < 4; j++) {
			WMPoint a = shape->corners[i][j], b = shape->corners[i][(j + 1) % 4];
			int dx = b.x - a.x, dy = b.y - a.y, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
			int len = adx > ady ? adx : ady, parts = (len + WMEFFECT_PIECE - 1) / WMEFFECT_PIECE;

			if (dx == 0 || dy == 0) {
				if (n >= max)
					return n;
				pieces[n].straight = True;
				pieces[n].x = a.x < b.x ? a.x : b.x;
				pieces[n].y = a.y < b.y ? a.y : b.y;
				pieces[n].width = adx + 1;
				pieces[n].height = ady + 1;
				pieces[n].a = a;
				pieces[n].b = b;
				n++;
				continue;
			}
			for (k = 0; k < parts; k++) {
				WMPoint p, q;

				if (n >= max)
					return n;
				p.x = a.x + dx * k / parts;
				p.y = a.y + dy * k / parts;
				q.x = a.x + dx * (k + 1) / parts;
				q.y = a.y + dy * (k + 1) / parts;
				pieces[n].straight = False;
				pieces[n].a = p;
				pieces[n].b = q;
				/* a pixel of room before, the shadow's after */
				pieces[n].x = (p.x < q.x ? p.x : q.x) - 1;
				pieces[n].y = (p.y < q.y ? p.y : q.y) - 1;
				pieces[n].width = (q.x > p.x ? q.x - p.x : p.x - q.x) + 3;
				pieces[n].height = (q.y > p.y ? q.y - p.y : p.y - q.y) + 3;
				n++;
			}
		}
	return n;
}

void WMEffectDrawPiece(const WMEffectPiece *piece, uint32_t *pixels, size_t stride, uint32_t color, uint32_t shadow)
{
	int ox = piece->x, oy = piece->y;

	if (shadow)
		line(pixels, piece->width, piece->height, stride, piece->a.x - ox + 1, piece->a.y - oy + 1,
		     piece->b.x - ox + 1, piece->b.y - oy + 1, shadow);
	line(pixels, piece->width, piece->height, stride, piece->a.x - ox, piece->a.y - oy, piece->b.x - ox,
	     piece->b.y - oy, color);
}

/* --- timing ---------------------------------------------------------------------- */

double WMEaseInOut(double t)
{
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	return t * t * (3 - 2 * t);
}

double WMEaseOut(double t)
{
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	return 1 - (1 - t) * (1 - t) * (1 - t);
}

/* --- the hot corner ripple ---------------------------------------------------------- */

void WMDrawCornerRipple(uint32_t *pixels, int size, size_t stride, WMCorner corner, double t, uint32_t color)
{
	static const double starts[3] = { 0.0, 0.18, 0.36 };	/* each ring a little after the one before */
	Bool right = corner == WMCornerTopRight || corner == WMCornerBottomRight;
	Bool bottom = corner == WMCornerBottomLeft || corner == WMCornerBottomRight;
	unsigned r = (color >> 16) & 0xff, g = (color >> 8) & 0xff, b = color & 0xff;
	/* a ring of its own time: it grows out with an ease out, thinner and fainter (the same for every pixel) */
	struct {
		Bool on;
		double p, radius, width, fade;
	} ring[3];
	int i, j, k;

	for (k = 0; k < 3; k++) {
		double p = (t - starts[k]) / (1.0 - starts[k]);

		ring[k].on = p > 0 && p < 1;
		p = 1 - (1 - p) * (1 - p);
		ring[k].p = p;
		ring[k].radius = p * size * 0.92;
		ring[k].width = 7.0 * (1 - p) + 2.5;
		ring[k].fade = 1 - p * 0.7;
	}
	/*
	 * By the distance from the corner: the same on both sides of its
	 * diagonal, each such pair worked out once (i, j: pixels away from it)
	 */
	for (j = 0; j < size; j++)
		for (i = j; i < size; i++) {
			double d = sqrt((i + 0.5) * (i + 0.5) + (j + 0.5) * (j + 0.5)), a = 0;
			uint32_t px;
			unsigned A;

			for (k = 0; k < 3; k++) {
				double near, alpha;

				if (!ring[k].on)
					continue;
				near = 1 - fabs(d - ring[k].radius) / ring[k].width;
				alpha = near > 0 ? near * ring[k].fade * (k == 0 ? 1.0 : 0.75) : 0;
				/* the inside of the first ring, lightly lit */
				if (k == 0 && d < ring[k].radius && alpha < 0.3 * (1 - ring[k].p))
					alpha = 0.3 * (1 - ring[k].p);
				if (alpha > a)
					a = alpha;
			}
			if (a > 1)
				a = 1;
			A = (unsigned)(a * 255 + 0.5);
			px = ((uint32_t)A << 24) | ((r * A / 255) << 16) | ((g * A / 255) << 8) | (b * A / 255);
			{
				int x = right ? size - 1 - i : i, y = bottom ? size - 1 - j : j;
				int xm = right ? size - 1 - j : j, ym = bottom ? size - 1 - i : i;

				((uint32_t *)((char *)pixels + (size_t)y * stride))[x] = px;
				((uint32_t *)((char *)pixels + (size_t)ym * stride))[xm] = px;
			}
		}
}
