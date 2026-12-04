/* The colours of the editor, as both modes paint them (text.h): the 16
 * colours of a palette with its foreground and background, the editor's
 * light and dark ones, and what each part of the text is painted in. */
#include "text.h"

/* the editor's own: a light one (dark text on white, the syntax in deep
 * tones) and a dark one (light text on near black) */
const unsigned long palette_light[PAL_COUNT] = {
	0x1E1E1E, 0xC62828, 0x2E7D32, 0x8D6E00, 0x0B5CAD, 0x8E24AA, 0x00796B, 0xE8E8E8,
	0x707070, 0xE53935, 0x43A047, 0xB58900, 0x0B57D0, 0xAB47BC, 0x00897B, 0xFFFFFF,
	0x1E1E1E, 0xFFFFFF
};
const unsigned long palette_dark[PAL_COUNT] = {
	0x1A1A1A, 0xF14C4C, 0x98C379, 0xD7BA7D, 0x3B8EEA, 0xC586C0, 0x4EC9B0, 0xCCCCCC,
	0x6A6A6A, 0xF47171, 0xB5E08F, 0xE5C07B, 0x569CD6, 0xD69FD6, 0x7FDBCA, 0xFFFFFF,
	0xD4D4D4, 0x1E1E1E
};

unsigned long
colour_blend(unsigned long a, unsigned long b, int num, int den)
{
	unsigned long r = 0;
	int sh, x, y;

	for(sh = 0; sh < 24; sh += 8) {
		x = (int)(a >> sh & 0xFF);
		y = (int)(b >> sh & 0xFF);
		r |= (unsigned long)((x * num + y * (den - num)) / den) << sh;
	}
	return r;
}

int
colour_light(unsigned long c)
{
	long l = (long)(c >> 16 & 0xFF) * 299 + (long)(c >> 8 & 0xFF) * 587 + (long)(c & 0xFF) * 114;

	return l > 128000;
}

void
palette_make(struct palette *p, const unsigned long *pal)
{
	unsigned long fg = pal[PAL_FG], bg = pal[PAL_BG];

	p->text = fg;
	p->back = bg;
	p->dots = colour_blend(fg, bg, 1, 2);
	p->selection = colour_blend(pal[PAL_BRIGHTBLUE], fg, 1, 2);
	p->seltext = colour_light(p->selection) ? pal[PAL_BLACK] : pal[PAL_BRIGHTWHITE];
	p->selblur = colour_blend(p->selection, bg, 1, 2);
	p->selblurtext = colour_light(p->selblur) ? pal[PAL_BLACK] : pal[PAL_BRIGHTWHITE];
	/* the line of the cursor: a little lighter (or darker) than the text */
	p->curline = colour_blend(fg, bg, 1, 8);
	p->number = fg;
	p->curnumber = pal[PAL_BRIGHTWHITE] == bg ? pal[PAL_BLACK] : fg;
	p->syntax[HL_TEXT] = fg;
	p->syntax[HL_KEYWORD] = pal[PAL_BRIGHTBLUE];
	p->syntax[HL_TYPE] = pal[PAL_CYAN];
	p->syntax[HL_STRING] = pal[PAL_GREEN];
	p->syntax[HL_COMMENT] = colour_blend(fg, bg, 1, 2);
	p->syntax[HL_NUMBER] = pal[PAL_YELLOW];
	p->syntax[HL_PREPROC] = pal[PAL_MAGENTA];
	p->syntax[HL_DELETED] = pal[PAL_RED];
}
