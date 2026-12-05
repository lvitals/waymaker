/* The colours of the styles (colours.h). */
#include <string.h>
#include "colours.h"

/* the 16 colours, the foreground and the background (Campbell, until the
 * terminal says) */
unsigned long pal[18] = {
	0x0C0C0C, 0xC50F1F, 0x13A10E, 0xC19C00, 0x0037DA, 0x881798, 0x3A96DD, 0xCCCCCC,
	0x767676, 0xE74856, 0x16C60C, 0xF9F1A5, 0x3B78FF, 0xB4009E, 0x61D6D6, 0xF2F2F2,
	0xCCCCCC, 0x0C0C0C
};
unsigned long sfg[S_LAST], sbg[S_LAST];
static unsigned long syspal[18];
static char hassys;

void
colours_system(void)
{
	memcpy(syspal, pal, sizeof syspal);
	hassys = 1;
}

void
colours_theme(int theme)
{
	if(theme == THEME_LIGHT)
		memcpy(pal, palette_light, sizeof pal);
	else if(theme == THEME_DARK)
		memcpy(pal, palette_dark, sizeof pal);
	else if(hassys)
		memcpy(pal, syspal, sizeof syspal);
	colours_styles();
}

/* black or white: what reads on c */
static unsigned long
contrast(unsigned long c)
{
	return colour_light(c) ? pal[BLACK] : pal[BRIGHTWHITE];
}

void
colours_styles(void)
{
	unsigned long fg = pal[FG], bg = pal[BG];
	struct palette p;
	int i;

	palette_make(&p, pal);	/* the text: as the window paints it */
	for(i = 0; i < S_LAST; i++) {
		sfg[i] = fg;
		sbg[i] = bg;
	}
	sfg[S_DOTS] = p.dots;
	sbg[S_SELECTION] = p.selection;
	sfg[S_SELECTION] = p.seltext;
	sbg[S_SELBLUR] = p.selblur;
	sfg[S_SELBLUR] = p.selblurtext;
	sbg[S_BAR] = colour_blend(pal[BRIGHTBLUE], bg, 1, 2);
	sfg[S_BAR] = contrast(sbg[S_BAR]);
	sbg[S_FLOAT] = colour_blend(fg, bg, 1, 3);
	sfg[S_FLOAT] = contrast(sbg[S_FLOAT]);
	sbg[S_FOCUS] = pal[GREEN];
	sfg[S_FOCUS] = contrast(pal[GREEN]);
	/* the bars over and beside the text (the Explorer, the tabs, Find): a
	   shade off the text's background, its text the text's, as the
	   window's theme lays them */
	sbg[S_PANEL] = colour_blend(bg, fg, colour_light(bg) ? 14 : 15, 16);
	sfg[S_PANEL] = fg;
	sbg[S_FAIL] = sbg[S_ALERT] = pal[RED];
	sfg[S_FAIL] = sfg[S_ALERT] = pal[BRIGHTWHITE];
	sbg[S_LIST] = colour_blend(pal[BLACK], sbg[S_FLOAT], 1, 4);
	sfg[S_LIST] = sfg[S_FLOAT];
	sbg[S_TRACK] = sbg[S_THUMB] = colour_blend(fg, bg, 1, 8);
	sfg[S_THUMB] = colour_blend(fg, bg, 2, 3);
	/* the line of the cursor: a little lighter (or darker) than the text */
	sbg[S_CURLINE] = sbg[S_CURNUM] = p.curline;
	sfg[S_CURNUM] = p.curnumber;
	/* the syntax */
	for(i = HL_KEYWORD; i < HL_COUNT; i++)
		sfg[S_KEYWORD + i - HL_KEYWORD] = p.syntax[i];
	/* the horizontal bar: its track and thumb a band across the middle
	   of the cells, on the background of the text, level with ◀ ▶ */
	sfg[S_HTRACK] = sbg[S_TRACK];
	sbg[S_HTRACK] = bg;
	sfg[S_HTHUMB] = sfg[S_THUMB];
	sbg[S_HTHUMB] = bg;
	for(i = 0; i <= S_DELETED - S_KEYWORD; i++) {
		sfg[S_CL_KEYWORD + i] = sfg[S_KEYWORD + i];
		sbg[S_CL_KEYWORD + i] = sbg[S_CURLINE];
	}
}

/* rgb:RRRR/GGGG/BBBB, the answer to a colour asked */
