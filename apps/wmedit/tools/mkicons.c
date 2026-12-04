/*
 * mkicons.c -- the icons of the languages of the editor, made from its
 * table (src/lang/langs): one SVG each, the short name of the language
 * (C, PY, RS, C++, {}) in its colour, a glyph as the icons of an
 * editor's side bar, the letters drawn as strokes (an icon is read without fonts: libwings' SVG skips
 * <text>).  The Explorer's side bar shows them by the files' names; the
 * kinds that are no language (a folder, an image, an archive...) are
 * drawn by hand in data/icons/files.
 *
 *   mkicons OUTDIR     writes OUTDIR/NAME.svg for each language
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/lang/syntax.h"

/* the colour and the label of a language known by its look; the others:
 * a colour of their name, the first suffix as the label */
static const struct {
	const char *name, *color, *label;
} known[] = {
	{ "ada", "#02a35a", "ADA" },
	{ "asm", "#6e4c13", "ASM" },
	{ "awk", "#4a7f2c", "AWK" },
	{ "bash", "#3e7d1c", "SH" },
	{ "batch", "#5b7d1a", "BAT" },
	{ "c", "#3f6cb4", "C" },
	{ "caml", "#ef7a08", "ML" },
	{ "clojure", "#db5855", "CLJ" },
	{ "cmake", "#da3434", "CM" },
	{ "cobol", "#005ca5", "CBL" },
	{ "coffeescript", "#244776", "CS" },
	{ "cpp", "#f34b7d", "C++" },
	{ "crystal", "#2b2b2b", "CR" },
	{ "csharp", "#178600", "C#" },
	{ "css", "#563d7c", "CSS" },
	{ "cuda", "#3a7a3a", "CU" },
	{ "d", "#ba595e", "D" },
	{ "dart", "#00a4ab", "DT" },
	{ "diff", "#4a8a8a", "+-" },
	{ "dockerfile", "#2496ed", "DK" },
	{ "elixir", "#6e4a7e", "EX" },
	{ "elm", "#60b5cc", "ELM" },
	{ "erlang", "#b83998", "ERL" },
	{ "fish", "#3e7d1c", "FSH" },
	{ "fortran", "#4d41b1", "F" },
	{ "fsharp", "#b845fc", "F#" },
	{ "gleam", "#c35fb8", "GLM" },
	{ "glsl", "#5686a5", "GL" },
	{ "go", "#00add8", "GO" },
	{ "groovy", "#4298b8", "GVY" },
	{ "hare", "#9d7424", "HA" },
	{ "haskell", "#5e5086", "HS" },
	{ "html", "#e34c26", "<>" },
	{ "ini", "#6d8086", "INI" },
	{ "java", "#b07219", "J" },
	{ "javascript", "#e8d44d", "JS" },
	{ "json", "#c99a2e", "{}" },
	{ "julia", "#a270ba", "JL" },
	{ "latex", "#3d6117", "TEX" },
	{ "less", "#1d365d", "LES" },
	{ "lisp", "#3fb68b", "LSP" },
	{ "lua", "#000080", "LUA" },
	{ "makefile", "#e37933", "M" },
	{ "markdown", "#519aba", "MD" },
	{ "matlab", "#e16737", "M" },
	{ "meson", "#007800", "MSN" },
	{ "nim", "#d9a400", "NIM" },
	{ "nix", "#7e7eff", "NIX" },
	{ "objective_c", "#438eff", "OC" },
	{ "pascal", "#b0a020", "PAS" },
	{ "perl", "#0298c3", "PL" },
	{ "php", "#4f5d95", "PHP" },
	{ "powershell", "#012456", "PS" },
	{ "protobuf", "#4a7fbf", "PB" },
	{ "python", "#3572a5", "PY" },
	{ "r", "#198ce7", "R" },
	{ "ruby", "#cc342d", "RB" },
	{ "rust", "#ce422b", "RS" },
	{ "sass", "#a53b70", "SAS" },
	{ "scala", "#c22d40", "SC" },
	{ "scheme", "#1e4aec", "SCM" },
	{ "sql", "#e38c00", "SQL" },
	{ "systemd", "#30d475", "SD" },
	{ "tcl", "#e4cc98", "TCL" },
	{ "tex", "#3d6117", "TEX" },
	{ "toml", "#9c4221", "TML" },
	{ "typescript", "#3178c6", "TS" },
	{ "vala", "#a56de2", "VA" },
	{ "vb", "#945db7", "VB" },
	{ "verilog", "#b2b7f8", "V" },
	{ "vhdl", "#adb2cb", "VHD" },
	{ "xml", "#0060ac", "XML" },
	{ "yaml", "#cb171e", "YML" },
	{ "zig", "#ec915c", "ZIG" },
};

/*
 * The letters, as strokes in a box 8 wide and 12 high (y down): lines
 * apart by ';', each its points "x,y" apart by blanks.
 */
static const struct {
	char c;
	const char *strokes;
} glyphs[] = {
	{ 'A', "0,12 4,0 8,12;1.4,8 6.6,8" },
	{ 'B', "0,12 0,0 5.5,0 7.5,2 7.5,4 5.5,6 0,6;5.5,6 8,8 8,10 6,12 0,12" },
	{ 'C', "8,2 6,0 2,0 0,2 0,10 2,12 6,12 8,10" },
	{ 'D', "0,0 5,0 8,3 8,9 5,12 0,12 0,0" },
	{ 'E', "8,0 0,0 0,12 8,12;0,6 6,6" },
	{ 'F', "8,0 0,0 0,12;0,6 6,6" },
	{ 'G', "8,2 6,0 2,0 0,2 0,10 2,12 6,12 8,10 8,7 5,7" },
	{ 'H', "0,0 0,12;8,0 8,12;0,6 8,6" },
	{ 'I', "1,0 7,0;4,0 4,12;1,12 7,12" },
	{ 'J', "8,0 8,10 6,12 2,12 0,10" },
	{ 'K', "0,0 0,12;8,0 0,7;3,4.5 8,12" },
	{ 'L', "0,0 0,12 8,12" },
	{ 'M', "0,12 0,0 4,7 8,0 8,12" },
	{ 'N', "0,12 0,0 8,12 8,0" },
	{ 'O', "2,0 6,0 8,2 8,10 6,12 2,12 0,10 0,2 2,0" },
	{ 'P', "0,12 0,0 6,0 8,2 8,5 6,7 0,7" },
	{ 'Q', "2,0 6,0 8,2 8,10 6,12 2,12 0,10 0,2 2,0;5,9 8,12" },
	{ 'R', "0,12 0,0 6,0 8,2 8,5 6,7 0,7;4,7 8,12" },
	{ 'S', "8,2 6,0 2,0 0,2 0,4 2,6 6,6 8,8 8,10 6,12 2,12 0,10" },
	{ 'T', "0,0 8,0;4,0 4,12" },
	{ 'U', "0,0 0,10 2,12 6,12 8,10 8,0" },
	{ 'V', "0,0 4,12 8,0" },
	{ 'W', "0,0 2,12 4,5 6,12 8,0" },
	{ 'X', "0,0 8,12;8,0 0,12" },
	{ 'Y', "0,0 4,6 8,0;4,6 4,12" },
	{ 'Z', "0,0 8,0 0,12 8,12" },
	{ '0', "2,0 6,0 8,2 8,10 6,12 2,12 0,10 0,2 2,0;7,1.5 1,10.5" },
	{ '1', "1.5,2.5 4,0 4,12;1,12 7,12" },
	{ '2', "0,2 2,0 6,0 8,2 8,4 0,12 8,12" },
	{ '3', "0,0 8,0 4,5 6,5 8,7 8,10 6,12 2,12 0,10" },
	{ '4', "6,12 6,0 0,8 8,8" },
	{ '5', "8,0 0,0 0,5 6,5 8,7 8,10 6,12 0,12" },
	{ '6', "7,0 3,0 0,4 0,10 2,12 6,12 8,10 8,8 6,6 0,6" },
	{ '7', "0,0 8,0 3,12" },
	{ '8', "2,0 6,0 8,2 8,4 6,6 2,6 0,8 0,10 2,12 6,12 8,10 8,8 6,6;2,6 0,4 0,2 2,0" },
	{ '9', "1,12 5,12 8,8 8,2 6,0 2,0 0,2 0,4 2,6 8,6" },
	{ '+', "4,3 4,9;1,6 7,6" },
	{ '-', "1,6 7,6" },
	{ '#', "3,1 2,11;6,1 5,11;0.5,4 8,4;0,8 7.5,8" },
	{ '<', "7,1 1,6 7,11" },
	{ '>', "1,1 7,6 1,11" },
	{ '{', "6,0 4.5,0 3,1.5 3,4.5 1,6 3,7.5 3,10.5 4.5,12 6,12" },
	{ '}', "2,0 3.5,0 5,1.5 5,4.5 7,6 5,7.5 5,10.5 3.5,12 2,12" },
};

#define GLYPH_W 8
#define GLYPH_H 12
#define GAP 2.5		/* between two letters */

static const char *strokesOf(int c)
{
	size_t i;

	for (i = 0; i < sizeof glyphs / sizeof glyphs[0]; i++)
		if (glyphs[i].c == c)
			return glyphs[i].strokes;
	return NULL;
}

/* a colour of the name, the same each time: a hue of its hash, dark
 * enough for white letters */
static void colorOfName(const char *name, char *out)
{
	unsigned h = 2166136261u;
	double hue, s = 0.55, l = 0.42, c, x, m, rgb[3] = { 0, 0, 0 };
	int i;

	for (; *name; name++)
		h = (h ^ (unsigned char)*name) * 16777619u;
	hue = (h % 360) / 60.0;
	c = (1 - fabs(2 * l - 1)) * s;
	x = c * (1 - fabs(fmod(hue, 2) - 1));
	m = l - c / 2;
	i = (int)hue;
	{	/* the sextants of the hue: the channel at c, the one at x */
		static const int big[6] = { 0, 1, 1, 2, 2, 0 }, mid[6] = { 1, 0, 2, 1, 0, 2 };

		rgb[big[i]] = c;
		rgb[mid[i]] = x;
	}
	sprintf(out, "#%02x%02x%02x", (int)((rgb[0] + m) * 255 + 0.5), (int)((rgb[1] + m) * 255 + 0.5),
		(int)((rgb[2] + m) * 255 + 0.5));
}

/* the label of a language with no look of its own: its first suffix (or
 * its name), up to 3 letters that the strokes have */
static void labelOf(const struct syn *l, char *out)
{
	const char *s = l->extensions && *l->extensions ? l->extensions : l->name;
	int n = 0;

	for (; *s && *s != ' ' && n < 3; s++)
		if (strokesOf(toupper((unsigned char)*s)))
			out[n++] = (char)toupper((unsigned char)*s);
	out[n] = 0;
	if (n == 0)
		strcpy(out, "?");
}

static void writeStrokes(FILE *f, const char *strokes, double ox)
{
	const char *p = strokes;

	fputs("<path d=\"", f);
	while (*p) {
		int first = 1;

		while (*p && *p != ';') {
			double x = strtod(p, (char **)&p), y;

			p++;	/* , */
			y = strtod(p, (char **)&p);
			fprintf(f, "%s%g %g", first ? "M" : "L", x + ox, y);
			first = 0;
			while (*p == ' ')
				p++;
		}
		if (*p == ';')
			p++;
	}
	fputs("\"/>\n", f);
}

/* too dark to be seen on a dark theme: lighter (the hue kept) */
static void readable(const char *hex, char *out)
{
	unsigned v = (unsigned)strtoul(hex + 1, NULL, 16);
	int r = (int)(v >> 16), g = (int)((v >> 8) & 255), b = (int)(v & 255);
	double l = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;

	if (l < 0.3) {	/* toward white, enough to stand on near black */
		double t = (0.3 - l) / 0.3 * 0.55 + 0.15;

		r += (int)((255 - r) * t);
		g += (int)((255 - g) * t);
		b += (int)((255 - b) * t);
	}
	sprintf(out, "#%02x%02x%02x", r, g, b);
}

/*
 * The icon (32 x 32): the label alone in the colour of the language, as
 * large as it fits (the icons of an editor's side bar: a glyph, no page
 * behind it), thick enough to read at 16 pixels.
 */
static int writeIcon(const char *dir, const char *name, const char *color, const char *label)
{
	char path[4096], ink[16];
	FILE *f;
	int n = (int)strlen(label), i;
	double w = n * GLYPH_W + (n - 1) * GAP, scale, sw, tx, ty;

	snprintf(path, sizeof path, "%s/%s.svg", dir, name);
	if ((f = fopen(path, "w")) == NULL) {
		perror(path);
		return 0;
	}
	sw = n == 1 ? 3.6 : n == 2 ? 3.2 : 2.6;	/* in the icon's units */
	/* the room of the label: 28 wide, 21 high at most, its strokes inside */
	scale = (28.0 - sw) / w;
	if (scale > (21.0 - sw) / GLYPH_H)
		scale = (21.0 - sw) / GLYPH_H;
	tx = 16 - w * scale / 2;
	ty = 16 - GLYPH_H * scale / 2;
	readable(color, ink);
	fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"32\" height=\"32\" viewBox=\"0 0 32 32\">\n"
		"<!-- %s: made by tools/mkicons from the languages of wmedit -->\n"
		"<g transform=\"translate(%g %g) scale(%g)\" fill=\"none\" stroke=\"%s\" stroke-width=\"%g\" "
		"stroke-linecap=\"round\" stroke-linejoin=\"round\">\n",
		name, tx, ty, scale, ink, sw / scale);
	for (i = 0; i < n; i++)
		writeStrokes(f, strokesOf((unsigned char)label[i]), i * (GLYPH_W + GAP));
	fputs("</g>\n</svg>\n", f);
	return fclose(f) == 0;
}

int main(int argc, char **argv)
{
	int i, made = 0;

	if (argc != 2) {
		fprintf(stderr, "usage: mkicons OUTDIR\n");
		return 2;
	}
	for (i = 0; i < (int)(sizeof known / sizeof known[0]); i++) {
		const char *p;

		for (p = known[i].label; *p; p++)
			if (!strokesOf((unsigned char)*p)) {
				fprintf(stderr, "mkicons: no stroke for '%c' (%s)\n", *p, known[i].name);
				return 1;
			}
	}
	for (i = 1; i < nsyns; i++) {	/* 0: plain text, drawn by hand */
		const struct syn *l = syns[i];
		char color[8], label[8];
		size_t k;

		colorOfName(l->name, color);
		labelOf(l, label);
		for (k = 0; k < sizeof known / sizeof known[0]; k++)
			if (strcmp(known[k].name, l->name) == 0) {
				strcpy(color, known[k].color);
				strcpy(label, known[k].label);
			}
		if (!writeIcon(argv[1], l->name, color, label))
			return 1;
		made++;
	}
	printf("mkicons: %d icons in %s\n", made, argv[1]);
	return 0;
}
