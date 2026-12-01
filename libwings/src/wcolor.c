/*
 * wcolor.c -- WMColor
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdio.h>

WMColor *WMCreateRGBAColor(WMScreen *scr, unsigned short red, unsigned short green,
			   unsigned short blue, unsigned short alpha, Bool exact)
{
	WMColor *color = wmalloc(sizeof(WMColor));

	(void)exact;	/* every color is exact on a true color buffer */
	color->screen = scr;
	color->refCount = 1;
	color->red = red;
	color->green = green;
	color->blue = blue;
	color->alpha = alpha;
	return color;
}

WMColor *WMCreateRGBColor(WMScreen *scr, unsigned short red, unsigned short green,
			  unsigned short blue, Bool exact)
{
	return WMCreateRGBAColor(scr, red, green, blue, 0xffff, exact);
}

WMColor *WMCreateColorWithRColor(WMScreen *scr, const RColor *c)
{
	return WMCreateRGBAColor(scr, (unsigned short)(c->red * 257), (unsigned short)(c->green * 257),
				 (unsigned short)(c->blue * 257), (unsigned short)(c->alpha * 257), True);
}

WMColor *WMCreateNamedColor(WMScreen *scr, const char *name, Bool exact)
{
	RColor c;

	if (!RParseColor(name, &c))
		return NULL;
	return WMCreateRGBColor(scr, (unsigned short)(c.red * 257), (unsigned short)(c.green * 257),
				(unsigned short)(c.blue * 257), exact);
}

RColor WMGetRColorFromColor(WMColor *color)
{
	RColor c;

	c.red = (unsigned char)(color->red >> 8);
	c.green = (unsigned char)(color->green >> 8);
	c.blue = (unsigned char)(color->blue >> 8);
	c.alpha = (unsigned char)(color->alpha >> 8);
	return c;
}

WMColor *WMRetainColor(WMColor *color)
{
	if (color)
		color->refCount++;
	return color;
}

void WMReleaseColor(WMColor *color)
{
	if (color == NULL || --color->refCount > 0)
		return;
	wfree(color);
}

void WMSetColorAlpha(WMColor *color, unsigned short alpha)
{
	color->alpha = alpha;
}

unsigned short WMRedComponentOfColor(WMColor *color)
{
	return color->red;
}

unsigned short WMGreenComponentOfColor(WMColor *color)
{
	return color->green;
}

unsigned short WMBlueComponentOfColor(WMColor *color)
{
	return color->blue;
}

unsigned short WMGetColorAlpha(WMColor *color)
{
	return color->alpha;
}

char *WMGetColorRGBDescription(WMColor *color)
{
	return wstrprintf("#%02x%02x%02x", color->red >> 8, color->green >> 8, color->blue >> 8);
}

WMPixel WMColorPixel(WMColor *color)
{
	return ((WMPixel)(color->alpha >> 8) << 24) | ((WMPixel)(color->red >> 8) << 16) |
		((WMPixel)(color->green >> 8) << 8) | (WMPixel)(color->blue >> 8);
}

Bool WMIsColorEqualToColor(WMColor *c1, WMColor *c2)
{
	return c1->red == c2->red && c1->green == c2->green && c1->blue == c2->blue &&
		c1->alpha == c2->alpha;
}

WMColor *WMWhiteColor(WMScreen *scr)
{
	return WMRetainColor(scr->nextWhite);
}

WMColor *WMLightEdgeColor(WMScreen *scr)
{
	return WMRetainColor(scr->white);
}

WMColor *WMBlackColor(WMScreen *scr)
{
	return WMRetainColor(scr->nextBlack);
}

WMColor *WMShadowColor(WMScreen *scr)
{
	return WMRetainColor(scr->black);
}

WMColor *WMGrayColor(WMScreen *scr)
{
	return WMRetainColor(scr->gray);
}

WMColor *WMSeparatorColor(WMScreen *scr)
{
	return WMRetainColor(scr->separator);
}

WMColor *WMSidebarColor(WMScreen *scr)
{
	return WMRetainColor(scr->sidebar);
}

WMColor *WMSecondaryTextColor(WMScreen *scr)
{
	return WMRetainColor(scr->secondaryText);
}

WMColor *WMDarkGrayColor(WMScreen *scr)
{
	return WMRetainColor(scr->darkGray);
}

WMColor *WMTextColor(WMScreen *scr)
{
	return WMRetainColor(scr->text);
}

WMColor *WMDisabledTextColor(WMScreen *scr)
{
	return WMRetainColor(scr->disabledText);
}

WMColor *WMBaseColor(WMScreen *scr)
{
	return WMRetainColor(scr->base);
}

WMColor *WMSelectedColor(WMScreen *scr)
{
	return WMRetainColor(scr->selected);
}

WMColor *WMSelectedTextColor(WMScreen *scr)
{
	return WMRetainColor(scr->selectedText);
}

WMColor *WMAccentColor(WMScreen *scr)
{
	return WMRetainColor(scr->accent);
}

/* premultiplied ARGB32 */
uint32_t W_RGBAToPixel(unsigned r, unsigned g, unsigned b, unsigned a)
{
	r = r * a / 255;
	g = g * a / 255;
	b = b * a / 255;
	return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

uint32_t W_ColorToPixel(WMColor *color)
{
	return W_RGBAToPixel(color->red >> 8, color->green >> 8, color->blue >> 8, color->alpha >> 8);
}
