/* The menus of the bar and the context menu, laid out as the window's:
 * the commands not reached for so often in submenus (menu_groups), each
 * opening beside its entry (an arrow at its right) as the mouse reaches
 * it, or by Right, Enter or its letter; Left or Escape closes it.  Each
 * item with its accelerator and its shortcut, a check column only in a
 * menu that has options.  Drawn while one is open. */
#include "console.h"

#define ISSEP(it)	menu_item_is_line(it)
#define MAXE		64	/* the entries of a menu, at most */
#define MENU_MAX	60	/* the widest a menu is (and no wider than the screen) */

/* an entry as it is shown: an item, a line, or the entry of a submenu */
struct entry {
	const struct menu_item *it;	/* the item or a line; 0: the entry of submenu group */
	int group;
};

/* a menu on the screen: its entries and where they are */
struct pane {
	struct entry e[MAXE];
	int n;
	int x, y, x2, v;	/* the frame from x to x2, v rows of entries under y */
	int top;		/* the first entry shown */
	int L;			/* the cells before the text: a check column, or a blank */
	int kx;			/* where the shortcuts start */
	int arrows;		/* an entry of a submenu in it: its arrow, at the right */
};

static const struct menu_item line_item = { "-", 0, 0, A_NONE, 0, 0 };

/* a line before what comes next: not first, not twice */
static int
add_line(struct entry *e, int n)
{
	if(n == 0 || n >= MAXE || (e[n - 1].it && ISSEP(e[n - 1].it)))
		return n;
	e[n].it = &line_item;
	e[n].group = -1;
	return n + 1;
}

/* the entries of menu m (sub -1), or of its submenu sub: the items in
 * order, those of a group in its submenu, its entry where its first item
 * was; the lines of the table kept, inside a submenu too (as the window
 * lays them out) */
static int
entries(int m, int sub, struct entry *out)
{
	const struct menu_item *it;
	char seen[32] = { 0 };
	int n = 0, line = 0, last = -2, g;

	for(it = menus[m]; it->text; it++) {
		if(ISSEP(it)) {
			line = 1;
			continue;
		}
		g = menu_group_of(m, it->action);
		if(g >= 0 && g < 32 && !seen[g]) {	/* its entry, here */
			if(line && sub < 0)
				n = add_line(out, n);
			line = 0;
			seen[g] = 1;
			if(sub < 0 && n < MAXE) {
				out[n].it = 0;
				out[n].group = g;
				n++;
			}
		}
		if(line && (g == last ? g : -1) == sub)
			n = add_line(out, n);
		line = 0;
		if(g == sub && n < MAXE) {
			out[n].it = it;
			out[n].group = -1;
			n++;
		}
		last = g;
	}
	return n;
}

static int
item_ok(const struct menu_item *it)
{
	return !it->doc || docs != 0;
}

/* an entry that can be chosen: not a line, one that applies now (a
 * submenu: one of its items does) */
static int
usable(int m, const struct entry *e)
{
	struct entry sub[MAXE];
	int n, i;

	if(e->it)
		return !ISSEP(e->it) && item_ok(e->it);
	n = entries(m, e->group, sub);
	for(i = 0; i < n; i++)
		if(usable(m, &sub[i]))
			return 1;
	return 0;
}

/* in the language of the session; the Explorer: a column shown or not
 * (checked), not a window that opens */
static const char *
text_of(const struct entry *e)
{
	if(e->it && e->it->action == A_EXPLORER)
		return _("Explorer");
	return _(e->it ? e->it->text : menu_groups[e->group].title);
}

static int
is_option(int a)
{
	return a == A_EXPLORER || menu_item_is_option(a);
}

static int
checked(int a)
{
	return a == A_EXPLORER ? settings_explorer() : command_checked(a);
}

/* its letter, as the window's menus have it: only if its text (in the
 * language of the session) has it; 0 none */
static int
accel_of(const struct entry *e)
{
	int a = e->it ? e->it->accel : menu_groups[e->group].accel;

	return a && ui_accel_at(text_of(e), a) >= 0 ? a : 0;
}

/* the next entry from i (dir 1 or -1, around) that can be chosen: -1, none */
static int
next_entry(int m, const struct pane *p, int i, int dir)
{
	int k;

	for(k = 0; k < p->n; k++) {
		i = (i + dir + p->n) % p->n;
		if(usable(m, &p->e[i]))
			return i;
	}
	return -1;
}

/* its size: the texts, the shortcuts in a column after the longest text
 * that has one, the check column if it has options, the arrows if it
 * has submenus; up to MENU_MAX, and the screen */
static int
inner_width(struct pane *p, int *wk)
{
	int i, l, k, w = 0, ws = 0, iw, checks = 0;
	char keys[24];

	*wk = 0;
	p->arrows = 0;
	for(i = 0; i < p->n; i++) {
		const struct entry *e = &p->e[i];

		if(e->it && ISSEP(e->it))
			continue;
		if(!e->it)
			p->arrows = 1;
		else if(is_option(e->it->action))
			checks = 1;
		l = utf8_width(text_of(e));
		if(l > w)
			w = l;
		if(!e->it || (k = key_text(e->it->mods, e->it->key, keys)) == 0)
			continue;
		if(l > *wk)
			*wk = l;
		if(k > ws)
			ws = k;
	}
	p->L = checks ? 2 : 1;
	iw = p->L + w + 2;
	if(ws && p->L + *wk + 2 + ws + 2 > iw)
		iw = p->L + *wk + 2 + ws + 2;
	if(p->arrows)
		iw += 2;
	i = (scr_cols < MENU_MAX ? scr_cols : MENU_MAX) - 2;
	if(iw > i)		/* too wide: cut at the right, the shortcuts first */
		iw = i > 1 ? i : 1;
	return iw;
}

/* the entry under the mouse, -1 if none */
static int
hovered(const struct pane *p, int xlim)
{
	struct mouse *ms = &term_mouse;

	if(ui_key != K_MOUSE || ms->x < p->x || ms->x > xlim || ms->y <= p->y || ms->y > p->y + p->v)
		return -1;
	return p->top + ms->y - p->y - 1;
}

static int
inside(const struct pane *p)
{
	struct mouse *ms = &term_mouse;

	return ui_key == K_MOUSE && ms->x >= p->x && ms->x <= p->x2 && ms->y >= p->y && ms->y <= p->y + p->v + 1;
}

static void
draw_pane(int m, const struct pane *p, int focused, int open_group)
{
	int row, i, a, x2 = p->x2, lim, kx;
	const struct entry *e;
	char keys[24];

	scr_fill(p->x, p->y, x2, p->y + p->v + 1, ' ', S_FLOAT);
	scr_frame(p->x, p->y, x2, p->y + p->v + 1, S_FLOAT);
	for(row = 0; row < p->v; row++) {
		i = p->top + row;
		e = &p->e[i];
		if(e->it && ISSEP(e->it)) {	/* a line across, between groups */
			scr_put(p->x, p->y + 1 + row, G_SEPL, S_FLOAT);
			scr_fill(p->x + 1, p->y + 1 + row, x2 - 1, p->y + 1 + row, G_H, S_FLOAT);
			scr_put(x2, p->y + 1 + row, G_SEPR, S_FLOAT);
			continue;
		}
		a = i == focused || (!e->it && e->group == open_group) ? S_FOCUS : S_FLOAT;
		if(!usable(m, e))	/* it does not apply now: greyed */
			a = S_FLOAT | F_DIM;
		scr_fill(p->x + 1, p->y + 1 + row, x2 - 1, p->y + 1 + row, ' ', a);
		if(e->it && checked(e->it->action))
			scr_put(p->x + 1, p->y + 1 + row, G_CHECKED, a);
		lim = p->arrows ? x2 - 2 : x2;
		keys[0] = 0;
		if(e->it)
			key_text(e->it->mods, e->it->key, keys);
		/* the shortcut at the right, as the window has it (before the
		   arrows' column) */
		kx = (p->arrows ? x2 - 4 : x2 - 2) - utf8_width(keys);
		if(kx < p->kx)
			kx = p->kx;
		ui_accel(p->x + 1 + p->L, p->y + 1 + row, text_of(e), accel_of(e), a,
		    keys[0] && kx - 1 < lim ? kx - 1 : lim);
		if(keys[0] && kx < lim)
			scr_text(kx, p->y + 1 + row, keys, a, lim);
		if(!e->it)	/* a submenu: its arrow */
			scr_put(x2 - 2, p->y + 1 + row, G_SCROLLRIGHT, a);
	}
}

/* the item chosen: the menus close, it is done */
static void
choose(const struct entry *e)
{
	int a = e->it->action;

	close_menu();
	app_action(a);
}

/* the submenu of entry i of the menu opened (focused: its first item has
 * the keys) */
static void
open_sub(int m, const struct pane *p, int i, int focused)
{
	struct pane s;

	st.mitem = i;
	st.msub = p->e[i].group;
	st.msfocus = (char)focused;
	st.msitem = -1;
	if(focused) {
		s.n = entries(m, st.msub, s.e);
		st.msitem = next_entry(m, &s, -1, 1);
	}
	ui_again = 1;
}

static void
close_sub(void)
{
	if(st.msub < 0)
		return;
	st.msub = st.msitem = -1;
	st.msfocus = 0;
	ui_again = 1;
}

/* Left or Right past the menus: the one beside it on the bar */
static void
beside(int m, int dir)
{
	if(m == CTX_MENU) {
		close_menu();
		return;
	}
	do
		m = (m + (dir < 0 ? NMENUS - 1 : 1)) % NMENUS;
	while(!menu_shown(m));
	open_menu(m);
}

/* the item of a letter (no Ctrl, no Alt) in p: its index, -1 none */
static int
lettered(int m, const struct pane *p, kcode k)
{
	int i;

	if(k & (K_CTRL | K_ALT))
		return -1;
	for(i = 0; i < p->n; i++)
		if(usable(m, &p->e[i]) && accel_of(&p->e[i]) && (K_CODE(k) & ~0x20) == accel_of(&p->e[i]))
			return i;
	return -1;
}

/* another letter (no Ctrl, no Alt): the next entry after from whose text
 * starts with it, around, as the window's menus do; -1 none */
static int
starting(int m, const struct pane *p, int from, kcode k)
{
	int i, j;
	kcode c = K_CODE(k);

	if((k & (K_CTRL | K_ALT)) || c <= ' ' || c >= 0x80)
		return -1;
	for(j = 1; j <= p->n; j++) {
		i = ((from < 0 ? -1 : from) + j + p->n) % p->n;
		if(usable(m, &p->e[i]) && (((unsigned char)text_of(&p->e[i])[0]) | 0x20) == (c | 0x20))
			return i;
	}
	return -1;
}

/* the open menu, over the rest: as wide as its items need, up to
 * MENU_MAX; one taller than the screen shows the rows that fit, with a
 * scrollbar on its right side: the wheel, its arrows, its track and the
 * keys move them.  A submenu open beside it, over it where they meet. */
void
draw_menus(void)
{
	static char bardrag;	/* the thumb of its scrollbar is dragged */
	static struct pane p, s;
	int m = st.menu, i, iw, wk, room, bar, row, hrow;
	struct mouse *ms = &term_mouse;
	kcode k;

	if(m < 0)
		return;
	if(ui_focus == ID_MENU)
		ui_steal(ID_MENU);	/* it is seen */
	p.n = entries(m, -1, p.e);
	if(st.mitem >= p.n || st.mitem < 0 || !usable(m, &p.e[st.mitem])) {
		i = next_entry(m, &p, st.mitem >= p.n ? p.n - 1 : st.mitem < 0 ? -1 : st.mitem, 1);
		st.mitem = i < 0 ? 0 : i;
		close_sub();
	}
	iw = inner_width(&p, &wk);
	p.x = m == CTX_MENU ? st.mx : menu_x[m];
	if(p.x + iw + 2 > scr_cols)
		p.x = scr_cols - iw - 2;
	if(p.x < 0)
		p.x = 0;
	p.x2 = p.x + iw + 1;
	p.kx = p.x + 1 + p.L + wk + 2;	/* where the shortcuts start */
	/* the rows: as many entries as fit under the bar (with the frame) */
	room = scr_rows - 1 - 2;
	if(room < 1)
		room = 1;
	p.v = p.n < room ? p.n : room;
	p.y = 1;
	if(m == CTX_MENU) {	/* under the click, or over it near the bottom */
		p.y = st.my;
		if(p.y + p.v + 2 > scr_rows)
			p.y = st.my - p.v - 1;
		if(p.y + p.v + 2 > scr_rows)
			p.y = scr_rows - p.v - 2;
		if(p.y < 1)
			p.y = 1;
	}
	bar = p.v < p.n;	/* not all fit: scrolled */
	if(!bar)
		st.mtop = 0;
	if(st.mitem < st.mtop)
		st.mtop = st.mitem;
	if(st.mitem >= st.mtop + p.v)
		st.mtop = st.mitem - p.v + 1;
	/* its scrollbar (the right side of the frame): the wheel over the
	   menu, a click on an arrow or the track, a drag of the thumb */
	if(ui_key == K_MOUSE && ms->kind == M_RELEASE && bardrag) {
		bardrag = 0;
		ui_key = 0;
	}
	if(bar && ui_key == K_MOUSE && ms->x >= p.x && ms->x <= p.x2 && ms->y > p.y && ms->y <= p.y + p.v &&
	   (ms->kind == M_WHEELUP || ms->kind == M_WHEELDOWN)) {
		st.mtop += ms->kind == M_WHEELUP ? -1 : 1;
		close_sub();
		ui_key = 0;
		ui_again = 1;
	} else if(bar && ui_key == K_MOUSE && ((ms->kind == M_PRESS && ms->x == p.x2 && ms->y > p.y &&
	    ms->y <= p.y + p.v) || (ms->kind == M_DRAG && bardrag))) {
		row = ms->y - p.y - 1;
		if(ms->kind == M_PRESS && (row == 0 || p.v < 3))
			st.mtop--;
		else if(ms->kind == M_PRESS && row == p.v - 1)
			st.mtop++;
		else {
			bardrag = 1;
			st.mtop = (int)ui_scrollbar_at(p.v, p.n, p.v, row < 1 ? 1 : row > p.v - 2 ? p.v - 2 : row);
		}
		close_sub();
		ui_key = 0;
		ui_again = 1;
	}
	if(st.mtop > p.n - p.v)
		st.mtop = p.n - p.v;
	if(st.mtop < 0)
		st.mtop = 0;
	p.top = st.mtop;
	if(bar && (st.mitem < p.top || st.mitem >= p.top + p.v)) {
		/* scrolled by the mouse: the focus on an entry in sight */
		i = next_entry(m, &p, st.mitem < p.top ? p.top - 1 : p.top + p.v, st.mitem < p.top ? 1 : -1);
		st.mitem = i < 0 ? 0 : i;
	}

	/* the submenu open: beside its entry, its first item level with it;
	   at the left of the menu when the screen ends at its right */
	s.n = 0;
	if(st.msub >= 0) {
		hrow = -1;
		for(i = 0; i < p.n; i++)
			if(!p.e[i].it && p.e[i].group == st.msub)
				hrow = i;
		if(hrow < p.top || hrow >= p.top + p.v)
			close_sub();
		else {
			s.n = entries(m, st.msub, s.e);
			iw = inner_width(&s, &wk);
			s.x = p.x2;
			if(s.x + iw + 2 > scr_cols)
				s.x = p.x - iw - 1;
			if(s.x < 0)
				s.x = 0;
			s.x2 = s.x + iw + 1;
			s.kx = s.x + 1 + s.L + wk + 2;
			s.v = s.n < room ? s.n : room;
			s.y = p.y + (hrow - p.top);
			if(s.y + s.v + 2 > scr_rows)
				s.y = scr_rows - s.v - 2;
			if(s.y < 1)
				s.y = 1;
			s.top = 0;
		}
	}

	/* the mouse: over the submenu first (it is over the menu) */
	if(s.n && inside(&s)) {
		i = hovered(&s, s.x2);
		if(i < 0 || !usable(m, &s.e[i]))	/* its frame, a line, a greyed item: nothing */
			ui_key = 0;
		else if(ms->kind == M_MOVE || ms->kind == M_DRAG) {
			if(ms->kind == M_DRAG)
				st.mdrag = 1;
			if(st.msitem != i || !st.msfocus)
				ui_again = 1;
			st.msitem = i;
			st.msfocus = 1;
			ui_key = 0;
		} else if((ms->kind == M_PRESS && (ms->button == MB_LEFT || m == CTX_MENU)) ||
		    (ms->kind == M_RELEASE && st.mdrag)) {
			ui_key = 0;
			choose(&s.e[i]);
			return;
		} else
			ui_key = 0;
	} else if((i = hovered(&p, bar ? p.x2 - 1 : p.x2)) >= 0) {
		/* moved or dragged over an entry, it is focused (a submenu's
		   opens); pressed on an item, or released on it after a drag,
		   it is done */
		if(!usable(m, &p.e[i]))
			ui_key = 0;
		else if(ms->kind == M_MOVE || ms->kind == M_DRAG) {
			if(ms->kind == M_DRAG)
				st.mdrag = 1;
			if(st.mitem != i)
				ui_again = 1;
			st.mitem = i;
			if(!p.e[i].it) {
				if(st.msub != p.e[i].group)
					open_sub(m, &p, i, 0);
			} else
				close_sub();
			ui_key = 0;
		} else if(!p.e[i].it && ms->kind == M_PRESS) {
			open_sub(m, &p, i, 1);
			ui_key = 0;
		} else if(p.e[i].it && ((ms->kind == M_PRESS && (ms->button == MB_LEFT || m == CTX_MENU)) ||
		    (ms->kind == M_RELEASE && st.mdrag))) {
			ui_key = 0;
			choose(&p.e[i]);
			return;
		} else
			ui_key = 0;
	} else if(ui_key == K_MOUSE && ms->kind == M_DRAG)
		st.mdrag = 1;

	/* the keys: the submenu's while it has them */
	k = ui_key;
	if(ui_focus == ID_MENU && k && k != K_MOUSE) {
		ui_key = 0;
		ui_again = 1;
		if(s.n && st.msfocus) {
			if(k == K_UP || k == K_DOWN) {
				i = next_entry(m, &s, st.msitem, k == K_UP ? -1 : 1);
				if(i >= 0)
					st.msitem = i;
			} else if(k == K_HOME || k == K_PGUP || k == K_END || k == K_PGDN) {
				i = next_entry(m, &s, k == K_HOME || k == K_PGUP ? -1 : s.n, k == K_HOME || k == K_PGUP ? 1 : -1);
				if(i >= 0)
					st.msitem = i;
			} else if(k == K_LEFT || k == 27) {
				close_sub();	/* back to its entry */
			} else if(k == K_RIGHT) {
				beside(m, 1);
				return;
			} else if((k == 13 || k == ' ') && st.msitem >= 0 && usable(m, &s.e[st.msitem])) {
				choose(&s.e[st.msitem]);
				return;
			} else if((i = lettered(m, &s, k)) >= 0) {
				choose(&s.e[i]);
				return;
			} else if((i = starting(m, &s, st.msitem, k)) >= 0) {
				st.msitem = i;
			} else if(k & (K_CTRL | K_ALT)) {
				close_menu();	/* a shortcut: the menu closes and does it */
				ui_key = k;
				return;
			}
		} else {
			if(k == K_UP || k == K_DOWN) {
				i = next_entry(m, &p, st.mitem, k == K_UP ? -1 : 1);
				if(i >= 0)
					st.mitem = i;
				close_sub();
			} else if(k == K_HOME || k == K_PGUP) {	/* the first (a page up) */
				i = k == K_HOME || st.mitem - (p.v - 1) < 0 ? 0 : st.mitem - (p.v - 1);
				if((i = next_entry(m, &p, i - 1, 1)) >= 0)
					st.mitem = i;
				close_sub();
			} else if(k == K_END || k == K_PGDN) {	/* the last (a page down) */
				i = k == K_END || st.mitem + p.v - 1 > p.n - 1 ? p.n - 1 : st.mitem + p.v - 1;
				if((i = next_entry(m, &p, i + 1, -1)) >= 0)
					st.mitem = i;
				close_sub();
			} else if(k == K_RIGHT && !p.e[st.mitem].it) {
				open_sub(m, &p, st.mitem, 1);
			} else if(k == K_LEFT || k == K_RIGHT) {
				beside(m, k == K_LEFT ? -1 : 1);
				return;
			} else if(k == 27) {
				close_menu();
				return;
			} else if((k == 13 || k == ' ') && usable(m, &p.e[st.mitem])) {
				if(!p.e[st.mitem].it)
					open_sub(m, &p, st.mitem, 1);
				else {
					choose(&p.e[st.mitem]);
					return;
				}
			} else if((i = lettered(m, &p, k)) >= 0) {
				if(!p.e[i].it)
					open_sub(m, &p, i, 1);
				else {
					choose(&p.e[i]);
					return;
				}
			} else if((i = starting(m, &p, st.mitem, k)) >= 0) {
				st.mitem = i;
				close_sub();
			} else if(k & (K_CTRL | K_ALT)) {
				close_menu();	/* a shortcut: the menu closes and does it */
				ui_key = k;
				return;
			}
		}
		if(st.mitem < st.mtop)	/* the keys moved the focus: in sight */
			st.mtop = st.mitem;
		if(st.mitem >= st.mtop + p.v)
			st.mtop = st.mitem - p.v + 1;
		p.top = st.mtop;
		if(st.msub >= 0 && s.n == 0) {	/* opened now: laid out next pass */
			ui_again = 1;
		}
	} else if(k == K_MOUSE)
		ui_key = k;

	draw_pane(m, &p, st.msub >= 0 && st.msfocus ? -1 : st.mitem, st.msub);
	if(bar) {	/* on the right side of the frame */
		ui_scrollbar_again();
		if(p.v >= 3)
			ui_scrollbar(p.x2, p.y + 1, p.v, p.top, p.n, p.v, 1);
		else {
			if(p.top > 0)
				scr_put(p.x2, p.y + 1, G_SCROLLUP, S_TRACK);
			if(p.top + p.v < p.n)
				scr_put(p.x2, p.y + p.v, G_SCROLLDOWN, S_TRACK);
		}
		ui_scrollbar_again();	/* the editor's: drawn whole next time */
	}
	if(st.msub >= 0 && s.n)
		draw_pane(m, &s, st.msitem, -1);
	if(ui_key == K_MOUSE && term_mouse.kind == M_PRESS) {
		ui_key = 0;	/* a click elsewhere closes it */
		close_menu();
	} else if(ui_key == K_MOUSE && term_mouse.kind == M_RELEASE && st.mdrag) {
		st.mdrag = 0;	/* a drag let go elsewhere: it stays open */
		ui_key = 0;
	}
}
