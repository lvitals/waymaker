/* The menu bar: File, Edit, View; Alt and the
 * letter of a menu, or F10, opens it; one that needs a document is greyed
 * without one (the bar keeps its shape, as the window's).  The menus
 * themselves are menus.c. */
#include <string.h>
#include "console.h"

int menu_x[NMENUS];	/* where each title is */

int
menu_shown(int m)
{
	if(m >= NMENUS)
		return docs != 0;	/* the context menu */
	return !menu_docs[m] || docs != 0;
}

void
open_menu(int m)
{
	st.menu = m;
	st.mitem = 0;
	st.mtop = 0;
	st.mdrag = 0;
	st.msub = st.msitem = -1;
	st.msfocus = 0;
	ui_steal(ID_MENU);
	ui_again = 1;
}

void
close_menu(void)
{
	st.menu = -1;
	st.msub = st.msitem = -1;
	st.msfocus = 0;
	if(ui_focus == ID_MENU)
		ui_focus = ID_NONE;
	ui_again = 1;
}

static char by_keys;	/* the menu open was opened from the keyboard */

/* where the letter of menu m is in its title (in the language of the
 * session), as the window marks it: each menu its own; -1 none */
static int
bar_letter_at(int m)
{
	const char *titles[NMENUS];
	int i;

	for(i = 0; i < NMENUS; i++)
		titles[i] = _(menu_titles[i]);
	return menu_bar_letter(titles, m);
}

/* the letter itself (a capital), 0 none */
static int
bar_letter(int m)
{
	int k = bar_letter_at(m);

	return k < 0 ? 0 : _(menu_titles[m])[k] & ~0x20;
}

/* Alt and the letter of a menu, F10: it opens */
int
menu_shortcut(void)
{
	kcode k = ui_key;
	int m;

	if(k == K_F10) {
		ui_key = 0;
		if(st.menu >= 0)
			close_menu();
		else {
			by_keys = 1;
			open_menu(0);
		}
		return 1;
	}
	if(!(k & K_ALT) || (k & (K_CTRL | K_SHIFT)))
		return 0;
	for(m = 0; m < NMENUS; m++)
		if(menu_shown(m) && bar_letter(m) && (K_CODE(k) & ~0x20) == (kcode)bar_letter(m)) {
			ui_key = 0;
			by_keys = 1;
			open_menu(m);
			return 1;
		}
	return 0;
}

void
draw_menubar(void)
{
	int m, x = 0, a, i, k;
	const char *t;

	if(st.menu >= 0 && (ui_focus != ID_MENU || !menu_shown(st.menu)))
		st.menu = -1;
	for(m = 0; m < NMENUS; m++) {
		menu_x[m] = x;
		a = st.menu == m ? S_FOCUS : menu_shown(m) ? S_BAR : S_BAR | F_GREY;
		scr_put(x, 0, ' ', a);
		/* the title; its letter underlined only while Alt is held (as the
		   terminal tells it) or a menu opened from the keyboard is shown */
		t = _(menu_titles[m]);
		k = term_alt() || (st.menu >= 0 && st.menu < NMENUS && by_keys) ? bar_letter_at(m) : -1;
		if(k < 0)
			x = scr_text(x + 1, 0, t, a, scr_cols);
		else {
			x = scr_ntext(x + 1, 0, t, k, a, scr_cols);
			x = scr_ntext(x, 0, t + k, 1, a | F_UNDER, scr_cols);
			x = scr_text(x, 0, t + k + 1, a, scr_cols);
		}
		scr_put(x++, 0, ' ', a);
		if(!menu_shown(m)) {	/* greyed: not opened (a click on it is nothing) */
			if(ui_mouse(menu_x[m], 0, x - 1))
				ui_key = 0;
			continue;
		}
		if(ui_mouse(menu_x[m], 0, x - 1)) {
			ui_key = 0;
			by_keys = 0;
			if(st.menu == m)
				close_menu();
			else
				open_menu(m);
		} else if(st.menu >= 0 && st.menu < NMENUS && st.menu != m && ui_key == K_MOUSE &&
		    (term_mouse.kind == M_MOVE || term_mouse.kind == M_DRAG) && term_mouse.y == 0 &&
		    term_mouse.x >= menu_x[m] && term_mouse.x < x) {
			/* a menu open: the one under the mouse instead */
			ui_key = 0;
			i = term_mouse.kind == M_DRAG;
			by_keys = 0;
			open_menu(m);
			st.mdrag = (char)i;
		}
	}
	scr_fill(x, 0, scr_cols - 1, 0, ' ', S_BAR);	/* after: a cell once */
}

