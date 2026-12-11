/*
 * jsnumber.c -- the values of ECMAScript's numeric literals
 *
 * A decimal's value is the double nearest it, ties to even (6.1.6.1,
 * 12.9.3.3: RoundMVResult). The C library's strtod rounds so; only its
 * decimal point is the locale's, so the digits are given to it as an
 * integer and an exponent, with no point. The digits of a power-of-two
 * radix are rounded here: the first 53 significant bits, the next one
 * and whether any other is set.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "jsP.h"
#include "webbaseP.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPONENT_LIMIT 100000000L	/* past it the value is 0 or infinite whatever the digits */

double W_JSDecimalToDouble(const char *text, size_t length)
{
	char *buffer = SX_Alloc(length + 32), *out = buffer;
	long exponent = 0, written = 0;
	int afterPoint = 0, any = 0;
	size_t i = 0;
	double value;

	for (; i < length; i++) {
		char c = text[i];

		if (c >= '0' && c <= '9') {
			/* leading zeros left out, so that the count of digits is the significant ones' */
			if (c != '0' || any) {
				*out++ = c;
				any = 1;
			}
			if (afterPoint)
				exponent--;
		} else if (c == '.') {
			afterPoint = 1;
		} else {
			break;
		}
	}
	if (i < length && (text[i] == 'e' || text[i] == 'E')) {
		int sign = 1;

		i++;
		if (i < length && (text[i] == '+' || text[i] == '-'))
			sign = text[i++] == '-' ? -1 : 1;
		for (; i < length && text[i] >= '0' && text[i] <= '9'; i++)
			if (written < EXPONENT_LIMIT)
				written = written * 10 + (text[i] - '0');
		exponent += sign * written;
	}
	if (!any) {
		SX_Free(buffer);
		return 0;
	}
	if (exponent > EXPONENT_LIMIT)
		exponent = EXPONENT_LIMIT;
	if (exponent < -EXPONENT_LIMIT - (long)length)
		exponent = -EXPONENT_LIMIT - (long)length;
	sprintf(out, "e%ld", exponent);
	value = strtod(buffer, NULL);
	SX_Free(buffer);
	return value;
}

static int digitValue(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

double W_JSRadixToDouble(const char *digits, size_t length, int radix)
{
	int bitsPerDigit = radix == 16 ? 4 : radix == 8 ? 3 : 1;
	uint64_t mantissa = 0;		/* the first 54 significant bits: 53 kept, one to round by */
	int kept = 0, sticky = 0;
	long dropped = 0;		/* the bits past the 54 */
	double value;

	for (size_t i = 0; i < length; i++) {
		int d = digitValue(digits[i]);

		if (d < 0 || d >= radix)
			continue;
		for (int b = bitsPerDigit - 1; b >= 0; b--) {
			int bit = (d >> b) & 1;

			if (kept == 0 && bit == 0)
				continue;
			if (kept < 54) {
				mantissa = mantissa << 1 | (uint64_t)bit;
				kept++;
			} else {
				sticky |= bit;
				if (dropped < LONG_MAX)
					dropped++;
			}
		}
	}
	if (kept == 54) {
		/* ties to even: up when the bit after is set and anything past it, or the last kept bit is */
		int half = (int)(mantissa & 1);

		mantissa >>= 1;
		dropped++;
		if (half && (sticky || (mantissa & 1)))
			mantissa++;
	}
	value = ldexp((double)mantissa, dropped > INT_MAX ? INT_MAX : (int)dropped);
	return value;
}
