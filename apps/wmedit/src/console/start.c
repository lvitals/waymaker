/* The start of the console mode: the arguments and the documents
 * (text/start.c), then the terminal. */
#include "console.h"

/* -1: on to the editor; else the code to exit with */
int
app_start(int argc, char **argv, int *cols, int *rows)
{
	int r;

	st.menu = -1;
	if((r = text_start(argc, argv)) >= 0)
		return r;
	if(!term_open(cols, rows)) {
		plat_print(plat_name);
		plat_print(_(": the terminal cannot be used"));
		plat_print("\r\n");
		return 1;
	}
	term_set_theme(settings_theme());	/* the colours, as they were */
	return -1;
}
