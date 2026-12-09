/*
 * testplatform.h -- a platform for the tests of the engine (webplatformP.h)
 *
 * What the tests ask of the system, answered without one: the bidi
 * classes of the scripts the tests write in (Latin letters strong left
 * to right, Hebrew strong right to left, Arabic letters AL, digits
 * European numbers, white space and the rest neutral). Nothing of the
 * machine the tests run on is read.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SEXTANT_TESTPLATFORM_H
#define SEXTANT_TESTPLATFORM_H

#include "webplatformP.h"

static W_WebBidiClass testBidiClass(void *data, unsigned c)
{
	(void)data;
	if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xc0 && c <= 0x24f && c != 0xd7 && c != 0xf7))
		return W_WebBidiL;
	if (c >= '0' && c <= '9')
		return W_WebBidiEN;
	if (c >= 0x5d0 && c <= 0x5ff)
		return W_WebBidiR;
	if (c >= 0x620 && c <= 0x64a)
		return W_WebBidiAL;
	if (c == ' ' || c == '\t')
		return W_WebBidiWS;
	if (c == '\n' || c == '\r')
		return W_WebBidiB;
	return W_WebBidiON;
}

static const W_WebPlatform bidiPlatform = { .bidiClass = testBidiClass };

#endif
