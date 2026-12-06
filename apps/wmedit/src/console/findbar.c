/* The Find/Replace bar of the console: its fields, its switches, its
 * buttons (the search itself: text/search.c). */
#include <string.h>
#include "console.h"

/* what the fields hold, to the search */
static void
take_fields(void)
{
	strcpy(find.needle, st.needle.s);
	strcpy(find.repl, st.repl.s);
}

void
draw_search(int y)
{
	const char *find_t = _("Find:"), *repl_t = _("Replace:"), *t;
	int lw = utf8_width(find_t) + 1, x, act = -1, changed = 0, narrow;

	if(docs == 0) {
		st.search = SEARCH_HIDDEN;
		return;
	}
	if(st.search_focus) {
		st.search_focus = 0;
		ui_steal(ID_FIND);
		if(search_take_selection()) {
			edl_set(&st.needle, find.needle);
			if(st.search == SEARCH_REPLACE)
				ui_steal(ID_REPLACE);
		}
	}
	if(st.search == SEARCH_REPLACE && utf8_width(repl_t) + 1 > lw)
		lw = utf8_width(repl_t) + 1;
	ui_well_begin(0);
	scr_fill(0, y, scr_cols - 1, y + (st.search == SEARCH_REPLACE ? 2 : 1), ' ', S_PANEL);
	scr_text(0, y, find_t, S_PANEL, scr_cols);
	if(ui_edit(ID_FIND, lw, y, scr_cols - lw, &st.needle, find.fail ? S_FAIL : S_PANEL)) {
		hit = POS_NONE;
		act = SEARCH;
	}
	if(ui_focus == ID_FIND && ui_key == 13) {
		ui_key = 0;
		act = SEARCH;
	}
	if(st.search == SEARCH_REPLACE) {
		y++;
		scr_text(0, y, repl_t, S_PANEL, scr_cols);
		ui_edit(ID_REPLACE, lw, y, scr_cols - lw, &st.repl, S_PANEL);
		if(ui_focus == ID_REPLACE && ui_key == 13) {
			ui_key = 0;
			act = REPLACE;
		} else if(ui_focus == ID_REPLACE && ui_key == (K_CTRL | K_ALT | 13)) {
			ui_key = 0;
			act = REPLACE_ALL;
		}
	}
	y++;
	x = 0;
	/* the options: shorter, closer, on a narrow screen */
	narrow = scr_cols < 50;
	t = narrow ? _("Case") : _("Match Case");
	changed |= ui_check(ID_CASE, x, y, t, &find.mcase, S_PANEL);
	x += utf8_width(t) + (narrow ? 6 : 7);
	t = narrow ? _("Word") : _("Whole Word");
	changed |= ui_check(ID_WORD, x, y, t, &find.wword, S_PANEL);
	x += utf8_width(t) + (narrow ? 6 : 7);
	t = narrow ? _("Regex") : _("Use Regex");
	changed |= ui_check(ID_REGEX, x, y, t, &find.regex, S_PANEL);
	x += utf8_width(t) + (narrow ? 6 : 7);
	if(changed) {
		hit = POS_NONE;
		act = SEARCH;
		settings_find_changed();	/* kept for the next time */
	}
	if(st.search == SEARCH_REPLACE) {
		t = narrow ? _("All") : _("Replace All");
		if(ui_button(ID_REPLALL, x, y, t, 0, S_PANEL))
			act = REPLACE_ALL;
		x += utf8_width(t) + (narrow ? 3 : 4);
	}
	if(ui_button(ID_CLOSE, x, y, _("Close"), 0, S_PANEL))
		st.search = SEARCH_HIDDEN;
	if(ui_well_end() && ui_key == 27) {
		ui_key = 0;
		st.search = SEARCH_HIDDEN;
		ui_again = 1;
	}
	take_fields();
	if(act >= 0)
		search_execute(act);
}
