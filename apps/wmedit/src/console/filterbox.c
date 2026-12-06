/* The box of Filter Through Command (Alt+|): the command to run (the
 * running: text/filter.c). */
#include <string.h>
#include "console.h"

static struct edl cmdline;	/* the command, kept for the next time */

void
draw_filter(void)
{
	int x, y, w = dialog_width(60), done = 0;
	const char *title = has_sel() ? _("Filter Selection Through Command") :
	    _("Insert Command Output");

	if(docs == 0) {
		st.wants_filter = 0;
		return;
	}
	ui_modal_begin(title, w, 4, S_FLOAT, &x, &y);
	ui_steal(ID_FILTER);
	ui_edit(ID_FILTER, x + 1, y + 1, w - 2, &cmdline, S_FLOAT);
	scr_text(x + 1, y + 2, has_sel() ? _("The selection in, the result in its place (Ctrl+U clears)") :
	    _("What it writes goes in at the cursor (Ctrl+U clears)"), S_FLOAT | F_DIM, x + w - 1);
	if(ui_key == 13) {
		ui_key = 0;
		if(cmdline.len > 0) {
			cmdline.s[cmdline.len] = 0;
			done = 1;
		}
		ui_again = 1;
	}
	if(ui_modal_end() || done) {
		st.wants_filter = 0;
		rows_stale = 1;
		if(done)
			filter_run(cmdline.s);
	}
}
