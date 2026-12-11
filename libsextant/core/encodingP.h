/*
 * encodingP.h -- text encodings, as the WHATWG Encoding Standard defines
 * them (private; encoding.c, encodingdata.c)
 *
 * What a byte stream of a web page, a style sheet, an XML file or an
 * e-book says its characters are in: found by its label ("latin1",
 * "utf-8"...), by a byte order mark, or for HTML by the prescan of its
 * first bytes; then decoded to UTF-8, every error a U+FFFD, as browsers
 * decode.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_ENCODINGP_H
#define WINGS_ENCODINGP_H

#include <stddef.h>

#define W_ENCODING_HIGH_BYTES 128	/* the bytes 0x80 to 0xFF a single-byte index maps */
#define W_HTML_PRESCAN_BYTES 1024	/* how far the prescan of HTML looks for a <meta> charset */

typedef enum {
	W_EncodingKindUTF8,
	W_EncodingKindUTF16LE,
	W_EncodingKindUTF16BE,
	W_EncodingKindSingleByte,	/* ASCII, then the index for 0x80 to 0xFF */
	W_EncodingKindUserDefined,	/* x-user-defined: 0x80 to 0xFF as U+F780 to U+F7FF */
	W_EncodingKindReplacement,	/* replacement: what is unsafe to decode becomes one U+FFFD */
	W_EncodingKindUnsupported	/* the multi-byte CJK encodings: known by name, not decoded yet */
} W_EncodingKind;

/*
 * The tables hold no pointers (names in arrays of their own, indexes by
 * their row), so that a shared library loads them as they are, without
 * relocating them in every program. tools/genencodings checks the sizes.
 */
#define W_ENCODING_NAME_SIZE 16		/* the longest name ("x-mac-cyrillic") and its NUL, rounded up */
#define W_ENCODING_LABEL_SIZE 20	/* the longest label ("iso_8859-1:1987") and its NUL, rounded up */

typedef struct {
	char name[W_ENCODING_NAME_SIZE];	/* the standard's name: "windows-1252" */
	W_EncodingKind kind;
	int index;			/* single-byte: its row of W_EncodingIndexes; -1 for the others */
} W_Encoding;

typedef struct {
	char label[W_ENCODING_LABEL_SIZE];
	int encoding;			/* its place in W_Encodings */
} W_EncodingLabel;

/* encodingdata.c */
extern const unsigned short W_EncodingIndexes[][W_ENCODING_HIGH_BYTES];
extern const W_Encoding W_Encodings[];
extern const int W_EncodingCount;
extern const W_EncodingLabel W_EncodingLabels[];
extern const int W_EncodingLabelCount;

/* the encoding of a label, ASCII whitespace around it ignored and its case too ("get an encoding"); NULL: none */
const W_Encoding *W_EncodingForLabel(const char *label, size_t length);
const W_Encoding *W_EncodingUTF8(void);
/* the encoding a byte order mark at the start says, and the BOM's length; NULL when there is none */
const W_Encoding *W_EncodingFromBOM(const unsigned char *bytes, size_t size, size_t *bomLength);
/* an encoding the decoder reads (not one of the multi-byte ones still to come) */
int W_EncodingDecodes(const W_Encoding *encoding);

/*
 * bytes decoded to UTF-8, a new string (malloc) of *length bytes and a
 * NUL after them (the text may hold U+0000 too), every error a U+FFFD.
 * A byte order mark is not skipped: W_EncodingFromBOM tells how long it
 * is. NULL when memory runs out or the encoding is not decoded yet.
 */
char *W_DecodeText(const W_Encoding *encoding, const unsigned char *bytes, size_t size, size_t *length);

/*
 * text (UTF-8, length bytes) encoded (the Encoding Standard's encode, its
 * html error mode): a character the encoding cannot hold written as a
 * character reference, "&#1234;". The encoding's output encoding first:
 * UTF-16 and replacement are written as UTF-8, and so are those not
 * encoded yet (the multi-byte CJK ones). New bytes (malloc), *size of
 * them and a NUL after; NULL when memory runs out.
 */
unsigned char *W_EncodeText(const W_Encoding *encoding, const char *text, size_t length, size_t *size);

/* how sure an encoding of HTML is (the HTML Standard's confidence) */
typedef enum {
	W_EncodingTentative,	/* from the prescan or the default: a <meta> parsed later may change it */
	W_EncodingCertain	/* from a byte order mark or the transport (HTTP's Content-Type, a file's own) */
} W_EncodingConfidence;

/*
 * The encoding of an HTML byte stream (HTML Standard, 13.2.3.2): its
 * byte order mark, else the label the transport gives (NULL: none), else
 * the prescan of its first W_HTML_PRESCAN_BYTES for a <meta charset> or
 * http-equiv Content-Type, else windows-1252, the default of the
 * standard for documents of no locale. *confidence may be NULL.
 */
const W_Encoding *W_SniffHTMLEncoding(const unsigned char *bytes, size_t size, const char *transportLabel,
				      W_EncodingConfidence *confidence);

#endif
