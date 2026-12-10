/*
 * test_raster.c -- the raster device (Sextant/SXRaster.h)
 *
 * A page is drawn through the device's operations into a small buffer of
 * pixels and single pixels are checked: where shapes, clips and groups
 * reach, and the colours the paints and blend modes give, worked out by
 * hand from the formulas of ISO 32000-2, 11.3. Only the public headers.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include <Sextant/Sextant.h>

#include <stdlib.h>
#include <string.h>

#define SIDE 20			/* the pixels of the test page, each way */
#define CHANNEL_TOLERANCE 2	/* rounding through 8 bit channels */

typedef struct {
	unsigned char *rgba;
	int width;
	SXDevice *device;
} Page;

static void openPageWith(Page *page, int width, int height, const SXPlatform *platform)
{
	page->rgba = malloc((size_t)width * (size_t)height * 4);
	page->width = width;
	page->device = SXNewRasterDevice(page->rgba, width, height, 1, platform);
}

static void openPage(Page *page, int width, int height)
{
	openPageWith(page, width, height, NULL);
}

static int closePage(Page *page)
{
	int ok = SXFinishRasterDevice(page->device);

	free(page->rgba);
	return ok;
}

/* the pixel at (x, y) is r, g, b, within rounding, and opaque */
static int pixelIs(const Page *page, int x, int y, int r, int g, int b)
{
	const unsigned char *p = page->rgba + ((size_t)y * (size_t)page->width + (size_t)x) * 4;

	return abs(p[0] - r) <= CHANNEL_TOLERANCE && abs(p[1] - g) <= CHANNEL_TOLERANCE
	    && abs(p[2] - b) <= CHANNEL_TOLERANCE && p[3] == 255;
}

static void fillRectangle(Page *page, double x, double y, double w, double h, const SXPaint *paint)
{
	SXPath p;

	SXInitPath(&p);
	SXPathRectangle(&p, x, y, w, h);
	page->device->ops->fillPath(page->device, &p, SXIdentityMatrix, SXFillNonZero, paint);
	SXFreePath(&p);
}

static void clipRectangle(Page *page, double x, double y, double w, double h)
{
	SXPath p;

	SXInitPath(&p);
	SXPathRectangle(&p, x, y, w, h);
	page->device->ops->pushClip(page->device, &p, SXIdentityMatrix, SXFillNonZero);
	SXFreePath(&p);
}

static void testFill(void)
{
	Page page;
	SXPaint red = SXSolidPaint(1, 0, 0);

	openPage(&page, SIDE, SIDE);
	CHECK(pixelIs(&page, 0, 0, 255, 255, 255));	/* white paper */
	fillRectangle(&page, 5, 5, 10, 10, &red);
	CHECK(pixelIs(&page, 5, 5, 255, 0, 0));
	CHECK(pixelIs(&page, 14, 14, 255, 0, 0));
	CHECK(pixelIs(&page, 4, 10, 255, 255, 255));
	CHECK(pixelIs(&page, 15, 10, 255, 255, 255));
	/* half a pixel covered: half the colour */
	fillRectangle(&page, 0.5, 0, 0.5, 1, &red);
	fillRectangle(&page, 0, 0, 0.5, 1, &(SXPaint){ .kind = SXPaintSolid, .alpha = 0 });
	CHECK(pixelIs(&page, 0, 0, 255, 128, 128));
	CHECK(closePage(&page));
}

static void testClips(void)
{
	Page page;
	SXPaint blue = SXSolidPaint(0, 0, 1), green = SXSolidPaint(0, 1, 0);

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
	SXPaint black = SXSolidPaint(0, 0, 0), halfBlack = black;

	openPage(&page, SIDE, SIDE);
	/* two overlapping shapes at half opacity each: the overlap darker */
	halfBlack.alpha = 0.5;
	fillRectangle(&page, 0, 0, 10, 5, &halfBlack);
	fillRectangle(&page, 5, 0, 10, 5, &halfBlack);
	CHECK(pixelIs(&page, 2, 2, 128, 128, 128));
	CHECK(pixelIs(&page, 7, 2, 64, 64, 64));
	/* the same in a group at half opacity: one shape, even all over */
	page.device->ops->beginGroup(page.device, 0.5, SXBlendNormal);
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
	SXPaint black = SXSolidPaint(0, 0, 0);

	openPage(&page, SIDE, SIDE);
	page.device->ops->beginGroup(page.device, 1, SXBlendNormal);
	fillRectangle(&page, 0, 0, 3, 3, &black);
	CHECK(SXFinishRasterDevice(page.device));
	CHECK(pixelIs(&page, 1, 1, 0, 0, 0));
	free(page.rgba);
}

/* source over a backdrop by a mode: the pixel left */
static int blended(SXBlendMode mode, double br, double bg, double bb, double sr, double sg, double sb, int r, int g,
		   int b)
{
	Page page;
	SXPaint backdrop = SXSolidPaint(br, bg, bb), source = SXSolidPaint(sr, sg, sb);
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
	CHECK(blended(SXBlendMultiply, 1, 1, 0, 0, 1, 1, 0, 255, 0));
	CHECK(blended(SXBlendScreen, 1, 0, 0, 0, 0, 1, 255, 0, 255));
	CHECK(blended(SXBlendDarken, 0.2, 0.8, 0.5, 0.6, 0.4, 0.5, 51, 102, 128));
	CHECK(blended(SXBlendLighten, 0.2, 0.8, 0.5, 0.6, 0.4, 0.5, 153, 204, 128));
	CHECK(blended(SXBlendDifference, 1, 0.5, 0, 0.25, 0.25, 0.25, 191, 64, 64));
	CHECK(blended(SXBlendExclusion, 0.5, 0.5, 0.5, 1, 0, 0.5, 128, 128, 128));
	/* overlay: the hard light of the backdrop; 2 * 0.25 * 0.5 below the middle, a screen above it */
	CHECK(blended(SXBlendOverlay, 0.25, 0.75, 0.5, 0.5, 0.5, 0.5, 64, 191, 128));
	CHECK(blended(SXBlendHardLight, 0.5, 0.5, 0.5, 0.25, 0.75, 0.5, 64, 191, 128));
	CHECK(blended(SXBlendColorDodge, 0.5, 0, 0.25, 0.5, 0.5, 1, 255, 0, 255));
	CHECK(blended(SXBlendColorBurn, 0.5, 1, 0.75, 0.5, 0, 0.5, 0, 255, 128));
	/* soft light over 0.25 by 0.75: 0.25 + 0.5 * (D(0.25) - 0.25), D(0.25) = 0.25 * (4 - 12 * 0.25 + ...) */
	CHECK(blended(SXBlendSoftLight, 0.25, 0.25, 0.25, 0.5, 0.5, 0.5, 64, 64, 64));
	/* the backdrop's luminosity (a grey of 0.5) given red's hue and saturation: (1, 2/7, 2/7) */
	CHECK(blended(SXBlendColor, 0.5, 0.5, 0.5, 1, 0, 0, 255, 73, 73));
	CHECK(blended(SXBlendLuminosity, 1, 0, 0, 0.5, 0.5, 0.5, 255, 73, 73));
	/* a grey's hue and saturation: none, the backdrop's luminosity kept */
	CHECK(blended(SXBlendHue, 0.5, 0.5, 0.5, 1, 0, 0, 128, 128, 128));
	CHECK(blended(SXBlendSaturation, 1, 0, 0, 0.5, 0.5, 0.5, 77, 77, 77));
}

static void testStrokes(void)
{
	Page page;
	SXPaint black = SXSolidPaint(0, 0, 0);
	SXStrokeStyle style = { 2, SXCapButt, SXJoinMiter, 4, NULL, 0, 0 };
	SXPath line;

	/* a pen of width 2 under a matrix four times taller: 8 pixels high */
	openPage(&page, SIDE, 2 * SIDE);
	SXInitPath(&line);
	SXPathMoveTo(&line, 2, 5);
	SXPathLineTo(&line, 18, 5);
	page.device->ops->strokePath(page.device, &line, (SXMatrix){ 1, 0, 0, 4, 0, 0 }, &style, &black);
	CHECK(pixelIs(&page, 10, 16, 0, 0, 0));
	CHECK(pixelIs(&page, 10, 23, 0, 0, 0));
	CHECK(pixelIs(&page, 10, 15, 255, 255, 255));
	CHECK(pixelIs(&page, 10, 24, 255, 255, 255));
	CHECK(pixelIs(&page, 1, 20, 255, 255, 255));
	/* width 0: a hairline, one pixel whatever the matrix */
	style.width = 0;
	SXFreePath(&line);
	SXInitPath(&line);
	SXPathMoveTo(&line, 2, 30.5);
	SXPathLineTo(&line, 18, 30.5);
	page.device->ops->strokePath(page.device, &line, SXIdentityMatrix, &style, &black);
	CHECK(pixelIs(&page, 10, 30, 0, 0, 0));
	CHECK(pixelIs(&page, 10, 29, 255, 255, 255));
	CHECK(pixelIs(&page, 10, 31, 255, 255, 255));
	SXFreePath(&line);
	CHECK(closePage(&page));
}

static void testPaints(void)
{
	Page page;
	SXGradient ramp = { 0 };
	SXPaint paint = SXSolidPaint(0, 0, 0);
	SXImage tile = { 0 };

	/* a gradient from black at x 0 to white at x 20: grey in the middle */
	ramp.x2 = SIDE;
	ramp.stopCount = 2;
	ramp.stops[0] = (SXGradientStop){ 0, { 0, 0, 0, 1 } };
	ramp.stops[1] = (SXGradientStop){ 1, { 1, 1, 1, 1 } };
	openPage(&page, SIDE, SIDE);
	paint.kind = SXPaintGradient;
	paint.gradient = &ramp;
	fillRectangle(&page, 0, 0, SIDE, 5, &paint);
	CHECK(pixelIs(&page, 0, 2, 6, 6, 6));	/* the centre of pixel 0: 0.5 / 20 */
	CHECK(pixelIs(&page, 10, 2, 134, 134, 134));
	/* a pattern: a 2 x 2 checker tile over 2 x 2 page points, a point a pixel, sampled at its pixels' centres */
	CHECK(SXSetImagePixels(&tile, 2, 2));
	for (int i = 0; i < 4; i++) {
		unsigned char value = (i == 0 || i == 3) ? 0 : 255;

		tile.rgba[4 * i] = tile.rgba[4 * i + 1] = tile.rgba[4 * i + 2] = value;
		tile.rgba[4 * i + 3] = 255;
	}
	paint.kind = SXPaintPattern;
	paint.tile = &tile;
	paint.paintToPage = (SXMatrix){ 2, 0, 0, 2, 0, 0 };
	fillRectangle(&page, 0, 10, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 10, 0, 0, 0));
	CHECK(pixelIs(&page, 1, 10, 255, 255, 255));
	CHECK(pixelIs(&page, 0, 11, 255, 255, 255));
	CHECK(pixelIs(&page, 18, 12, 0, 0, 0));		/* tiles on */
	CHECK(pixelIs(&page, 19, 13, 0, 0, 0));
	/* the tile moved by one point: the checker the other way round, before its origin too */
	paint.paintToPage = (SXMatrix){ 2, 0, 0, 2, 1, 0 };
	fillRectangle(&page, 0, 15, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 16, 255, 255, 255));	/* black unmoved */
	CHECK(pixelIs(&page, 1, 16, 0, 0, 0));
	CHECK(pixelIs(&page, 2, 15, 0, 0, 0));
	SXClearImage(&tile);
	/* a gradient seen through a 4 x 4 point tile: the ramp squeezed into it, again on each tile */
	paint.tile = NULL;
	paint.gradient = &ramp;
	paint.gradientToTile = (SXMatrix){ 1.0 / SIDE, 0, 0, 1, 0, 0 };
	paint.paintToPage = (SXMatrix){ 4, 0, 0, 4, 0, 0 };
	fillRectangle(&page, 0, 0, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 1, 32, 32, 32));	/* 0.5 / 4 of the ramp */
	CHECK(pixelIs(&page, 3, 1, 223, 223, 223));	/* 3.5 / 4 */
	CHECK(pixelIs(&page, 4, 1, 32, 32, 32));	/* the next tile */
	/* moved by one point: the pixel before its origin from the tile before */
	paint.paintToPage = (SXMatrix){ 4, 0, 0, 4, 1, 0 };
	fillRectangle(&page, 0, 0, SIDE, 4, &paint);
	CHECK(pixelIs(&page, 0, 1, 223, 223, 223));
	CHECK(pixelIs(&page, 1, 1, 32, 32, 32));
	CHECK(closePage(&page));
}

static void testImages(void)
{
	Page page;
	SXImage pixels = { 0 }, *image = &pixels;
	SXMatrix turned = { 0, 10, -10, 0, 15, 5 };	/* a quarter turn: the image's x along the page's y */

	CHECK(SXSetImagePixels(image, 2, 1));
	image->rgba[0] = 255, image->rgba[3] = 255;
	image->rgba[6] = 255, image->rgba[7] = 255;
	openPage(&page, SIDE, SIDE);
	/* upright, 10 x 10: red on the left half, blue on the right */
	page.device->ops->drawImage(page.device, image, (SXMatrix){ 10, 0, 0, 10, 0, 0 }, 1, SXBlendNormal);
	CHECK(pixelIs(&page, 0, 5, 255, 0, 0));
	CHECK(pixelIs(&page, 9, 5, 0, 0, 255));
	CHECK(pixelIs(&page, 10, 5, 255, 255, 255));
	/* turned, onto [5, 15] x [5, 15]: red at the top, blue at the bottom */
	page.device->ops->drawImage(page.device, image, turned, 1, SXBlendNormal);
	CHECK(pixelIs(&page, 10, 6, 255, 0, 0));
	CHECK(pixelIs(&page, 10, 13, 0, 0, 255));
	CHECK(pixelIs(&page, 16, 10, 255, 255, 255));
	/* at half opacity onto white */
	page.device->ops->drawImage(page.device, image, (SXMatrix){ 4, 0, 0, 4, 16, 16 }, 0.5, SXBlendNormal);
	CHECK(pixelIs(&page, 16, 18, 255, 128, 128));
	SXClearImage(image);
	CHECK(closePage(&page));
}

/* ---- images decoded by the platform ---- */

/* a "picture" of one byte: 'P' a 2 x 1 picture of pixels (red, blue), 'V' a vector one, drawn green at any size */
static int decodeCalls, lastWidth, lastHeight;

static unsigned char *testDecode(void *data, const unsigned char *bytes, size_t size, int width, int height,
				 double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	unsigned char *rgba;

	(void)data;
	(void)maxPixels;
	decodeCalls++;
	lastWidth = width;
	lastHeight = height;
	if (size != 1 || (bytes[0] != 'P' && bytes[0] != 'V'))
		return NULL;
	if (bytes[0] == 'P') {
		static const unsigned char pixels[] = { 255, 0, 0, 255, 0, 0, 255, 255 };

		rgba = malloc(sizeof(pixels));
		memcpy(rgba, pixels, sizeof(pixels));
		*outWidth = 2, *outHeight = 1, *scalable = 0;
		return rgba;
	}
	rgba = malloc((size_t)width * (size_t)height * 4);
	for (int i = 0; i < width * height; i++) {
		rgba[4 * i] = 0, rgba[4 * i + 1] = 255, rgba[4 * i + 2] = 0, rgba[4 * i + 3] = 255;
	}
	*outWidth = width, *outHeight = height, *scalable = 1;
	return rgba;
}

static const SXPlatform decodingPlatform = { .decodeImage = testDecode };

static void testDecodedImages(void)
{
	static const unsigned char picture[] = "P", vector[] = "V", broken[] = "X";
	SXImage image;
	Page page;

	openPageWith(&page, SIDE, SIDE, &decodingPlatform);
	decodeCalls = 0;
	SXInitImage(&image, picture, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 10, 0, 0, 10, 0, 0 }, 1, SXBlendNormal);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 4, 0, 0, 4, 12, 12 }, 1, SXBlendNormal);
	CHECK(pixelIs(&page, 0, 5, 255, 0, 0));
	CHECK(pixelIs(&page, 9, 5, 0, 0, 255));
	CHECK(pixelIs(&page, 15, 13, 0, 0, 255));
	CHECK_INT(decodeCalls, 1);	/* pixels decoded once, kept in the image */
	SXClearImage(&image);
	/* a vector picture drawn at the size it comes to, again at another */
	decodeCalls = 0;
	SXInitImage(&image, vector, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 6, 0, 0, 3, 0, 15 }, 1, SXBlendNormal);
	CHECK_INT(lastWidth, 6);
	CHECK_INT(lastHeight, 3);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 6, 0, 0, 3, 7, 15 }, 1, SXBlendNormal);
	CHECK_INT(decodeCalls, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 2, 0, 0, 2, 16, 0 }, 1, SXBlendNormal);
	CHECK_INT(decodeCalls, 2);
	CHECK(pixelIs(&page, 3, 16, 0, 255, 0));
	CHECK(pixelIs(&page, 17, 1, 0, 255, 0));
	SXClearImage(&image);
	/* what the platform cannot decode is not drawn, and not asked for twice */
	decodeCalls = 0;
	SXInitImage(&image, broken, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 2, 0, 0, 2, 12, 2 }, 1, SXBlendNormal);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 2, 0, 0, 2, 12, 2 }, 1, SXBlendNormal);
	CHECK_INT(decodeCalls, 1);
	CHECK(pixelIs(&page, 12, 2, 255, 255, 255));
	SXClearImage(&image);
	/* a picture placed outside the page, or outside the clip, is not even decoded */
	decodeCalls = 0;
	SXInitImage(&image, picture, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 10, 0, 0, 10, SIDE + 5, 0 }, 1, SXBlendNormal);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 10, 0, 0, 10, 0, -30 }, 1, SXBlendNormal);
	clipRectangle(&page, 0, 0, 4, 4);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 4, 0, 0, 4, 10, 10 }, 1, SXBlendNormal);
	page.device->ops->popClip(page.device);
	CHECK_INT(decodeCalls, 0);
	SXClearImage(&image);
	CHECK(closePage(&page));
	/* drawn again at a size it was drawn at, and at another: the same pixels as the first time */
	openPageWith(&page, SIDE, SIDE, &decodingPlatform);
	decodeCalls = 0;
	SXInitImage(&image, picture, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 8, 0, 0, 4, 0, 0 }, 1, SXBlendNormal);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 8, 0, 0, 4, 0, 6 }, 1, SXBlendNormal);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 12, 0, 0, 4, 0, 12 }, 1, SXBlendNormal);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 8, 0, 0, 4, 12, 0 }, 1, SXBlendNormal);
	CHECK_INT(decodeCalls, 1);
	CHECK(pixelIs(&page, 3, 1, 255, 0, 0) && pixelIs(&page, 4, 1, 0, 0, 255));
	CHECK(pixelIs(&page, 3, 7, 255, 0, 0) && pixelIs(&page, 4, 7, 0, 0, 255));
	CHECK(pixelIs(&page, 5, 13, 255, 0, 0) && pixelIs(&page, 6, 13, 0, 0, 255));
	CHECK(pixelIs(&page, 15, 1, 255, 0, 0) && pixelIs(&page, 16, 1, 0, 0, 255));
	SXClearImage(&image);
	CHECK(closePage(&page));
	/* a picture scaled up and clipped: the part the clip lets through, as the whole would be there */
	openPageWith(&page, SIDE, SIDE, &decodingPlatform);
	SXInitImage(&image, picture, 1);
	clipRectangle(&page, 7, 0, 6, SIDE);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 20, 0, 0, 10, 0, 0 }, 1, SXBlendNormal);
	page.device->ops->popClip(page.device);
	CHECK(pixelIs(&page, 6, 5, 255, 255, 255));	/* left of the clip */
	CHECK(pixelIs(&page, 7, 5, 255, 0, 0));
	CHECK(pixelIs(&page, 9, 5, 255, 0, 0));		/* the red half ends at 10 */
	CHECK(pixelIs(&page, 10, 5, 0, 0, 255));
	CHECK(pixelIs(&page, 12, 5, 0, 0, 255));
	CHECK(pixelIs(&page, 13, 5, 255, 255, 255));	/* right of the clip */
	SXClearImage(&image);
	CHECK(closePage(&page));
	/* without a platform, encoded pictures are not drawn */
	openPage(&page, SIDE, SIDE);
	SXInitImage(&image, picture, 1);
	page.device->ops->drawImage(page.device, &image, (SXMatrix){ 10, 0, 0, 10, 0, 0 }, 1, SXBlendNormal);
	CHECK(pixelIs(&page, 0, 5, 255, 255, 255));
	SXClearImage(&image);
	CHECK(closePage(&page));
}

static void testSizes(void)
{
	unsigned char pixel[4];
	int w = 0, h = 0;

	CHECK(SXRasterSize(10, 5, 2, &w, &h));
	CHECK_INT(w, 20);
	CHECK_INT(h, 10);
	CHECK(SXRasterSize(10.0000001, 0.1, 1, &w, &h));	/* a hair over: that number; under one: one */
	CHECK_INT(w, 10);
	CHECK_INT(h, 1);
	CHECK(!SXRasterSize(0, 5, 1, &w, &h));
	CHECK(!SXRasterSize(1e9, 1e9, 1, &w, &h));
	CHECK(SXNewRasterDevice(pixel, 0, 1, 1, NULL) == NULL);
	CHECK(SXNewRasterDevice(pixel, 1, 1, 0, NULL) == NULL);
	CHECK(SXNewRasterDevice(NULL, 1, 1, 1, NULL) == NULL);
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
	RUN(testDecodedImages);
	RUN(testSizes);
	return testsDone();
}
