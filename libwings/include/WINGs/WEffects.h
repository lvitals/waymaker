/*
 * WEffects.h -- the animations of Window Maker, without a display
 *
 * Window Maker draws its effects straight on the screen (actions.c,
 * superfluous.c, dock.c). Here they are only the motion: each
 * effect is a small state stepped frame by frame, which says where things
 * are now; whoever shows them (the compositor, a libwings client, a test)
 * draws that frame and waits the frame's delay. The shapes of the
 * iconification styles can be drawn into ARGB pixels (WMEffectDrawShape).
 *
 *   iconification (IconificationStyle): a window going to its icon and back
 *       Zoom    a trail of shrinking rectangles (animateResizeZoom)
 *       Twist   a rectangle turning half a turn (animateResizeTwist)
 *       Flip    a rectangle tilting over (animateResizeFlip)
 *       None, random
 *   window birth (WindowBirthZoom): a new window grows from its middle
 *   kaboom (Superfluous, UndockAnimation): an icon flying apart in pieces
 *       Explode  the pieces thrown up, falling (DoKaboom)
 *       Spread   the pieces fleeing in four directions (SPREAD_ICON, 0.20)
 *       Bounce   the pieces bouncing off the bottom (ICON_KABOOM_EXTRA, 0.92)
 *       Dissolve the pieces fading out in place, one by one
 *       Zoom     the icon shrinking to its middle
 *       Fall     the icon falling off the screen, whole
 *       Fade     the icon fading out
 *       Twist    the icon turning half a turn as it shrinks
 *   bounce: an appicon jumping off its edge when its application starts
 *       (wAppBounce)
 *   icon slide (IconSlideSpeed): an icon gliding to its place, eased
 *   shade (ShadeSpeed): how long a window takes to roll up
 *   mark (DockScrollMarkEffect): a small mark coming in and going out (the
 *       docks' arrows to their icons out of sight)
 *       Slide    sliding to its place toward where it points as it fades in;
 *                back the other way as it fades out
 *       Fade     fading in and out in place
 *       Pulse    fading in, then dimming and lighting up again once
 *       Nudge    fading in, then a nudge back from where it points and in again
 *       None     there or not
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WEFFECTS_H_
#define _WEFFECTS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>
#include <stdint.h>

#include <WINGs/WINGs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- the shapes of a frame ------------------------------------------------ */

#define WMEFFECT_MAX_POLYGONS 8

/* closed outlines of four corners each: one frame of an iconification */
typedef struct {
	int count;
	WMPoint corners[WMEFFECT_MAX_POLYGONS][4];
} WMEffectShape;

/* the box holding every outline of the shape (empty when it has none) */
void WMEffectShapeBounds(const WMEffectShape *shape, WMRect *bounds);

/*
 * The outlines, 1 pixel wide, in color over a shadow one pixel down and to
 * the right in shadow (0: none), into premultiplied ARGB pixels whose
 * top left corner is at (originX, originY) of the shape's coordinates.
 */
void WMEffectDrawShape(const WMEffectShape *shape, uint32_t *pixels, int width, int height, size_t stride,
		       int originX, int originY, uint32_t color, uint32_t shadow);

/*
 * A frame's outlines as pieces a display shows cheaply: a straight edge is
 * a line rectangle (its shadow the same, a pixel down and right); a slanted
 * one is cut in pieces of at most WMEFFECT_PIECE pixels, each drawn into
 * its own small picture (WMEffectDrawPiece), so that no frame needs a
 * picture the size of a window. Returns how many pieces were written.
 */
#define WMEFFECT_PIECE 32
#define WMEFFECT_MAX_PIECES 1024

typedef struct {
	Bool straight;
	int x, y, width, height;	/* straight: the line; slanted: the picture of the piece */
	WMPoint a, b;	/* slanted: its ends, in the shape's coordinates */
} WMEffectPiece;

int WMEffectShapePieces(const WMEffectShape *shape, WMEffectPiece *pieces, int max);

/* a slanted piece into its width x height picture (stride in bytes), over its shadow */
void WMEffectDrawPiece(const WMEffectPiece *piece, uint32_t *pixels, size_t stride, uint32_t color, uint32_t shadow);

/* --- iconification -------------------------------------------------------- */

typedef enum {
	WMIconifyZoom,
	WMIconifyTwist,
	WMIconifyFlip,
	WMIconifyNone,
	WMIconifyRandom	/* one of the three, chosen when the animation starts */
} WMIconifyStyle;

/* Zoom, Twist, Flip, None, random (any case); anything else: Zoom */
WMIconifyStyle WMIconifyStyleFromName(const char *name);
const char *WMIconifyStyleName(WMIconifyStyle style);

typedef struct {
	WMIconifyStyle style;	/* never Random once started */
	int frame, frames;	/* the frame to show next, how many there are */
	int delay;	/* ms between frames */
	float x, y, w, h;	/* where the outline is (Twist: its middle) */
	float dx, dy, dw, dh;	/* its move per frame */
	float angle, delta;	/* Twist, Flip */
	float trail[7][4];	/* Zoom: the rectangles left behind, the oldest first */
} WMIconifyAnimation;

/*
 * From one box to another: a window to its icon (miniaturize, hide), an
 * icon to its window (deiconify), a point to a window (birth). The random
 * style is chosen with seed (rand_r-like state; NULL: the first one, Zoom).
 * Returns False for None (nothing to show).
 */
Bool WMIconifyAnimationStart(WMIconifyAnimation *anim, WMIconifyStyle style, WMRect from, WMRect to,
			     unsigned *seed);

/* the shape of the next frame; False when the animation is over (shape empty) */
Bool WMIconifyAnimationStep(WMIconifyAnimation *anim, WMEffectShape *shape);

/* the box a new window grows from: its middle, at most 20x20 (DoWindowBirth) */
WMRect WMWindowBirthBox(WMRect frame);

/* --- kaboom --------------------------------------------------------------- */

#define WMKABOOM_PIECE 4	/* ICON_KABOOM_PIECE_SIZE */
#define WMKABOOM_MAX_PIECES 1024	/* a 128 pixel icon */
#define WMKABOOM_DELAY 20	/* ms between frames */

typedef struct {
	int srcX, srcY;	/* where the piece is in the icon */
	int srcSize;	/* its side in the icon: WMKABOOM_PIECE, or the whole icon */
	int x, y;	/* where it is now (x in 1/16 pixel: use WMKaboomPieceX) */
	int vx, vy;	/* Zoom: the middle of the icon */
	int size;	/* its side on the screen (Zoom shrinks it) */
	int alpha;	/* 255 opaque .. 0 gone (Dissolve, Fade) */
	int life;	/* Dissolve: the frames before it fades; Zoom, Twist: the frames left */
	int angle;	/* Twist: degrees turned */
	int scale;	/* Twist: the icon in it, per mille (size is the box it turns in) */
	Bool alive;
} WMKaboomPiece;

typedef enum {
	WMKaboomExplode,	/* thrown up, they fall off the screen (the default) */
	WMKaboomSpread,	/* away from the icon in four directions, faster and faster */
	WMKaboomBounce,	/* thrown up, they bounce off the bottom, lower each time */
	WMKaboomDissolve,	/* every piece in place, fading out one by one at random */
	WMKaboomZoom,	/* the whole icon shrinking to its middle */
	WMKaboomFall,	/* the whole icon hopping a little, then falling off the screen */
	WMKaboomFade,	/* the whole icon fading out where it is */
	WMKaboomTwist	/* the whole icon turning half a turn as it shrinks (draw it: WMKaboomDrawTwist) */
} WMKaboomStyle;

typedef struct {
	WMKaboomPiece pieces[WMKABOOM_MAX_PIECES];
	int count, live;
	int iconSize;
	WMKaboomStyle style;
} WMKaboom;

/* "Explode", "Spread", "Bounce", "Dissolve", "Zoom", "Fall", "Fade" or "Twist" (any case); Explode when unknown */
WMKaboomStyle WMKaboomStyleFromName(const char *name);

/* half of the pieces of an iconSize icon at (x, y), thrown up at random (Explode) */
void WMKaboomStart(WMKaboom *kaboom, int x, int y, int iconSize, unsigned *seed);

/* the same, the pieces moving as style says */
void WMKaboomStartStyle(WMKaboom *kaboom, int x, int y, int iconSize, WMKaboomStyle style, unsigned *seed);

/* a frame of motion; the pieces leaving area die (Bounce: the bottom of area is the floor). Returns the live ones */
int WMKaboomStep(WMKaboom *kaboom, WMRect area);

int WMKaboomPieceX(const WMKaboomPiece *piece);

/*
 * A Twist piece drawn: the icon (iconSize square, ARGB) turned by its angle
 * and scaled, in the middle of a size x size box; the rest transparent.
 */
void WMKaboomDrawTwist(const WMKaboomPiece *piece, const uint32_t *icon, int iconSize, size_t iconStride,
		       uint32_t *out, size_t outStride);

/* --- bounce --------------------------------------------------------------- */

#define WMBOUNCE_DELAY 40	/* ms between frames: 25 Hz */

typedef enum {
	WMBounceRight,	/* off the left edge */
	WMBounceLeft,	/* off the right edge */
	WMBounceDown,	/* off the top edge */
	WMBounceUp	/* off the bottom edge */
} WMBounceDirection;

typedef struct {
	WMBounceDirection direction;
	int count, power;
} WMBounce;

/*
 * Away from the edge of the screen the icon is nearest to. An icon of a
 * dock bounces across the dock: dockVertical 1 for a column (sideways), 0
 * for a row (up or down), -1 for an icon not in a dock.
 */
WMBounceDirection WMBounceDirectionFor(WMRect icon, WMRect screen, int dockVertical);

void WMBounceStart(WMBounce *bounce, WMBounceDirection direction);

/* the icon's offset from its place for the next frame; False when it is back at rest */
Bool WMBounceStep(WMBounce *bounce, int *dx, int *dy);

/* --- a mark coming in and going out ----------------------------------------- */

/*
 * A small mark (an arrow pointing somewhere) shown and hidden: its opacity
 * and how far it is from its place along the way it points (negative:
 * back, the other way), at a time since it began to come in or to go out.
 * It never goes past its place the way it points: put against an edge, it
 * stays inside.
 */
typedef enum {
	WMMarkSlide,	/* the default */
	WMMarkFade,
	WMMarkPulse,
	WMMarkNudge,
	WMMarkNone
} WMMarkEffect;

#define WMMARK_FRAME_DELAY 16	/* ms between frames */
#define WMMARK_SLIDE 6	/* pixels a Slide comes from, a Nudge goes back */

/* "Slide", "Fade", "Pulse", "Nudge" or "None" (any case); Slide when unknown */
WMMarkEffect WMMarkEffectFromName(const char *name);
const char *WMMarkEffectName(WMMarkEffect effect);

/* how long coming in (in True) or going out takes, in ms (0 for None) */
int WMMarkEffectDuration(WMMarkEffect effect, Bool in);

/*
 * The frame ms after it began to come in (in True) or to go out: its
 * opacity (0 gone .. 1) and offset (pixels along the way it points, 0 or
 * less). False once it is over: in, shown at its place; out, gone.
 */
Bool WMMarkEffectAt(WMMarkEffect effect, Bool in, long ms, float *opacity, int *offset);

/* --- a panel coming in and going out ------------------------------------------ */

/*
 * A panel shown and hidden (the virtual keyboard): sliding in from the
 * bottom of the screen and out again, from the top, fading in and out
 * where it is, or there at once. The frame ms after it began to come in
 * (in True) or to go out: its opacity (0 .. 1) and how far it is from its
 * place, toward where it comes from (distance: the whole way, its height
 * and the gap under it for the bottom). False once it is over.
 */
typedef enum {
	WMRevealSlideUp,	/* from the bottom (the default) */
	WMRevealSlideDown,	/* from the top */
	WMRevealFade,
	WMRevealNone
} WMRevealStyle;

#define WMREVEAL_FRAME_DELAY 16

/* "SlideUp", "SlideDown", "Fade" or "None" (any case); SlideUp when unknown */
WMRevealStyle WMRevealStyleFromName(const char *name);
const char *WMRevealStyleName(WMRevealStyle style);
int WMRevealDuration(WMRevealStyle style, Bool in);
Bool WMRevealAt(WMRevealStyle style, Bool in, long ms, int distance, float *opacity, int *dx, int *dy);

/* --- icon slide and shade --------------------------------------------------- */

/* the frames of 16 ms an icon takes to slide (ultrafast, fast, medium, slow, ultraslow) */
/*
 * GNOME's hot corner ripple: three rings growing from a corner of a size x
 * size premultiplied ARGB buffer one after another and fading, at time t
 * (0 to 1); color as 0xRRGGBB, cleared first.
 */
typedef enum { WMCornerTopLeft, WMCornerTopRight, WMCornerBottomLeft, WMCornerBottomRight } WMCorner;
void WMDrawCornerRipple(uint32_t *pixels, int size, size_t stride, WMCorner corner, double t, uint32_t color);

/* the ms an icon or a dock takes to slide in or out, however far (IconSlideSpeed): 150 at fast */
int WMIconSlideDuration(const char *speed);

/* how much slower than Window Maker's own timing a speed is: fast 1, ultrafast 0.5 ... ultraslow 4 */
float WMAnimationSpeedScale(const char *speed);

/* where a slide from a to b is at step of steps (or ms of a duration): fast first, slow at the end */
int WMIconSlideAt(int a, int b, int step, int steps);

/* the ms a window takes to roll up or down (ShadeSpeed) */
int WMShadeDuration(const char *speed);

/* easing of a time t from 0 to 1: smooth at both ends (shade), quick then slow (outlines) */
double WMEaseInOut(double t);
double WMEaseOut(double t);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
