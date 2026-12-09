/*
 * sextant.c -- what Sextant.h says of the library itself
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/Sextant.h>

/* the parts of a version in one number: major * SX_VERSION_SCALE + minor */
#define SX_VERSION_SCALE 1000

int SXVersion(void)
{
	return SX_VERSION_MAJOR * SX_VERSION_SCALE + SX_VERSION_MINOR;
}
