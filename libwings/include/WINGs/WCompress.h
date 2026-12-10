/*
 * WCompress.h -- checksums and the compression formats of libwings
 *
 * CRC-32 (ISO 3309, as ZIP, PNG and gzip use it), Adler-32 (RFC 1950),
 * raw deflate streams (RFC 1951) and zlib streams (RFC 1950), written and
 * read without zlib: the PNG pictures of libwings, and what a program
 * reads or writes of ZIP archives, the documents built on them and the
 * streams of PDF files. Brotli streams (RFC 7932), read only: WOFF2 fonts
 * and the "br" content coding of the web.
 *
 * Every buffer returned is malloc'ed and belongs to the caller (free()).
 * A result of zero bytes is still a valid pointer.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCOMPRESS_H_
#define _WCOMPRESS_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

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

/*
 * A Brotli stream (RFC 7932) decoded, *outSize bytes: what WOFF2 fonts
 * and the "br" content coding hold. maxOut as WMInflate. NULL when the
 * stream is damaged, ends early or gives more than maxOut.
 */
unsigned char *WMBrotliDecode(const void *data, size_t size, size_t maxOut, size_t *outSize);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
