/* UTF-8, and the columns of a character (utf8.h). */
#include <string.h>
#include "utf8.h"

int
utf8_encode(rune c, char *s)
{
	if(c < 0x80) {
		s[0] = (char)c;
		return 1;
	}
	if(c < 0x800) {
		s[0] = (char)(0xC0 | c >> 6);
		s[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if(c < 0x10000) {
		s[0] = (char)(0xE0 | c >> 12);
		s[1] = (char)(0x80 | (c >> 6 & 0x3F));
		s[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	s[0] = (char)(0xF0 | c >> 18);
	s[1] = (char)(0x80 | (c >> 12 & 0x3F));
	s[2] = (char)(0x80 | (c >> 6 & 0x3F));
	s[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

rune
utf8_decode(const char *s, int n, int *len)
{
	const unsigned char *p = (const unsigned char *)s;
	int k, i;
	rune c;

	if(p[0] < 0x80) {
		*len = 1;
		return p[0];
	}
	if(p[0] >= 0xF0 && p[0] < 0xF5) {
		k = 3;
		c = p[0] & 7;
	} else if(p[0] >= 0xE0 && p[0] < 0xF0) {
		k = 2;
		c = p[0] & 15;
	} else if(p[0] >= 0xC2 && p[0] < 0xE0) {
		k = 1;
		c = p[0] & 31;
	} else {
		*len = 1;
		return 0xFFFD;
	}
	for(i = 1; i <= k; i++) {
		if(i >= n || (p[i] & 0xC0) != 0x80) {
			*len = 1;
			return 0xFFFD;
		}
		c = c << 6 | (p[i] & 0x3F);
	}
	*len = k + 1;
	return c;
}

int
cwidth(rune c)
{
	if(c < 0x300)
		return 1;
	if((c >= 0x300 && c < 0x370) || (c >= 0x200B && c <= 0x200F) ||
	   (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1AB0 && c < 0x1B00) ||
	   (c >= 0x20D0 && c < 0x2100))
		return 0;	/* the combining marks */
	if((c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) ||
	   (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
	   (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
	   (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) ||
	   (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD))
		return 2;
	return 1;
}

int
utf8_width(const char *s)
{
	int n = (int)strlen(s), i = 0, len, w = 0;

	while(i < n) {
		w += cwidth(utf8_decode(s + i, n - i, &len));
		i += len;
	}
	return w;
}
