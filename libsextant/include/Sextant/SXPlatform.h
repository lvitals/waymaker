/*
 * SXPlatform.h -- what Sextant, the web engine, asks of the system it runs on
 *
 * The engine (encodings, URLs, HTML, XML, the DOM, CSS, layout, painting)
 * never builds on what depends on where it runs: the fonts installed (as
 * SXFont, SXGraphics.h), the files and the network, the pictures (their
 * sizes, their pixels), the colors of the desktop, the Unicode data it
 * does not carry (bidi classes). Whoever embeds it fills in an SXPlatform, a table of
 * operations, as WebKit's ports fill in its platform layer, and hands it
 * to the engine: the program that embeds it gives one (its fonts, local
 * files, its colors, its bidi classes, its compression, its picture
 * codecs), a test gives its own.
 *
 * Every operation may be NULL: the engine then goes without (no installed
 * font, no resource but data: URLs, no system color). What an operation
 * returns, and how long it lives, is said beside it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXPLATFORM_H
#define SEXTANT_SXPLATFORM_H

#include <stddef.h>
#include <stdint.h>

#include <Sextant/SXGraphics.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/* the system colors of CSS Color 4 (6.2), what the deprecated ones stand for (appendix A) after them */
typedef enum {
	SXSystemAccentColor, SXSystemAccentColorText, SXSystemActiveText, SXSystemButtonBorder,
	SXSystemButtonFace, SXSystemButtonText, SXSystemCanvas, SXSystemCanvasText, SXSystemField,
	SXSystemFieldText, SXSystemGrayText, SXSystemHighlight, SXSystemHighlightText, SXSystemLinkText,
	SXSystemMark, SXSystemMarkText, SXSystemSelectedItem, SXSystemSelectedItemText, SXSystemVisitedText,
	SXSystemColorCount
} SXSystemColor;

/* the style of a face asked for: flags */
enum {
	SXFontBold = 1,
	SXFontItalic = 2
};

/*
 * The Bidi_Class of a character (UAX #9, Table 4), as the platform knows
 * it from the Unicode Character Database
 */
typedef enum {
	SXBidiL, SXBidiR, SXBidiAL,				/* strong */
	SXBidiEN, SXBidiES, SXBidiET, SXBidiAN, SXBidiCS, SXBidiNSM, SXBidiBN,	/* weak */
	SXBidiB, SXBidiS, SXBidiWS, SXBidiON,		/* neutral */
	SXBidiLRE, SXBidiLRO, SXBidiRLE, SXBidiRLO, SXBidiPDF,	/* explicit */
	SXBidiLRI, SXBidiRLI, SXBidiFSI, SXBidiPDI
} SXBidiClass;

/* how hard a compressor looks for repeated strings: the time against the size */
typedef enum {
	SXCompressFastest,	/* a short search: about the speed of copying */
	SXCompressDefault,	/* what zlib's level 6 gives */
	SXCompressSmallest	/* the longest search: for files written once and read often */
} SXCompressLevel;

/* the value a running CRC-32 starts from */
#define SX_CRC32_INITIAL ((uint32_t)0)

typedef struct SXPlatform {
	/*
	 * The installed face of family (any case) nearest to style (the
	 * SXFont* style flags), NULL when the family is not installed; *mono
	 * whether it is fixed pitch. The font is the platform's: it outlives
	 * every layout and is never freed by the engine.
	 */
	SXFont *(*findFont)(void *data, const char *family, int style, int *mono);
	/* an installed face with a glyph for codepoint (a fixed pitch one first when mono), the glyph in *glyph; NULL
	 * when none has it. The platform's, as findFont's */
	SXFont *(*fallbackFont)(void *data, unsigned codepoint, int mono, unsigned *glyph);
	/* the installed family the generic families stand for: the monospace one (mono) or the interface one; NULL
	 * when none is installed */
	const char *(*genericFamily)(void *data, int mono);
	/*
	 * The bytes an absolute URL points to, malloc'ed (the engine frees
	 * them, or gives them back: releaseLoaded), their count in *size;
	 * NULL when they cannot be had (a scheme the platform does not read,
	 * a file that is not there). data: URLs never come here: the engine
	 * reads them itself.
	 */
	unsigned char *(*load)(void *data, const char *url, size_t *size);
	/*
	 * The bytes load gave, which the engine is done with: a platform that
	 * keeps them (what it fetched) gives them to the engine without a
	 * copy, which only reads them, and is told here. NULL: the engine
	 * frees them.
	 */
	void (*releaseLoaded)(void *data, unsigned char *bytes);
	/*
	 * Whether the bytes of url, which load did not give, are on their way
	 * (a platform that loads in the background and lays the page out again
	 * when they come): the engine then waits for them rather than taking
	 * the next of a list (a @font-face's src). NULL: none ever is.
	 */
	int (*loading)(void *data, const char *url);
	/* a system color (CSS Color 4, 6.2) in sRGB, 0 to 1: 0 when the platform has none for it */
	int (*systemColor)(void *data, SXSystemColor which, double rgba[4]);
	/*
	 * What the bytes of an image are: its natural width and height in CSS
	 * px and their ratio (CSS Images 3, 5.1: a dimension it has none of
	 * below 0, no ratio 0), read from its header without decoding it. 0
	 * when they are no picture the platform's drawing device decodes:
	 * the engine then shows no image.
	 */
	int (*imageSize)(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
			 double *ratio);
	/* the Bidi_Class of a code point (the auto directionality of :dir(), later the bidi algorithm); NULL: every
	 * character is taken as ON, none strong */
	SXBidiClass (*bidiClass)(void *data, unsigned codepoint);

	/* ---- Compression (the document engine's archives; NULL: the formats that need it cannot be read or written) ---- */

	/*
	 * A raw deflate stream (RFC 1951) decoded, malloc'ed, *outSize bytes;
	 * maxOut bounds it (0: none), a stream that gives more an error.
	 * *consumed (may be NULL) the bytes the stream took, to the end of its
	 * last block. NULL when it is damaged or too large.
	 */
	unsigned char *(*inflate)(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize,
				  size_t *consumed);
	/* the first count bytes a deflate stream gives (fewer when shorter), decoding no further; NULL when they cannot
	 * be decoded */
	unsigned char *(*inflatePrefix)(void *data, const void *bytes, size_t size, size_t count, size_t *outSize);
	/*
	 * A Brotli stream (RFC 7932) decoded, malloc'ed, *outSize bytes;
	 * maxOut bounds it as inflate's. NULL when it is damaged or too large.
	 * The web engine's WOFF 2.0 fonts: NULL here, they are passed over
	 * for the next source of their @font-face.
	 */
	unsigned char *(*brotliDecode)(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize);
	/* bytes compressed as raw deflate, malloc'ed, *outSize bytes; NULL when memory runs out */
	unsigned char *(*deflate)(void *data, const void *bytes, size_t size, SXCompressLevel level, size_t *outSize);
	/* crc (SX_CRC32_INITIAL for the first piece) continued over size bytes: the CRC-32 of ISO 3309, ZIP's and 7z's */
	uint32_t (*crc32)(void *data, uint32_t crc, const void *bytes, size_t size);

	/* ---- Pictures (the document engine's books of pictures; NULL: no archive is read as one, none is turned) ---- */

	/*
	 * The format of the bytes of a picture, told from their start (its
	 * first kilobyte is enough): its usual short name in capitals ("PNG",
	 * "JPEG", "GIF", "WEBP", "JXL", "AVIF", "HEIC", "SVG", "BMP", "TIFF"...),
	 * a string of the platform's that outlives every document; NULL when
	 * they are no picture the platform knows. Its size: imageSize.
	 */
	const char *(*imageFormat)(void *data, const unsigned char *bytes, size_t size);
	/*
	 * The picture turned quarterTurns (1 to 3) quarters clockwise and
	 * encoded again, malloc'ed, *outSize bytes: in its own format when the
	 * platform writes that one, else in one it writes (its format then
	 * told by imageFormat). NULL when it cannot be decoded or memory runs
	 * out.
	 */
	unsigned char *(*turnImage)(void *data, const unsigned char *bytes, size_t size, int quarterTurns,
				    size_t *outSize);
	/*
	 * Pixels (RGBA, 8 bits a channel, alpha not premultiplied, rows top
	 * down) encoded in a format the platform writes (told by
	 * imageFormat), malloc'ed, *outSize bytes. NULL when memory runs out.
	 * A book of pictures written from a document of another format.
	 */
	unsigned char *(*encodeImage)(void *data, const unsigned char *rgba, int width, int height, size_t *outSize);

	/* ---- Drawing pictures (the raster device, SXRaster.h; NULL: no image is drawn into pixels) ---- */

	/*
	 * The pixels of a picture (RGBA as encodeImage's), malloc'ed (the
	 * engine frees them), *outWidth x *outHeight of them. A picture made
	 * of pixels gives its own, none when it has more than maxPixels (a
	 * few bytes may ask for gigabytes); a vector one (SVG) is drawn at
	 * width x height and sets *scalable, and is asked for again when it
	 * is drawn at another size. NULL when the bytes are no picture the
	 * platform decodes or memory runs out.
	 */
	unsigned char *(*decodeImage)(void *data, const unsigned char *bytes, size_t size, int width, int height,
				      double maxPixels, int *outWidth, int *outHeight, int *scalable);
	/*
	 * The pixels decodeImage gave, no longer drawn from (the image they
	 * were decoded for is cleared, or drawn at another size): a platform
	 * that keeps its own (a cache of what it decoded) gives them to the
	 * engine without a copy, which only reads them, and is told here when
	 * the engine is done.
	 * NULL: the engine frees them. data stays valid while an image
	 * decoded with it remains.
	 */
	void (*releaseImage)(void *data, unsigned char *rgba);
	/*
	 * Whether decodeImage decodes pictures of a MIME type ("image/webp",
	 * parameters and all, as a document names it): a <picture>'s sources
	 * of a type it does not are passed over for the next (HTML, 4.8.4.3).
	 * NULL: every type is taken.
	 */
	int (*decodesImageType)(void *data, const char *mimeType);

	/* ---- The fonts of a document (@font-face; NULL: only the installed ones are used) ---- */

	/*
	 * A font from the bytes of a font file (TrueType or OpenType: a WOFF
	 * file the engine has unpacked to those), kept by the platform (the
	 * engine frees the bytes after the call); NULL when they are no font
	 * it reads. Given back with closeFont when the layout that asked for
	 * it goes.
	 */
	SXFont *(*openFont)(void *data, const unsigned char *bytes, size_t size);
	void (*closeFont)(void *data, SXFont *font);
	void *data;
} SXPlatform;

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
