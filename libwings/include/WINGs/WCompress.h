/*
 * WCompress.h -- checksums and the deflate compression of libwings
 *
 * CRC-32 (ISO 3309, as ZIP, PNG and gzip use it), Adler-32 (RFC 1950),
 * raw deflate streams (RFC 1951) and zlib streams (RFC 1950), and LZMA and
 * LZMA2 streams (the methods of 7-Zip and xz), written and read without
 * zlib or liblzma. PNG pictures, ZIP archives and the documents built
 * on them (comic books, EPUB, OpenDocument, XPS) and the streams of PDF
 * files all go through here.
 *
 * Every buffer returned is malloc'ed and belongs to the caller (free()).
 * A result of zero bytes is still a valid pointer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCOMPRESS_H_
#define _WCOMPRESS_H_

#include <stddef.h>
#include <stdint.h>

/* the value a running checksum starts from */
#define WMCrc32Initial ((uint32_t)0)
#define WMAdler32Initial ((uint32_t)1)

/* crc (WMCrc32Initial for the first piece) continued over size bytes of data */
uint32_t WMCrc32(uint32_t crc, const void *data, size_t size);
/* adler (WMAdler32Initial for the first piece) continued over size bytes of data */
uint32_t WMAdler32(uint32_t adler, const void *data, size_t size);

/* how hard the compressor looks for repeated strings: the time against the size */
typedef enum {
	WMCompressFastest,	/* a short search: about the speed of copying */
	WMCompressDefault,	/* what zlib's level 6 gives, at about its speed */
	WMCompressSmallest	/* the longest search: for files written once and read often */
} WMCompressLevel;

/*
 * Raw deflate (RFC 1951): the size bytes of data compressed, *outSize
 * bytes. Each block is written in the cheapest of the three kinds
 * (stored, fixed or dynamic Huffman codes), so incompressible data grows
 * by five bytes per 64 KiB at most. NULL when memory runs out.
 */
unsigned char *WMDeflate(const void *data, size_t size, WMCompressLevel level, size_t *outSize);

/*
 * Raw inflate: a deflate stream decoded, *outSize bytes. maxOut bounds
 * the result (0: no bound): a stream that would give more is an error,
 * which keeps a few bytes from filling the memory. *consumed (may be
 * NULL) is set to the bytes of data the stream took, up to the end of
 * its last block. NULL when the stream is damaged or too large.
 */
unsigned char *WMInflate(const void *data, size_t size, size_t maxOut, size_t *outSize, size_t *consumed);

/*
 * The first count bytes a deflate stream gives (fewer when it is
 * shorter), decoding no further: what a file starts with, to tell its
 * type without uncompressing all of it. NULL when they cannot be decoded.
 */
unsigned char *WMInflatePrefix(const void *data, size_t size, size_t count, size_t *outSize);

/* a zlib stream (RFC 1950): a two byte header, deflate data, the Adler-32 of the data */
unsigned char *WMZlibCompress(const void *data, size_t size, WMCompressLevel level, size_t *outSize);
/* a zlib stream decoded and its Adler-32 checked; maxOut as WMInflate */
unsigned char *WMZlibDecompress(const void *data, size_t size, size_t maxOut, size_t *outSize);

/* ------------------------------------------------------------------ */
/* LZMA and LZMA2                                                     */
/* ------------------------------------------------------------------ */

/* the properties of an LZMA stream as 7z keeps them: lc/lp/pb in one byte, the dictionary size */
#define WMLzmaPropertiesSize 5

/*
 * An LZMA stream decoded to exactly outSize bytes (the size 7z keeps
 * beside it); an end marker before that is accepted only at outSize.
 * NULL when the stream is damaged or its properties are not valid.
 */
unsigned char *WMLzmaDecode(const unsigned char properties[WMLzmaPropertiesSize], const void *data, size_t size,
			    size_t outSize);

/* an LZMA2 stream (chunks of LZMA and stored data) decoded to exactly outSize bytes; dictionaryProperty is
 * its one byte of properties */
unsigned char *WMLzma2Decode(unsigned char dictionaryProperty, const void *data, size_t size, size_t outSize);

/*
 * data compressed with LZMA, without an end marker (the reader knows the
 * size); properties receives the five bytes the decoder needs. NULL when
 * memory runs out or the data is 4 GiB or more (positions are kept in 32
 * bits; 7z splits larger files with LZMA2).
 */
unsigned char *WMLzmaEncode(const void *data, size_t size, WMCompressLevel level,
			    unsigned char properties[WMLzmaPropertiesSize], size_t *outSize);

#endif
