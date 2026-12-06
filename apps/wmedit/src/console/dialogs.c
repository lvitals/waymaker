/* The modals: Go to Line:Column, Unsaved Changes, the
 * errors; and what Save and Exit do. */
#include <stdio.h>
#include <string.h>
#include "console.h"
#include "../core/mem.h"

/* the words of s in lines of w columns from (x, y): the count of lines;
 * y < 0 only counts */
int
wrap_text(int x, int y, int w, const char *s, int at)
{
	const char *p = s, *brk, *q;
	int n = 0;
	char line[100];
	size_t k;

	while(*p) {
		brk = 0;
		for(q = p; *q && q - p < w; q++)
			if(*q == ' ')
				brk = q;
		if(*q == 0)
			brk = q;
		else if(brk == 0)
			brk = q;
		k = (size_t)(brk - p) < sizeof line ? (size_t)(brk - p) : sizeof line - 1;
		memcpy(line, p, k);
		line[k] = 0;
		if(y >= 0)
			scr_text(x + (w - utf8_width(line)) / 2, y + n, line, at, x + w);
		n++;
		p = *brk == ' ' ? brk + 1 : brk;
	}
	return n;
}

/* a row of buttons, centered from x0 in w columns, two blanks between */
int
buttons(int x0, int y, int w, const char *const *text, const char *accel,
    const int *ids, int n, int at)
{
	int i, tw = 0, x, r = -1;

	for(i = 0; i < n; i++)
		tw += utf8_width(text[i]) + 2 + (i ? 2 : 0);
	x = x0 + (w - tw) / 2;
	for(i = 0; i < n; i++) {
		if(n == 1 && !(accel && accel[0])) {	/* [Ok] alone: not reversed */
			if(ui_button_sole(ids[i], x, y, text[i], at))
				r = i;
		} else if(ui_button(ids[i], x, y, text[i], accel ? accel[i] : 0, at))
			r = i;
		x += utf8_width(text[i]) + 4;
	}
	return r;
}

int
dialog_width(int want)
{
	return want > scr_cols ? scr_cols : want;
}

static const char *const btn_text[] = { N_("OK"), N_("Save"), N_("Don't Save"), N_("Cancel"),
	N_("Yes"), N_("No") };
static const int btn_ids[] = { ID_OK, ID_YES, ID_NO, ID_CANCEL, ID_YES, ID_NO };
static const char btn_first[] = { 0, 1, 4 }, btn_count[] = { 1, 3, 2 };
static const char btn_keyed[] = { 0, 2, 2 };	/* the buttons with a letter */

int
msgbox(const char *title, const char *const *line, int n, int set, int at)
{
	int w = 20, h = 0, i, x, y, r, nb = btn_count[set];
	const char *text[3];
	char acc[3] = { 0, 0, 0 }, c;

	/* the buttons in the language of the session; the letter of one the
	   first of its text (none if another has it) */
	for(i = 0; i < nb; i++) {
		text[i] = _(btn_text[btn_first[set] + i]);
		c = (char)(text[i][0] & ~0x20);
		if(i < btn_keyed[set] && c >= 'A' && c <= 'Z' && memchr(acc, c, sizeof acc) == 0)
			acc[i] = c;
	}

	for(i = 0; i < n; i++)
		if(utf8_width(line[i]) + 6 > w)
			w = utf8_width(line[i]) + 6;
	w = dialog_width(w);
	for(i = 0; i < n; i++)
		h += wrap_text(0, -1, w - 6, line[i], 0);
	ui_modal_begin(title, w, h + 6, at, &x, &y);
	for(y += 2, i = 0; i < n; i++)
		y += wrap_text(x + 3, y, w - 6, line[i], at);
	r = buttons(x + 1, y + 1, w - 2, text, set == MB_SAVE ? acc : 0,
	    btn_ids + btn_first[set], nb, at);
	for(i = 0; i < nb; i++)
		if(acc[i] && (ui_key == acc[i] || ui_key == (acc[i] | 0x20)))
			r = i;
	if(ui_modal_end())
		r = nb - 1;
	return r;
}

void
draw_goto(void)
{
	int x, y, done = 0;
	pos_t line, col;

	if(docs == 0) {
		st.wants_goto = 0;
		return;
	}
	ui_modal_begin(_("Go to Line:Column\xe2\x80\xa6"), dialog_width(26), 3, S_FLOAT, &x, &y);
	ui_steal(ID_GOTO);
	if(ui_edit(ID_GOTO, x + 1, y + 1, dialog_width(26) - 2, &st.gototarget,
	    st.goto_invalid ? S_FAIL : S_FLOAT))
		st.goto_invalid = 0;
	if(ui_key == 13) {
		ui_key = 0;
		if(goto_parse(st.gototarget.s, &line, &col)) {
			cmd_goto(line, col);
			cursor_visible();
			done = 1;
		} else
			st.goto_invalid = 1;
		ui_again = 1;
	}
	if(ui_modal_end() || done) {
		st.wants_goto = 0;
		edl_set(&st.gototarget, "");
		st.goto_invalid = 0;
	}
}

/* the file of the active document changed on the disk (and it has no
 * unsaved changes): Yes reads it again, No keeps the text as it is */
void
draw_reload(void)
{
	static char line[PATH_MAX_ + 64];
	const char *msg[1];
	int r;

	if(docs == 0 || D->path == 0 || buf_dirty(B)) {
		st.wants_reload = 0;
		return;
	}
	snprintf(line, sizeof line, _("%s was changed by another program. Do you want to reload it?"),
	    D->name);
	msg[0] = line;
	r = msgbox(_("File Changed"), msg, 1, MB_YESNO, S_ALERT);
	if(r < 0)
		return;
	st.wants_reload = 0;
	ui_again = 1;
	if(r == 0) {
		doc_reload(D->path);
		cursor_visible();
	}
}

void
draw_unsaved(void)
{
	const char *msg[1];
	int act;

	if(docs == 0) {
		st.wants_close = 0;
		return;
	}
	if(!buf_dirty(B)) {
		act = 1;
		ui_again = 1;
	} else {
		msg[0] = _("Do you want to save the changes you made?");
		act = msgbox(_("Unsaved Changes"), msg, 1, MB_SAVE, S_ALERT);
	}
	if(act == 0)
		st.wants_save = 1;
	else if(act == 2)
		st.wants_close = st.wants_exit = 0;
	if(act >= 0)
		ui_again = 1;
	if(act != 1)
		return;
	doc_close();
	st.wants_close = 0;
}

void
draw_errors(void)
{
	int i;

	if(msgbox(_("Error"), (const char *const *)errors, nerr, MB_OK, S_ALERT) >= 0) {
		for(i = 0; i < nerr; i++)
			mem_free(errors[i]);
		nerr = 0;
		ui_again = 1;
	}
}

/* before a folder or a file of the file picker goes to the Trash (Del,
   [Trash]) */
void
draw_trash(void)
{
	static char line[PATH_MAX_ + 64];
	const char *msg[2];
	int r;

	snprintf(line, sizeof line, _("Move \"%s\" to the Trash?"), path_last(st.trash));
	msg[0] = line;
	msg[1] = _("It can be restored from the Trash of the system.");
	r = msgbox(_("Move to Trash"), msg, 2, MB_YESNO, S_ALERT);
	if(r < 0)
		return;
	if(r == 0) {
		picker_trash(st.trash);
		if(settings_explorer())
			explorer_changed();
	}
	mem_free(st.trash);
	st.trash = 0;
	ui_steal(st.picker || !settings_explorer() ? ID_P_LIST : ID_X_LIST);
	ui_again = 1;
}

/* the warning before Save As writes over a file */
void
draw_overwrite(void)
{
	const char *msg = _("A file with that name already exists. Replace it?");
	char path[PATH_MAX_ + 2];
	int r;

	r = msgbox(_("Replace File"), &msg, 1, MB_YESNO, S_ALERT);
	if(r == 0) {
		strcpy(path, st.overwrite);
		mem_free(st.overwrite);
		st.overwrite = 0;
		picker_finish(path);
		return;
	}
	if(r == 1) {
		mem_free(st.overwrite);
		st.overwrite = 0;
		ui_steal(ID_P_NAME);
	}
}
