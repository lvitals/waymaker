/* screen: the cells the application draws, and what the terminal shows;
 * scr_flush sends only the cells that changed (a typed key usually
 * changes one line). */
#ifndef SCREEN_H
#define SCREEN_H

#include "term.h"
#include "../core/utf8.h"

extern int scr_cols, scr_rows;

int scr_init(int cols, int rows);	/* 0 without memory */
void scr_put(int x, int y, rune c, int at);
/* the text of s (UTF-8) from x, up to column lim (not
 * included): the column after it */
int scr_text(int x, int y, const char *s, int at, int lim);
int scr_ntext(int x, int y, const char *s, int n, int at, int lim);
void scr_fill(int x1, int y1, int x2, int y2, rune c, int at);
void scr_frame(int x1, int y1, int x2, int y2, int at);
/* the looks of the cells: (at & keep) | set */
void scr_attr(int x1, int y1, int x2, int y2, int keep, int set);
void scr_flush(void);	/* the cells that changed, to the terminal: then term_cursor sends them */
/* the cells x1..x2 of rows y1..y2 take typed text (the text, an edit
 * line): the pointer is the I-beam over them, until a cell is drawn over */
void scr_input(int x1, int y1, int x2, int y2);
/* the mouse at x, y of the whole screen: the pointer of the cell under it
 * (scr_flush looks again, the cells may have changed) */
void scr_pointer(int x, int y);
/* columns x1 to x2 of rows y1 to y2 moved k up (k < 0: down): the rows
 * left behind keep what they had, to be drawn again */
void scr_scroll(int x1, int x2, int y1, int y2, int k);
void scr_redraw(void);		/* all of it again, at the next flush */
/* columns x to x + w - 1 drawn as if they were the whole screen (scr_cols
 * is w, column 0 is x) until scr_viewport_end: a part beside another (the
 * text beside the Explorer) */
void scr_viewport(int x, int w);
void scr_viewport_end(void);
int scr_viewport_x(void);	/* where the part drawn starts: 0, the whole */

#endif
