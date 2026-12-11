/*
 * test_raster.c -- images, gradients, transforms, color parsing and codecs (PNG, JPEG, JPEG XL)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <wraster.h>
#include <WINGs/WUtil.h>
#include <WINGs/WCompress.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "test.h"

static RColor rgb(int r, int g, int b)
{
	RColor c;

	c.red = (unsigned char)r;
	c.green = (unsigned char)g;
	c.blue = (unsigned char)b;
	c.alpha = 255;
	return c;
}

static int pixelIs(RImage *img, int x, int y, int r, int g, int b)
{
	RColor c;

	if (!RGetPixel(img, x, y, &c))
		return 0;
	return c.red == r && c.green == g && c.blue == b;
}

static void testCreate(void)
{
	RImage *img = RCreateImage(10, 5, 1), *clone, *sub;
	RColor red = rgb(255, 0, 0), c;

	CHECK(img != NULL);
	CHECK_INT(img->width, 10);
	CHECK(RImageHasAlpha(img));
	RClearImage(img, &red);
	CHECK(pixelIs(img, 9, 4, 255, 0, 0));
	clone = RCloneImage(img);
	CHECK(memcmp(clone->data, img->data, 10 * 5 * 4) == 0);
	sub = RGetSubImage(img, 8, 3, 10, 10);
	CHECK_INT(sub->width, 2);
	CHECK_INT(sub->height, 2);
	CHECK(!RGetPixel(img, 10, 0, &c));
	CHECK(RCreateImage(0, 10, 0) == NULL);
	RReleaseImage(sub);
	RReleaseImage(clone);
	RReleaseImage(img);
}

/* pixels taken by an image and given back, without a copy; a copy when the image is still held */
static void testAdoptedPixels(void)
{
	unsigned char *data = malloc(4 * 3 * 2), *back;
	RImage *img, *held;

	memset(data, 7, 4 * 3 * 2);
	img = RCreateImageWithData(4, 2, 0, data);
	CHECK(img != NULL);
	CHECK(img->data == data);
	CHECK(!RImageHasAlpha(img));
	CHECK(pixelIs(img, 3, 1, 7, 7, 7));
	back = RReleaseImageTakingData(img);
	CHECK(back == data);
	img = RCreateImageWithData(4, 2, 0, back);
	held = RRetainImage(img);
	back = RReleaseImageTakingData(img);
	CHECK(back != NULL && back != held->data);
	CHECK(back && memcmp(back, held->data, 4 * 3 * 2) == 0);
	RReleaseImage(held);
	free(back);
	CHECK(RCreateImageWithData(0, 2, 1, malloc(8)) == NULL);	/* the data freed (no leak under sanitizers) */
	CHECK(RReleaseImageTakingData(NULL) == NULL);
}

static void testGradients(void)
{
	RColor black = rgb(0, 0, 0), white = rgb(255, 255, 255), red = rgb(255, 0, 0);
	RColor *colors[4];
	RImage *h = RRenderGradient(256, 4, &black, &white, RHorizontalGradient);
	RImage *v = RRenderGradient(3, 100, &red, &black, RVerticalGradient);
	RImage *d = RRenderGradient(50, 50, &black, &white, RDiagonalGradient);
	RImage *m;
	RColor c;

	/* wrlib steps (255 << 16) / 256 per pixel */
	CHECK(pixelIs(h, 0, 0, 0, 0, 0));
	CHECK(pixelIs(h, 128, 2, 127, 127, 127));
	CHECK(pixelIs(h, 255, 3, 254, 254, 254));
	CHECK(pixelIs(v, 2, 0, 255, 0, 0));
	RGetPixel(v, 0, 99, &c);
	CHECK(c.red <= 3);
	CHECK(pixelIs(d, 0, 0, 0, 0, 0));
	RGetPixel(d, 49, 49, &c);
	CHECK(c.red > 240);
	RGetPixel(d, 49, 0, &c);
	CHECK(c.red > 100 && c.red < 160);

	colors[0] = &red;
	colors[1] = &white;
	colors[2] = &black;
	colors[3] = NULL;
	m = RRenderMultiGradient(101, 10, colors, RHorizontalGradient);
	CHECK(pixelIs(m, 0, 0, 255, 0, 0));
	RGetPixel(m, 50, 0, &c);
	CHECK(c.red > 245 && c.green > 245);
	CHECK(pixelIs(m, 100, 9, 0, 0, 0));
	RReleaseImage(m);
	RReleaseImage(h);
	RReleaseImage(v);
	RReleaseImage(d);
}

static void testTransforms(void)
{
	RImage *img = RCreateImage(4, 2, 0), *r, *s, *f, *t;
	RColor red = rgb(255, 0, 0), blue = rgb(0, 0, 255);

	RClearImage(img, &blue);
	RPutPixel(img, 0, 0, &red);

	r = RRotateImage(img, 90);
	CHECK_INT(r->width, 2);
	CHECK_INT(r->height, 4);
	CHECK(pixelIs(r, 0, 3, 255, 0, 0));	/* counter-clockwise */
	RReleaseImage(r);
	r = RRotateImage(img, 180);
	CHECK(pixelIs(r, 3, 1, 255, 0, 0));
	RReleaseImage(r);
	r = RRotateImage(img, 45);
	CHECK(r->width >= 4 && r->height >= 4);
	RReleaseImage(r);

	f = RFlipImage(img, RHorizontalFlip);
	CHECK(pixelIs(f, 3, 0, 255, 0, 0));
	RReleaseImage(f);
	f = RFlipImage(img, RVerticalFlip);
	CHECK(pixelIs(f, 0, 1, 255, 0, 0));
	RReleaseImage(f);

	s = RScaleImage(img, 8, 4);
	CHECK(pixelIs(s, 1, 1, 255, 0, 0));
	CHECK(pixelIs(s, 2, 0, 0, 0, 255));
	RReleaseImage(s);
	s = RSmoothScaleImage(img, 2, 1);
	{
		RColor c;

		RGetPixel(s, 0, 0, &c);
		/* 1 red of 4 pixels averaged */
		CHECK(c.red > 50 && c.red < 80);
	}
	RReleaseImage(s);

	t = RMakeTiledImage(img, 10, 5);
	CHECK(pixelIs(t, 8, 4, 255, 0, 0));
	RReleaseImage(t);
	t = RMakeCenteredImage(img, 8, 6, &red);
	CHECK(pixelIs(t, 2, 2, 255, 0, 0));
	CHECK(pixelIs(t, 3, 2, 0, 0, 255));
	CHECK(pixelIs(t, 0, 0, 255, 0, 0));	/* border color */
	RReleaseImage(t);
	RReleaseImage(img);
}

static void testCompositing(void)
{
	RImage *dst = RCreateImage(2, 1, 0), *src = RCreateImage(2, 1, 1);
	RColor white = rgb(255, 255, 255), half = rgb(0, 0, 0);

	RClearImage(dst, &white);
	half.alpha = 128;
	RClearImage(src, &half);
	RCombineImages(dst, src);
	CHECK(pixelIs(dst, 0, 0, 127, 127, 127));
	RCombineImageWithColor(src, &white);
	CHECK(pixelIs(src, 1, 0, 127, 127, 127));
	RReleaseImage(dst);
	RReleaseImage(src);
}

static void testColors(void)
{
	RColor c, back;
	RHSVColor hsv;

	CHECK(RParseColor("#ff8000", &c) && c.red == 255 && c.green == 128 && c.blue == 0);
	CHECK(RParseColor("#f80", &c) && c.red == 255 && c.green == 136 && c.blue == 0);
	CHECK(RParseColor("rgb:ff/00/7f", &c) && c.red == 255 && c.blue == 127);
	CHECK(RParseColor("gray80", &c) && c.red == 204);
	CHECK(RParseColor("Dark Slate Blue", &c) && c.red == 72 && c.green == 61 && c.blue == 139);
	CHECK(RParseColor("white", &c) && c.red == 255);
	CHECK(!RParseColor("notacolor", &c));
	CHECK(!RParseColor("#12345", &c));

	c = rgb(200, 100, 50);
	RRGBtoHSV(&c, &hsv);
	CHECK_INT(hsv.hue, 20);
	RHSVtoRGB(&hsv, &back);
	CHECK(abs(back.red - 200) <= 2 && abs(back.green - 100) <= 2 && abs(back.blue - 50) <= 2);
}

static char *XPM_DATA[] = {
	"4 2 3 1",
	"  c None",
	". c #ff0000",
	"x c dark slate blue",
	" .x.",
	"x.  "
};

static void testXPM(void)
{
	RImage *img = RCreateImageFromXPMData(XPM_DATA);
	RColor c;

	CHECK(img != NULL);
	if (!img)
		return;
	CHECK(RGetPixel(img, 0, 0, &c) && c.alpha == 0);
	CHECK(pixelIs(img, 1, 0, 255, 0, 0));
	CHECK(pixelIs(img, 2, 0, 72, 61, 139));
	RReleaseImage(img);
}

static void testCodecs(void)
{
	RImage *img = RRenderGradient(37, 23, &(RColor){ 10, 20, 30, 255 }, &(RColor){ 200, 100, 0, 255 },
				      RDiagonalGradient);
	RImage *alpha = RCreateImage(5, 5, 1), *back;
	char path[256];
	RColor see = { 1, 2, 3, 77 };
	const char *formats[] = { "PNG", "PPM", "XPM" };
	int i;

	RClearImage(alpha, &see);
	for (i = 0; i < 3; i++) {
		snprintf(path, sizeof(path), "/tmp/wings-raster-%ld.%s", (long)getpid(), formats[i]);
		CHECK(RSaveImage(img, path, formats[i]));
		CHECK_STR(RGetImageFileFormat(path), formats[i]);
		back = RLoadImage(path, 0);
		CHECK(back != NULL);
		if (back) {
			int x, y, same = 1;

			for (y = 0; y < img->height; y++)
				for (x = 0; x < img->width; x++) {
					RColor a, b;

					RGetPixel(img, x, y, &a);
					RGetPixel(back, x, y, &b);
					if (a.red != b.red || a.green != b.green || a.blue != b.blue)
						same = 0;
				}
			CHECK(same);
			RReleaseImage(back);
		}
		unlink(path);
	}

	/* alpha survives PNG */
	snprintf(path, sizeof(path), "/tmp/wings-raster-%ld-a.png", (long)getpid());
	CHECK(RSaveImage(alpha, path, "PNG"));
	back = RLoadImage(path, 0);
	CHECK(back && RGetPixel(back, 4, 4, &see) && see.alpha == 77 && see.blue == 3);
	if (back)
		RReleaseImage(back);
	unlink(path);

	CHECK(RLoadImage("/nonexistent.png", 0) == NULL);
	CHECK_INT(RErrorCode, RERR_OPEN);
	RReleaseImage(alpha);
	RReleaseImage(img);
}

/* A 20x20 RGBA icon compressed by zlib (dynamic Huffman blocks, several
 * filter types): close_active.png of the AntiX-Red theme (GPL-3.0-or-later). */
static const unsigned char pngDynamic[] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
	0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x14, 0x08, 0x06, 0x00, 0x00, 0x00, 0x8d, 0x89, 0x1d,
	0x0d, 0x00, 0x00, 0x02, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0xad, 0x95, 0xbf, 0x4e, 0xb3,
	0x60, 0x14, 0xc6, 0x7f, 0x7c, 0x10, 0xad, 0x37, 0xd0, 0xa1, 0xd5, 0xa5, 0x37, 0x00, 0x6b, 0x6f,
	0x40, 0x16, 0x2f, 0x80, 0xa1, 0x43, 0x37, 0x17, 0x77, 0x8d, 0x3a, 0x74, 0x32, 0x0d, 0x01, 0x97,
	0x26, 0x1a, 0x9b, 0x90, 0x38, 0x74, 0xe8, 0x05, 0xb0, 0xd0, 0x1b, 0x70, 0x2d, 0xab, 0x0a, 0x68,
	0xac, 0x4d, 0x4c, 0x37, 0x57, 0xa0, 0xef, 0x37, 0x81, 0xfc, 0xab, 0x93, 0x27, 0x79, 0x93, 0x97,
	0xe7, 0x3c, 0xe7, 0xe1, 0x9c, 0x87, 0x17, 0x90, 0x00, 0xc1, 0x1f, 0x86, 0x32, 0x9f, 0xcf, 0x77,
	0x26, 0x0d, 0xc3, 0xe0, 0xb7, 0x7c, 0xa3, 0xe0, 0x66, 0xb3, 0x41, 0x92, 0x24, 0x00, 0x84, 0xf8,
	0x69, 0x36, 0xc3, 0x64, 0x59, 0xe6, 0xeb, 0xeb, 0x0b, 0x21, 0x04, 0x92, 0x24, 0xe5, 0x9c, 0x5d,
	0x35, 0x4a, 0x9a, 0xa6, 0x79, 0xb2, 0x18, 0x19, 0x71, 0xbb, 0xdd, 0x92, 0xa6, 0x69, 0x8e, 0x15,
	0x85, 0x8a, 0x75, 0xd9, 0xb5, 0xb2, 0xdd, 0x6e, 0x7f, 0x1d, 0x41, 0x08, 0x91, 0x0b, 0x66, 0xd1,
	0xe9, 0x74, 0x00, 0x58, 0xaf, 0xd7, 0xf5, 0x91, 0xe3, 0x38, 0xae, 0x81, 0xe7, 0xe7, 0xe7, 0xf9,
	0x3e, 0x49, 0x12, 0x8a, 0x9c, 0x6e, 0xb7, 0x8b, 0x61, 0x18, 0x00, 0xcc, 0x66, 0x33, 0x3e, 0x3f,
	0x3f, 0x9b, 0x05, 0xb3, 0xf6, 0xaf, 0xae, 0xae, 0x4a, 0x3e, 0x15, 0x05, 0x0f, 0x0f, 0x0f, 0x19,
	0x0c, 0x06, 0xa5, 0xfc, 0xe3, 0xe3, 0x23, 0xab, 0xd5, 0x2a, 0xf7, 0x57, 0x49, 0x92, 0xa4, 0x74,
	0x87, 0xd1, 0x68, 0x94, 0x27, 0x33, 0x5f, 0x1c, 0xc7, 0x01, 0x60, 0x38, 0x1c, 0x96, 0xc4, 0x1c,
	0xc7, 0xe1, 0xed, 0xed, 0xad, 0xdc, 0x61, 0x55, 0x10, 0xe0, 0xfa, 0xfa, 0x1a, 0x49, 0x92, 0x08,
	0xc3, 0x90, 0x30, 0x0c, 0xe9, 0xf5, 0x7a, 0x00, 0x84, 0x61, 0x48, 0x14, 0x45, 0xf4, 0x7a, 0x3d,
	0xa6, 0xd3, 0x29, 0x51, 0x14, 0xd5, 0x6a, 0xa5, 0x8b, 0x8b, 0x8b, 0x9d, 0x07, 0x7b, 0x3c, 0x1e,
	0xf3, 0xf4, 0xf4, 0x54, 0xc2, 0xfa, 0xfd, 0x3e, 0xf7, 0xf7, 0xf7, 0xbc, 0xbf, 0xbf, 0x37, 0xd6,
	0x94, 0x3a, 0x2c, 0x9e, 0xb3, 0x2c, 0xbe, 0xbf, 0xbf, 0x6b, 0x45, 0x69, 0x9a, 0xd2, 0x34, 0x19,
	0xc0, 0xbf, 0x24, 0x49, 0xc8, 0x56, 0x1c, 0xc7, 0xf9, 0xde, 0xb2, 0x2c, 0x5c, 0xd7, 0x25, 0x8e,
	0x63, 0x74, 0x5d, 0x47, 0xd7, 0x75, 0xe2, 0x38, 0xc6, 0x75, 0x5d, 0xce, 0xce, 0xce, 0x38, 0x3a,
	0x3a, 0xa2, 0x58, 0x9b, 0x2d, 0xa5, 0x7a, 0xc6, 0x00, 0x26, 0x93, 0x09, 0x9e, 0xe7, 0x01, 0xa0,
	0xeb, 0x3a, 0xb7, 0xb7, 0xb7, 0x00, 0x9c, 0x9c, 0x9c, 0xb0, 0x58, 0x2c, 0xf0, 0x3c, 0x2f, 0xc7,
	0xab, 0x3e, 0x96, 0x0e, 0xb6, 0x10, 0x82, 0xbb, 0xbb, 0x3b, 0x7c, 0xdf, 0x47, 0x08, 0x81, 0xa6,
	0x69, 0x58, 0x96, 0xc5, 0xeb, 0xeb, 0x2b, 0x00, 0xb6, 0x6d, 0x73, 0x7c, 0x7c, 0xcc, 0x72, 0xb9,
	0xc4, 0xf7, 0x7d, 0x54, 0x55, 0xc5, 0xb6, 0x6d, 0xc2, 0x30, 0xfc, 0x79, 0x53, 0xaa, 0x5e, 0x9c,
	0x9e, 0x9e, 0xa2, 0xaa, 0x2a, 0x00, 0xa6, 0x69, 0xf2, 0xf2, 0xf2, 0x92, 0xe7, 0x9e, 0x9f, 0x9f,
	0x31, 0x4d, 0x13, 0x4d, 0xd3, 0x76, 0xfa, 0xa9, 0x54, 0xc7, 0x7d, 0x78, 0x78, 0xe0, 0xe6, 0xe6,
	0x06, 0x80, 0x20, 0x08, 0x6a, 0x76, 0x04, 0x41, 0x90, 0xe7, 0x2f, 0x2f, 0x2f, 0x6b, 0x0f, 0x47,
	0x51, 0x14, 0xa5, 0xf1, 0x4b, 0xf2, 0xf1, 0xf1, 0x81, 0x2c, 0xcb, 0x25, 0x72, 0xc6, 0x59, 0xad,
	0x56, 0x55, 0x91, 0xdc, 0x32, 0x65, 0x6f, 0x6f, 0xaf, 0xd6, 0x45, 0xab, 0xd5, 0x62, 0x7f, 0x7f,
	0xbf, 0x86, 0x37, 0xc5, 0xc1, 0xc1, 0x01, 0x45, 0x0d, 0xa5, 0xdd, 0x6e, 0x37, 0x92, 0x9a, 0xf0,
	0xa6, 0x68, 0xb5, 0x5a, 0x25, 0xae, 0xf4, 0xd7, 0xbf, 0x80, 0xff, 0x14, 0x70, 0x3f, 0x4e, 0xb5,
	0xc1, 0xee, 0x28, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};


/* 32x32, red lime / blue white quadrants: progressive 4:2:0 turned by Exif (6), baseline 4:4:4 with restarts */
static const unsigned char jpegProgressive[] = {
	0xff, 0xd8, 0xff, 0xe1, 0x00, 0x22, 0x45, 0x78, 0x69, 0x66, 0x00, 0x00, 0x4d, 0x4d, 0x00, 0x2a,
	0x00, 0x00, 0x00, 0x08, 0x00, 0x01, 0x01, 0x12, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, 0x00, 0x06,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
	0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x02, 0x01, 0x01,
	0x01, 0x01, 0x01, 0x02, 0x01, 0x01, 0x01, 0x02, 0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02,
	0x02, 0x02, 0x05, 0x04, 0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06,
	0x07, 0x09, 0x08, 0x06, 0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08, 0x09, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x06, 0x08, 0x0b, 0x0c, 0x0b, 0x0a, 0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xdb, 0x00,
	0x43, 0x01, 0x02, 0x02, 0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0a, 0x07, 0x06, 0x07,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0xff, 0xc2, 0x00, 0x11, 0x08, 0x00, 0x20, 0x00, 0x20, 0x03, 0x01, 0x22, 0x00, 0x02,
	0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00, 0x17, 0x00, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x09, 0xff, 0xc4,
	0x00, 0x17, 0x01, 0x00, 0x03, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x07, 0x08, 0x09, 0x06, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x10,
	0x03, 0x10, 0x00, 0x00, 0x01, 0xc5, 0xc0, 0xa5, 0xfe, 0xa5, 0x00, 0xb6, 0x15, 0xc1, 0xa2, 0xd3,
	0x35, 0x9d, 0xc4, 0x08, 0x0e, 0xab, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0xff, 0xda, 0x00, 0x08,
	0x01, 0x01, 0x00, 0x01, 0x05, 0x02, 0x07, 0xff, 0xc4, 0x00, 0x14, 0x11, 0x01, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0xff, 0xda, 0x00,
	0x08, 0x01, 0x03, 0x01, 0x01, 0x3f, 0x01, 0x1f, 0xff, 0xc4, 0x00, 0x14, 0x11, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0xff, 0xda,
	0x00, 0x08, 0x01, 0x02, 0x01, 0x01, 0x3f, 0x01, 0x1f, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0xff,
	0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x06, 0x3f, 0x02, 0x07, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40,
	0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x01, 0x3f, 0x21, 0x07, 0xff, 0xda, 0x00, 0x0c, 0x03,
	0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0xff, 0xc4, 0x00, 0x14,
	0x11, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x20, 0xff, 0xda, 0x00, 0x08, 0x01, 0x03, 0x01, 0x01, 0x3f, 0x10, 0x1f, 0xff, 0xc4, 0x00,
	0x14, 0x11, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x20, 0xff, 0xda, 0x00, 0x08, 0x01, 0x02, 0x01, 0x01, 0x3f, 0x10, 0x1f, 0xff, 0xc4,
	0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x40, 0xff, 0xda, 0x00, 0x08, 0x01, 0x01, 0x00, 0x01, 0x3f, 0x10, 0x07, 0xff,
	0xd9,
};

static const unsigned char jpegBaseline[] = {
	0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
	0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x02,
	0x01, 0x01, 0x01, 0x02, 0x02, 0x02, 0x02, 0x02, 0x04, 0x03, 0x02, 0x02, 0x02, 0x02, 0x05, 0x04,
	0x04, 0x03, 0x04, 0x06, 0x05, 0x06, 0x06, 0x06, 0x05, 0x06, 0x06, 0x06, 0x07, 0x09, 0x08, 0x06,
	0x07, 0x09, 0x07, 0x06, 0x06, 0x08, 0x0b, 0x08, 0x09, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x06, 0x08,
	0x0b, 0x0c, 0x0b, 0x0a, 0x0c, 0x09, 0x0a, 0x0a, 0x0a, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x02, 0x02,
	0x02, 0x02, 0x02, 0x02, 0x05, 0x03, 0x03, 0x05, 0x0a, 0x07, 0x06, 0x07, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a,
	0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0xff, 0xc0,
	0x00, 0x11, 0x08, 0x00, 0x20, 0x00, 0x20, 0x03, 0x01, 0x11, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
	0x01, 0xff, 0xc4, 0x00, 0x16, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x07, 0x08, 0xff, 0xc4, 0x00, 0x14, 0x10, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff,
	0xc4, 0x00, 0x17, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x07, 0x08, 0xff, 0xc4, 0x00, 0x14, 0x11, 0x01, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xdd,
	0x00, 0x04, 0x00, 0x01, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00,
	0x3f, 0x00, 0xc5, 0xee, 0x53, 0x3f, 0x8f, 0xff, 0xd0, 0xc5, 0xee, 0x53, 0x3f, 0x8f, 0xff, 0xd1,
	0xac, 0x0a, 0xf0, 0xa6, 0xff, 0xd2, 0xac, 0x0a, 0xf0, 0xa6, 0xff, 0xd3, 0xc5, 0xee, 0x53, 0x3f,
	0x8f, 0xff, 0xd4, 0xc5, 0xee, 0x53, 0x3f, 0x8f, 0xff, 0xd5, 0xac, 0x0a, 0xf0, 0xa6, 0xff, 0xd6,
	0xac, 0x0a, 0xf0, 0xa6, 0xff, 0xd7, 0x1c, 0xcf, 0xe3, 0x2b, 0x7f, 0xff, 0xd0, 0x1c, 0xcf, 0xe3,
	0x2b, 0x7f, 0xff, 0xd1, 0x7f, 0x12, 0x7f, 0xff, 0xd2, 0x7f, 0x12, 0x7f, 0xff, 0xd3, 0x1c, 0xcf,
	0xe3, 0x2b, 0x7f, 0xff, 0xd4, 0x1c, 0xcf, 0xe3, 0x2b, 0x7f, 0xff, 0xd5, 0x7f, 0x12, 0x7f, 0xff,
	0xd6, 0x7f, 0x12, 0x7f, 0xff, 0xd9,
};

static int near(RImage *img, int x, int y, int r, int g, int b)
{
	RColor c;

	return RGetPixel(img, x, y, &c) && abs(c.red - r) <= 6 && abs(c.green - g) <= 6 && abs(c.blue - b) <= 6;
}

static void testJPEG(void)
{
	char path[] = "/tmp/wingsjpegXXXXXX";
	int fd = mkstemp(path);
	RImage *p, *b;

	CHECK(fd >= 0);
	CHECK(write(fd, jpegProgressive, sizeof(jpegProgressive)) == (ssize_t)sizeof(jpegProgressive));
	close(fd);
	CHECK(RGetImageFileFormat(path) != NULL && strcmp(RGetImageFileFormat(path), "JPEG") == 0);
	p = RLoadImage(path, 0);
	unlink(path);
	CHECK(p != NULL && p->width == 32 && p->height == 32);
	if (p) {
		/* turned a quarter clockwise: blue red over white lime */
		CHECK(near(p, 8, 8, 0, 0, 255));
		CHECK(near(p, 24, 8, 255, 0, 0));
		CHECK(near(p, 8, 24, 255, 255, 255));
		CHECK(near(p, 24, 24, 0, 255, 0));
		RReleaseImage(p);
	}
	fd = mkstemp(strcpy(path, "/tmp/wingsjpegXXXXXX"));
	CHECK(fd >= 0);
	CHECK(write(fd, jpegBaseline, sizeof(jpegBaseline)) == (ssize_t)sizeof(jpegBaseline));
	close(fd);
	b = RLoadImage(path, 0);
	unlink(path);
	CHECK(b != NULL);
	if (b) {
		CHECK(near(b, 8, 8, 255, 0, 0));
		CHECK(near(b, 24, 8, 0, 255, 0));
		CHECK(near(b, 8, 24, 0, 0, 255));
		CHECK(near(b, 24, 24, 255, 255, 255));
		RReleaseImage(b);
	}
	/* cut short and spoiled: nothing, or an image, never a crash */
	{
		unsigned char bad[sizeof(jpegProgressive)];
		size_t n;

		for (n = 0; n < sizeof(bad); n += 7) {
			FILE *f;

			memcpy(bad, jpegProgressive, sizeof(bad));
			bad[n] ^= 0x5a;
			fd = mkstemp(strcpy(path, "/tmp/wingsjpegXXXXXX"));
			f = fdopen(fd, "wb");
			fwrite(bad, 1, n + 1, f);
			fclose(f);
			p = RLoadImage(path, 0);
			if (p)
				RReleaseImage(p);
			unlink(path);
		}
	}
}

/* 24x16 RGBA, lossless (cjxl -d 0 -e 7) */
static const unsigned char jxlAlpha[] = {
	0xff, 0x0a, 0x03, 0xc1, 0x4a, 0x08, 0x00, 0x10, 0x00, 0x5c, 0x01, 0x4b,
	0x28, 0xb1, 0x71, 0x31, 0xb3, 0x1e, 0xae, 0x0a, 0x0a, 0x0a, 0x4a, 0x8a,
	0x02, 0x22, 0x6c, 0x08, 0x63, 0xf0, 0x16, 0xc6, 0x18, 0x88, 0xc1, 0x4b,
	0x37, 0xe8, 0x7f, 0x43, 0x0a, 0x17, 0x02, 0x01, 0x01, 0x84, 0x00, 0x03,
	0xa8, 0x96, 0xaa, 0xaa, 0x11, 0xa5, 0xea, 0x4a, 0x14, 0x85, 0xf3, 0x4a,
	0x14, 0x05, 0x9d, 0x54, 0xfc, 0x24, 0x49, 0x02, 0xf0, 0x99, 0x24, 0x49,
	0xd2, 0x03, 0x0f, 0x24, 0x06, 0x48, 0xd2, 0x5c, 0x93, 0x24, 0x49, 0x92,
	0x24, 0x62, 0x6b, 0x80, 0xd2, 0x6a, 0xa5, 0x4e, 0x5f, 0xda, 0x57, 0xcd,
	0x2f, 0x01,
};

/* 40x40 gray, four discs: patches of a reference frame (cjxl -d 0 -e 9 --patches=1) */
static const unsigned char jxlPatches[] = {
	0xff, 0x0a, 0x49, 0x40, 0x50, 0xdc, 0x08, 0x0c, 0x88, 0x02, 0x09, 0x07,
	0x00, 0xc4, 0x00, 0x4b, 0x18, 0x8b, 0x0d, 0xc2, 0x09, 0xaa, 0x83, 0x65,
	0xbd, 0xa0, 0x5e, 0x00, 0x0a, 0x80, 0xbf, 0xff, 0xb5, 0x5f, 0xf2, 0xb3,
	0x7c, 0x8e, 0x07, 0xd6, 0xe5, 0x08, 0x5a, 0xd6, 0x1c, 0x56, 0xd0, 0xa4,
	0x80, 0x1e, 0x03, 0x2c, 0x19, 0x10, 0x47, 0x81, 0x43, 0x52, 0x38, 0xc2,
	0x91, 0x2e, 0x47, 0x00, 0x58, 0x00, 0x10, 0x00, 0x7c, 0x00, 0x12, 0x8a,
	0x70, 0x4e, 0x79, 0x73, 0x86, 0xc7, 0xc3, 0x63, 0x88, 0x90, 0x42, 0x1d,
	0x11, 0xd2, 0x12, 0xc6, 0x62, 0x05, 0x60, 0x97, 0xfe, 0x9f, 0x40, 0xa2,
	0x00, 0x00, 0x34, 0x2c, 0x7f,
};

static RImage *loadBytes(const unsigned char *data, size_t size)
{
	char path[] = "/tmp/wingsjxlXXXXXX";
	int fd = mkstemp(path);
	RImage *img;

	CHECK(fd >= 0);
	CHECK(write(fd, data, size) == (ssize_t)size);
	close(fd);
	img = RLoadImage(path, 0);
	unlink(path);
	return img;
}

/* of the pixels djxl gives: the decoder is exact */
static unsigned pixelsHash(const RImage *img)
{
	size_t i, n = (size_t)img->width * (size_t)img->height * (img->format == RRGBAFormat ? 4 : 3);
	unsigned h = 2166136261u;

	for (i = 0; i < n; i++)
		h = (h ^ img->data[i]) * 16777619u;
	return h;
}

/* a whole file, malloc'ed; NULL when it cannot be read */
static unsigned char *readWhole(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *bytes = NULL;
	long n;

	if (f && fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0
	    && (bytes = malloc((size_t)n)) != NULL) {
		if (fread(bytes, 1, (size_t)n, f) == (size_t)n) {
			*size = (size_t)n;
		} else {
			free(bytes);
			bytes = NULL;
		}
	}
	if (f)
		fclose(f);
	return bytes;
}

/* the largest difference of two pictures of one size in a channel, the colour under a transparent pixel left out */
static int pictureDifference(const RImage *a, const RImage *b)
{
	int ca = a->format == RRGBAFormat ? 4 : 3, cb = b->format == RRGBAFormat ? 4 : 3, worst = 0;

	for (int i = 0; i < a->width * a->height; i++) {
		int alphaA = ca == 4 ? a->data[i * ca + 3] : 255, alphaB = cb == 4 ? b->data[i * cb + 3] : 255;

		worst = abs(alphaA - alphaB) > worst ? abs(alphaA - alphaB) : worst;
		if (alphaA == 0)
			continue;
		for (int c = 0; c < 3; c++) {
			int d = abs(a->data[i * ca + c] - b->data[i * cb + c]);

			if (d > worst)
				worst = d;
		}
	}
	return worst;
}

/*
 * The pictures of a folder of tests/data, each decoded natively against a
 * PNG of another decoder's decoding of it, within tolerance levels a
 * channel: from the file and from memory alike, its format told, its size
 * read from its header. A file cut short gives nothing, or a picture,
 * without harm.
 */
static void checkPictures(const char *folder, const char *extension, const char *format,
			  const char *const *names, size_t count, int tolerance)
{
	char path[256];

	for (size_t k = 0; k < count; k++) {
		RImage *picture, *reference, *fromMemory;
		unsigned char *bytes;
		size_t size = 0;
		int w = 0, h = 0;

		snprintf(path, sizeof(path), "tests/data/%s/%s.%s", folder, names[k], extension);
		picture = RLoadImage(path, 0);
		snprintf(path, sizeof(path), "tests/data/%s/%s.png", folder, names[k]);
		reference = RLoadImage(path, 0);
		CHECK(picture != NULL && reference != NULL);
		if (picture == NULL || reference == NULL) {
			fprintf(stderr, "  %s/%s\n", folder, names[k]);
			if (picture)
				RReleaseImage(picture);
			if (reference)
				RReleaseImage(reference);
			continue;
		}
		CHECK_INT(picture->width, reference->width);
		CHECK_INT(picture->height, reference->height);
		if (picture->width == reference->width && picture->height == reference->height
		    && pictureDifference(picture, reference) > tolerance) {
			CHECK(0);
			fprintf(stderr, "  %s/%s differs by %d\n", folder, names[k], pictureDifference(picture, reference));
		}
		snprintf(path, sizeof(path), "tests/data/%s/%s.%s", folder, names[k], extension);
		bytes = readWhole(path, &size);
		CHECK(bytes != NULL);
		if (bytes) {
			CHECK_STR(RGetImageDataFormat(bytes, size), format);
			CHECK(RGetImageDataSize(bytes, size, &w, &h));
			CHECK_INT(w, reference->width);
			CHECK_INT(h, reference->height);
			fromMemory = RDecodeImageData(bytes, size);
			CHECK(fromMemory != NULL);
			if (fromMemory)
				CHECK_INT(pictureDifference(fromMemory, picture), 0);
			RReleaseImage(fromMemory);
			fromMemory = RDecodeImageData(bytes, size / 2);
			RReleaseImage(fromMemory);
			free(bytes);
		}
		RReleaseImage(picture);
		RReleaseImage(reference);
	}
}

/*
 * WebP decoded natively (webp.c): lossy (segments, partitions, the simple
 * filter, fine quantizers), lossless (with alpha, with a palette), lossy
 * with an ALPH chunk, an animation's first frame; each against libwebp's
 * decoding of it (tests/data/webp), within one level of the RGB
 * conversion's rounding
 */
static void testWebP(void)
{
	static const char *const names[] = { "lossy", "simple", "fine", "lossless", "palette", "alpha", "anim" };

	checkPictures("webp", "webp", "WEBP", names, sizeof(names) / sizeof(names[0]), 1);
}

/* GIF decoded natively (gif.c): plain, interlaced, transparent, an animation's first frame, a frame smaller than
 * its screen; exactly as ImageMagick decodes them (tests/data/gif) */
static void testGIF(void)
{
	static const char *const names[] = { "plain", "interlaced", "transparent", "anim", "offset" };

	checkPictures("gif", "gif", "GIF", names, sizeof(names) / sizeof(names[0]), 0);
}

/* BMP decoded natively (bmp.c): 1, 4, 8 bits by a color table, RLE4 and RLE8, 5-6-5 bitfields (within one level of
 * the scaling of five and six bits), 24 bits, 32 with alpha, OS/2's core header (tests/data/bmp) */
static void testBMP(void)
{
	static const char *const names[] = { "1bit", "4bit", "rle4", "8bit", "rle8", "565", "24bit", "32alpha", "os2" };

	checkPictures("bmp", "bmp", "BMP", names, sizeof(names) / sizeof(names[0]), 1);
}

/* TIFF decoded natively (tiff.c): the compressions, the predictor, both byte orders, tiles, planes, palette,
 * bilevel, 16 bits, alpha both ways, CMYK (within one level of its conversion) (tests/data/tiff) */
static void testTIFF(void)
{
	static const char *const names[] = { "none", "packbits", "deflate", "lzw", "bigendian", "tiled", "planar",
		"palette4", "bilevel", "gray16", "rgb16", "alpha", "associated", "cmyk" };

	checkPictures("tiff", "tif", "TIFF", names, sizeof(names) / sizeof(names[0]), 1);
}

static void testJXL(void)
{
	const unsigned char *const data[] = { jxlAlpha, jxlPatches };
	const size_t size[] = { sizeof(jxlAlpha), sizeof(jxlPatches) };
	const char *path = getenv("PATH");
	char *saved = path ? strdup(path) : NULL;
	RImage *img;
	int k;

	/* no djxl, no ImageMagick: libwings alone */
	setenv("PATH", "/nonexistent", 1);
	img = loadBytes(jxlAlpha, sizeof(jxlAlpha));
	CHECK(img != NULL && img->width == 24 && img->height == 16 && img->format == RRGBAFormat);
	if (img) {
		CHECK(pixelsHash(img) == 0xd3ecfc45u);
		RReleaseImage(img);
	}
	img = loadBytes(jxlPatches, sizeof(jxlPatches));
	CHECK(img != NULL && img->width == 40 && img->height == 40);
	if (img) {
		CHECK(pixelsHash(img) == 0x0bb36fd5u);
		RReleaseImage(img);
	}
	/* cut short and spoiled: nothing, or an image, never a crash */
	for (k = 0; k < 2; k++) {
		unsigned char bad[256];
		size_t n;

		for (n = 2; n < size[k]; n++) {
			memcpy(bad, data[k], size[k]);
			img = loadBytes(bad, n);
			if (img)
				RReleaseImage(img);
			bad[n] ^= 0x5a;
			img = loadBytes(bad, size[k]);
			if (img)
				RReleaseImage(img);
		}
	}
	if (saved)
		setenv("PATH", saved, 1);
	free(saved);
}

static void testPNGDecoder(void)
{
	RImage *img = RCreateImageFromPNGData(pngDynamic, sizeof(pngDynamic));

	CHECK(img != NULL);
	if (img) {
		CHECK_INT(img->width, 20);
		CHECK_INT(img->height, 20);
		RReleaseImage(img);
	}
	/* corrupted CRC */
	{
		unsigned char bad[sizeof(pngDynamic)];

		memcpy(bad, pngDynamic, sizeof(bad));
		bad[40] ^= 0xff;
		CHECK(RCreateImageFromPNGData(bad, sizeof(bad)) == NULL);
	}
}

/*
 * A <use> of a <symbol>: the symbol's viewBox fitted to the use's size,
 * its own fill (rgb(), opaque without an alpha) over the use's; rgb() with
 * an alpha half covering
 */
static void testSVGSymbol(void)
{
	static const char svg[] =
		"<svg xmlns='http://www.w3.org/2000/svg' width='8' height='4'>"
		"<defs><symbol id='s' viewBox='0 0 1 1' fill='rgb(0, 0, 255)'><rect width='1' height='1'/></symbol></defs>"
		"<use href='#s' width='4' height='4'/>"
		"<rect x='4' width='4' height='4' fill='rgb(255 0 0 / 50%)'/></svg>";
	RImage *img = RRenderSVG(svg, sizeof(svg) - 1, 8, 4);
	int ch;

	CHECK(img != NULL);
	if (img == NULL)
		return;
	ch = img->format == RRGBAFormat ? 4 : 3;
	/* the symbol over the whole 4 by 4 of the use, opaque blue */
	CHECK_INT(img->data[(3 * 8 + 3) * ch + 2], 255);
	CHECK_INT(img->data[(3 * 8 + 3) * ch], 0);
	if (ch == 4) {
		CHECK_INT(img->data[(3 * 8 + 3) * ch + 3], 255);
		CHECK(img->data[(1 * 8 + 6) * ch + 3] > 100 && img->data[(1 * 8 + 6) * ch + 3] < 160);
	}
	RReleaseImage(img);
}

/*
 * The style sheet "current-color-scheme" of the icon themes made for KDE:
 * the colors given take the place of the file's (the ink of the text the
 * icon is drawn beside), the classes not given keep the file's, and
 * without colors the file is drawn as it is.
 */
static void testIconColorScheme(void)
{
	static const char svg[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 2 1'>"
		"<style id='current-color-scheme' type='text/css'>"
		".ColorScheme-Text { color:#dedede; } .ColorScheme-NegativeText { color:#da4453; }</style>"
		"<rect class='ColorScheme-Text' x='0' y='0' width='1' height='1' style='fill:currentColor'/>"
		"<rect class='ColorScheme-NegativeText' x='1' y='0' width='1' height='1' fill='currentColor'/>"
		"</svg>";
	RIconColors colors;
	RImage *img;

	memset(&colors, 0, sizeof(colors));
	colors.text = (RColor){ 0x2e, 0x2e, 0x32, 255 };
	img = RRenderSVGWithColors(svg, sizeof(svg) - 1, 2, 1, &colors);
	CHECK(img != NULL);
	if (img) {
		CHECK_INT(img->data[0], 0x2e);	/* the ink of the text given */
		CHECK_INT(img->data[2], 0x32);
		CHECK_INT(img->data[4], 0xda);	/* a class not given: the file's */
		RReleaseImage(img);
	}
	img = RRenderSVG(svg, sizeof(svg) - 1, 2, 1);
	CHECK(img != NULL);
	if (img) {
		CHECK_INT(img->data[0], 0xde);	/* no colors: the file's */
		RReleaseImage(img);
	}
}

/*
 * In the ink of the text: an icon that draws all of it in the color of the
 * text given (Breeze's monochrome ones), not one with another color, a
 * gradient, or drawn without colors given
 */
static void testIconInInk(void)
{
	static const char mono[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 2 1'>"
		"<style id='current-color-scheme' type='text/css'>.ColorScheme-Text { color:#232629; }</style>"
		"<rect class='ColorScheme-Text' x='0' y='0' width='1' height='1' style='fill:currentColor'/>"
		"<path class='ColorScheme-Text' d='M1 0H2V1' fill='none' stroke='currentColor'/>"
		"</svg>";
	static const char mixed[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 2 1'>"
		"<style id='current-color-scheme' type='text/css'>.ColorScheme-Text { color:#232629; }</style>"
		"<rect class='ColorScheme-Text' x='0' y='0' width='1' height='1' style='fill:currentColor'/>"
		"<rect x='1' y='0' width='1' height='1' fill='#3daee9'/>"
		"</svg>";
	static const char gradient[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 2 1'><linearGradient id='g'>"
		"<stop offset='0' stop-color='#000'/><stop offset='1' stop-color='#fff'/></linearGradient>"
		"<rect width='2' height='1' fill='url(#g)'/></svg>";
	RIconColors colors;
	RImage *img;
	int ink = -1;

	memset(&colors, 0, sizeof(colors));
	colors.text = (RColor){ 0xde, 0xde, 0xde, 255 };
	img = RRenderSVGInColors(mono, sizeof(mono) - 1, 2, 1, &colors, &ink);
	CHECK(img != NULL && ink == 1);
	if (img)
		RReleaseImage(img);
	img = RRenderSVGInColors(mixed, sizeof(mixed) - 1, 2, 1, &colors, &ink);
	CHECK(img != NULL && ink == 0);
	if (img)
		RReleaseImage(img);
	img = RRenderSVGInColors(gradient, sizeof(gradient) - 1, 2, 1, &colors, &ink);
	CHECK(img != NULL && ink == 0);
	if (img)
		RReleaseImage(img);
	ink = -1;
	img = RRenderSVGInColors(mono, sizeof(mono) - 1, 2, 1, NULL, &ink);
	CHECK(img != NULL && ink == 0);	/* no colors given: the file's own */
	if (img)
		RReleaseImage(img);
}

/* a PNG embedded as a data: URI (<image>), in its box; a drop shadow under a shape kept sharp */
/* the red and alpha of pixel (x, y) of an RGBA picture */
static int redAt(const RImage *img, int x, int y)
{
	return img->data[((size_t)y * (size_t)img->width + (size_t)x) * 4];
}

static int alphaAt(const RImage *img, int x, int y)
{
	return img->data[((size_t)y * (size_t)img->width + (size_t)x) * 4 + 3];
}

/* <clipPath>: the union of its shapes, its units, and a clipPath clipped itself */
static void testSVGClipPath(void)
{
	/* user space: the left half of the square, two shapes united */
	static const char user[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
		"<clipPath id='c'><rect width='10' height='10'/><rect y='10' width='10' height='10'/></clipPath>"
		"<rect width='20' height='20' fill='#ff0000' clip-path='url(#c)'/></svg>";
	/* objectBoundingBox: fractions of the clipped element's box, here the rect from 10 to 20 */
	static const char box[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
		"<clipPath id='c' clipPathUnits='objectBoundingBox'><rect width='0.5' height='1'/></clipPath>"
		"<rect x='10' width='10' height='20' fill='#ff0000' clip-path='url(#c)'/></svg>";
	/* a clipPath with a clip-path of its own: the top half of the left half */
	static const char nested[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
		"<clipPath id='top'><rect width='20' height='10'/></clipPath>"
		"<clipPath id='c' clip-path='url(#top)'><rect width='10' height='20'/></clipPath>"
		"<rect width='20' height='20' fill='#ff0000' clip-path='url(#c)'/></svg>";
	RImage *img;

	img = RRenderSVG(user, sizeof(user) - 1, 20, 20);
	CHECK(img != NULL && img->format == RRGBAFormat);
	if (img) {
		CHECK(alphaAt(img, 5, 5) == 255 && redAt(img, 5, 5) == 255 && alphaAt(img, 5, 15) == 255);
		CHECK(alphaAt(img, 15, 5) == 0 && alphaAt(img, 15, 15) == 0);
		RReleaseImage(img);
	}
	img = RRenderSVG(box, sizeof(box) - 1, 20, 20);
	CHECK(img != NULL);
	if (img) {
		CHECK(alphaAt(img, 12, 10) == 255 && alphaAt(img, 17, 10) == 0 && alphaAt(img, 5, 10) == 0);
		RReleaseImage(img);
	}
	img = RRenderSVG(nested, sizeof(nested) - 1, 20, 20);
	CHECK(img != NULL);
	if (img) {
		CHECK(alphaAt(img, 5, 5) == 255 && alphaAt(img, 5, 15) == 0 && alphaAt(img, 15, 5) == 0);
		RReleaseImage(img);
	}
}

static void testSVGImageAndShadow(void)
{
	static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	static const char shadow[] =
		"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
		"<filter id='d' x='0' y='0' width='20' height='20' filterUnits='userSpaceOnUse'>"
		"<feFlood flood-opacity='0' result='bg'/>"
		"<feColorMatrix in='SourceAlpha' result='hardAlpha' values='0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 127 0'/>"
		"<feOffset dy='4'/><feGaussianBlur stdDeviation='1'/>"
		"<feComposite in2='hardAlpha' operator='out'/>"
		"<feColorMatrix values='0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0.5 0'/>"
		"<feBlend in2='bg' result='shadow'/><feBlend in='SourceGraphic' in2='shadow'/></filter>"
		"<rect x='5' y='3' width='10' height='10' fill='#ff0000' filter='url(#d)'/></svg>";
	RImage *dot = RCreateImage(2, 2, 1), *img;
	RColor green = { 0, 255, 0, 255 };
	unsigned char *png;
	size_t size = 0, i;
	char *doc, *p;

	/* a green picture of 2 x 2, as base64 in the document, stretched over 8 x 8 */
	RFillImage(dot, &green);
	png = RSavePNGToMemory(dot, &size);
	RReleaseImage(dot);
	CHECK(png != NULL);
	if (png == NULL)
		return;
	doc = malloc(size * 2 + 512);
	p = doc + sprintf(doc, "<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' "
			  "viewBox='0 0 8 8'><image x='0' y='0' width='8' height='8' preserveAspectRatio='none' "
			  "xlink:href='data:image/png;base64,");
	for (i = 0; i < size; i += 3) {
		unsigned v = (unsigned)png[i] << 16 | (i + 1 < size ? (unsigned)png[i + 1] << 8 : 0) |
			     (i + 2 < size ? png[i + 2] : 0);

		*p++ = b64[v >> 18 & 63];
		*p++ = b64[v >> 12 & 63];
		*p++ = i + 1 < size ? b64[v >> 6 & 63] : '=';
		*p++ = i + 2 < size ? b64[v & 63] : '=';
	}
	strcpy(p, "'/></svg>");
	free(png);
	img = RRenderSVG(doc, strlen(doc), 8, 8);
	free(doc);
	CHECK(img != NULL);
	if (img) {
		unsigned char *c = img->data + (4 * 8 + 4) * 4;	/* the middle */

		CHECK_INT(c[0], 0);
		CHECK_INT(c[1], 255);
		CHECK_INT(c[3], 255);
		RReleaseImage(img);
	}

	img = RRenderSVG(shadow, sizeof(shadow) - 1, 20, 20);
	CHECK(img != NULL);
	if (img) {
		unsigned char *in = img->data + (8 * 20 + 10) * 4, *below = img->data + (15 * 20 + 10) * 4;

		CHECK_INT(in[0], 255);	/* the shape itself, not blurred */
		CHECK_INT(in[3], 255);
		CHECK(below[3] > 0 && below[3] < 200);	/* its shadow, under it */
		CHECK(below[0] < 40);	/* dark, not the red of the shape */
		RReleaseImage(img);
	}
}

/* written and read back: within a few levels at high quality, smaller at low quality */
static void testJPEGSave(void)
{
	RImage *img = RCreateImage(37, 29, 1), *back;	/* not a multiple of 8: the edges repeated */
	unsigned char *hi, *lo;
	size_t hiSize = 0, loSize = 0, i, worst = 0;
	char path[] = "/tmp/wingsjpegXXXXXX";
	int x, y, fd;

	for (y = 0; y < 29; y++)
		for (x = 0; x < 37; x++) {
			unsigned char *p = img->data + ((size_t)y * 37 + (size_t)x) * 4;

			p[0] = (unsigned char)(x < 18 ? 230 : 20);
			p[1] = (unsigned char)(y * 8);
			p[2] = (unsigned char)(x * 6);
			p[3] = 255;
		}
	hi = RSaveJPEGToMemory(img, 95, &hiSize);
	lo = RSaveJPEGToMemory(img, 10, &loSize);
	CHECK(hi != NULL && lo != NULL);
	CHECK(loSize < hiSize);
	fd = mkstemp(path);
	CHECK(fd >= 0 && hi && write(fd, hi, hiSize) == (ssize_t)hiSize);
	close(fd);
	back = RLoadImage(path, 0);
	unlink(path);
	CHECK(back != NULL && back->width == 37 && back->height == 29);
	if (back) {
		int bpp = back->format == RRGBAFormat ? 4 : 3;

		for (i = 0; i < (size_t)37 * 29; i++) {
			int c;

			for (c = 0; c < 3; c++) {
				int d = abs((int)img->data[i * 4 + (size_t)c] - (int)back->data[i * (size_t)bpp + (size_t)c]);

				if ((size_t)d > worst)
					worst = (size_t)d;
			}
		}
		CHECK(worst < 40);	/* the sharp edge rings a little; flat parts within a few */
		CHECK(near(back, 5, 5, 230, 40, 30));
		RReleaseImage(back);
	}
	fd = mkstemp(strcpy(path, "/tmp/wingsjpegXXXXXX"));
	CHECK(fd >= 0);
	close(fd);
	CHECK(RSaveImage(img, path, "JPEG"));
	CHECK(RGetImageFileFormat(path) != NULL && strcmp(RGetImageFileFormat(path), "JPEG") == 0);
	back = RLoadImage(path, 0);
	CHECK(back != NULL);
	if (back)
		RReleaseImage(back);
	unlink(path);
	free(hi);
	free(lo);
	RReleaseImage(img);
}

/*
 * Decoded smaller when a smaller picture is asked for: an eighth when that
 * is enough, half when that is still twice as large, else whole; the half
 * as its full decoding made half as large.
 */
static void testJPEGScaled(void)
{
	RImage *img = RCreateImage(160, 120, 0), *full, *half, *eighth, *whole, *shrunk;
	unsigned char *jpeg;
	size_t size = 0, i;
	long sum = 0;
	char path[] = "/tmp/wingsjpegXXXXXX";
	int x, y, fd;

	for (y = 0; y < 120; y++)
		for (x = 0; x < 160; x++) {
			unsigned char *p = img->data + ((size_t)y * 160 + (size_t)x) * 3;

			p[0] = (unsigned char)(x * 255 / 159);
			p[1] = (unsigned char)(y * 2);
			p[2] = (unsigned char)((x / 20 + y / 20) % 2 ? 200 : 60);
		}
	jpeg = RSaveJPEGToMemory(img, 95, &size);
	fd = mkstemp(path);
	CHECK(fd >= 0 && jpeg && write(fd, jpeg, size) == (ssize_t)size);
	close(fd);
	full = RLoadImage(path, 0);
	half = RLoadImageAtSize(path, 40, 0);	/* 160 / 4 >= 40: decoded at 80 */
	eighth = RLoadImageAtSize(path, 20, 0);
	whole = RLoadImageAtSize(path, 50, 0);	/* half would be 80, not twice 50 */
	unlink(path);
	CHECK(full && full->width == 160 && full->height == 120);
	CHECK(half && half->width == 80 && half->height == 60);
	CHECK(eighth && eighth->width == 20 && eighth->height == 15);
	CHECK(whole && whole->width == 160 && whole->height == 120);
	if (full && half && half->width == 80) {
		int bpp = half->format == RRGBAFormat ? 4 : 3;

		shrunk = RSmoothScaleImage(full, 80, 60);
		CHECK(shrunk != NULL && shrunk->format == half->format);
		for (i = 0; shrunk && i < (size_t)80 * 60 * (size_t)bpp; i++)
			sum += labs((long)shrunk->data[i] - (long)half->data[i]);
		CHECK(sum < 4L * 80 * 60 * bpp);	/* within a few levels on the whole */
		if (shrunk)
			RReleaseImage(shrunk);
	}
	if (full)
		RReleaseImage(full);
	if (half)
		RReleaseImage(half);
	if (eighth)
		RReleaseImage(eighth);
	if (whole)
		RReleaseImage(whole);
	free(jpeg);
	RReleaseImage(img);
}

/* the checksums' published check values, and deflate and zlib streams read back */
static void testChecksums(void)
{
	static const char text[] = "a line, a line again, and a line once more: a line";
	unsigned char *packed, *unpacked;
	size_t packedSize, size, consumed;
	uint32_t crc;

	CHECK(WMCrc32(WMCrc32Initial, "123456789", 9) == 0xcbf43926u);
	crc = WMCrc32(WMCrc32Initial, "1234", 4);
	CHECK(WMCrc32(crc, "56789", 5) == 0xcbf43926u);	/* in pieces as at once */
	CHECK(WMAdler32(WMAdler32Initial, "Wikipedia", 9) == 0x11e60398u);
	packed = WMDeflate(text, sizeof(text), WMCompressDefault, &packedSize);
	CHECK(packed != NULL && packedSize < sizeof(text));
	unpacked = packed ? WMInflate(packed, packedSize, 0, &size, &consumed) : NULL;
	CHECK(unpacked != NULL && size == sizeof(text) && memcmp(unpacked, text, size) == 0 && consumed == packedSize);
	free(unpacked);
	free(packed);
	packed = WMZlibCompress(text, sizeof(text), WMCompressSmallest, &packedSize);
	unpacked = packed ? WMZlibDecompress(packed, packedSize, 0, &size) : NULL;
	CHECK(unpacked != NULL && size == sizeof(text) && memcmp(unpacked, text, size) == 0);
	free(unpacked);
	if (packed) {
		packed[packedSize - 1] ^= 1;	/* the Adler-32 at its end checked */
		CHECK(WMZlibDecompress(packed, packedSize, 0, &size) == NULL);
	}
	free(packed);
}

/*
 * Brotli: streams of brotli's own encoder (tests/data/brotli: a page at
 * three qualities and window sizes, the dictionary and its transforms
 * used; noise, kept in stored meta-blocks) read back to their sources;
 * the trivial compressor's streams of RFC 7932 (11.1); a stream cut
 * short or past maxOut refused, one with bits changed read without harm
 */
static void testBrotli(void)
{
	static const char *const streams[][2] = {
		{ "page.q11.br", "page.html" }, { "page.q5.br", "page.html" },
		{ "page.q1.br", "page.html" }, { "noise.br", "noise.bin" },
	};
	/* 11.1: an empty input is the byte 6; five bytes, 12, (r & 31) << 3, r >> 5, 8 + (r >> 13) for r = 4, the
	 * bytes, then 3 */
	static const unsigned char empty[] = { 6 };
	static const unsigned char hello[] = { 12, 4 << 3, 0, 8, 'h', 'e', 'l', 'l', 'o', 3 };
	unsigned char *out;
	size_t size;

	for (size_t k = 0; k < sizeof(streams) / sizeof(streams[0]); k++) {
		char path[256];
		unsigned char *packed, *source;
		size_t packedSize, sourceSize;

		snprintf(path, sizeof(path), "tests/data/brotli/%s", streams[k][0]);
		packed = readWhole(path, &packedSize);
		snprintf(path, sizeof(path), "tests/data/brotli/%s", streams[k][1]);
		source = readWhole(path, &sourceSize);
		CHECK(packed != NULL && source != NULL);
		if (packed == NULL || source == NULL) {
			free(packed);
			free(source);
			continue;
		}
		out = WMBrotliDecode(packed, packedSize, 0, &size);
		CHECK(out != NULL && size == sourceSize && memcmp(out, source, size) == 0);
		free(out);
		CHECK(WMBrotliDecode(packed, packedSize / 2, 0, &size) == NULL);
		CHECK(WMBrotliDecode(packed, packedSize, sourceSize - 1, &size) == NULL);
		/* changed bits: refused or decoded, never out of bounds (the sanitizers' part) */
		for (size_t at = 0; at < packedSize; at += packedSize / 16 + 1) {
			packed[at] ^= 0x10;
			free(WMBrotliDecode(packed, packedSize, 0, &size));
			packed[at] ^= 0x10;
		}
		free(packed);
		free(source);
	}
	out = WMBrotliDecode(empty, sizeof(empty), 0, &size);
	CHECK(out != NULL && size == 0);
	free(out);
	out = WMBrotliDecode(hello, sizeof(hello), 0, &size);
	CHECK(out != NULL && size == 5 && memcmp(out, "hello", 5) == 0);
	free(out);
	CHECK(WMBrotliDecode(hello, sizeof(hello) - 1, 0, &size) == NULL);
}

int main(void)
{
	RUN(testChecksums);
	RUN(testBrotli);
	RUN(testCreate);
	RUN(testAdoptedPixels);
	RUN(testGradients);
	RUN(testTransforms);
	RUN(testCompositing);
	RUN(testColors);
	RUN(testXPM);
	RUN(testCodecs);
	RUN(testPNGDecoder);
	RUN(testJPEG);
	RUN(testJPEGScaled);
	RUN(testWebP);
	RUN(testGIF);
	RUN(testBMP);
	RUN(testTIFF);
	RUN(testJXL);
	RUN(testJPEGSave);
	RUN(testIconColorScheme);
	RUN(testIconInInk);
	RUN(testSVGImageAndShadow);
	RUN(testSVGClipPath);
	RUN(testSVGSymbol);
	return testsDone();
}
