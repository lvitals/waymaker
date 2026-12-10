/*
 * SXUnicode.h -- Sextant's UTF-8: code points read and written
 *
 * The engine's text is UTF-8 everywhere; these are its decoder and
 * encoder, for whoever builds on it (the document engine) to read and
 * write text the same way.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXUNICODE_H
#define SEXTANT_SXUNICODE_H

#include <stddef.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

/* the longest UTF-8 sequence of a code point, in bytes */
#define SX_UTF8_MAX 4

/* the character U+FFFD, what replaces what cannot be read */
#define SX_REPLACEMENT_CHARACTER 0xFFFD

/*
 * The code point of the UTF-8 sequence at s (len bytes there), in
 * *codepoint; the bytes it takes. An invalid sequence (a stray or
 * missing continuation byte, an overlong form, a surrogate, past
 * U+10FFFF) gives U+FFFD and the bytes up to where it went wrong, at
 * least one; len 0 gives 0.
 */
int SXUtf8Decode(const char *s, size_t len, unsigned *codepoint);

/* codepoint written in UTF-8 into out (SX_UTF8_MAX bytes at least, no NUL put): the bytes written. A surrogate or
 * a value past U+10FFFF is written as U+FFFD */
int SXUtf8Encode(unsigned codepoint, char *out);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
