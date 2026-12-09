/*
 * test_device.c -- the raster device of the document engine (docraster.c)
 *
 * A page is drawn through the device's operations into a small image and
 * single pixels are checked: where shapes, clips and groups reach, and
 * the colours the paints and blend modes give, worked out by hand from
 * the formulas of ISO 32000-2, 11.3.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "documentP.h"
#include "rasterdeviceP.h"

#include <stdlib.h>

#define SIDE 20			/* the pixels of the test page, each way */
#define CHANNEL_TOLERANCE 2	/* rounding through 8 bit channels */

typedef struct {
	RImage *image;
	W_RasterDevice raster;
	W_DocDevice *device;
} Page;

static void openPage(Page *page, int width, int height)
{
	page->image = RCreateImage((unsigned)width, (unsigned)height, 0);
	W_InitRasterDevice(&page->raster, page->image, 1);
	page->device = &page->raster.device;
}

static int closePage(Page *page)
{
	int ok = W_FinishRasterDevice(&page->raster);

	RReleaseImage(page->image);
	return ok;
}

/* the pixel at (x, y) is r, g, b, within rounding */
static int pixelIs(const Page *page, int x, int y, int r, int g, int b)
{
	const unsigned char *p = page->image->data + ((size_t)y * (size_t)page->image->width + (size_t)x) * 3;

	return abs(p[0] - r) <= CHANNEL_TOLERANCE && abs(p[1] - g) <= CHANNEL_TOLERANCE
	    && abs(p[2] - b) <= CHANNEL_TOLERANCE;
}

static void fillRectangle(Page *page, double x, double y, double w, double h, const W_DocPaint *paint)
{
	SX_Path p;

	SX_InitPath(&p);
	SX_PathRectangle(&p, x, y, w, h);
	page->device->ops->fillPath(page->device, &p, SX_IdentityMatrix, SX_FillNonZero, paint);
	SX_FreePath(&p);
}

static void clipRectangle(Page *page, double x, double y, double w, double h)
{
	SX_Path p;

	SX_InitPath(&p);
	SX_PathRectangle(&p, x, y, w, h);
	page->device->ops->pushClip(page->device, &p, SX_IdentityMatrix, SX_FillNonZero);
	SX_FreePath(&p);
}

static void testFill(void)
{
	Page page;
	W_DocPaint red = W_DocSolidPaint(1, 0, 0);

	openPage(&page, SIDE, SIDE);
	CHECK(pixelIs(&page, 0, 0, 255, 255, 255));	/* white paper */
	fillRectangle(&page, 5, 5, 10, 10, &red);
	CHECK(pixelIs(&page, 5, 5, 255, 0, 0));
	CHECK(pixelIs(&page, 14, 14, 255, 0, 0));
	CHECK(pixelIs(&page, 4, 10, 255, 255, 255));
	CHECK(pixelIs(&page, 15, 10, 255, 255, 255));
	/* half a pixel covered: half the colour */
	fillRectangle(&page, 0.5, 0, 0.5, 1, &red);
	fillRectangle(&page, 0, 0, 0.5, 1, &(W_DocPaint){ .kind = W_PaintSolid, .alpha = 0 });
	CHECK(pixelIs(&page, 0, 0, 255, 128, 128));
	CHECK(closePage(&page));
}

static void testClips(void)
{
	Page page;
	W_DocPaint blue = W_DocSolidPaint(0, 0, 1), green = W_DocSolidPaint(0, 1, 0);

	openPage(&page, SIDE, SIDE);
	clipRectangle(&page, 0, 0, 10, SIDE);
	clipRectangle(&page, 0, 5, SIDE, 10);	/* the two together: x below 10, y from 5 to 15 */
	fillRectangle(&page, 0, 0, SIDE, SIDE, &blue);
	CHECK(pixelIs(&page, 2, 7, 0, 0, 255));
	CHECK(pixelIs(&page, 12, 7, 255, 255, 255));
	CHECK(pixelIs(&page, 2, 2, 255, 255, 255));
	page.device->ops->popClip(page.device);
	fillRectangle(&page, 0, 0, SIDE, 5, &green);	/* only the first clip now */
	CHECK(pixelIs(&page, 2, 2, 0, 255, 0));
	CHECK(pixelIs(&page, 12, 2, 255, 255, 255));
	page.device->ops->popClip(page.device);
	fillRectangle(&page, 15, 15, 5, 5, &green);
	CHECK(pixelIs(&page, 17, 17, 0, 255, 0));
	/* a clip with nothing in it lets nothing through */
	clipRectangle(&page, 30, 30, 5, 5);
	fillRectangle(&page, 0, 0, SIDE, SIDE, &blue);
	CHECK(pixelIs(&page, 17, 17, 0, 255, 0));
	page.device->ops->popClip(page.device);
	CHECK(closePage(&page));
}

static void testGroups(void)
{
	Page page;
	W_DocPaint black = W_DocSolidPaint(0, 0, 0), halfBlack = black;

	openPage(&page, SIDE, SIDE);
	/* two overlapping shapes at half opacity each: the overlap darker */
	halfBlack.alpha = 0.5;
	fillRectangle(&page, 0, 0, 10, 5, &halfBlack);
	fillRectangle(&page, 5, 0, 10, 5, &halfBlack);
	CHECK(pixelIs(&page, 2, 2, 128, 128, 128));
	CHECK(pixelIs(&page, 7, 2, 64, 64, 64));
	/* the same in a group at half opacity: one shape, even all over */
	page.device->ops->beginGroup(page.device, 0.5, W_BlendNormal);
	fillRectangle(&page, 0, 10, 10, 5, &black);
	fillRectangle(&page, 5, 10, 10, 5, &black);
	page.device->ops->endGroup(page.device);
	CHECK(pixelIs(&page, 2, 12, 128, 128, 128));
	CHECK(pixelIs(&page, 7, 12, 128, 128, 128));
	CHECK(pixelIs(&page, 17, 12, 255, 255, 255));
	CHECK(closePage(&page));
}

/* a group the page leaves open still reaches it */
static void testUnclosedGroup(void)
{
	Page page;
	W_DocPaint black = W_DocSolidPaint(0, 0, 0);

	openPage(&page, SIDE, SIDE);
	page.device->ops->beginGroup(page.device, 1, W_BlendNormal);
	fillRectangle(&page, 0, 0, 3, 3, &black);
	CHECK(W_FinishRasterDevice(&page.raster));
	CHECK(pixelIs(&page, 1, 1, 0, 0, 0));
	RReleaseImage(page.image);
}

/* source over a backdrop by a mode: the pixel left */
static int blended(W_BlendMode mode, double br, double bg, double bb, double sr, double sg, double sb, int r, int g,
		   int b)
{
	Page page;
	W_DocPaint backdrop = W_DocSolidPaint(br, bg, bb), source = W_DocSolidPaint(sr, sg, sb);
	int ok;

	openPage(&page, 1, 1);
	fillRectangle(&page, 0, 0, 1, 1, &backdrop);
	source.blend = mode;
	fillRectangle(&page, 0, 0, 1, 1, &source);
	ok = pixelIs(&page, 0, 0, r, g, b);
	closePage(&page);
	return ok;
}

static void testBlendModes(void)
{
	CHECK(blended(W_BlendMultiply, 1, 1, 0, 0, 1, 1, 0, 255, 0));
	CHECK(blended(W_BlendScreen, 1, 0, 0, 0, 0, 1, 255, 0, 255));
	CHECK(blended(W_BlendDarken, 0.2, 0.8, 0.5, 0.6, 0.4, 0.5, 51, 102, 128));
	CHECK(blended(W_BlendLighten, 0.2, 0.8, 0.5, 0.6, 0.4, 0.5, 153, 204, 128));
	CHECK(blended(W_BlendDifference, 1, 0.5, 0, 0.25, 0.25, 0.25, 191, 64, 64));
	CHECK(blended(W_BlendExclusion, 0.5, 0.5, 0.5, 1, 0, 0.5, 128, 128, 128));
	/* overlay: the hard light of the backdrop; 2 * 0.25 * 0.5 below the middle, a screen above it */
	CHECK(blended(W_BlendOverlay, 0.25, 0.75, 0.5, 0.5, 0.5, 0.5, 64, 191, 128));
	CHECK(blended(W_BlendHardLight, 0.5, 0.5, 0.5, 0.25, 0.75, 0.5, 64, 191, 128));
	CHECK(blended(W_BlendColorDodge, 0.5, 0, 0.25, 0.5, 0.5, 1, 255, 0, 255));
	CHECK(blended(W_BlendColorBurn, 0.5, 1, 0.75, 0.5, 0, 0.5, 0, 255, 128));
	/* soft light over 0.25 by 0.75: 0.25 + 0.5 * (D(0.25) - 0.25), D(0.25) = 0.25 * (4 - 12 * 0.25 + ...) */
	CHECK(blended(W_BlendSoftLight, 0.25, 0.25, 0.25, 0.5, 0.5, 0.5, 64, 64, 64));
	/* the backdrop's luminosity (a grey of 0.5) given red's hue and saturation: (1, 2/7, 2/7) */
	CHECK(blended(W_BlendColor, 0.5, 0.5, 0.5, 1, 0, 0, 255, 73, 73));
	CHECK(blended(W_BlendLuminosity, 1, 0, 0, 0.5, 0.5, 0.5, 255, 73, 73));
	/* a grey's hue and saturation: none, the backdrop's luminosity kept */
	CHECK(blended(W_BlendHue, 0.5, 0.5, 0.5, 1, 0, 0, 128, 128, 128));
	CHECK(blended(W_BlendSaturation, 1, 0, 0, 0.5, 0.5, 0.5, 77, 77, 77));
}

static void testStrokes(void)
{
	Page page;
	W_DocPaint black = W_DocSolidPaint(0, 0, 0);
	SX_StrokeStyle style = { 2, SX_CapButt, SX_JoinMiter, 4, NULL, 0, 0 };
	SX_Path line;

	/* a pen of width 2 under a matrix four times taller: 8 pixels high */
	openPage(&page, SIDE, 2 * SIDE);
	SX_InitPath(&line);
	SX_PathMoveTo(&line, 2, 5);
	SX_PathLineTo(&line, 18, 5);
	page.device->ops->strokePath(page.device, &line, (SX_Matrix){ 1, 0, 0, 4, 0, 0 }, &style, &black);
	CHECK(pixelIs(&page, 10, 16, 0, 0, 0));
	CHECK(pixelIs(&page, 10, 23, 0, 0, 0));
	CHECK(pixelIs(&page, 10, 15, 255, 255, 255));
	CHECK(pixelIs(&page, 10, 24, 255, 255, 255));
	CHECK(pixelIs(&page, 1, 20, 255, 255, 255));
	/* width 0: a hairline, one pixel whatever the matrix */
	style.width = 0;
	SX_FreePath(&line);
	SX_InitPath(&line);
	SX_PathMoveTo(&line, 2, 30.5);
	SX_PathLineTo(&line, 18, 30.5);
	page.device->ops->strokePath(page.device, &line, SX_IdentityMatrix, &style, &black);
	CHECK(pixelIs(&page, 10, 30, 0, 0, 0));
	CHECK(pixelIs(&page, 10, 29, 255, 255, 255));
	CHECK(pixelIs(&page, 10, 31, 255, 255, 255));
	SX_FreePath(&line);
	CHECK(closePage(&page));
}

static void testPaints(void)
{
	Page page;
	SX_Gradient ramp = { 0 };
	W_DocPaint paint = W_DocSolidPaint(0, 0, 0);
	W_GraphicsImage tile = { 0 };

	/* a gradient from black at x 0 to white at x 20: grey in the middle */
	ramp.x2 = SIDE;
	ramp.stopCount = 2;
	ramp.stops[0] = (SX_GradientStop){ 0, { 0, 0, 0, 1 } };
	ramp.stops[1] = (SX_GradientStop){ 1, { 1, 1, 1, 1 } };
	openPage(&page, SIDE, SIDE);
	paint.kind = W_PaintGradient;
	paint.gradient = &ramp;
	fillRectangle(&page, 0, 0, SIDE, 5, &paint);
	CHECK(pixelIs(&page, 0, 2, 6, 6, 6));	/* the centre of pixel 0: 0.5 / 20 */
	CHECK(pixelIs(&page, 10, 2, 134, 134, 134));
	/* a pattern: a 2 x 2 checker tile over 2 x 2 page points, a point a pixel, sampled at its pixels' centres */
	CHECK(W_SetImagePixels(&tile, 2, 2));
	for (int i = 0; i < 4; i++) {
		unsigned char value = (i == 0 || i == 3) ? 0 : 255;

		tile.rgba[4 * i] = tile.rgba[4 * i + 1] = tile.rgba[4 * i + 2] = value;
		tile.rgba[4 * i + 3] = 255;
	}
	paint.kind = W_PaintPattern;
	paint.tile = &tile;
	paint.paintToPage = (SX_Matrix){ 2, 0, 0, 2, 0, 0 };
	fillRectangle(&page, 0, 10, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 10, 0, 0, 0));
	CHECK(pixelIs(&page, 1, 10, 255, 255, 255));
	CHECK(pixelIs(&page, 0, 11, 255, 255, 255));
	CHECK(pixelIs(&page, 18, 12, 0, 0, 0));		/* tiles on */
	CHECK(pixelIs(&page, 19, 13, 0, 0, 0));
	/* the tile moved by one point: the checker the other way round, before its origin too */
	paint.paintToPage = (SX_Matrix){ 2, 0, 0, 2, 1, 0 };
	fillRectangle(&page, 0, 15, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 16, 255, 255, 255));	/* black unmoved */
	CHECK(pixelIs(&page, 1, 16, 0, 0, 0));
	CHECK(pixelIs(&page, 2, 15, 0, 0, 0));
	W_ClearGraphicsImage(&tile);
	/* a gradient seen through a 4 x 4 point tile: the ramp squeezed into it, again on each tile */
	paint.tile = NULL;
	paint.gradient = &ramp;
	paint.gradientToTile = (SX_Matrix){ 1.0 / SIDE, 0, 0, 1, 0, 0 };
	paint.paintToPage = (SX_Matrix){ 4, 0, 0, 4, 0, 0 };
	fillRectangle(&page, 0, 0, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 1, 32, 32, 32));	/* 0.5 / 4 of the ramp */
	CHECK(pixelIs(&page, 3, 1, 223, 223, 223));	/* 3.5 / 4 */
	CHECK(pixelIs(&page, 4, 1, 32, 32, 32));	/* the next tile */
	/* moved by one point: the pixel before its origin from the tile before */
	paint.paintToPage = (SX_Matrix){ 4, 0, 0, 4, 1, 0 };
	fillRectangle(&page, 0, 0, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 1, 223, 223, 223));
	CHECK(pixelIs(&page, 1, 1, 32, 32, 32));
	CHECK(closePage(&page));
}

static void testImages(void)
{
	Page page;
	W_GraphicsImage pixels = { 0 }, *image = &pixels;
	SX_Matrix turned = { 0, 10, -10, 0, 15, 5 };	/* a quarter turn: the image's x along the page's y */

	CHECK(W_SetImagePixels(image, 2, 1));
	image->rgba[0] = 255, image->rgba[3] = 255;
	image->rgba[6] = 255, image->rgba[7] = 255;
	openPage(&page, SIDE, SIDE);
	/* upright, 10 x 10: red on the left half, blue on the right */
	page.device->ops->drawImage(page.device, image, (SX_Matrix){ 10, 0, 0, 10, 0, 0 }, 1, W_BlendNormal);
	CHECK(pixelIs(&page, 0, 5, 255, 0, 0));
	CHECK(pixelIs(&page, 9, 5, 0, 0, 255));
	CHECK(pixelIs(&page, 10, 5, 255, 255, 255));
	/* turned, onto [5, 15] x [5, 15]: red at the top, blue at the bottom */
	page.device->ops->drawImage(page.device, image, turned, 1, W_BlendNormal);
	CHECK(pixelIs(&page, 10, 6, 255, 0, 0));
	CHECK(pixelIs(&page, 10, 13, 0, 0, 255));
	CHECK(pixelIs(&page, 16, 10, 255, 255, 255));
	/* at half opacity onto white */
	page.device->ops->drawImage(page.device, image, (SX_Matrix){ 4, 0, 0, 4, 16, 16 }, 0.5, W_BlendNormal);
	CHECK(pixelIs(&page, 16, 18, 255, 128, 128));
	W_ClearGraphicsImage(image);
	CHECK(closePage(&page));
}

int main(void)
{
	RUN(testFill);
	RUN(testClips);
	RUN(testGroups);
	RUN(testUnclosedGroup);
	RUN(testBlendModes);
	RUN(testStrokes);
	RUN(testPaints);
	RUN(testImages);
	return testsDone();
}
