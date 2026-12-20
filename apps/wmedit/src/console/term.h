/* The terminal of the console mode: a grid of cells, the cursor, the keys
 * and the mouse (posix: truecolor, UTF-8). */
#ifndef TERM_H
#define TERM_H

#include "../platform/platform.h"

typedef unsigned int cell_t;	/* a Unicode code point */
#define CELL_WIDE	0x110000u	/* the right half of a wide character */

/* The glyphs the interface draws, as cells below 20h (a control
 * character of the text is shown otherwise) */
enum {
	G_TL = 1, G_TR, G_BL, G_BR, G_H, G_V,	/* the frames */
	G_THUMB,		/* the scrollbar */
	G_CHECKED, G_UNCHECKED,	/* ✓, blank */
	G_WRAPDOT,		/* ∙ the margin of a wrapped line */
	G_ELLIPSIS,		/* … */
	G_CONTROL,		/* a control character of the text */
	G_TABVIEW, G_EOLVIEW, G_EOFVIEW,	/* the visible tab, line end, end of file */
	G_SCROLLUP, G_SCROLLDOWN,
	G_BOXON, G_BOXOFF,	/* ☑ ☐: a check box */
	G_SCROLLLEFT, G_SCROLLRIGHT, G_HTHUMB,	/* ◀ ▶ and a band: the horizontal bar */
	G_HBANDR, G_HBANDL,	/* half the band: a gap next to an arrow */
	G_TABLINE, G_TABEND,	/* Show Tabs: the cells of a tab after its first,
				   its last (a window draws a line to an arrow) */
	G_GUIDE,		/* │ an indent guide */
	G_SEPL, G_SEPR,		/* ├ ┤: a line across a frame (a menu's groups) */
	G_LAST
};

/* The looks of a cell: a style (the low 5 bits) and flags */
enum {
	S_TEXT, S_MARGIN, S_DOTS, S_SELECTION, S_SELBLUR, S_BAR, S_FLOAT,
	S_FOCUS, S_PANEL, S_FAIL, S_ALERT, S_LIST, S_TRACK, S_THUMB,
	S_CURLINE, S_CURNUM,	/* the line of the cursor: its text, its number */
	/* the syntax (HL_KEYWORD on): on another line, on that of the cursor */
	S_KEYWORD, S_TYPE, S_STRING, S_COMMENT, S_NUMBER, S_PREPROC, S_DELETED,
	S_CL_KEYWORD, S_CL_TYPE, S_CL_STRING, S_CL_COMMENT, S_CL_NUMBER, S_CL_PREPROC,
	S_CL_DELETED,
	S_HTRACK, S_HTHUMB,	/* the horizontal scrollbar: a band across its row */
	S_LAST			/* at most 32: STYLE() takes 5 bits */
};
#define F_UNDER		0x20	/* the accelerator of a menu */
#define F_REV		0x40	/* reversed: a focused button */
#define F_DIM		0x80	/* behind a modal; on a float, its text greyed */
#define F_HOVER		0x100	/* the mouse over it: a button, focused or not */
#define F_GREY		0x200	/* its text greyed, its background kept (a title of the bar that does not apply) */
#define F_NEW		0x400	/* the Explorer: a file new to git, in green */
#define F_MODIFIED	0x800	/* the Explorer: a file git has, modified, in yellow */
/* a file's changes (Open Changes): a line removed on red, one added on
 * green; F_PART the part of it that changed, darker; F_MARK the colour
 * itself, as the text (the signs, the changes in small at the side) */
#define F_DEL		0x1000
#define F_ADD		0x2000
#define F_PART		0x4000
#define F_MARK		0x8000
#define STYLE(a)	((a) & 0x1F)
typedef unsigned short attr_t;	/* the looks of a cell: a style and flags */

/* The keys: a character, or one of these, with the modifiers.  8 BS,
 * 9 TAB, 13 ENTER, 27 ESC; Ctrl and a letter is K_CTRL | 'A', Alt and a
 * letter K_ALT | 'A'.  They take more than 16 bits: a code point and the
 * modifiers. */
typedef long kcode;
#define K_FIRST		0x110000L
#define K_SHIFT		0x1000000L
#define K_CTRL		0x2000000L
#define K_ALT		0x4000000L
#define K_CODE(k)	((k) & 0xFFFFFFL)
#define K_UP		(K_FIRST + 0)
#define K_DOWN		(K_FIRST + 1)
#define K_LEFT		(K_FIRST + 2)
#define K_RIGHT		(K_FIRST + 3)
#define K_HOME		(K_FIRST + 4)
#define K_END		(K_FIRST + 5)
#define K_PGUP		(K_FIRST + 6)
#define K_PGDN		(K_FIRST + 7)
#define K_INS		(K_FIRST + 8)
#define K_DEL		(K_FIRST + 9)
#define K_F3		(K_FIRST + 10)
#define K_F10		(K_FIRST + 11)
#define K_RESIZE	(K_FIRST + 12)
#define K_MOUSE		(K_FIRST + 13)	/* see term_mouse */
#define K_PASTE		(K_FIRST + 14)	/* see term_paste */
#define K_NONE		(K_FIRST + 15)	/* nothing: a redraw */
#define K_F1		(K_FIRST + 16)
#define K_F2		(K_FIRST + 17)
#define K_F4		(K_FIRST + 18)
#define K_F5		(K_FIRST + 19)
#define K_F7		(K_FIRST + 20)
#define K_MODS		(K_SHIFT | K_CTRL | K_ALT)

/* the mouse of the last K_MOUSE */
enum { M_PRESS, M_DRAG, M_RELEASE, M_WHEELUP, M_WHEELDOWN, M_MOVE, M_WHEELLEFT, M_WHEELRIGHT };
enum { MB_LEFT, MB_MIDDLE, MB_RIGHT };
struct mouse {
	int x, y, kind;
	int clicks;	/* 2 for a double click, 3 for a triple one */
	int button;	/* of a press, a drag or a release */
	kcode mods;
};
extern struct mouse term_mouse;
/* Shift is held now: a window knows it, a terminal of the kitty keyboard
 * protocol too (a press or a release of Shift alone brings a K_NONE, to
 * be drawn again); another terminal tells it only with the mouse (its
 * last event) */
int term_shift(void);
/* Alt is held now: told only by a terminal of the kitty keyboard protocol
 * (a press or a release of Alt alone brings a K_NONE, to be drawn again) */
int term_alt(void);

/* the terminal: its size; 0 if it cannot be used */
int term_open(int *cols, int *rows);
void term_close(void);
int term_size(int *cols, int *rows);	/* after K_RESIZE */
/* n cells of row y from column x: their characters and looks */
void term_write(int x, int y, const cell_t *ch, const attr_t *at, int n);
/* the cursor: where it is, shown or not; a bar (DECSCUSR), or the
 * terminal's own shape */
void term_cursor(int x, int y, int visible, int bar);
/* the pointer over the cells (OSC 22): the text's I-beam, or the arrow;
 * a terminal that has not got it ignores it */
void term_pointer(int text);
void term_flush(void);
kcode term_key(void);		/* waits for one; K_NONE after a second
				   without any (the editor looks at its files) */
int term_keyready(void);	/* one waits: the screen may wait */
void term_beep(void);
void term_title(const char *name, int dirty);
/* the text of the last K_PASTE */
const char *term_paste(size_t *n);
/* the clipboard of the terminal (OSC 52): what was copied */
void term_clipboard(const char *s, size_t n);

/* the person's shell in dir, in place of the editor: the terminal its
 * own until it ends (exit), then the editor's again, drawn whole (a
 * K_RESIZE comes); 0 if it could not be started */
int term_shell(const char *dir);

/* the colours: the terminal's palette (THEME_SYSTEM), or a theme's */
void term_set_theme(int theme);

#endif
