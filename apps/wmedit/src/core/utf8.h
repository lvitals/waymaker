/* UTF-8, and the columns a character takes in a monospaced text (a
 * terminal's cells, or the advances of a monospaced font). */
#ifndef UTF8_H
#define UTF8_H

#include "../platform/platform.h"

/* c as UTF-8 at s (room for 4): its bytes */
int utf8_encode(rune c, char *s);
/* the character at s (n bytes there): its bytes at *len (1 for a byte that
 * is not UTF-8, decoded as U+FFFD) */
rune utf8_decode(const char *s, int n, int *len);
/* the columns of a character: 0 a combining mark, 2 a wide one, else 1 */
int cwidth(rune c);
/* the columns of the UTF-8 text s */
int utf8_width(const char *s);

#endif
