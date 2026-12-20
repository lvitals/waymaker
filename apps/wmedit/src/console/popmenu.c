/* A menu that pops up at the mouse, or under what it is of (the
 * Explorer's, a tab's), as the window's side bar and tabs have theirs: no
 * letters (a letter typed: the next item that starts with it), the
 * shortcuts at the right, a column for the checks.  While it is open the
 * keys and the mouse are its own. */
#include "console.h"

static int
is_line(const struct popmenu *m, int i)
{
	return m->items[i].text[0] == '-';
}

static int
shown(const struct popmenu *m, int i)
{
	return !m->shown || m->shown(i);
}

static int
usable(const struct popmenu *m, int i)
{
	return shown(m, i) && !is_line(m, i) && m->usable(i);
}

/* the rows shown */
static int
rows(const struct popmenu *m)
{
	int i, n = 0;

	for(i = 0; i < m->n; i++)
		n += shown(m, i);
	return n;
}

/* the item of row r, -1 none */
static int
item_at(const struct popmenu *m, int r)
{
	int i;

	for(i = 0; i < m->n; i++)
		if(shown(m, i) && r-- == 0)
			return i;
	return -1;
}

/* the next item that can be chosen from i (dir 1 or -1, around): i if none */
static int
next(const struct popmenu *m, int i, int dir)
{
	int k, j = i;

	for(k = 0; k < m->n; k++) {
		j = (j + dir + m->n) % m->n;
		if(usable(m, j))
			return j;
	}
	return i;
}

void
popmenu_open(struct popmenu *m, int x, int y)
{
	m->open = 1;
	m->drag = 0;
	m->x = x;
	m->y = y;
	m->sel = next(m, m->n - 1, 1);
	ui_again = 1;
}

/* its frame: as wide as its texts and shortcuts, where it opened (over
 * it near the bottom, at the left near the right edge) */
static void
box(const struct popmenu *m, int *x, int *y, int *x2, int *y2)
{
	int i, tw = 0, kw = 0, w, n = rows(m);

	for(i = 0; i < m->n; i++) {	/* those not shown too: as wide always */
		if(utf8_width(_(m->items[i].text)) > tw)
			tw = utf8_width(_(m->items[i].text));
		if(utf8_width(m->items[i].keys) > kw)
			kw = utf8_width(m->items[i].keys);
	}
	w = 1 + 2 + tw + (kw ? 3 + kw : 1) + 1 + 1;
	*x = m->x;
	*y = m->y;
	if(*x + w > scr_cols)
		*x = scr_cols - w;
	if(*y + n + 2 > scr_rows)
		*y = m->y - n - 1;
	if(*y + n + 2 > scr_rows)
		*y = scr_rows - n - 2;
	if(*x < 0)
		*x = 0;
	if(*y < 0)
		*y = 0;
	*x2 = *x + w - 1;
	*y2 = *y + n + 1;
}

int
popmenu_input(struct popmenu *m)
{
	int x, y, x2, y2, i, d;
	kcode k = ui_key;
	struct mouse *ms = &term_mouse;

	if(!m->open || k == 0)
		return -1;
	ui_key = 0;
	ui_again = 1;
	box(m, &x, &y, &x2, &y2);
	i = -1;
	if(k == K_MOUSE) {
		d = ms->x > x && ms->x < x2 && ms->y > y && ms->y < y2 ? item_at(m, ms->y - y - 1) : -1;
		if(ms->kind == M_MOVE || ms->kind == M_DRAG) {
			m->drag |= ms->kind == M_DRAG;
			if(d >= 0 && usable(m, d))
				m->sel = d;
		} else if(ms->kind == M_PRESS) {
			if(d >= 0 && usable(m, d))
				i = d;
			else if(!(ms->x >= x && ms->x <= x2 && ms->y >= y && ms->y <= y2))
				m->open = 0;	/* elsewhere: it closes */
		} else if(ms->kind == M_RELEASE && m->drag && d >= 0 && usable(m, d))
			i = d;		/* the button that opened it, dragged onto one */
	} else if(k == 27 || k == (K_SHIFT | K_F10))
		m->open = 0;
	else if(k == K_UP || k == K_DOWN)
		m->sel = next(m, m->sel, k == K_UP ? -1 : 1);
	else if(k == K_HOME || k == K_PGUP)
		m->sel = next(m, m->n - 1, 1);
	else if(k == K_END || k == K_PGDN)
		m->sel = next(m, 0, -1);
	else if((k == 13 || k == ' ') && usable(m, m->sel))
		i = m->sel;
	else if(!(k & (K_CTRL | K_ALT)) && K_CODE(k) > ' ' && K_CODE(k) < 0x80)
		for(d = 1; d <= m->n; d++) {	/* the next that starts with it */
			int j = (m->sel + d) % m->n;

			if(usable(m, j) && (((unsigned char)_(m->items[j].text)[0]) | 0x20) == (K_CODE(k) | 0x20)) {
				m->sel = j;
				break;
			}
		}
	if(i >= 0)
		m->open = 0;
	return i;
}

void
popmenu_draw(const struct popmenu *m)
{
	int x, y, x2, y2, i, a, r = 0, ry;

	if(!m->open)
		return;
	box(m, &x, &y, &x2, &y2);
	scr_fill(x, y, x2, y2, ' ', S_FLOAT);
	scr_frame(x, y, x2, y2, S_FLOAT);
	for(i = 0; i < m->n; i++) {
		if(!shown(m, i))
			continue;
		ry = y + 1 + r++;	/* its row */
		if(is_line(m, i)) {
			scr_put(x, ry, G_SEPL, S_FLOAT);
			scr_fill(x + 1, ry, x2 - 1, ry, G_H, S_FLOAT);
			scr_put(x2, ry, G_SEPR, S_FLOAT);
			continue;
		}
		a = !usable(m, i) ? S_FLOAT | F_DIM : i == m->sel ? S_FOCUS : S_FLOAT;
		scr_fill(x + 1, ry, x2 - 1, ry, ' ', a);
		if(m->checked && m->checked(i))
			scr_put(x + 1, ry, G_CHECKED, a);
		scr_text(x + 3, ry, _(m->items[i].text), a, x2 - 1 - utf8_width(m->items[i].keys));
		scr_text(x2 - 1 - utf8_width(m->items[i].keys), ry, m->items[i].keys, a, x2);
	}
}
