/* The POSIX terminal: raw termios, the alternate screen, truecolor in the
 * colours of the terminal itself (asked with OSC 4, 10 and 11), UTF-8, the
 * mouse (SGR), bracketed paste, OSC 52 for the clipboard and OSC 0 for the
 * title. */
#define _XOPEN_SOURCE 700
#define __BSD_VISIBLE 1	/* SIGWINCH and the window size: the BSDs hide them from POSIX programs */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "term.h"
#include "colours.h"

struct mouse term_mouse;
const char plat_name[] = "wmed";
const char *const plat_options[] = { 0 };

static struct termios saved;
static char out[16384];
static int nout, curat = -1, isopen;
static int pointer = -1;	/* the shape asked last (term_pointer); -1: none */
static volatile sig_atomic_t resized;
/* Shift is held: told by the kitty keyboard protocol (the press and the
 * release of Shift alone, the modifiers of a key) and by the mouse (its
 * events) */
static char shiftdown;
static int title_dirty = -1;	/* the title sent last: dirty (-1 none) */

/* the screen taken: the alternate screen, the mouse (all its moves, the
   focus, SGR), bracketed paste, the keys of modifyOtherKeys and the kitty
   keyboard protocol (1 Esc, Alt and Ctrl told apart, 2 the keys let go,
   8 all keys so, the modifiers too, 16 their text: Alt held is known; a
   terminal without them ignores them), cleared */
static const char enter_seq[] = "\033[?1049h\033[?1003;1004;1006;2004h\033[>4;1m\033[>27u\033[H\033[2J";
/* and given back: the terminal's own looks, cursor and title */
static const char leave_seq[] = "\033[0m\033[0 q\033[?25h\033]0;\a\033[<u\033[>4;0m\033[?1003;1004;1006;2004l\033[?1049l";


static void
emit(const char *s, int n)
{
	if(nout + n > (int)sizeof out)
		term_flush();
	if(n > (int)sizeof out) {
		(void)!write(1, s, n);
		return;
	}
	memcpy(out + nout, s, n);
	nout += n;
}

static void
emits(const char *s)
{
	emit(s, (int)strlen(s));
}

void
term_flush(void)
{
	int n = 0, r;

	while(n < nout) {
		r = (int)write(1, out + n, nout - n);
		if(r <= 0)
			break;
		n += r;
	}
	nout = 0;
}

static int
parse_rgb(const char *s, unsigned long *c)
{
	unsigned long v[3];
	int i, n;
	const char *p = strstr(s, "rgb:");

	if(p == 0)
		return 0;
	p += 4;
	for(i = 0; i < 3; i++) {
		v[i] = 0;
		for(n = 0; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'); p++, n++)
			v[i] = v[i] * 16 + (unsigned long)(*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
		if(n == 0)
			return 0;
		if(n > 2)
			v[i] >>= 4 * (n - 2);
		else if(n == 1)
			v[i] *= 17;
		if(i < 2 && *p++ != '/')
			return 0;
	}
	*c = v[0] << 16 | v[1] << 8 | v[2];
	return 1;
}

static int
waitkey(int ms)
{
	struct pollfd p;

	p.fd = 0;
	p.events = POLLIN;
	return poll(&p, 1, ms) > 0;
}

/* the palette, as the terminal answers: the answers end at the one of
 * DA1 (ESC [ ? ... c), which every terminal gives */
static void
ask_colours(void)
{
	char b[4096], *p, *e;
	int n = 0, r, idx;
	unsigned long c;

	emits("\033]4;0;?;1;?;2;?;3;?;4;?;5;?;6;?;7;?\a"
	    "\033]4;8;?;9;?;10;?;11;?;12;?;13;?;14;?;15;?\a"
	    "\033]10;?\a\033]11;?\a\033[c");
	term_flush();
	while(n < (int)sizeof b - 1 && waitkey(300)) {
		r = (int)read(0, b + n, sizeof b - 1 - n);
		if(r <= 0)
			break;
		n += r;
		b[n] = 0;
		if((p = strstr(b, "\033[?")) != 0 && strchr(p, 'c'))
			break;
	}
	b[n] = 0;
	for(p = b; (p = strstr(p, "\033]")) != 0; p = e) {
		p += 2;
		for(e = p; *e && *e != '\a' && *e != '\033'; e++)
			;
		if(*e)
			*e++ = 0;
		if(strncmp(p, "4;", 2) == 0) {
			idx = atoi(p + 2);
			if(idx >= 0 && idx < 16 && parse_rgb(p, &c))
				pal[idx] = c;
		} else if(strncmp(p, "10;", 3) == 0 && parse_rgb(p, &c))
			pal[FG] = c;
		else if(strncmp(p, "11;", 3) == 0 && parse_rgb(p, &c))
			pal[BG] = c;
	}
}

/* --- the screen ---------------------------------------------------------- */

static void
onwinch(int sig)
{
	(void)sig;
	resized = 1;
}

int
term_size(int *cols, int *rows)
{
	struct winsize ws;

	*cols = 80;
	*rows = 25;
	if(ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
		*cols = ws.ws_col;
		*rows = ws.ws_row;
	}
	if(*cols < 20)
		*cols = 20;
	if(*rows < 8)
		*rows = 8;
	curat = -1;
	return 1;
}

/* the keys raw: each byte as it comes, nothing echoed nor turned into a
 * signal */
static void
raw(void)
{
	struct termios t = saved;

	t.c_iflag &= ~(IXON | ICRNL | INLCR | ISTRIP | BRKINT);
	t.c_oflag &= ~OPOST;
	t.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
	t.c_cc[VMIN] = 1;
	t.c_cc[VTIME] = 0;
	tcsetattr(0, TCSAFLUSH, &t);
}

int
term_open(int *cols, int *rows)
{
	struct sigaction sa;

	if(!isatty(0) || !isatty(1) || tcgetattr(0, &saved) < 0)
		return 0;
	raw();
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = onwinch;
	sigaction(SIGWINCH, &sa, 0);
	isopen = 1;
	ask_colours();
	colours_system();	/* the terminal's, for the System theme */
	colours_styles();
	term_size(cols, rows);
	emits(enter_seq);
	pointer = -1;
	return 1;
}

/* the colours of a theme: the cells drawn again in them (the editor
 * redraws all) */
void
term_set_theme(int theme)
{
	colours_theme(theme);
	curat = -1;
}

static int cur_bar;	/* the cursor a bar (DECSCUSR), not the terminal's own shape */

void
term_close(void)
{
	if(!isopen)
		return;
	if(pointer >= 0)	/* the terminal's own again */
		emits("\033]22;\033\\");
	emits(leave_seq);
	term_flush();
	tcsetattr(0, TCSAFLUSH, &saved);
	isopen = 0;
	cur_bar = 0;	/* the terminal's shape again */
}

static void
style(int at)
{
	char b[80];
	unsigned long fg = sfg[STYLE(at)], bg = sbg[STYLE(at)], t;

	if(at == curat)
		return;
	curat = at;
	if(at & F_DIM) {	/* greyed (on a float: the text alone, an item
				   that does not apply) */
		fg = colour_blend(fg, STYLE(at) == S_FLOAT ? bg : pal[BG], 1, 2);
		if(STYLE(at) != S_FLOAT)
			bg = colour_blend(bg, pal[BG], 1, 2);
	}
	if(at & (F_NEW | F_MODIFIED))
		fg = pal[at & F_NEW ? GREEN : YELLOW];
	if(at & (F_DEL | F_ADD)) {
		t = pal[at & F_DEL ? RED : GREEN];
		if(at & F_MARK)
			fg = t;
		else
			bg = at & F_PART ? colour_blend(t, bg, 2, 5) : colour_blend(t, bg, 1, 6);
	}
	if(at & F_GREY)
		fg = colour_blend(fg, bg, 1, 2);
	if(at & F_REV) {
		t = fg;
		fg = bg;
		bg = t;
	}
	if(at & F_HOVER)	/* the mouse over it: a tint of the text's colour */
		bg = colour_blend(fg, bg, 1, 5);
	snprintf(b, sizeof b, "\033[0;%s38;2;%lu;%lu;%lu;48;2;%lu;%lu;%lum", at & F_UNDER ? "4;" : "",
	    fg >> 16, fg >> 8 & 0xFF, fg & 0xFF, bg >> 16, bg >> 8 & 0xFF, bg & 0xFF);
	emits(b);
}

static const char *const glyphs[G_LAST] = {
	" ", "\xe2\x94\x8c", "\xe2\x94\x90", "\xe2\x94\x94", "\xe2\x94\x98",
	"\xe2\x94\x80", "\xe2\x94\x82",		/* ┌ ┐ └ ┘ ─ │ */
	"\xe2\x96\x88",				/* █ */
	"\xe2\x9c\x93", " ",			/* ✓, and none */
	"\xe2\x88\x99", "\xe2\x80\xa6",		/* ∙ … */
	"\xef\xbf\xbd",				/* � */
	"\xe2\x94\x80", "\xe2\x86\xb5", "\xe2\x97\x86",	/* ─ (a tab's first cell) ↵ ◆ */
	"\xe2\x96\xb2", "\xe2\x96\xbc",		/* ▲ ▼ */
	"\xe2\x98\x91", "\xe2\x98\x90",		/* ☑ ☐ */
	"\xe2\x97\x80", "\xe2\x96\xb6",		/* ◀ ▶ */
	"\xf0\x9f\xac\x8b",		/* the middle third of a cell (U+1FB0B):
					   level with the arrows */
	"\xf0\x9f\xac\x87", "\xf0\x9f\xac\x83",	/* its right half, its left
					   half (U+1FB07, U+1FB03) */
	"\xe2\x94\x80", "\xe2\x86\x92",		/* a tab: ─ to its last cell, → */
	"\xe2\x94\x82",				/* │ an indent guide */
	"\xe2\x94\x9c", "\xe2\x94\xa4",		/* ├ ┤ */
};

static int
utf8(unsigned long c, char *s)
{
	if(c < 0x80) {
		s[0] = (char)c;
		return 1;
	}
	if(c < 0x800) {
		s[0] = (char)(0xC0 | c >> 6);
		s[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if(c < 0x10000) {
		s[0] = (char)(0xE0 | c >> 12);
		s[1] = (char)(0x80 | (c >> 6 & 0x3F));
		s[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	s[0] = (char)(0xF0 | c >> 18);
	s[1] = (char)(0x80 | (c >> 12 & 0x3F));
	s[2] = (char)(0x80 | (c >> 6 & 0x3F));
	s[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

/* A frame: the cells that changed, then the cursor (term_cursor), sent at
 * once.  While the cells are written the cursor is hidden (else it is
 * seen running over the screen to each of them) and the terminal is told
 * the frame is one (synchronized output: drawn whole, where it knows it). */
static char framing;		/* cells written: the cursor hidden, the frame open */
static int cur_x = -1, cur_y = -1, cur_on;	/* the cursor as the terminal has it */

void
term_write(int x, int y, const cell_t *ch, const attr_t *at, int n)
{
	char b[32];
	int i;

	if(!framing) {
		emits("\033[?2026h\033[?25l");
		framing = 1;
		cur_on = 0;
	}
	snprintf(b, sizeof b, "\033[%d;%dH", y + 1, x + 1);
	emits(b);
	for(i = 0; i < n; i++) {
		if(ch[i] == CELL_WIDE)
			continue;
		style(at[i]);
		if(ch[i] < G_LAST)
			emits(glyphs[ch[i]]);
		else
			emit(b, utf8(ch[i], b));
	}
}

void
term_pointer(int text)
{
	text = text != 0;
	if(!isopen || text == pointer)
		return;
	pointer = text;
	emits(text ? "\033]22;text\033\\" : "\033]22;default\033\\");
	if(!framing)	/* in a frame: sent with it (term_cursor) */
		term_flush();
}

void
term_cursor(int x, int y, int visible, int bar)
{
	char b[48];

	bar = bar != 0;
	if(visible && bar != cur_bar) {	/* a blinking bar, or the terminal's own */
		emits(bar ? "\033[5 q" : "\033[0 q");
		cur_bar = bar;
	}
	if(!visible) {
		if(cur_on || framing)
			emits("\033[?25l");
		cur_on = 0;
	} else if(framing || !cur_on || x != cur_x || y != cur_y) {
		/* where it goes, shown: only when it moved or the frame hid it
		   (shown again, a terminal starts its blink over) */
		snprintf(b, sizeof b, "\033[%d;%dH\033[?25h", y + 1, x + 1);
		emits(b);
		cur_x = x;
		cur_y = y;
		cur_on = 1;
	}
	if(framing)
		emits("\033[?2026l");
	framing = 0;
	term_flush();
}

int
term_shift(void)
{
	return shiftdown;
}

void
term_beep(void)
{
	emits("\a");
	term_flush();
}

void
term_title(const char *name, int dirty)
{
	static char last[64];
	char b[128];
	const char *p;
	int n = 0;

	if(strncmp(last, name, sizeof last - 1) == 0 && dirty == title_dirty)
		return;
	strncpy(last, name, sizeof last - 1);
	title_dirty = dirty;
	emits("\033]0;");
	if(dirty)
		emits("\xe2\x97\x8f ");		/* ● */
	for(p = name; *p && n < (int)sizeof b - 1; p++)
		if((unsigned char)*p >= ' ' && *p != 127)
			b[n++] = *p;
	b[n] = 0;
	emits(b);
	emits(" - ");
	emits(plat_name);
	emits("\033\\");
	term_flush();
}

void
term_clipboard(const char *s, size_t n)
{
	static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char q[4];
	size_t i;
	unsigned long v;

	if(n > 128 * 1024)
		return;		/* too large for the terminal to take */
	emits("\033]52;c;");
	for(i = 0; i < n; i += 3) {
		v = (unsigned long)(unsigned char)s[i] << 16;
		if(i + 1 < n)
			v |= (unsigned long)(unsigned char)s[i + 1] << 8;
		if(i + 2 < n)
			v |= (unsigned char)s[i + 2];
		q[0] = b64[v >> 18 & 63];
		q[1] = b64[v >> 12 & 63];
		q[2] = i + 1 < n ? b64[v >> 6 & 63] : '=';
		q[3] = i + 2 < n ? b64[v & 63] : '=';
		emit(q, 4);
	}
	emits("\a");
	term_flush();
}

/* --- the keys ------------------------------------------------------------ */

static unsigned char inbuf[4096];
static int inlen, inpos;
static char *pastebuf;
static size_t pastelen, pastecap;

static int
getbyte(int ms)
{
	int r;

	if(inpos < inlen)
		return inbuf[inpos++];
	if(ms >= 0 && !waitkey(ms))
		return -1;
	for(;;) {
		r = (int)read(0, inbuf, sizeof inbuf);
		if(r > 0)
			break;
		if(r == 0)
			return -1;
		if(resized)
			return -2;
	}
	inlen = r;
	inpos = 1;
	return inbuf[0];
}

int
term_keyready(void)
{
	return inpos < inlen || waitkey(0);
}

const char *
term_paste(size_t *n)
{
	*n = pastelen;
	return pastebuf;
}

static void
paste_add(int c)
{
	char *p;

	if(pastelen == pastecap) {
		p = realloc(pastebuf, pastecap ? pastecap * 2 : 4096);
		if(p == 0)
			return;
		pastebuf = p;
		pastecap = pastecap ? pastecap * 2 : 4096;
	}
	pastebuf[pastelen++] = (char)c;
}

/* the text until ESC [ 201 ~ */
static long
read_paste(void)
{
	static const char end[] = "\033[201~";
	int c, m = 0, i;

	pastelen = 0;
	while((c = getbyte(-1)) >= 0) {
		if(c == (unsigned char)end[m]) {
			if(++m == 6)
				break;
			continue;
		}
		for(i = 0; i < m; i++)	/* a part of the end that was not: text */
			paste_add(end[i]);
		m = c == end[0];
		if(!m)
			paste_add(c);
	}
	return K_PASTE;
}

static kcode
mods(int m)
{
	kcode k = 0;

	if(m > 1) {
		if((m - 1) & 1)
			k |= K_SHIFT;
		if((m - 1) & 2)
			k |= K_ALT;
		if((m - 1) & 4)
			k |= K_CTRL;
	}
	return k;
}

static long
mouse(int b, int x, int y, int up)
{
	static struct timespec last;
	static int lx, ly, lclicks;
	struct timespec now;
	long ms;

	term_mouse.x = x - 1;
	term_mouse.y = y - 1;
	term_mouse.mods = (b & 4 ? K_SHIFT : 0) | (b & 8 ? K_ALT : 0) | (b & 16 ? K_CTRL : 0);
	shiftdown = (b & 4) != 0;
	term_mouse.clicks = 1;
	term_mouse.button = b & 3;	/* 3: none (a move) */
	if(b & 64) {
		if(b & 2)	/* the wheel sideways */
			term_mouse.kind = (b & 1) ? M_WHEELRIGHT : M_WHEELLEFT;
		else
			term_mouse.kind = (b & 1) ? M_WHEELDOWN : M_WHEELUP;
	} else if(up)
		term_mouse.kind = M_RELEASE;
	else if(b & 32)
		term_mouse.kind = (b & 3) == 3 ? M_MOVE : M_DRAG;
	else {
		term_mouse.kind = M_PRESS;
		if((b & 3) == 3)
			return K_NONE;
		/* the clicks in a row at one place: 1, 2, 3, then 1 again */
		clock_gettime(CLOCK_MONOTONIC, &now);
		ms = (now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000;
		if(ms < 400 && lx == term_mouse.x && ly == term_mouse.y && term_mouse.button == MB_LEFT)
			term_mouse.clicks = lclicks % 3 + 1;
		lclicks = term_mouse.clicks;
		last = now;
		lx = term_mouse.x;
		ly = term_mouse.y;
	}
	return K_MOUSE;
}

/* Alt is held: told by the kitty keyboard protocol (the press and the
 * release of Alt alone), when the terminal has it */
static char altdown;

int
term_alt(void)
{
	return altdown;
}

/* the kitty keyboard protocol's codes of Alt (left, right), and the first
 * and last of its modifier keys */
#define KITTY_ALT_L	57443
#define KITTY_ALT_R	57449
#define KITTY_SHIFT_L	57441
#define KITTY_SHIFT_R	57447
#define KITTY_MOD_FIRST	57441
#define KITTY_MOD_LAST	57452
#define KITTY_CAPS	57358

/* a key of the PC: CSI params final; the params' parts after ':' too (the
 * kitty keyboard protocol: code ; modifiers:event ; text).  0: nothing,
 * read on (a key let go) */
static long
csi(void)
{
	int p[4] = { 0, 0, 0, 0 }, sub[4] = { 0, 0, 0, 0 }, np = 0, part = 0, c, priv = 0, ev;
	kcode m;

	c = getbyte(50);
	if(c == '<' || c == '?' || c == '>') {
		priv = c;
		c = getbyte(50);
	}
	for(;;) {
		if(c >= '0' && c <= '9') {
			if(np == 0)
				np = 1;
			if(part == 0)
				p[np - 1] = p[np - 1] * 10 + c - '0';
			else if(part == 1)	/* the first part after ':' kept */
				sub[np - 1] = sub[np - 1] * 10 + c - '0';
		} else if(c == ';') {
			if(np == 0)
				np = 1;
			if(np < 4)
				np++;
			part = 0;
		} else if(c == ':') {
			if(np == 0)
				np = 1;
			part++;
		} else
			break;
		c = getbyte(50);
	}
	if(c < 0)
		return 27;
	if(priv == '<' && (c == 'M' || c == 'm'))
		return mouse(p[0], p[1], p[2], c == 'm');
	if(priv)
		return K_NONE;	/* an answer to a question */
	ev = sub[1] ? sub[1] : 1;	/* 1 pressed, 2 repeated, 3 let go */
	m = mods(p[1]);
	if(c == 'O') {	/* the terminal's window lost the keyboard: Alt, Shift let go */
		altdown = 0;
		shiftdown = 0;
		return K_NONE;
	}
	if(c == 'u') {
		if(p[0] == KITTY_ALT_L || p[0] == KITTY_ALT_R) {
			altdown = ev != 3;
			return K_NONE;	/* drawn again: the menu bar shows its letters */
		}
		if(p[0] == KITTY_SHIFT_L || p[0] == KITTY_SHIFT_R) {
			shiftdown = ev != 3;
			return K_NONE;	/* drawn again: a menu shows what Shift changes */
		}
		if(np >= 2) {
			altdown = (m & K_ALT) != 0;
			shiftdown = (m & K_SHIFT) != 0;
		}
		if(ev == 3 || p[0] == KITTY_CAPS || (p[0] >= KITTY_MOD_FIRST && p[0] <= KITTY_MOD_LAST))
			return 0;
		switch(p[0]) {
		case 13: case 9: case 27: return p[0] | m;
		case 127: return 8 | m;
		}
		if(m & (K_CTRL | K_ALT))	/* as modifyOtherKeys: a letter in capital */
			return (p[0] >= 'a' && p[0] <= 'z' ? p[0] - 32 : p[0]) | m;
		if(np >= 3 && p[2])	/* its text: what it types */
			return p[2];
		if((m & K_SHIFT) && p[0] >= 'a' && p[0] <= 'z')
			return p[0] - 32;
		return p[0] | m;
	}
	if(ev == 3)
		return 0;	/* a key let go: nothing */
	switch(c) {
	case 'A': return K_UP | m;
	case 'B': return K_DOWN | m;
	case 'C': return K_RIGHT | m;
	case 'D': return K_LEFT | m;
	case 'H': return K_HOME | m;
	case 'F': return K_END | m;
	case 'Q': return K_F2 | m;
	case 'R': return K_F3 | m;
	case 'Z': return K_SHIFT | 9;
	case '~':
		break;
	default:
		return K_NONE;
	}
	switch(p[0]) {
	case 1: case 7: return K_HOME | m;
	case 4: case 8: return K_END | m;
	case 2: return K_INS | m;
	case 3: return K_DEL | m;
	case 5: return K_PGUP | m;
	case 6: return K_PGDN | m;
	case 12: return K_F2 | m;
	case 13: return K_F3 | m;
	case 15: return K_F5 | m;
	case 18: return K_F7 | m;
	case 21: return K_F10 | m;
	case 200: return read_paste();
	case 27:	/* modifyOtherKeys: 27 ; mods ; code */
		if(p[2] >= 'a' && p[2] <= 'z')
			return (p[2] - 32) | m;
		if(p[2] >= 'A' && p[2] <= 'Z')
			return p[2] | m | K_SHIFT;
		if(p[2] == 127)
			return 8 | m;
		return p[2] | m;
	}
	return K_NONE;
}

static long
utf8key(int c)
{
	int n, i, d;
	long cp;

	if(c >= 0xF0) {
		n = 3;
		cp = c & 7;
	} else if(c >= 0xE0) {
		n = 2;
		cp = c & 15;
	} else if(c >= 0xC0) {
		n = 1;
		cp = c & 31;
	} else
		return 0xFFFD;
	for(i = 0; i < n; i++) {
		d = getbyte(50);
		if(d < 0 || (d & 0xC0) != 0x80)
			return 0xFFFD;
		cp = cp << 6 | (d & 0x3F);
	}
	return cp;
}

static long
key(void)
{
	int c, d;

	term_flush();
	for(;;) {
		if(resized) {
			resized = 0;
			return K_RESIZE;
		}
		if(inpos >= inlen && !waitkey(1000)) {
			if(resized)
				continue;	/* K_RESIZE, above */
			return K_NONE;	/* idle a second */
		}
		c = getbyte(-1);
		if(c == -2)
			continue;
		if(c < 0)
			return K_CTRL | 'Q';	/* the terminal went */
		break;
	}
	if(c == 127)
		return 8;
	if(c == 8)
		return K_CTRL | 8;
	if(c == 9 || c == 13)
		return c;
	if(c == 0)
		return K_CTRL | ' ';
	if(c < 27)
		return K_CTRL | ('A' + c - 1);
	if(c > 27 && c < 32)	/* Ctrl+\ ] ^ _ */
		return K_CTRL | ('A' + c - 1);
	if(c >= 0x80)
		return utf8key(c);
	if(c != 27)
		return c;
	d = getbyte(30);
	if(d == 27)
		inpos--;	/* Esc, then another key: that one is read next */
	if(d < 0 || d == 27)
		return 27;
	if(d == '[')
		return csi();
	if(d == 'O') {
		d = getbyte(50);
		switch(d) {
		case 'A': return K_UP;
		case 'B': return K_DOWN;
		case 'C': return K_RIGHT;
		case 'D': return K_LEFT;
		case 'H': return K_HOME;
		case 'F': return K_END;
		case 'Q': return K_F2;
		case 'R': return K_F3;
		}
		return K_NONE;
	}
	if(d >= 'a' && d <= 'z')
		return K_ALT | (d - 32);
	if(d == 13)
		return K_ALT | 13;
	if(d < 27)
		return K_CTRL | K_ALT | ('A' + d - 1);
	return K_ALT | d;
}

long
term_key(void)
{
	kcode k;

	while((k = key()) == 0)	/* a key let go: the next */
		;
	return k;
}

/* --- a shell ------------------------------------------------------------- */

/* the person's shell: $SHELL, else the one of the accounts' database */
static const char *
shell(void)
{
	const char *sh = getenv("SHELL");
	struct passwd *pw;

	if(sh && *sh)
		return sh;
	if((pw = getpwuid(getuid())) != 0 && pw->pw_shell && *pw->pw_shell)
		return pw->pw_shell;
	return "/bin/sh";
}

int
term_shell(const char *dir)
{
	static const int sigs[] = { SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU, SIGPIPE, SIGWINCH };
	struct sigaction ign, old;
	const char *sh = shell();
	long max, fd;
	pid_t pid, r;
	size_t i;
	int status;

	if(!isopen)
		return 0;
	memset(&ign, 0, sizeof ign);
	ign.sa_handler = SIG_IGN;
	sigaction(SIGTTOU, &ign, &old);	/* the terminal given and taken back */
	emits(leave_seq);
	term_flush();
	tcsetattr(0, TCSAFLUSH, &saved);
	if((pid = fork()) == 0) {
		struct sigaction dfl;

		setpgid(0, 0);	/* its own group, in the foreground: Ctrl+C is its own */
		tcsetpgrp(0, getpgrp());	/* SIGTTOU still ignored */
		memset(&dfl, 0, sizeof dfl);
		dfl.sa_handler = SIG_DFL;
		for(i = 0; i < sizeof sigs / sizeof sigs[0]; i++)
			sigaction(sigs[i], &dfl, 0);
		max = sysconf(_SC_OPEN_MAX);	/* the editor's files are not its */
		if(max < 0 || max > 65536)
			max = 65536;
		for(fd = 3; fd < max; fd++)
			close((int)fd);
		if(chdir(dir) == 0)
			execl(sh, sh, (char *)0);
		_exit(127);
	}
	if(pid > 0) {
		setpgid(pid, pid);	/* as the child does: whichever comes first */
		tcsetpgrp(0, pid);
		do
			r = waitpid(pid, &status, 0);
		while(r < 0 && errno == EINTR);
		tcsetpgrp(0, getpgrp());	/* the keys the editor's again */
	}
	sigaction(SIGTTOU, &old, 0);
	/* the screen taken again: drawn whole, its size asked (it may have
	   changed while the shell ran), what was typed for the shell dropped */
	raw();
	inpos = inlen = 0;
	emits(enter_seq);
	if(pointer >= 0)
		emits(pointer ? "\033]22;text\033\\" : "\033]22;default\033\\");
	term_flush();
	curat = -1;
	cur_on = 0;
	cur_bar = 0;
	cur_x = cur_y = -1;
	title_dirty = -1;
	resized = 1;
	return pid > 0;
}
