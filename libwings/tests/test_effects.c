/*
 * test_effects.c -- the animations of Window Maker (WEffects.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WEffects.h>

#include <stdlib.h>

#include "test.h"

static WMRect rect(int x, int y, unsigned w, unsigned h)
{
	WMRect r;

	r.pos.x = x;
	r.pos.y = y;
	r.size.width = w;
	r.size.height = h;
	return r;
}

static void testStyleNames(void)
{
	CHECK_INT(WMIconifyStyleFromName("zoom"), WMIconifyZoom);
	CHECK_INT(WMIconifyStyleFromName("Twist"), WMIconifyTwist);
	CHECK_INT(WMIconifyStyleFromName("FLIP"), WMIconifyFlip);
	CHECK_INT(WMIconifyStyleFromName("None"), WMIconifyNone);
	CHECK_INT(WMIconifyStyleFromName("random"), WMIconifyRandom);
	CHECK_INT(WMIconifyStyleFromName("bogus"), WMIconifyZoom);
	CHECK_INT(WMIconifyStyleFromName(NULL), WMIconifyZoom);
	CHECK(strcmp(WMIconifyStyleName(WMIconifyFlip), "Flip") == 0);
}

/* Zoom: 17 frames of a trail of 7 rectangles; the head ends on the icon */
static void testZoom(void)
{
	WMIconifyAnimation a;
	WMEffectShape s;
	int frames = 0;

	CHECK(WMIconifyAnimationStart(&a, WMIconifyZoom, rect(100, 100, 400, 300), rect(900, 700, 64, 64), NULL));
	CHECK_INT(a.delay, 10);
	while (WMIconifyAnimationStep(&a, &s)) {
		CHECK_INT(s.count, 7);
		if (frames == 0) {
			CHECK_INT(s.corners[0][0].x, 100);
			CHECK_INT(s.corners[6][2].x, 500);
		}
		frames++;
	}
	CHECK_INT(frames, 17);
	CHECK_INT(s.count, 0);
	/* the last frame shown: its head on the icon */
	CHECK_INT((int)(a.trail[6][0] + 0.5f), 900);
	CHECK_INT((int)(a.trail[6][1] + 0.5f), 700);
	CHECK_INT((int)(a.trail[6][2] + 0.5f), 64);
}

/* Twist: half a turn around the middle, which goes from the window's to the icon's */
static void testTwist(void)
{
	WMIconifyAnimation a;
	WMEffectShape s, last;

	memset(&last, 0, sizeof(last));
	int frames = 0;

	CHECK(WMIconifyAnimationStart(&a, WMIconifyTwist, rect(0, 0, 200, 100), rect(1000, 500, 64, 64), NULL));
	CHECK_INT(a.delay, 20);
	CHECK(WMIconifyAnimationStep(&a, &s));
	/* no turn yet: the window's corners */
	CHECK(abs(s.corners[0][0].x - 200) <= 1 && abs(s.corners[0][0].y - 0) <= 1);
	CHECK(abs(s.corners[0][2].x - 0) <= 1 && abs(s.corners[0][2].y - 100) <= 1);
	frames = 1;
	while (WMIconifyAnimationStep(&a, &s)) {
		last = s;
		frames++;
	}
	CHECK_INT(frames, 13);
	/* half a turn later, the icon's corners swapped around its middle (1032, 532) */
	CHECK(abs(last.corners[0][0].x - 1000) <= 1 && abs(last.corners[0][0].y - 564) <= 1);
}

/* Flip: tilted over, flat at the middle of the way, ends upside down on the icon */
static void testFlip(void)
{
	WMIconifyAnimation a;
	WMEffectShape s, last;

	memset(&last, 0, sizeof(last));
	int frames = 0, flat = 0;

	CHECK(WMIconifyAnimationStart(&a, WMIconifyFlip, rect(0, 0, 200, 100), rect(1000, 500, 50, 50), NULL));
	while (WMIconifyAnimationStep(&a, &s)) {
		if (abs(s.corners[0][0].y - s.corners[0][2].y) <= 1)
			flat++;
		last = s;
		frames++;
	}
	CHECK_INT(frames, 13);
	CHECK(flat >= 1);
	CHECK(abs(last.corners[0][3].x - 995) <= 1);	/* its tilt: a tenth of the width */
	CHECK(abs(last.corners[0][0].y - 550) <= 1);
}

static void testNoneAndRandom(void)
{
	WMIconifyAnimation a;
	WMEffectShape s;
	unsigned seed = 7;
	int i, seen[3] = { 0, 0, 0 };

	CHECK(!WMIconifyAnimationStart(&a, WMIconifyNone, rect(0, 0, 10, 10), rect(5, 5, 1, 1), NULL));
	CHECK(!WMIconifyAnimationStep(&a, &s));
	for (i = 0; i < 60; i++) {
		CHECK(WMIconifyAnimationStart(&a, WMIconifyRandom, rect(0, 0, 10, 10), rect(5, 5, 1, 1), &seed));
		CHECK(a.style <= WMIconifyFlip);
		seen[a.style]++;
	}
	CHECK(seen[0] && seen[1] && seen[2]);
}

static void testDrawShape(void)
{
	uint32_t px[20 * 20];
	WMEffectShape s;
	WMRect b;

	memset(px, 0, sizeof(px));
	s.count = 1;
	s.corners[0][0].x = 12;
	s.corners[0][0].y = 12;
	s.corners[0][1].x = 20;
	s.corners[0][1].y = 12;
	s.corners[0][2].x = 20;
	s.corners[0][2].y = 20;
	s.corners[0][3].x = 12;
	s.corners[0][3].y = 20;
	WMEffectShapeBounds(&s, &b);
	CHECK_INT(b.pos.x, 12);
	CHECK_INT(b.size.width, 9);
	/* drawn with its origin at (10, 10), clipped to 20x20 */
	WMEffectDrawShape(&s, px, 20, 20, 20 * 4, 10, 10, 0xffffffffu, 0xff000000u);
	CHECK(px[2 * 20 + 2] == 0xffffffffu);	/* the corner */
	CHECK(px[2 * 20 + 6] == 0xffffffffu);	/* the top edge */
	CHECK(px[3 * 20 + 6] == 0xff000000u);	/* its shadow under it */
	CHECK(px[5 * 20 + 5] == 0);	/* inside: untouched */
	CHECK(px[0] == 0);
}

static void testBirth(void)
{
	WMRect b = WMWindowBirthBox(rect(100, 200, 300, 400));

	CHECK_INT(b.pos.x, 240);
	CHECK_INT(b.pos.y, 390);
	CHECK_INT(b.size.width, 1);
}

static void testKaboom(void)
{
	static WMKaboom k;
	unsigned seed = 3;
	int frames = 0, i;

	WMKaboomStart(&k, 500, 500, 64, &seed);
	CHECK(k.count > 0 && k.count < 256);
	CHECK_INT(k.live, k.count);
	for (i = 0; i < k.count; i++) {
		CHECK(k.pieces[i].vy < 0);
		CHECK_INT(WMKaboomPieceX(&k.pieces[i]), 500 + k.pieces[i].srcX);
	}
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 1000)
		frames++;
	CHECK(frames > 10 && frames < 1000);
	CHECK_INT(k.live, 0);
}

static void testKaboomStyles(void)
{
	static WMKaboom k;
	unsigned seed = 5;
	int frames = 0, i, bounced = 0;

	CHECK_INT(WMKaboomStyleFromName("spread"), WMKaboomSpread);
	CHECK_INT(WMKaboomStyleFromName("Bounce"), WMKaboomBounce);
	CHECK_INT(WMKaboomStyleFromName("Explode"), WMKaboomExplode);
	CHECK_INT(WMKaboomStyleFromName("nonsense"), WMKaboomExplode);
	CHECK_INT(WMKaboomStyleFromName(NULL), WMKaboomExplode);

	/* spread: slow at first, every way, all gone soon (they speed up) */
	WMKaboomStartStyle(&k, 500, 500, 64, WMKaboomSpread, &seed);
	CHECK(k.count > 0);
	for (i = 0; i < k.count; i++)
		CHECK(k.pieces[i].vy >= -3 && k.pieces[i].vy <= 3);
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 1000)
		frames++;
	CHECK(frames > 3 && frames < 100);
	CHECK_INT(k.live, 0);

	/* bounce: pieces landing on the floor go back up, and die in the end */
	seed = 5;
	frames = 0;
	WMKaboomStartStyle(&k, 500, 900, 64, WMKaboomBounce, &seed);
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 2000) {
		for (i = 0; i < k.count; i++)
			if (k.pieces[i].alive && k.pieces[i].vy < 0 && k.pieces[i].y == 1000 - WMKABOOM_PIECE)
				bounced++;
		frames++;
	}
	CHECK(bounced > 0);
	CHECK(frames < 2000);
	CHECK_INT(k.live, 0);
}

/* the effects that do not throw pieces: in place, or the icon whole */
static void testKaboomInPlace(void)
{
	static WMKaboom k;
	unsigned seed = 7;
	int frames = 0, i, size, alpha;
	Bool moved = False, fading = False;

	CHECK_INT(WMKaboomStyleFromName("dissolve"), WMKaboomDissolve);
	CHECK_INT(WMKaboomStyleFromName("Zoom"), WMKaboomZoom);
	CHECK_INT(WMKaboomStyleFromName("FALL"), WMKaboomFall);
	CHECK_INT(WMKaboomStyleFromName("Fade"), WMKaboomFade);

	/* dissolve: every piece, none moving, gone one by one */
	WMKaboomStartStyle(&k, 500, 500, 64, WMKaboomDissolve, &seed);
	CHECK_INT(k.count, 256);
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 1000) {
		int live = 0;

		for (i = 0; i < k.count; i++) {
			if (WMKaboomPieceX(&k.pieces[i]) != 500 + k.pieces[i].srcX || k.pieces[i].y != 500 + k.pieces[i].srcY)
				moved = True;
			if (k.pieces[i].alive && k.pieces[i].alpha < 255)
				fading = True;
			live += k.pieces[i].alive;
		}
		CHECK_INT(live, k.live);
		frames++;
	}
	CHECK(!moved && fading);
	CHECK(frames > 5 && frames < 40);

	/* zoom: one piece, smaller each frame around the same middle */
	WMKaboomStartStyle(&k, 100, 200, 64, WMKaboomZoom, &seed);
	CHECK_INT(k.count, 1);
	CHECK_INT(k.pieces[0].srcSize, 64);
	frames = 0;
	size = 64;
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 100) {
		CHECK(k.pieces[0].size < size);
		size = k.pieces[0].size;
		CHECK(abs(WMKaboomPieceX(&k.pieces[0]) + size / 2 - 132) <= 1);
		CHECK(abs(k.pieces[0].y + size / 2 - 232) <= 1);
		frames++;
	}
	CHECK(frames > 5 && frames < 20);

	/* fall: up a little first, then down off the screen */
	WMKaboomStartStyle(&k, 500, 500, 64, WMKaboomFall, &seed);
	frames = 0;
	WMKaboomStep(&k, rect(0, 0, 1000, 1000));
	CHECK(k.pieces[0].y < 500);
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 1000)
		frames++;
	CHECK(frames > 10 && frames < 100);
	CHECK(k.pieces[0].y >= 1000);

	/* fade: in place, less opaque each frame */
	WMKaboomStartStyle(&k, 500, 500, 64, WMKaboomFade, &seed);
	frames = 0;
	alpha = 255;
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 100) {
		CHECK(k.pieces[0].alpha < alpha);
		CHECK_INT(k.pieces[0].y, 500);
		alpha = k.pieces[0].alpha;
		frames++;
	}
	CHECK(frames > 5 && frames < 30);
}

/* twist: half a turn while it shrinks, drawn turned in its box */
static void testKaboomTwist(void)
{
	static WMKaboom k;
	static uint32_t icon[8 * 8], out[12 * 12];
	unsigned seed = 9;
	int frames = 0, angle = -1, scale = 1001, i;

	CHECK_INT(WMKaboomStyleFromName("twist"), WMKaboomTwist);
	WMKaboomStartStyle(&k, 100, 100, 64, WMKaboomTwist, &seed);
	CHECK_INT(k.count, 1);
	CHECK_INT(k.pieces[0].size, 96);	/* a box for its corners, around the icon */
	CHECK_INT(WMKaboomPieceX(&k.pieces[0]), 84);
	CHECK_INT(k.pieces[0].y, 84);
	while (WMKaboomStep(&k, rect(0, 0, 1000, 1000)) > 0 && frames < 100) {
		CHECK(k.pieces[0].angle > angle && k.pieces[0].scale < scale);
		CHECK_INT(k.pieces[0].y, 84);
		angle = k.pieces[0].angle;
		scale = k.pieces[0].scale;
		frames++;
	}
	CHECK(frames > 5 && frames < 20);
	CHECK(angle > 90 && angle <= 180);

	/* an 8x8 icon, its top left quarter marked; turned half a turn: the bottom right */
	for (i = 0; i < 64; i++)
		icon[i] = (i % 8 < 4 && i / 8 < 4) ? 0xffff0000u : 0xff0000ffu;
	k.pieces[0].size = 12;
	k.pieces[0].scale = 1000;
	k.pieces[0].angle = 0;
	WMKaboomDrawTwist(&k.pieces[0], icon, 8, 8 * 4, out, 12 * 4);
	CHECK(out[0] == 0);	/* the box around it: clear */
	CHECK(out[3 * 12 + 3] == 0xffff0000u);
	CHECK(out[8 * 12 + 8] == 0xff0000ffu);
	k.pieces[0].angle = 180;
	WMKaboomDrawTwist(&k.pieces[0], icon, 8, 8 * 4, out, 12 * 4);
	CHECK(out[3 * 12 + 3] == 0xff0000ffu);
	CHECK(out[8 * 12 + 8] == 0xffff0000u);
	k.pieces[0].scale = 0;
	WMKaboomDrawTwist(&k.pieces[0], icon, 8, 8 * 4, out, 12 * 4);
	CHECK(out[6 * 12 + 6] == 0);
}

static void testBounce(void)
{
	WMBounce b;
	int dx, dy, frames = 0, top = 0, landings = 0, prev = 0;

	CHECK_INT(WMBounceDirectionFor(rect(1856, 0, 64, 64), rect(0, 0, 1920, 1080), 1), WMBounceLeft);
	CHECK_INT(WMBounceDirectionFor(rect(0, 500, 64, 64), rect(0, 0, 1920, 1080), 1), WMBounceRight);
	CHECK_INT(WMBounceDirectionFor(rect(600, 1016, 64, 64), rect(0, 0, 1920, 1080), -1), WMBounceUp);
	CHECK_INT(WMBounceDirectionFor(rect(600, 0, 64, 64), rect(0, 0, 1920, 1080), 0), WMBounceDown);
	WMBounceStart(&b, WMBounceUp);
	while (WMBounceStep(&b, &dx, &dy)) {
		CHECK_INT(dx, 0);
		CHECK(dy <= 0);
		if (-dy > top)
			top = -dy;
		if (dy == 0 && prev < 0)
			landings++;
		prev = dy;
		frames++;
		if (frames > 200)
			break;
	}
	CHECK(top >= 20 && top <= 24);
	CHECK(frames > 5 && frames < 60);
	CHECK(landings >= 1);
	CHECK(!WMBounceStep(&b, &dx, &dy) && dx == 0 && dy == 0);
}

static void testSlideAndShade(void)
{
	CHECK_INT(WMIconSlideDuration("fast"), 150);
	CHECK_INT(WMIconSlideDuration("UltraSlow"), 700);
	CHECK_INT(WMIconSlideDuration(NULL), 150);
	CHECK_INT(WMIconSlideAt(0, 1000, 700, 700), 1000);	/* in ms: whole at the end */
	CHECK_INT(WMIconSlideAt(0, 100, 0, 10), 0);
	CHECK_INT(WMIconSlideAt(0, 100, 10, 10), 100);
	CHECK_INT(WMIconSlideAt(0, 100, 5, 10), 75);	/* eased: three quarters at half time */
	CHECK_INT(WMShadeDuration("slow"), 300);
	CHECK_INT(WMShadeDuration("nope"), 120);
	CHECK(WMAnimationSpeedScale("fast") == 1.0f);
	CHECK(WMAnimationSpeedScale("UltraSlow") > WMAnimationSpeedScale("slow"));
	CHECK(WMAnimationSpeedScale("ultrafast") < 1.0f);
}

/* straight edges as rectangles, slanted ones in small pieces */
static void testPieces(void)
{
	static WMEffectPiece pieces[WMEFFECT_MAX_PIECES];
	WMIconifyAnimation a;
	WMEffectShape s;
	uint32_t px[40 * 40];
	int n, i;

	WMIconifyAnimationStart(&a, WMIconifyZoom, rect(0, 0, 400, 300), rect(900, 600, 64, 64), NULL);
	WMIconifyAnimationStep(&a, &s);
	n = WMEffectShapePieces(&s, pieces, WMEFFECT_MAX_PIECES);
	CHECK_INT(n, 28);
	for (i = 0; i < n; i++)
		CHECK(pieces[i].straight && (pieces[i].width == 1 || pieces[i].height == 1));
	WMIconifyAnimationStart(&a, WMIconifyTwist, rect(0, 0, 400, 300), rect(900, 600, 64, 64), NULL);
	WMIconifyAnimationStep(&a, &s);
	WMIconifyAnimationStep(&a, &s);
	n = WMEffectShapePieces(&s, pieces, WMEFFECT_MAX_PIECES);
	CHECK(n > 4);
	for (i = 0; i < n; i++)
		if (!pieces[i].straight) {
			CHECK(pieces[i].width <= WMEFFECT_PIECE + 3 && pieces[i].height <= WMEFFECT_PIECE + 3);
			memset(px, 0, sizeof(px));
			WMEffectDrawPiece(&pieces[i], px, (size_t)pieces[i].width * 4, 0xffffffffu, 0xff000000u);
			CHECK(px[1 * pieces[i].width + 1] != 0 || px[1 * pieces[i].width + pieces[i].width - 2] != 0);
		}
	CHECK_INT(WMEffectShapePieces(&s, pieces, 2), 2);
	CHECK(WMEaseInOut(0.5) == 0.5 && WMEaseInOut(2) == 1);
	CHECK(WMEaseOut(0.5) > 0.8);
}

/* the hot corner ripple: lit near its corner while it grows, nothing at the far corner, gone at the end */
static void testCornerRipple(void)
{
	uint32_t px[64 * 64];

	WMDrawCornerRipple(px, 64, 64 * 4, WMCornerTopRight, 0.3, 0xffffff);
	CHECK((px[0 * 64 + 63] >> 24) > 0);	/* inside the first ring, at its corner */
	CHECK_INT((int)(px[63 * 64 + 0] >> 24), 0);	/* the opposite corner */
	WMDrawCornerRipple(px, 64, 64 * 4, WMCornerTopRight, 1.0, 0xffffff);
	CHECK_INT((int)(px[0 * 64 + 63] >> 24), 0);
}

/* a mark coming in and going out: at its place in the end, never past it, each style its own way */
static void testMarkEffects(void)
{
	static const WMMarkEffect all[] = { WMMarkSlide, WMMarkFade, WMMarkPulse, WMMarkNudge };
	float o;
	int off, i;
	long ms;

	CHECK_INT(WMMarkEffectFromName("slide"), WMMarkSlide);
	CHECK_INT(WMMarkEffectFromName("PULSE"), WMMarkPulse);
	CHECK_INT(WMMarkEffectFromName("Nudge"), WMMarkNudge);
	CHECK_INT(WMMarkEffectFromName("none"), WMMarkNone);
	CHECK_INT(WMMarkEffectFromName("bogus"), WMMarkSlide);
	CHECK_INT(WMMarkEffectFromName(NULL), WMMarkSlide);
	CHECK(strcmp(WMMarkEffectName(WMMarkFade), "Fade") == 0);

	/* None: there at once, gone at once */
	CHECK(!WMMarkEffectAt(WMMarkNone, True, 0, &o, &off) && o == 1.0f && off == 0);
	CHECK(!WMMarkEffectAt(WMMarkNone, False, 0, &o, &off) && o == 0.0f);

	for (i = 0; i < 4; i++) {
		int in = WMMarkEffectDuration(all[i], True), out = WMMarkEffectDuration(all[i], False);

		CHECK(in > 0 && out > 0);
		for (ms = 0; ms < in; ms += WMMARK_FRAME_DELAY) {
			CHECK(WMMarkEffectAt(all[i], True, ms, &o, &off));
			CHECK(o >= 0.0f && o <= 1.0f && off <= 0 && off >= -WMMARK_SLIDE);
		}
		CHECK(!WMMarkEffectAt(all[i], True, in, &o, &off) && o == 1.0f && off == 0);
		for (ms = 0; ms < out; ms += WMMARK_FRAME_DELAY)
			CHECK(WMMarkEffectAt(all[i], False, ms, &o, &off) && off <= 0);
		CHECK(!WMMarkEffectAt(all[i], False, out, &o, &off) && o == 0.0f);
	}
	/* Slide comes from further back and fades in; Fade stays in place */
	WMMarkEffectAt(WMMarkSlide, True, 16, &o, &off);
	CHECK(off < 0 && o < 0.5f);
	WMMarkEffectAt(WMMarkFade, True, 16, &o, &off);
	CHECK(off == 0 && o < 0.5f);
	/* Pulse dims after it is in; Nudge goes back after it is in */
	WMMarkEffectAt(WMMarkPulse, True, WMMarkEffectDuration(WMMarkPulse, True) - 225, &o, &off);
	CHECK(o < 0.7f && off == 0);
	WMMarkEffectAt(WMMarkNudge, True, WMMarkEffectDuration(WMMarkNudge, True) - 175, &o, &off);
	CHECK(o == 1.0f && off < -3);
}

/* a panel coming in and going out: from the bottom, from the top, fading, at once */
static void testReveal(void)
{
	float o;
	int dx, dy;

	CHECK_INT(WMRevealStyleFromName("slidedown"), WMRevealSlideDown);
	CHECK_INT(WMRevealStyleFromName("bogus"), WMRevealSlideUp);
	CHECK(strcmp(WMRevealStyleName(WMRevealFade), "Fade") == 0);
	/* from the bottom: far below at first, at its place at the end */
	CHECK(WMRevealAt(WMRevealSlideUp, True, 0, 300, &o, &dx, &dy) && dy == 300 && o == 1.0f);
	CHECK(WMRevealAt(WMRevealSlideUp, True, 120, 300, &o, &dx, &dy) && dy > 0 && dy < 150);
	CHECK(!WMRevealAt(WMRevealSlideUp, True, 1000, 300, &o, &dx, &dy) && dy == 0 && o == 1.0f);
	CHECK(WMRevealAt(WMRevealSlideUp, False, 100, 300, &o, &dx, &dy) && dy > 0);
	CHECK(!WMRevealAt(WMRevealSlideUp, False, 1000, 300, &o, &dx, &dy) && o == 0.0f);
	/* from the top: above its place */
	CHECK(WMRevealAt(WMRevealSlideDown, True, 50, 300, &o, &dx, &dy) && dy < 0);
	/* fading: in place */
	CHECK(WMRevealAt(WMRevealFade, True, 60, 300, &o, &dx, &dy) && dy == 0 && o > 0.0f && o < 1.0f);
	CHECK(!WMRevealAt(WMRevealNone, True, 0, 300, &o, &dx, &dy) && o == 1.0f);
}

int main(void)
{
	RUN(testStyleNames);
	RUN(testZoom);
	RUN(testTwist);
	RUN(testFlip);
	RUN(testNoneAndRandom);
	RUN(testDrawShape);
	RUN(testBirth);
	RUN(testKaboom);
	RUN(testKaboomStyles);
	RUN(testKaboomInPlace);
	RUN(testKaboomTwist);
	RUN(testBounce);
	RUN(testSlideAndShade);
	RUN(testPieces);
	RUN(testCornerRipple);
	RUN(testMarkEffects);
	RUN(testReveal);
	return testsDone();
}
