/* File Changed: a row over the text, under the Find bar, saying that
 * another program changed the file, with Reload (reads it again) and Keep
 * (the row goes), as the window has it, instead of a dialog over it.
 *
 * Each document changed is asked about on its own: the row shows the
 * active one's question, goes when another tab is shown and comes back
 * with its document, until it is answered.  A document asked about is
 * left out while it has unsaved changes (Reload could not read it again)
 * and forgotten when it is closed.
 *
 * The keys go to the row when it comes (to Reload): Enter or R reloads,
 * K or Esc keeps, Left, Right and Tab between them.  A click in the text
 * takes them back; the row stays until it is answered. */
#include <stdio.h>
#include "console.h"

#define ASKED_MAX	64

static struct doc *asked[ASKED_MAX];	/* the documents asked about */
static int nasked;
static struct doc *focused;	/* the one the row took the keys for, last */

static int
is_open(const struct doc *d)
{
	int i;

	for(i = 0; i < ndocs; i++)
		if(doc_nth(i) == d)
			return 1;
	return 0;
}

/* still asked: open (the memory of a closed one may be another's now:
 * that one was never told, warned 0), told and not read again */
static int
pending(const struct doc *d)
{
	return is_open(d) && d->path && d->warned != 0;
}

static int
is_asked(const struct doc *d)
{
	int i;

	for(i = 0; i < nasked; i++)
		if(asked[i] == d)
			return 1;
	return 0;
}

static void
forget(const struct doc *d)
{
	int i;

	for(i = 0; i < nasked; i++)
		if(asked[i] == d) {
			asked[i] = asked[--nasked];
			return;
		}
}

void
reload_ask(void)
{
	if(docs == 0 || D->path == 0 || buf_dirty(B) || is_asked(D) || nasked == ASKED_MAX)
		return;
	asked[nasked++] = D;
	focused = 0;
	ui_again = 1;
}

int
reload_shown(void)
{
	int i;

	for(i = 0; i < nasked; )
		if(!pending(asked[i]))
			asked[i] = asked[--nasked];
		else
			i++;
	return docs && is_asked(D) && !buf_dirty(B);
}

/* answered: Reload reads it again; the keys back to the text */
static void
answer(int reload)
{
	forget(D);
	if(reload && D->path && !buf_dirty(B)) {
		doc_reload(D->path);
		cursor_visible();
	}
	rows_stale = 1;
	bar_stale = 1;
	ui_steal(ID_EDITOR);
	ui_again = 1;
}

/* <name> was changed by another program. Do you want to reload it?  [Reload] [Keep] */
void
draw_reload(int y)
{
	static const int ids[] = { ID_RB_RELOAD, ID_RB_KEEP };
	char msg[sizeof D->name + 96];
	const char *text[2];
	char acc[2] = { 0, 0 };
	int i, w = 0, x, r, in;
	kcode k;

	if(!reload_shown()) {
		if(ui_focus == ID_RB_RELOAD || ui_focus == ID_RB_KEEP)
			ui_steal(ID_EDITOR);
		return;
	}
	if(focused != D && !modal_open()) {	/* shown now: the keys to it */
		focused = D;
		ui_steal(ID_RB_RELOAD);
	}
	/* the buttons in the language of the session; each the first letter
	   of its text (none if the other has it) */
	text[0] = _("Reload");
	text[1] = _("Keep");
	for(i = 0; i < 2; i++) {
		char c = (char)(text[i][0] & ~0x20);

		if(c >= 'A' && c <= 'Z' && (i == 0 || c != acc[0]))
			acc[i] = c;
		w += utf8_width(text[i]) + 2 + (i ? 2 : 0);
	}
	snprintf(msg, sizeof msg, _("%s was changed by another program. Do you want to reload it?"), D->name);
	ui_well_begin(0);
	scr_fill(0, y, scr_cols - 1, y, ' ', S_PANEL);
	x = scr_cols - w - 1;
	ui_trunc(1, y, msg, S_PANEL, x - 1 > 1 ? x - 1 : 1);
	r = buttons(x, y, w, text, acc, ids, 2, S_PANEL);
	in = ui_well_end();
	k = ui_key;
	if(in && r < 0 && k && k != K_MOUSE) {
		for(i = 0; i < 2; i++)
			if(acc[i] && (k == acc[i] || k == (acc[i] | 0x20)))
				r = i;
		if(k == 27)
			r = 1;
		if(r >= 0)
			ui_key = 0;
	}
	if(r >= 0)
		answer(r == 0);
}
