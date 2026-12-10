/*
 * load.c -- image file formats: detection, PNM/PAM, XPM and dispatch (JPEG in
 * jpeg.c, WebP in webp.c, GIF in gif.c, BMP in bmp.c, TIFF in tiff.c, lossless
 * JPEG XL in jxl.c; lossy JPEG XL, AVIF, HEIC and the TIFF files tiff.c does
 * not read through convert.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"
#include "webpP.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* JPEG, WebP, GIF, BMP, TIFF and lossless JPEG XL read here, the others through djxl or ImageMagick (convert.c) */
static char *supportedFormats[] = { "PNG", "JPEG", "SVG", "PPM", "PGM", "PBM", "PAM", "XPM",
				    "JXL", "WEBP", "AVIF", "HEIC", "GIF", "BMP", "TIFF", NULL };

/* read through a program (convert.c): all of them, or (JPEG XL, TIFF) what the native reader leaves */
static int converted(const char *format)
{
	return strcmp(format, "JXL") == 0 || strcmp(format, "AVIF") == 0 || strcmp(format, "HEIC") == 0 ||
		strcmp(format, "TIFF") == 0;
}

/* the formats read from memory by a native decoder (a file of them read whole first) */
typedef struct {
	const char *format;
	RImage *(*decode)(const unsigned char *data, size_t size);
	int (*size)(const unsigned char *data, size_t size, int *width, int *height);
} MemoryFormat;

static const MemoryFormat memoryFormats[] = {
	{ "WEBP", R_DecodeWebP, R_WebPSize },
	{ "GIF", R_DecodeGIF, R_GIFSize },
	{ "BMP", R_DecodeBMP, R_BMPSize },
	{ "TIFF", R_DecodeTIFF, R_TIFFSize },
};

static const MemoryFormat *memoryFormat(const char *format)
{
	for (size_t i = 0; format && i < sizeof(memoryFormats) / sizeof(memoryFormats[0]); i++)
		if (strcmp(format, memoryFormats[i].format) == 0)
			return &memoryFormats[i];
	return NULL;
}

RImage *R_OpaqueToRGB(RImage *image)
{
	size_t n;

	if (image == NULL || image->format != RRGBAFormat)
		return image;
	n = (size_t)image->width * (size_t)image->height;
	for (size_t i = 0; i < n; i++)
		if (image->data[i * 4 + 3] != 255)
			return image;
	for (size_t i = 0; i < n; i++)
		memmove(image->data + i * 3, image->data + i * 4, 3);
	image->format = RRGBFormat;
	return image;
}

char **RSupportedFileFormats(void)
{
	return supportedFormats;
}

/* the bytes of a file read to tell its format: enough for every signature, an SVG's root after a prologue */
#define FORMAT_PROBE_SIZE 1024

char *RGetImageFileFormat(const char *file)
{
	unsigned char buf[FORMAT_PROBE_SIZE];
	FILE *f = fopen(file, "rb");
	size_t n;

	if (f == NULL)
		return NULL;
	n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	return RGetImageDataFormat(buf, n);
}

char *RGetImageDataFormat(const void *data, size_t size)
{
	/* the SVG test reads text: a terminated copy of the start */
	unsigned char buf[FORMAT_PROBE_SIZE + 1];
	size_t n = size < FORMAT_PROBE_SIZE ? size : FORMAT_PROBE_SIZE;

	memcpy(buf, data, n);
	buf[n] = 0;
	if (n >= 8 && memcmp(buf, "\211PNG\r\n\032\n", 8) == 0)
		return "PNG";
	if (n >= 2 && buf[0] == 'P' && buf[1] >= '1' && buf[1] <= '7') {
		switch (buf[1]) {
		case '1': case '4': return "PBM";
		case '2': case '5': return "PGM";
		case '7': return "PAM";
		default: return "PPM";
		}
	}
	if (n >= 9 && memcmp(buf, "/* XPM */", 9) == 0)
		return "XPM";
	if (n >= 3 && buf[0] == 0xFF && buf[1] == 0xD8 && buf[2] == 0xFF)
		return "JPEG";
	if ((n >= 2 && buf[0] == 0xFF && buf[1] == 0x0A) ||
	    (n >= 12 && memcmp(buf, "\0\0\0\x0CJXL \r\n\x87\n", 12) == 0))
		return "JXL";
	if (n >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WEBP", 4) == 0)
		return "WEBP";
	if (n >= 12 && memcmp(buf + 4, "ftyp", 4) == 0) {
		if (memcmp(buf + 8, "avif", 4) == 0 || memcmp(buf + 8, "avis", 4) == 0)
			return "AVIF";
		if (memcmp(buf + 8, "heic", 4) == 0 || memcmp(buf + 8, "heix", 4) == 0 || memcmp(buf + 8, "mif1", 4) == 0)
			return "HEIC";
	}
	if (n >= 6 && (memcmp(buf, "GIF87a", 6) == 0 || memcmp(buf, "GIF89a", 6) == 0))
		return "GIF";
	if (n >= 2 && buf[0] == 'B' && buf[1] == 'M')
		return "BMP";
	if (n >= 4 && (memcmp(buf, "II*\0", 4) == 0 || memcmp(buf, "MM\0*", 4) == 0))
		return "TIFF";
	{
		/* SVG: XML (maybe after a BOM, a declaration and comments) whose root is svg */
		const char *s = (const char *)buf;

		if (n >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF)
			s += 3;
		while (*s && isspace((unsigned char)*s))
			s++;
		if (*s == '<' && strstr(s, "<svg"))
			return "SVG";
	}
	return NULL;
}

/* PNG: the IHDR chunk comes first, after the signature (PNG specification 5.2, 11.2.2) */
#define PNG_SIGNATURE_SIZE 8
#define PNG_IHDR_WIDTH (PNG_SIGNATURE_SIZE + 8)
#define PNG_IHDR_HEIGHT (PNG_IHDR_WIDTH + 4)
/* JPEG markers (ITU T.81, B.1.1.3): a frame header (SOFn) holds the size */
#define JPEG_MARKER 0xFFu
#define JPEG_START_OF_IMAGE_SIZE 2
#define JPEG_SOF_FIRST 0xC0u
#define JPEG_SOF_LAST 0xCFu
#define JPEG_DHT 0xC4u	/* in the SOFn range, but not frames */
#define JPEG_JPG 0xC8u
#define JPEG_DAC 0xCCu
#define JPEG_RST_FIRST 0xD0u	/* RSTn, SOI, EOI and TEM have no length */
#define JPEG_RST_LAST 0xD9u
#define JPEG_TEM 0x01u
#define JPEG_SOF_HEIGHT 3	/* after the marker's length: precision (1), height (2), width (2) */
#define JPEG_SOF_WIDTH 5

static unsigned long be16(const unsigned char *p)
{
	return (unsigned long)p[0] << 8 | p[1];
}

static unsigned long be32(const unsigned char *p)
{
	return be16(p) << 16 | be16(p + 2);
}

static int jpegSize(const unsigned char *p, size_t size, int *width, int *height)
{
	size_t at = JPEG_START_OF_IMAGE_SIZE;

	while (at + 4 <= size) {
		unsigned marker;
		size_t length;

		if (p[at] != JPEG_MARKER) {
			at++;
			continue;
		}
		marker = p[at + 1];
		if (marker == JPEG_MARKER || marker == JPEG_TEM || (marker >= JPEG_RST_FIRST && marker <= JPEG_RST_LAST)) {
			at += marker == JPEG_MARKER ? 1 : 2;
			continue;
		}
		length = be16(p + at + 2);
		if (marker >= JPEG_SOF_FIRST && marker <= JPEG_SOF_LAST && marker != JPEG_DHT && marker != JPEG_JPG &&
		    marker != JPEG_DAC) {
			if (at + 2 + JPEG_SOF_WIDTH + 2 > size)
				return 0;
			*height = (int)be16(p + at + 2 + JPEG_SOF_HEIGHT);
			*width = (int)be16(p + at + 2 + JPEG_SOF_WIDTH);
			return *width > 0 && *height > 0;
		}
		at += 2 + length;
	}
	return 0;
}

int RGetImageDataSize(const void *data, size_t size, int *width, int *height)
{
	const unsigned char *p = data;
	const char *format = RGetImageDataFormat(data, size);
	RImage *image;

	if (format && strcmp(format, "PNG") == 0) {
		if (size < PNG_IHDR_HEIGHT + 4)
			return 0;
		*width = (int)be32(p + PNG_IHDR_WIDTH);
		*height = (int)be32(p + PNG_IHDR_HEIGHT);
		return *width > 0 && *height > 0;
	}
	if (format && strcmp(format, "JPEG") == 0)
		return jpegSize(p, size, width, height);
	if (memoryFormat(format))
		return memoryFormat(format)->size(p, size, width, height);
	image = RDecodeImageData(data, size);	/* no header to read it from */
	if (image == NULL)
		return 0;
	*width = image->width;
	*height = image->height;
	RReleaseImage(image);
	return 1;
}

/* the formats read from memory (the others from files only, for now) */
static char *dataFormats[] = { "PNG", "JPEG", "WEBP", "GIF", "BMP", "TIFF", "SVG", NULL };

char **RSupportedDataFormats(void)
{
	return dataFormats;
}

RImage *RDecodeImageData(const void *data, size_t size)
{
	const char *format = RGetImageDataFormat(data, size);

	if (format == NULL) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	if (strcmp(format, "PNG") == 0)
		return RCreateImageFromPNGData(data, size);
	if (strcmp(format, "JPEG") == 0)
		return R_DecodeJPEG(data, size, 0, 0);
	if (memoryFormat(format))
		return memoryFormat(format)->decode(data, size);
	if (strcmp(format, "SVG") == 0)
		return RRenderSVG(data, size, 0, 0);
	RErrorCode = RERR_BADFORMAT;
	return NULL;
}

RImage *RLoadImage(const char *file, int index)
{
	char *format;

	if (index > 0) {
		RErrorCode = RERR_BADINDEX;
		return NULL;
	}
	format = RGetImageFileFormat(file);
	if (format == NULL) {
		FILE *f = fopen(file, "rb");

		if (f == NULL) {
			RErrorCode = RERR_OPEN;
		} else {
			fclose(f);
			RErrorCode = RERR_BADFORMAT;
		}
		return NULL;
	}
	if (strcmp(format, "PNG") == 0)
		return R_LoadPNG(file);
	if (strcmp(format, "JPEG") == 0)
		return R_LoadJPEG(file, 0, 0);
	if (memoryFormat(format)) {
		size_t size = 0;
		unsigned char *data = R_ReadFile(file, &size);
		RImage *image = data ? memoryFormat(format)->decode(data, size) : NULL;

		free(data);
		/* a kind the native reader leaves (a TIFF of JPEG or fax data): the program's */
		if (image || RErrorCode != RERR_BADFORMAT || !converted(format))
			return image;
		return R_LoadConverted(file, format);
	}
	if (strcmp(format, "JXL") == 0) {
		RImage *image = R_LoadJXL(file);

		if (image || RErrorCode != RERR_BADFORMAT)
			return image;
	}
	if (converted(format))
		return R_LoadConverted(file, format);
	if (strcmp(format, "SVG") == 0)
		return RLoadSVG(file, 0, 0);
	if (strcmp(format, "XPM") == 0)
		return R_LoadXPM(file);
	return R_LoadPNM(file);
}

RImage *RLoadImageAtSize(const char *file, int width, int height)
{
	return RLoadIconAtSize(file, width, height, NULL);
}

RImage *RLoadIconAtSize(const char *file, int width, int height, const RIconColors *colors)
{
	return RLoadIconInColors(file, width, height, colors, NULL);
}

RImage *RLoadIconInColors(const char *file, int width, int height, const RIconColors *colors, int *inInk)
{
	char *format = RGetImageFileFormat(file);

	if (inInk)
		*inInk = 0;	/* a picture: its own colors */
	if (format && strcmp(format, "SVG") == 0)
		return RLoadSVGInColors(file, width, height, colors, inInk);
	if (format && strcmp(format, "JPEG") == 0)
		return R_LoadJPEG(file, width, height);	/* an eighth or a half of it when that is enough */
	return RLoadImage(file, 0);
}

int RSaveJPEG(RImage *image, const char *filename, int quality)
{
	return R_SaveJPEG(image, filename, quality);
}

int RSaveImage(RImage *image, const char *filename, const char *format)
{
	if (format == NULL || strcasecmp(format, "PNG") == 0)
		return R_SavePNG(image, filename);
	if (strcasecmp(format, "PPM") == 0 || strcasecmp(format, "PAM") == 0)
		return R_SavePNM(image, filename);
	if (strcasecmp(format, "XPM") == 0)
		return R_SaveXPM(image, filename);
	if (strcasecmp(format, "JPEG") == 0 || strcasecmp(format, "JPG") == 0)
		return R_SaveJPEG(image, filename, 90);
	RErrorCode = RERR_BADFORMAT;
	return 0;
}

/* ------------------------------------------------------------------ */
/* PNM / PAM                                                          */
/* ------------------------------------------------------------------ */

static int pnmSkip(FILE *f)
{
	int c;

	for (;;) {
		c = fgetc(f);
		if (c == '#') {
			while (c != '\n' && c != EOF)
				c = fgetc(f);
		} else if (!isspace(c)) {
			return c;
		}
	}
}

static int pnmInt(FILE *f, unsigned *value)
{
	int c = pnmSkip(f);
	unsigned v = 0;

	if (!isdigit(c))
		return 0;
	while (isdigit(c)) {
		v = v * 10 + (unsigned)(c - '0');
		if (v > 1000000)
			return 0;
		c = fgetc(f);
	}
	*value = v;
	return 1;
}

static RImage *loadPAM(FILE *f)
{
	char line[128];
	unsigned w = 0, h = 0, depth = 0, maxval = 255, x, y, k;
	RImage *img;

	while (fgets(line, sizeof(line), f)) {
		if (line[0] == '#')
			continue;
		if (strncmp(line, "ENDHDR", 6) == 0)
			break;
		sscanf(line, "WIDTH %u", &w);
		sscanf(line, "HEIGHT %u", &h);
		sscanf(line, "DEPTH %u", &depth);
		sscanf(line, "MAXVAL %u", &maxval);
	}
	if (w == 0 || h == 0 || depth < 1 || depth > 4 || maxval == 0 || maxval > 65535) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	img = RCreateImage(w, h, depth == 2 || depth == 4);
	if (img == NULL)
		return NULL;
	/* RGB or RGBA of a byte a sample (the backgrounds kept in the cache): the file is the image's layout */
	if (maxval == 255 && (depth == 3 || depth == 4)) {
		size_t len = (size_t)w * h * depth;

		if (fread(img->data, 1, len, f) != len) {
			RReleaseImage(img);
			RErrorCode = RERR_READ;
			return NULL;
		}
		return img;
	}
	{
		/* a row at a time; samples of two bytes (big-endian) past 255, as djxl writes them */
		unsigned bytes = maxval > 255 ? 2 : 1, bpp = depth == 2 || depth == 4 ? 4 : 3;
		size_t rowBytes = (size_t)w * depth * bytes;
		unsigned char *row = malloc(rowBytes);

		if (row == NULL) {
			RReleaseImage(img);
			RErrorCode = RERR_NOMEMORY;
			return NULL;
		}
		for (y = 0; y < h; y++) {
			unsigned char *out = img->data + (size_t)y * w * bpp;

			if (fread(row, 1, rowBytes, f) != rowBytes) {
				free(row);
				RReleaseImage(img);
				RErrorCode = RERR_READ;
				return NULL;
			}
			for (x = 0; x < w; x++) {
				unsigned s[4] = { 0, 0, 0, 255 };

				for (k = 0; k < depth; k++) {
					const unsigned char *p = row + ((size_t)x * depth + k) * bytes;
					unsigned v = bytes == 2 ? (unsigned)(p[0] << 8 | p[1]) : p[0];

					s[k] = maxval == 255 ? v : (v * 255u + maxval / 2) / maxval;
				}
				if (depth <= 2) {
					out[0] = out[1] = out[2] = (unsigned char)s[0];
					if (bpp == 4)
						out[3] = (unsigned char)(depth == 2 ? s[1] : 255);
				} else {
					out[0] = (unsigned char)s[0];
					out[1] = (unsigned char)s[1];
					out[2] = (unsigned char)s[2];
					if (bpp == 4)
						out[3] = (unsigned char)(depth == 4 ? s[3] : 255);
				}
				out += bpp;
			}
		}
		free(row);
	}
	return img;
}

RImage *R_LoadPNM(const char *file)
{
	FILE *f = fopen(file, "rb");
	unsigned w, h, maxval = 1, x, y;
	int kind;
	RImage *img = NULL;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return NULL;
	}
	if (fgetc(f) != 'P') {
		fclose(f);
		RErrorCode = RERR_BADFORMAT;
		return NULL;
	}
	kind = fgetc(f) - '0';
	if (kind == 7) {
		img = loadPAM(f);
		fclose(f);
		return img;
	}
	if (kind < 1 || kind > 6 || !pnmInt(f, &w) || !pnmInt(f, &h) ||
	    (kind != 1 && kind != 4 && (!pnmInt(f, &maxval) || maxval == 0 || maxval > 65535))) {
		fclose(f);
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	img = RCreateImage(w, h, 0);
	if (img == NULL) {
		fclose(f);
		return NULL;
	}
	/*
	 * Binary, a byte a sample (the pictures saved here, the backgrounds
	 * among them): read a row at a time, not a sample at a time
	 */
	if ((kind == 5 || kind == 6) && maxval <= 255) {
		size_t rowLen = (size_t)w * (kind == 6 ? 3 : 1);
		unsigned char *row = kind == 6 && maxval == 255 ? NULL : malloc(rowLen);

		if (row == NULL && !(kind == 6 && maxval == 255))
			goto fail;
		for (y = 0; y < h; y++) {
			unsigned char *out = img->data + (size_t)y * w * 3, *in = row ? row : out;

			if (fread(in, 1, rowLen, f) != rowLen) {
				free(row);
				goto fail;
			}
			if (row == NULL)
				continue;	/* RGB of 0 to 255: as it is */
			for (x = 0; x < w; x++) {
				if (kind == 6) {
					out[3 * x] = (unsigned char)(row[3 * x] * 255u / maxval);
					out[3 * x + 1] = (unsigned char)(row[3 * x + 1] * 255u / maxval);
					out[3 * x + 2] = (unsigned char)(row[3 * x + 2] * 255u / maxval);
				} else {
					out[3 * x] = out[3 * x + 1] = out[3 * x + 2] = (unsigned char)(row[x] * 255u / maxval);
				}
			}
		}
		free(row);
		fclose(f);
		return img;
	}

	for (y = 0; y < h; y++) {
		int bitBuf = 0, bits = 0;

		for (x = 0; x < w; x++) {
			unsigned v[3] = { 0, 0, 0 };
			int k, n = (kind == 3 || kind == 6) ? 3 : 1;
			RColor c;

			for (k = 0; k < n; k++) {
				if (kind == 4) {
					if (bits == 0) {
						bitBuf = fgetc(f);
						bits = 8;
					}
					bits--;
					v[k] = ((bitBuf >> bits) & 1) ? 0 : 255;
				} else if (kind == 1) {
					int ch = pnmSkip(f);

					v[k] = ch == '1' ? 0 : 255;
				} else if (kind <= 3) {
					if (!pnmInt(f, &v[k]))
						goto fail;
					v[k] = v[k] * 255u / maxval;
				} else if (maxval > 255) {
					int hi = fgetc(f), lo = fgetc(f);

					if (lo == EOF)
						goto fail;
					v[k] = (((unsigned)hi << 8) | (unsigned)lo) * 255u / maxval;
				} else {
					int ch = fgetc(f);

					if (ch == EOF)
						goto fail;
					v[k] = (unsigned)ch * 255u / maxval;
				}
			}
			if (n == 1)
				v[1] = v[2] = v[0];
			c.red = (unsigned char)v[0];
			c.green = (unsigned char)v[1];
			c.blue = (unsigned char)v[2];
			c.alpha = 255;
			ROperatePixel(img, RClearOperation, (int)x, (int)y, &c);
		}
	}
	fclose(f);
	return img;

fail:
	fclose(f);
	RReleaseImage(img);
	RErrorCode = RERR_READ;
	return NULL;
}

int R_SavePNM(RImage *image, const char *file)
{
	FILE *f = fopen(file, "wb");
	int ok = 1, x, y;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return 0;
	}
	if (image->format == RRGBAFormat)
		fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",
			image->width, image->height);
	else
		fprintf(f, "P6\n%d %d\n255\n", image->width, image->height);
	for (y = 0; y < image->height && ok; y++)
		for (x = 0; x < image->width && ok; x++) {
			RColor c;
			unsigned char px[4];

			RGetPixel(image, x, y, &c);
			px[0] = c.red;
			px[1] = c.green;
			px[2] = c.blue;
			px[3] = c.alpha;
			if (fwrite(px, 1, (size_t)R_BPP(image), f) != (size_t)R_BPP(image))
				ok = 0;
		}
	if (fclose(f) != 0)
		ok = 0;
	if (!ok)
		RErrorCode = RERR_WRITE;
	return ok;
}

/* ------------------------------------------------------------------ */
/* XPM                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
	char *chars;
	RColor color;
} XPMColor;

static int parseXPMColor(const char *spec, RColor *color)
{
	/* spec: "<key> <value> [<key> <value> ...]"; prefer the "c" key */
	const char *keys[] = { "c", "g", "g4", "m", "s" };
	char *copy = malloc(strlen(spec) + 1), *tok, *tokens[64];
	int ntok = 0, k, i, ok = 0;

	if (copy == NULL)
		return 0;
	strcpy(copy, spec);
	for (tok = strtok(copy, " \t"); tok && ntok < 64; tok = strtok(NULL, " \t"))
		tokens[ntok++] = tok;

	for (k = 0; k < 5 && !ok; k++) {
		for (i = 0; i + 1 < ntok; i++) {
			if (strcmp(tokens[i], keys[k]) == 0) {
				/* the value may be several words ("dark slate gray") */
				char value[128];
				int j;

				value[0] = 0;
				for (j = i + 1; j < ntok; j++) {
					int isKey = strcmp(tokens[j], "c") == 0 || strcmp(tokens[j], "m") == 0 ||
						strcmp(tokens[j], "g") == 0 || strcmp(tokens[j], "g4") == 0 ||
						strcmp(tokens[j], "s") == 0;

					if (isKey && j > i + 1)
						break;
					if (value[0])
						strncat(value, " ", sizeof(value) - strlen(value) - 1);
					strncat(value, tokens[j], sizeof(value) - strlen(value) - 1);
				}
				if (strcasecmp(value, "None") == 0 || strcasecmp(value, "transparent") == 0) {
					color->red = color->green = color->blue = 0;
					color->alpha = 0;
					ok = 1;
				} else if (RParseColor(value, color)) {
					ok = 1;
				}
				break;
			}
		}
	}
	free(copy);
	return ok;
}

/* the characters of a pixel (at most 8) as one number */
static uint64_t xpmKey(const char *chars, int cpp)
{
	uint64_t k = 0;

	memcpy(&k, chars, (size_t)cpp);
	return k;
}

static size_t xpmSlot(uint64_t key, int bits)
{
	return (size_t)((key * 0x9e3779b97f4a7c15ull) >> (64 - bits));
}

static RImage *xpmFromLines(char **lines, int nlines)
{
	int w, h, ncolors, cpp, i, x, y, bits;
	XPMColor *colors;
	RImage *img;
	/*
	 * The colors by their characters: each pixel found in one look, not by
	 * going through them all (the widgets' images have thousands, and every
	 * program decodes them when it opens its screen)
	 */
	int *index;
	size_t slots, mask;

	if (nlines < 1 || sscanf(lines[0], "%d %d %d %d", &w, &h, &ncolors, &cpp) != 4 ||
	    w <= 0 || h <= 0 || ncolors <= 0 || cpp <= 0 || cpp > 8 || nlines < 1 + ncolors + h) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	colors = calloc((size_t)ncolors, sizeof(XPMColor));
	if (colors == NULL) {
		RErrorCode = RERR_NOMEMORY;
		return NULL;
	}
	for (i = 0; i < ncolors; i++) {
		const char *line = lines[1 + i];

		if ((int)strlen(line) < cpp || !parseXPMColor(line + cpp, &colors[i].color)) {
			int k;

			for (k = 0; k < i; k++)
				free(colors[k].chars);
			free(colors);
			RErrorCode = RERR_BADIMAGEFILE;
			return NULL;
		}
		colors[i].chars = malloc((size_t)cpp + 1);
		memcpy(colors[i].chars, line, (size_t)cpp);
		colors[i].chars[cpp] = 0;
	}

	for (bits = 4; ((size_t)1 << bits) < (size_t)ncolors * 2; bits++)
		;
	slots = (size_t)1 << bits;
	mask = slots - 1;
	index = malloc(slots * sizeof(int));
	img = index ? RCreateImage((unsigned)w, (unsigned)h, 1) : NULL;
	if (img != NULL) {
		size_t k;

		for (k = 0; k < slots; k++)
			index[k] = -1;
		for (i = 0; i < ncolors; i++) {
			uint64_t key = xpmKey(colors[i].chars, cpp);

			for (k = xpmSlot(key, bits); index[k] >= 0; k = (k + 1) & mask)
				if (xpmKey(colors[index[k]].chars, cpp) == key)
					break;	/* the same characters twice: the first one counts */
			if (index[k] < 0)
				index[k] = i;
		}
		for (y = 0; y < h; y++) {
			const char *row = lines[1 + ncolors + y];
			size_t rowLen = strlen(row);

			for (x = 0; x < w && (size_t)((x + 1) * cpp) <= rowLen; x++) {
				uint64_t key = xpmKey(row + x * cpp, cpp);

				for (k = xpmSlot(key, bits); index[k] >= 0; k = (k + 1) & mask)
					if (xpmKey(colors[index[k]].chars, cpp) == key) {
						ROperatePixel(img, RClearOperation, x, y, &colors[index[k]].color);
						break;
					}
			}
		}
	} else if (index == NULL) {
		RErrorCode = RERR_NOMEMORY;
	}
	free(index);
	for (i = 0; i < ncolors; i++)
		free(colors[i].chars);
	free(colors);
	return img;
}

RImage *RCreateImageFromXPMData(char **xpmData)
{
	int n = 0, w, h, ncolors, cpp;

	if (xpmData == NULL || xpmData[0] == NULL ||
	    sscanf(xpmData[0], "%d %d %d %d", &w, &h, &ncolors, &cpp) != 4) {
		RErrorCode = RERR_BADIMAGEFILE;
		return NULL;
	}
	n = 1 + ncolors + h;
	return xpmFromLines(xpmData, n);
}

RImage *R_LoadXPM(const char *file)
{
	FILE *f = fopen(file, "rb");
	char **lines = NULL, *buf = NULL;
	int nlines = 0, cap = 0, i;
	size_t blen = 0, bcap = 0;
	int c, inString = 0, inComment = 0, prev = 0;
	RImage *img;

	if (f == NULL) {
		RErrorCode = RERR_OPEN;
		return NULL;
	}
	/* collect the C string literals of the file */
	while ((c = fgetc(f)) != EOF) {
		if (inComment) {
			if (prev == '*' && c == '/')
				inComment = 0;
			prev = c;
			continue;
		}
		if (!inString) {
			if (prev == '/' && c == '*') {
				inComment = 1;
				prev = 0;
				continue;
			}
			if (c == '"') {
				inString = 1;
				blen = 0;
			}
			prev = c;
			continue;
		}
		if (c == '\\') {
			c = fgetc(f);
			if (c == EOF)
				break;
		} else if (c == '"') {
			inString = 0;
			if (nlines == cap) {
				cap = cap ? cap * 2 : 64;
				lines = realloc(lines, sizeof(char *) * (size_t)cap);
			}
			lines[nlines] = malloc(blen + 1);
			memcpy(lines[nlines], buf ? buf : "", blen);
			lines[nlines][blen] = 0;
			nlines++;
			prev = 0;
			continue;
		}
		if (blen + 1 >= bcap) {
			bcap = bcap ? bcap * 2 : 256;
			buf = realloc(buf, bcap);
		}
		buf[blen++] = (char)c;
	}
	fclose(f);
	free(buf);
	img = xpmFromLines(lines, nlines);
	for (i = 0; i < nlines; i++)
		free(lines[i]);
	free(lines);
	return img;
}

int R_SaveXPM(RImage *image, const char *file)
{
	/* one character pair per distinct color, up to 92*92 colors */
	static const char digits[] =
		" .XoO+@#$%&*=-;:>,<1234567890qwertyuipasdfghjklzxcvbnmMNBVCZASDFGHJKLPIUYTREWQ!~^/()_`'][{}|";
	int ndig = (int)strlen(digits);
	unsigned long *palette = NULL;
	int ncolors = 0, cap = 0, x, y, i, ok = 1;
	FILE *f;

	for (y = 0; y < image->height; y++)
		for (x = 0; x < image->width; x++) {
			RColor c;
			unsigned long key;

			RGetPixel(image, x, y, &c);
			key = c.alpha < 128 ? 0xff000000UL :
				((unsigned long)c.red << 16) | ((unsigned long)c.green << 8) | c.blue;
			for (i = 0; i < ncolors; i++)
				if (palette[i] == key)
					break;
			if (i == ncolors) {
				if (ncolors >= ndig * ndig) {
					free(palette);
					RErrorCode = RERR_BADFORMAT;
					return 0;
				}
				if (ncolors == cap) {
					cap = cap ? cap * 2 : 64;
					palette = realloc(palette, sizeof(unsigned long) * (size_t)cap);
				}
				palette[ncolors++] = key;
			}
		}

	f = fopen(file, "w");
	if (f == NULL) {
		free(palette);
		RErrorCode = RERR_OPEN;
		return 0;
	}
	fprintf(f, "/* XPM */\nstatic char *image[] = {\n\"%d %d %d 2\",\n", image->width,
		image->height, ncolors);
	for (i = 0; i < ncolors; i++) {
		if (palette[i] == 0xff000000UL)
			fprintf(f, "\"%c%c c None\",\n", digits[i / ndig], digits[i % ndig]);
		else
			fprintf(f, "\"%c%c c #%06lx\",\n", digits[i / ndig], digits[i % ndig], palette[i]);
	}
	for (y = 0; y < image->height; y++) {
		fputc('"', f);
		for (x = 0; x < image->width; x++) {
			RColor c;
			unsigned long key;

			RGetPixel(image, x, y, &c);
			key = c.alpha < 128 ? 0xff000000UL :
				((unsigned long)c.red << 16) | ((unsigned long)c.green << 8) | c.blue;
			for (i = 0; i < ncolors; i++)
				if (palette[i] == key)
					break;
			fputc(digits[i / ndig], f);
			fputc(digits[i % ndig], f);
		}
		fprintf(f, "\"%s\n", y == image->height - 1 ? "" : ",");
	}
	fprintf(f, "};\n");
	if (fclose(f) != 0)
		ok = 0;
	free(palette);
	if (!ok)
		RErrorCode = RERR_WRITE;
	return ok;
}
