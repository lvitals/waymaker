/*
 * webportP.h -- Sextant's platform on libwings (private; webportwings.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_WEBPORTP_H
#define WINGS_WEBPORTP_H

#include <Sextant/SXPlatform.h>

/* the installed fonts (fontdb.c), file: URLs, the colors of the palette, the sizes of the pictures wraster
 * decodes, the bidi classes of WBidi.h: one table for the life of the program */
const SXPlatform *W_WingsWebPlatform(void);

#endif
