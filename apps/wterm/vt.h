/*
 * vt.h -- terminal emulation core of wterm
 *
 * A screen of cells, a scrollback ring, the alternate screen and an
 * xterm compatible escape sequence parser (the dialect rxvt-unicode and
 * xterm share: VT100/VT220 controls, ISO 6429 CSI, DEC private modes,
 * SGR with 16, 256 and direct colors, OSC titles, OSC 52 clipboard
 * writes, bracketed paste and * mouse reporting). No user interface code: the view reads the cells and
 * the emulator talks back through callbacks.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WTERM_VT_H
#define WTERM_VT_H

#include <stddef.h>
#include <stdint.h>

#define WTERM_VERSION "0.1"	/* XTVERSION answers it */

/* colors: 0-255 palette, or one of these */
#define VT_DEFAULT_FG 256u
#define VT_DEFAULT_BG 257u
#define VT_RGB(r, g, b) (0x1000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define VT_IS_RGB(c) (((c) & 0x1000000u) != 0)

enum {
	VT_BOLD = 1 << 0,
	VT_DIM = 1 << 1,
	VT_ITALIC = 1 << 2,
	VT_UNDERLINE = 1 << 3,
	VT_BLINK = 1 << 4,
	VT_REVERSE = 1 << 5,
	VT_INVISIBLE = 1 << 6,
	VT_STRIKE = 1 << 7,
	VT_WIDE = 1 << 8,	/* first half of a double width character */
	VT_WIDE_CONT = 1 << 9	/* second half: draw nothing */
};

/* OSC 133 marks of the shell, on the first cell written after them: a
 * prompt (A) and the output of a command (C) begin there */
#define VT_PROMPT_START (1u << 13)
#define VT_OUTPUT_START (1u << 14)

/* the style of VT_UNDERLINE: bits 10-12 of attr (SGR 4:1 to 4:5, 21) */
enum { VT_UL_SINGLE, VT_UL_DOUBLE, VT_UL_CURLY, VT_UL_DOTTED, VT_UL_DASHED };
#define VT_UL_SHIFT 10
#define VT_UL_MASK (7u << VT_UL_SHIFT)
#define VT_UL_STYLE(attr) (((attr) & VT_UL_MASK) >> VT_UL_SHIFT)

typedef struct {
	uint32_t ch;	/* Unicode code point; 0 = empty */
	uint32_t fg, bg;
	uint16_t attr;
	uint16_t link;	/* OSC 8: the link the cell is part of (vt_link_uri); 0 = none */
	uint32_t comb;	/* a combining mark drawn over ch; 0 = none */
	uint32_t ul;	/* the underline's color (SGR 58); VT_DEFAULT_FG: the text's */
	uint32_t tile;	/* with image: the part of it the cell shows, row << 16 | column (in cells) */
	uint16_t image;	/* a picture (sixel) over the cell (vt_image); 0 = none */
} VTCell;

typedef struct {
	VTCell *cells;
	int width;	/* cells allocated (scrollback lines keep their width) */
	int wrapped;	/* continues on the next line: the width it was cut at; 0 if not */
	int mark;	/* a line editor began to read at column mark - 1; 0: none */
	int dirty;
} VTLine;

/* mouse reporting modes */
enum { VT_MOUSE_NONE, VT_MOUSE_X10 = 9, VT_MOUSE_NORMAL = 1000, VT_MOUSE_BUTTON = 1002, VT_MOUSE_ANY = 1003 };

/*
 * The pointer's shape a program asked for (OSC 22), over the cells;
 * VT_POINTER_NONE: not asked, the terminal chooses.
 */
enum {
	VT_POINTER_NONE, VT_POINTER_DEFAULT, VT_POINTER_TEXT, VT_POINTER_HAND, VT_POINTER_MOVE,
	VT_POINTER_RESIZE_H, VT_POINTER_RESIZE_V, VT_POINTER_WAIT, VT_POINTER_CROSSHAIR,
	VT_POINTER_NOT_ALLOWED
};

typedef struct VT VT;

typedef struct {
	void *data;
	void (*write)(void *data, const char *bytes, size_t len);	/* answers to the program */
	void (*title)(void *data, const char *title);
	void (*iconTitle)(void *data, const char *title);
	void (*bell)(void *data);
	/*
	 * OSC 52: the program sets a selection, 'c' the clipboard, 'p' the
	 * primary; text decoded from base64, len bytes (a NUL after them).
	 * Reading the selections back ('?') is never answered.
	 */
	void (*clipboard)(void *data, char which, const char *text, size_t len);
	/*
	 * The colors a program asks for or sets: OSC 4 (the palette, index
	 * 0-255), 10 the text, 11 the background, 12 the cursor (index 0).
	 * getColor: its 16 bit components, 0 if not known; setColor: spec as
	 * the program wrote it ("#rrggbb", "rgb:r/g/b", a name), NULL back to
	 * the configured one. Never kept in the preferences.
	 */
	int (*getColor)(void *data, int which, int index, unsigned short rgb[3]);
	void (*setColor)(void *data, int which, int index, const char *spec);
	/* the size in pixels of the text area and of a cell (CSI 14 t, 16 t) */
	void (*pixelSize)(void *data, int *width, int *height, int *cellWidth, int *cellHeight);
	/*
	 * The kitty graphics protocol: a PNG decoded (premultiplied ARGB,
	 * malloc'd; NULL when not one), a zlib stream inflated (maxOut bytes
	 * at most; malloc'd, NULL when bad). NULL: those formats refused.
	 */
	uint32_t *(*decodePNG)(void *data, const unsigned char *png, size_t len, int *width, int *height);
	unsigned char *(*inflate)(void *data, const unsigned char *in, size_t len, size_t *outLen, size_t maxOut);
	/* OSC 9 ; body, OSC 777 ; notify ; title ; body: a notification asked (title may be NULL) */
	void (*notify)(void *data, const char *title, const char *body);
} VTCallbacks;

enum { VT_COLOR_PALETTE = 4, VT_COLOR_FG = 10, VT_COLOR_BG = 11, VT_COLOR_CURSOR = 12 };

/* saveLines: the scrollback's length; 0 none, negative unlimited (it grows as long as memory lasts) */
VT *vt_new(int cols, int rows, int saveLines, const VTCallbacks *cb);
void vt_free(VT *vt);
void vt_resize(VT *vt, int cols, int rows);
/*
 * The user typed or pasted: what comes after is no prompt. A line editor
 * whose text follows the mark it reads from without any input is one that
 * writes its prompt after it.
 */
void vt_user_input(VT *vt);
void vt_write(VT *vt, const char *data, size_t len);	/* output of the program */
void vt_reset(VT *vt);
/* $TERM of the program: the TN capability XTGETTCAP answers (default xterm-256color) */
void vt_set_term_name(VT *vt, const char *name);

int vt_cols(VT *vt);
int vt_rows(VT *vt);
/* row 0..rows-1 of the screen; negative rows reach into the scrollback */
VTLine *vt_line(VT *vt, int row);
int vt_scrollback_count(VT *vt);	/* lines available above the screen */
/* lines that went up from the top of the main screen since it began (into the scrollback, or
 * gone when it is full): what moved the rows of a text kept by its row number */
unsigned long vt_lines_scrolled(VT *vt);
void vt_cursor(VT *vt, int *x, int *y, int *visible);

/* modes the view needs */
int vt_app_cursor(VT *vt);
int vt_app_keypad(VT *vt);
int vt_alt_screen(VT *vt);
/* the kitty keyboard protocol's flags in force (a program asked for them) */
enum {
	VT_KEYS_DISAMBIGUATE = 1,	/* Esc, Alt and Ctrl with a key: CSI ... u */
	VT_KEYS_EVENTS = 2,		/* repeats and releases told */
	VT_KEYS_ALTERNATES = 4,		/* the shifted key after the code (code:shifted); the base layout key is not sent */
	VT_KEYS_ALL = 31,
	VT_KEYS_ESCAPES = 8,		/* every key a CSI sequence, the modifiers too */
	VT_KEYS_TEXT = 16		/* the text of a key with it */
};
int vt_key_flags(VT *vt);
/* mode 2026: the program draws a frame; the view waits for its end to paint */
int vt_synchronized(VT *vt);
int vt_bracketed_paste(VT *vt);
int vt_mouse_mode(VT *vt);
int vt_mouse_sgr(VT *vt);
int vt_pointer_shape(VT *vt);	/* VT_POINTER_* */
int vt_focus_events(VT *vt);
int vt_reverse_video(VT *vt);
int vt_cursor_blink(VT *vt);
int vt_cursor_style(VT *vt);	/* DECSCUSR: 0/1/2 block, 3/4 underline, 5/6 bar */
const char *vt_title(VT *vt);
/*
 * OSC 8: the address of a cell's link, NULL for none (or one dropped: a
 * link no cell shows any more makes room for others). Only http, https,
 * ftp, mailto and local file addresses are kept.
 */
const char *vt_link_uri(VT *vt, unsigned link);
/*
 * A picture the cells show (VTCell.image): premultiplied ARGB, width x
 * height, drawn when cells were cellWidth x cellHeight pixels; NULL for
 * none (or one dropped: the pictures take some 256 MiB at most, those no
 * cell shows going first, then the oldest).
 */
const uint32_t *vt_image(VT *vt, unsigned image, int *width, int *height, int *cellWidth, int *cellHeight);

/* OSC 7: the folder the shell said it is in (a local file:// address, decoded); NULL: not said */
const char *vt_cwd(VT *vt);

/* drops the dirty marks after a repaint; vt_any_dirty() tells if one is needed */
void vt_clear_dirty(VT *vt);
int vt_any_dirty(VT *vt);
void vt_mark_all_dirty(VT *vt);

/* width of a code point in cells: 0, 1 or 2 (wcwidth.c) */
int vt_wcwidth(uint32_t cp);

#endif
