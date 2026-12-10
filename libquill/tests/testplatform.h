/*
 * testplatform.h -- a platform for the tests of the document engine (Sextant/SXPlatform.h)
 *
 * What the tests ask of the system, answered without one:
 *
 * - pictures of a format of the tests' own, "TPIC": the four bytes
 *   "TPIC", the width and the height (two bytes each, big-endian) and
 *   one byte of color; told and measured from those, turned by swapping
 *   the width and the height on a quarter turn (the turns asked counted);
 * - a page drawn as a picture: a TPIC of the pixels asked, its color the
 *   number of images drawn on it;
 * - the CRC-32 of ZIP and 7z, bit by bit; no deflate, so a ZIP keeps its
 *   entries stored.
 *
 * Nothing of the machine the tests run on is read.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef QUILL_TESTPLATFORM_H
#define QUILL_TESTPLATFORM_H

#include <Sextant/SXPlatform.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TPIC_SIZE 9

static int testTurns;		/* turnImage calls */

/* a TPIC picture, malloc'ed */
static unsigned char *testPicture(int width, int height, unsigned char color)
{
	unsigned char *p = malloc(TPIC_SIZE);

	if (p == NULL)
		return NULL;
	memcpy(p, "TPIC", 4);
	p[4] = (unsigned char)(width >> 8);
	p[5] = (unsigned char)width;
	p[6] = (unsigned char)(height >> 8);
	p[7] = (unsigned char)height;
	p[8] = color;
	return p;
}

static const char *testImageFormat(void *data, const unsigned char *bytes, size_t size)
{
	(void)data;
	return size >= TPIC_SIZE && memcmp(bytes, "TPIC", 4) == 0 ? "TPIC" : NULL;
}

static int testImageSize(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
			 double *ratio)
{
	if (testImageFormat(data, bytes, size) == NULL)
		return 0;
	*width = bytes[4] << 8 | bytes[5];
	*height = bytes[6] << 8 | bytes[7];
	*ratio = *height > 0 ? *width / *height : 0;
	return 1;
}

static unsigned char *testTurnImage(void *data, const unsigned char *bytes, size_t size, int quarterTurns,
				    size_t *outSize)
{
	double w, h, ratio;

	if (!testImageSize(data, bytes, size, &w, &h, &ratio))
		return NULL;
	testTurns++;
	*outSize = TPIC_SIZE;
	return quarterTurns % 2 ? testPicture((int)h, (int)w, bytes[8]) : testPicture((int)w, (int)h, bytes[8]);
}

/* the device a page is drawn on: it counts the images */
typedef struct {
	SXDevice device;
	int images;
} CountingDevice;

static void countImage(SXDevice *device, SXImage *image, SXMatrix placement, double alpha, SXBlendMode blend)
{
	(void)image;
	(void)placement;
	(void)alpha;
	(void)blend;
	((CountingDevice *)device)->images++;
}

static const SXDeviceOps countingOps = { .drawImage = countImage };

static unsigned char *testDrawPicture(void *data, double width, double height, double pixelsPerPoint,
				      int (*draw)(void *context, SXDevice *device), void *context, size_t *outSize)
{
	CountingDevice d = { { &countingOps, { pixelsPerPoint, 0, 0, pixelsPerPoint, 0, 0 } }, 0 };

	(void)data;
	if (!draw(context, &d.device))
		return NULL;
	*outSize = TPIC_SIZE;
	return testPicture((int)ceil(width * pixelsPerPoint), (int)ceil(height * pixelsPerPoint), (unsigned char)d.images);
}

static uint32_t testCrc32(void *data, uint32_t crc, const void *bytes, size_t size)
{
	const unsigned char *p = bytes;

	(void)data;
	crc = ~crc;
	while (size--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = crc & 1 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
	}
	return ~crc;
}

static const SXPlatform testPlatform = {
	.crc32 = testCrc32,
	.imageFormat = testImageFormat,
	.imageSize = testImageSize,
	.turnImage = testTurnImage,
	.drawPicture = testDrawPicture,
};

#endif
