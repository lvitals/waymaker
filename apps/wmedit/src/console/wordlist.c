/* The list of Complete Word at the cursor (the words: text/complete.c):
 *
 *   Up, Down, PgUp, PgDn	choose
 *   Enter, Tab, a click	take the word chosen
 *   Esc, a click elsewhere	close the list */
#include <string.h>
#include "console.h"

#define ROWS		8		/* the rows of the list */

static struct {
	int sel, top;
	int x, y, w, h;		/* the list, as drawn */
	char shown;		/* open at the last key */
	int n;			/* the words it had: another list, from its first */
	char prefix[64];
} wl;

/* after a key: the list follows the word typed (gone: closed) */
static int
follow(void)
{
	if(ui_focus != ID_EDITOR)
		complete_close();
	else
		complete_follow();
	if(!complete_open())
		return wl.shown = 0;
	if(!wl.shown || wl.n != complete_count() || strcmp(wl.prefix, complete_prefix()) != 0) {
		wl.shown = 1;
		wl.sel = wl.top = 0;
		wl.n = complete_count();
		strncpy(wl.prefix, complete_prefix(), sizeof wl.prefix - 1);
	}
	return 1;
}

void
complete_key(void)
{
	kcode k = ui_key;
	int mx, my;

	if(!follow() || k == 0)
		return;
	if(k == K_MOUSE) {
		mx = term_mouse.x;
		my = term_mouse.y;
		if(mx >= wl.x && mx < wl.x + wl.w && my >= wl.y && my < wl.y + wl.h) {
			if(term_mouse.kind == M_WHEELUP || term_mouse.kind == M_WHEELDOWN) {
				wl.sel += term_mouse.kind == M_WHEELUP ? -1 : 1;
				if(wl.sel < 0)
					wl.sel = 0;
				if(wl.sel >= complete_count())
					wl.sel = complete_count() - 1;
			} else if(term_mouse.kind == M_PRESS && term_mouse.button == MB_LEFT &&
			    wl.top + my - wl.y < complete_count())
				complete_take(wl.top + my - wl.y);
			ui_key = 0;
			ui_again = 1;
		} else if(term_mouse.kind == M_PRESS)
			complete_close();	/* and the click goes on to what is there */
		return;
	}
	if(ui_focus != ID_EDITOR)
		return;
	switch(k) {
	case K_UP:
		wl.sel = wl.sel ? wl.sel - 1 : complete_count() - 1;
		break;
	case K_DOWN:
	case K_CTRL | ' ':
		wl.sel = wl.sel + 1 < complete_count() ? wl.sel + 1 : 0;
		break;
	case K_PGUP:
		wl.sel = wl.sel > ROWS - 1 ? wl.sel - (ROWS - 1) : 0;
		break;
	case K_PGDN:
		wl.sel = wl.sel + ROWS - 1 < complete_count() ? wl.sel + ROWS - 1 : complete_count() - 1;
		break;
	case 13:
	case 9:
		complete_take(wl.sel);
		break;
	case 27:
		complete_close();
		break;
	default:
		return;	/* for the editor: typing narrows the list */
	}
	ui_key = 0;
	ui_again = 1;
}


/* the list, under the word typed (over it, if there is no room) */
void
draw_complete(void)
{
	int i, w = 0, n, x, y, at;

	if(!follow() || ui_cx < 0 || ui_cy < 0)
		return;
	for(i = 0; i < complete_count(); i++)
		if((n = utf8_width(complete_word(i))) > w)
			w = n;
	w += 3;		/* a space on each side, the scrollbar */
	if(w < 12)
		w = 12;
	if(w > scr_cols)
		w = scr_cols;
	wl.h = complete_count() < ROWS ? complete_count() : ROWS;
	x = ui_cx - utf8_width(complete_prefix()) - 1;
	if(x + w > scr_cols)
		x = scr_cols - w;
	if(x < 0)
		x = 0;
	y = ui_cy + 1;
	if(y + wl.h > scr_rows - 1)
		y = ui_cy - wl.h;
	if(y < 1)
		y = 1;
	if(wl.sel < wl.top)
		wl.top = wl.sel;
	if(wl.sel >= wl.top + wl.h)
		wl.top = wl.sel - wl.h + 1;
	wl.x = x;
	wl.y = y;
	wl.w = w;
	for(i = 0; i < wl.h; i++) {
		at = wl.top + i == wl.sel ? S_FOCUS : S_FLOAT;
		scr_fill(x, y + i, x + w - 1, y + i, ' ', at);
		ui_trunc(x + 1, y + i, complete_word(wl.top + i), at, x + w - 1);
	}
	ui_scrollbar_again();
	if(complete_count() > wl.h)
		ui_scrollbar(x + w - 1, y, wl.h, wl.top, complete_count(), wl.h, 0);
	ui_scrollbar_again();	/* the editor's: drawn again over the rows */
}
