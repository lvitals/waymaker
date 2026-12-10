/*
 * webportwings.c -- the web engine's platform on libwings (SXPlatform.h)
 *
 * What the engine asks of the system, answered by libwings: the fonts of
 * the font database (WSystemFonts.h), the files of file: URLs, the colors
 * of its palette (screen.c: WidgetColors, a desktop theme only when asked
 * for, else WINGs' own), the formats and sizes of the pictures wraster
 * decodes (the raster device, docraster.c, decodes them), a picture
 * turned and a page drawn as one (the document engine's books of
 * pictures; docpictures.c), the bidi classes of
 * WBidi.h, deflate and CRC-32 (WCompress.h; the document engine's
 * archives). Only translation lives here: the choices are
 * the engine's (which family, which face) or libwings' (which fonts are
 * installed, which colors are on).
 *
 * The palette is read once and kept until libwings says it
 * changed (WMPaletteDidChangeNotification): no file is read again
 * otherwise.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "docfontP.h"
#include "rasterdeviceP.h"
#include <WINGs/WEngines.h>

#include <WINGs/WBidi.h>
#include <WINGs/WCompress.h>
#include <WINGs/WINGs.h>
#include <WINGs/WSystemFonts.h>
#include <WINGs/WUtil.h>
#include <wraster.h>

#include <stdio.h>
#include <string.h>

/* the palette's colors, read when first asked and again after it changes */
static W_Palette palette;
static int paletteRead;
static int observing;

/* the installed faces as fonts of the graphics context: one each, kept as the font database keeps the files */
static struct {
	W_FontFile **files;
	W_DocFont **fonts;
	int count, capacity;
} faces;

static SXFont *faceFont(W_FontFile *file)
{
	if (file == NULL)
		return NULL;
	for (int i = 0; i < faces.count; i++)
		if (faces.files[i] == file)
			return W_DocFontHandle(faces.fonts[i]);
	if (faces.count == faces.capacity) {
		faces.capacity = faces.capacity ? faces.capacity * 2 : 16;
		faces.files = wrealloc(faces.files, sizeof(W_FontFile *) * (size_t)faces.capacity);
		faces.fonts = wrealloc(faces.fonts, sizeof(W_DocFont *) * (size_t)faces.capacity);
	}
	faces.fonts[faces.count] = W_DocUseFontFile(file);
	if (faces.fonts[faces.count] == NULL)
		return NULL;
	faces.files[faces.count] = file;
	return W_DocFontHandle(faces.fonts[faces.count++]);
}

static SXFont *findFont(void *data, const char *family, int style, int *mono)
{
	Bool isMono = False;
	int flags = ((style & SXFontBold) ? W_FONT_BOLD : 0) | ((style & SXFontItalic) ? W_FONT_ITALIC : 0);
	W_FontFile *file = W_FindSystemFont(family, flags, NULL, &isMono);

	(void)data;
	*mono = isMono;
	return faceFont(file);
}

static SXFont *fallbackFont(void *data, unsigned codepoint, int mono, unsigned *glyph)
{
	(void)data;
	return faceFont(W_FallbackFont(codepoint, mono ? True : False, glyph));
}

static const char *genericFamily(void *data, int mono)
{
	(void)data;
	return W_SystemFamilyForGeneric(mono ? True : False);
}

/* the bytes of a file: URL; any other scheme is not this port's to read */
static unsigned char *load(void *data, const char *url, size_t *size)
{
	char *path = wpathfromfileuri(url);
	unsigned char *bytes = NULL;
	FILE *file;
	long length;

	(void)data;
	if (path == NULL)
		return NULL;
	file = fopen(path, "rb");
	wfree(path);
	if (file == NULL)
		return NULL;
	if (fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) >= 0 && fseek(file, 0, SEEK_SET) == 0) {
		/* one byte more: an empty file is no failure */
		bytes = wmalloc((size_t)length + 1);
		if (fread(bytes, 1, (size_t)length, file) != (size_t)length) {
			wfree(bytes);
			bytes = NULL;
		} else {
			*size = (size_t)length;
		}
	}
	fclose(file);
	return bytes;
}

static void paletteChanged(void *observer, WMNotification *notification)
{
	(void)observer;
	(void)notification;
	paletteRead = 0;
}

static RColor slot(WMColor *color)
{
	RColor c = { (unsigned char)(WMRedComponentOfColor(color) >> 8),
		     (unsigned char)(WMGreenComponentOfColor(color) >> 8),
		     (unsigned char)(WMBlueComponentOfColor(color) >> 8), 255 };

	return c;
}

/*
 * The palette libwings shows: the screen's as it is (high contrast and
 * flashing included), or, without a screen, the one the defaults give
 * (WidgetColors and the Widget*Color keys, else WINGs' own).
 */
static void readPalette(void)
{
	WMScreen *scr = W_DefaultScreen();

	if (!observing) {
		WMAddNotificationObserver(paletteChanged, NULL, WMPaletteDidChangeNotification, NULL);
		observing = 1;
	}
	if (paletteRead)
		return;
	paletteRead = 1;
	if (scr == NULL || scr->base == NULL) {
		W_ReadPalette(False, False, &palette);
		return;
	}
	palette.back = slot(scr->gray);
	palette.dark = slot(scr->darkGray);
	palette.text = slot(scr->text);
	palette.dim = slot(scr->disabledText);
	palette.base = slot(scr->base);
	palette.selected = slot(scr->selected);
	palette.selectedText = slot(scr->selectedText);
	palette.accent = slot(scr->accent);
	palette.control = slot(scr->control);
}

/*
 * The system colors of CSS Color 4 (6.2) in the palette's terms: the
 * canvas and fields the base of text fields and lists, buttons the face
 * of bordered buttons with the text on it and their dark edge, disabled
 * text the dimmed text, highlights and selected items the chosen rows,
 * links and the accent the accent.
 */
static int systemColor(void *data, SXSystemColor which, double rgba[4])
{
	RColor c;

	(void)data;
	readPalette();
	switch (which) {
	case SXSystemCanvas:
	case SXSystemField:
		c = palette.base;
		break;
	case SXSystemCanvasText:
	case SXSystemFieldText:
	case SXSystemButtonText:
		c = palette.text;
		break;
	case SXSystemButtonFace:
		c = palette.control;
		break;
	case SXSystemButtonBorder:
		c = palette.dark;
		break;
	case SXSystemGrayText:
		c = palette.dim;
		break;
	case SXSystemHighlight:
	case SXSystemSelectedItem:
	case SXSystemMark:
		c = palette.selected;
		break;
	case SXSystemHighlightText:
	case SXSystemSelectedItemText:
	case SXSystemMarkText:
	case SXSystemAccentColorText:
		c = palette.selectedText;
		break;
	case SXSystemAccentColor:
	case SXSystemLinkText:
	case SXSystemVisitedText:
	case SXSystemActiveText:
		c = palette.accent;
		break;
	default:
		return 0;
	}
	rgba[0] = c.red / 255.0;
	rgba[1] = c.green / 255.0;
	rgba[2] = c.blue / 255.0;
	rgba[3] = 1;
	return 1;
}

/* the formats wraster decodes: an SVG's size from its root, the others' in pixels from their header */
static int imageSize(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
		     double *ratio)
{
	const char *format = RGetImageDataFormat(bytes, size);
	int w, h;

	(void)data;
	if (format == NULL)
		return 0;
	if (strcmp(format, "SVG") == 0)
		return RGetSVGDataSize((const char *)bytes, size, width, height, ratio);
	if (!RGetImageDataSize(bytes, size, &w, &h) || w <= 0 || h <= 0)
		return 0;
	*width = w;
	*height = h;
	*ratio = (double)w / h;
	return 1;
}

/* the Bidi_Class of WBidi.h (the Unicode Character Database), name by name */
static SXBidiClass bidiClass(void *data, unsigned codepoint)
{
	(void)data;
	switch (W_BidiClassOf(codepoint)) {
	case W_BIDI_L: return SXBidiL;
	case W_BIDI_R: return SXBidiR;
	case W_BIDI_AL: return SXBidiAL;
	case W_BIDI_EN: return SXBidiEN;
	case W_BIDI_ES: return SXBidiES;
	case W_BIDI_ET: return SXBidiET;
	case W_BIDI_AN: return SXBidiAN;
	case W_BIDI_CS: return SXBidiCS;
	case W_BIDI_NSM: return SXBidiNSM;
	case W_BIDI_BN: return SXBidiBN;
	case W_BIDI_B: return SXBidiB;
	case W_BIDI_S: return SXBidiS;
	case W_BIDI_WS: return SXBidiWS;
	case W_BIDI_LRE: return SXBidiLRE;
	case W_BIDI_LRO: return SXBidiLRO;
	case W_BIDI_RLE: return SXBidiRLE;
	case W_BIDI_RLO: return SXBidiRLO;
	case W_BIDI_PDF: return SXBidiPDF;
	case W_BIDI_LRI: return SXBidiLRI;
	case W_BIDI_RLI: return SXBidiRLI;
	case W_BIDI_FSI: return SXBidiFSI;
	case W_BIDI_PDI: return SXBidiPDI;
	case W_BIDI_ON: break;
	}
	return SXBidiON;
}

/* ---- compression: libwings' deflate and CRC-32 (WCompress.h) ---- */

static WMCompressLevel compressLevel(SXCompressLevel level)
{
	switch (level) {
	case SXCompressFastest:
		return WMCompressFastest;
	case SXCompressSmallest:
		return WMCompressSmallest;
	case SXCompressDefault:
		break;
	}
	return WMCompressDefault;
}

static unsigned char *inflate(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize,
			      size_t *consumed)
{
	(void)data;
	return WMInflate(bytes, size, maxOut, outSize, consumed);
}

static unsigned char *inflatePrefix(void *data, const void *bytes, size_t size, size_t count, size_t *outSize)
{
	(void)data;
	return WMInflatePrefix(bytes, size, count, outSize);
}

static unsigned char *deflate(void *data, const void *bytes, size_t size, SXCompressLevel level, size_t *outSize)
{
	(void)data;
	return WMDeflate(bytes, size, compressLevel(level), outSize);
}

static uint32_t crc32(void *data, uint32_t crc, const void *bytes, size_t size)
{
	(void)data;
	return WMCrc32(crc, bytes, size);
}

/* the formats wraster tells: their names are already the platform's ("PNG", "JPEG"...), static strings */
static const char *imageFormat(void *data, const unsigned char *bytes, size_t size)
{
	(void)data;
	return RGetImageDataFormat(bytes, size);
}

/* a JPEG turned is encoded again at the quality pictures are saved with (RSaveImage's), its loss unseen */
#define TURNED_JPEG_QUALITY 90
#define DEGREES_PER_QUARTER_TURN 90.0f

/* decoded, turned and encoded again: a JPEG as a JPEG, any other picture as a PNG */
static unsigned char *turnImage(void *data, const unsigned char *bytes, size_t size, int quarterTurns,
				size_t *outSize)
{
	const char *format = RGetImageDataFormat(bytes, size);
	RImage *image = RDecodeImageData(bytes, size), *turned;
	unsigned char *out;

	(void)data;
	if (image == NULL)
		return NULL;
	/* RRotateImage turns anticlockwise for a positive angle */
	turned = RRotateImage(image, -DEGREES_PER_QUARTER_TURN * (float)quarterTurns);
	RReleaseImage(image);
	if (turned == NULL)
		return NULL;
	if (format && strcmp(format, "JPEG") == 0)
		out = RSaveJPEGToMemory(turned, TURNED_JPEG_QUALITY, outSize);
	else
		out = RSavePNGToMemory(turned, outSize);
	RReleaseImage(turned);
	return out;
}

const SXPlatform *WMSextantPlatform(void)
{
	static const SXPlatform platform = {
		.findFont = findFont,
		.fallbackFont = fallbackFont,
		.genericFamily = genericFamily,
		.load = load,
		.systemColor = systemColor,
		.bidiClass = bidiClass,
		.imageSize = imageSize,
		.inflate = inflate,
		.inflatePrefix = inflatePrefix,
		.deflate = deflate,
		.crc32 = crc32,
		.imageFormat = imageFormat,
		.turnImage = turnImage,
		.drawPicture = W_DrawPicturePNG,
	};

	return &platform;
}
