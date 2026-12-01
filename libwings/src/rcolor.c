/*
 * rcolor.c -- color space conversion and color name parsing
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rasterP.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

void RRGBtoHSV(const RColor *color, RHSVColor *hsv)
{
	int r = color->red, g = color->green, b = color->blue;
	int max = r, min = r, delta, h = 0;

	if (g > max)
		max = g;
	if (b > max)
		max = b;
	if (g < min)
		min = g;
	if (b < min)
		min = b;
	delta = max - min;

	hsv->value = (unsigned char)max;
	hsv->saturation = (unsigned char)(max == 0 ? 0 : (delta * 255) / max);
	if (delta == 0) {
		hsv->hue = 0;
		return;
	}
	if (r == max)
		h = (60 * (g - b)) / delta;
	else if (g == max)
		h = 120 + (60 * (b - r)) / delta;
	else
		h = 240 + (60 * (r - g)) / delta;
	if (h < 0)
		h += 360;
	hsv->hue = (unsigned short)(h % 360);
}

void RHSVtoRGB(const RHSVColor *hsv, RColor *rgb)
{
	int h = hsv->hue % 360, s = hsv->saturation, v = hsv->value;
	int i, f, p, q, t;

	rgb->alpha = 255;
	if (s == 0) {
		rgb->red = rgb->green = rgb->blue = (unsigned char)v;
		return;
	}
	i = h / 60;
	f = h % 60;
	p = v * (255 - s) / 255;
	q = v * (255 - s * f / 60) / 255;
	t = v * (255 - s * (60 - f) / 60) / 255;
	switch (i) {
	case 0:
		rgb->red = (unsigned char)v; rgb->green = (unsigned char)t; rgb->blue = (unsigned char)p;
		break;
	case 1:
		rgb->red = (unsigned char)q; rgb->green = (unsigned char)v; rgb->blue = (unsigned char)p;
		break;
	case 2:
		rgb->red = (unsigned char)p; rgb->green = (unsigned char)v; rgb->blue = (unsigned char)t;
		break;
	case 3:
		rgb->red = (unsigned char)p; rgb->green = (unsigned char)q; rgb->blue = (unsigned char)v;
		break;
	case 4:
		rgb->red = (unsigned char)t; rgb->green = (unsigned char)p; rgb->blue = (unsigned char)v;
		break;
	default:
		rgb->red = (unsigned char)v; rgb->green = (unsigned char)p; rgb->blue = (unsigned char)q;
		break;
	}
}

static int hexDigit(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = tolower(c);
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

/* Reads `digits` hex digits and scales the value to 0-255. */
static int hexComponent(const char *s, int digits)
{
	int i, v = 0, max = 0;

	for (i = 0; i < digits; i++) {
		int d = hexDigit((unsigned char)s[i]);

		if (d < 0)
			return -1;
		v = v * 16 + d;
		max = max * 16 + 15;
	}
	return (v * 255 + max / 2) / max;
}

static int compareNamed(const void *key, const void *elem)
{
	return strcmp(key, ((const RNamedColor *)elem)->name);
}

int RParseColor(const char *spec, RColor *color)
{
	char name[64];
	size_t i, n = 0;
	const RNamedColor *found;

	if (spec == NULL)
		return 0;
	while (isspace((unsigned char)*spec))
		spec++;
	color->alpha = 255;

	if (spec[0] == '#') {
		size_t len = strlen(spec + 1);
		int digits, r, g, b;

		while (len > 0 && isspace((unsigned char)spec[len]))
			len--;
		if (len % 3 != 0 || len == 0 || len > 12)
			return 0;
		digits = (int)(len / 3);
		r = hexComponent(spec + 1, digits);
		g = hexComponent(spec + 1 + digits, digits);
		b = hexComponent(spec + 1 + 2 * digits, digits);
		if (r < 0 || g < 0 || b < 0)
			return 0;
		color->red = (unsigned char)r;
		color->green = (unsigned char)g;
		color->blue = (unsigned char)b;
		return 1;
	}

	if (strncmp(spec, "rgb:", 4) == 0) {
		const char *p = spec + 4;
		int comp[3], k;

		for (k = 0; k < 3; k++) {
			int digits = 0;

			while (hexDigit((unsigned char)p[digits]) >= 0)
				digits++;
			if (digits < 1 || digits > 4)
				return 0;
			comp[k] = hexComponent(p, digits);
			p += digits;
			if (k < 2) {
				if (*p != '/')
					return 0;
				p++;
			}
		}
		color->red = (unsigned char)comp[0];
		color->green = (unsigned char)comp[1];
		color->blue = (unsigned char)comp[2];
		return 1;
	}

	for (i = 0; spec[i] && n < sizeof(name) - 1; i++) {
		if (isspace((unsigned char)spec[i]))
			continue;
		name[n++] = (char)tolower((unsigned char)spec[i]);
	}
	name[n] = 0;
	found = bsearch(name, R_NamedColors, (size_t)R_NamedColorCount, sizeof(RNamedColor),
			compareNamed);
	if (found == NULL)
		return 0;
	color->red = found->red;
	color->green = found->green;
	color->blue = found->blue;
	return 1;
}
