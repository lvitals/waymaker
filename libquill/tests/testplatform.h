/*
 * testplatform.h -- a platform for the tests of the document engine (Sextant/SXPlatform.h)
 *
 * What the tests ask of the system, answered without one:
 *
 * - pictures of a format of the tests' own, "TPIC": the four bytes
 *   "TPIC", the width and the height (two bytes each, big-endian) and
 *   one byte of color; told and measured from those, turned by swapping
 *   the width and the height on a quarter turn (the turns asked counted);
 * - a TPIC decoded: its pixels all of its one grey; pixels encoded: a TPIC
 *   of their size, its color the red of the first pixel;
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

/* a TPIC's pixels: all of its one grey, opaque */
static unsigned char *testDecodeImage(void *data, const unsigned char *bytes, size_t size, int width, int height,
				      double maxPixels, int *outWidth, int *outHeight, int *scalable)
{
	double w, h, ratio;
	unsigned char *rgba;

	(void)width;
	(void)height;
	if (!testImageSize(data, bytes, size, &w, &h, &ratio) || w <= 0 || h <= 0 || w * h > maxPixels)
		return NULL;
	rgba = malloc((size_t)(w * h * 4));
	if (rgba == NULL)
		return NULL;
	for (size_t i = 0; i < (size_t)(w * h); i++) {
		rgba[4 * i] = rgba[4 * i + 1] = rgba[4 * i + 2] = bytes[8];
		rgba[4 * i + 3] = 255;
	}
	*outWidth = (int)w;
	*outHeight = (int)h;
	*scalable = 0;
	return rgba;
}

/* pixels as a TPIC: its color the red of the first pixel */
static unsigned char *testEncodeImage(void *data, const unsigned char *rgba, int width, int height, size_t *outSize)
{
	(void)data;
	*outSize = TPIC_SIZE;
	return testPicture(width, height, rgba[0]);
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
	.encodeImage = testEncodeImage,
	.decodeImage = testDecodeImage,
};

#endif
