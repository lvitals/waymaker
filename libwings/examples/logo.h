/*
 * logo.h -- the GNUstep logo of logo.xpm, drawn from its shapes
 *
 * A black disc with its bottom and right corners squared and a white step
 * inside it, in the 45 units of the original picture; each pixel takes 4 x 4
 * samples, so the edges are smooth at any size.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LOGO_H
#define LOGO_H

#include <WINGs/WINGs.h>

/* 0: outside, 1: black, 2: white */
static int logoAt(double x, double y)
{
	double dx = x - 22.5, dy = y - 22.5, d2 = dx * dx + dy * dy;

	if (x < 0 || y < 0 || x >= 45 || y >= 45)
		return 0;
	if (d2 < 20.8 * 20.8 && ((x >= 30 && y >= 8.5) || (x >= 15.5 && y >= 23)))
		return 2;
	if (d2 < 22.5 * 22.5 || (x >= 29 && y >= 7) || y >= 37)
		return 1;
	return 0;
}

static RImage *createLogoImage(int size)
{
	RImage *img = RCreateImage((unsigned)size, (unsigned)size, 1);
	double unit = 45.0 / size;
	int x, y, sx, sy;

	if (img == NULL)
		return NULL;
	for (y = 0; y < size; y++) {
		for (x = 0; x < size; x++) {
			unsigned char *px = img->data + ((size_t)y * (size_t)size + (size_t)x) * 4;
			int black = 0, white = 0;

			for (sy = 0; sy < 4; sy++) {
				for (sx = 0; sx < 4; sx++) {
					int k = logoAt((x + (sx + 0.5) / 4) * unit, (y + (sy + 0.5) / 4) * unit);

					black += k == 1;
					white += k == 2;
				}
			}
			px[0] = px[1] = px[2] = (unsigned char)(black + white ? 255 * white / (black + white) : 0);
			px[3] = (unsigned char)(255 * (black + white) / 16);
		}
	}
	return img;
}

#endif
