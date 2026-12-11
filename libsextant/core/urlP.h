/*
 * urlP.h -- URL references resolved, data: URLs read (private; url.c)
 *
 * What a document links to (its images, style sheets, links) is a
 * reference relative to the URL of the document or of the style sheet it
 * is written in: resolved by RFC 3986, 5.2, after the clean-up of the
 * WHATWG URL Standard (tabs and line breaks dropped, the white space
 * around trimmed, backslashes as slashes in the special schemes). The
 * bytes of a data: URL (RFC 2397) read as the data: URL processor of the
 * WHATWG Fetch Standard reads them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_URLP_H
#define WINGS_URLP_H

#include <Sextant/SXPlatform.h>

#include <stddef.h>

/* reference resolved against base (NULL: none, the reference then cleaned up only): a new string (SX_Free) */
char *W_ResolveURL(const char *base, const char *reference);

/* whether a reference holds its own scheme ("http:", "data:"...): it is then resolved without a base */
int W_URLIsAbsolute(const char *reference);

/*
 * The bytes a data: URL holds (malloc'ed, their count in *size; a NUL
 * after them, not counted) and its media type in *type when type is not
 * NULL (SX_Free; "text/plain;charset=US-ASCII" when it names none). NULL
 * when url is not a data: URL or its base64 is not valid.
 */
unsigned char *W_ReadDataURL(const char *url, size_t *size, char **type);

/* bytes the engine read: given back to the platform when its load gave them (loaded), freed when the engine's own */
void W_ReleaseLoaded(const SXPlatform *platform, unsigned char *bytes, int loaded);

#endif
