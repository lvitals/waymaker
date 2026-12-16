/* The start of both modes: the arguments (text.h, text_start), the
 * documents they name, the project's folder. */
#include <string.h>
#include "text.h"
#include "../core/mem.h"
#include "../lang/syntax.h"

#define _(text)	text_tr(text)
#define N_(text)	text

/* --- the arguments ------------------------------------------------------- */

/* the options of both modes: the flags, their help (N_: translated where
 * printed; the flags for the names of their values) */
static const char *const options[] = {
	N_("-g, --goto <FILE:LINE[:CHARACTER]>"), N_("Open a file at the specified line and character position"),
	"-h, --help", N_("Print this help message"),
	N_("    --lex <FILE> [LANGUAGE]"), N_("Print the colour of each character of FILE"),
	"", N_("(to write a language: src/lang/lang_def.h)"),
	"-n, --no-line-numbers", N_("Do not count nor show the line numbers"),
	"-v, --version", N_("Print the version number"),
	0
};

/* the flags of an option as printed: the names of their values translated */
static const char *
flags_of(const char *flags)
{
	return *flags ? _(flags) : flags;
}

/* an option and its help, the help in column col */
static void
option(const char *flags, const char *help, int col)
{
	char pad[64];
	int n;

	flags = flags_of(flags);	/* none: the help of the one before, on */
	n = col - 4 - utf8_width(flags);
	if(n < 2)
		n = 2;
	if(n > (int)sizeof pad - 1)
		n = (int)sizeof pad - 1;
	memset(pad, ' ', (size_t)n);
	pad[n] = 0;
	plat_print("    ");
	plat_print(flags);
	plat_print(pad);
	plat_print(_(help));
	plat_print("\r\n");
}

static void
usage(void)
{
	int i, w, col = 42;	/* the help's column: past the widest flags */

	for(i = 0; options[i]; i += 2)
		if((w = 4 + utf8_width(flags_of(options[i])) + 2) > col)
			col = w;
	for(i = 0; plat_options[i]; i += 2)
		if((w = 4 + utf8_width(flags_of(plat_options[i])) + 2) > col)
			col = w;
	plat_print(_("Usage: "));
	plat_print(plat_name);
	plat_print(_(" [OPTIONS] [FILE|DIR]..."));
	plat_print("\r\n");
	plat_print(_("A DIR is the project's folder (Open, Save As, Open File in Project, Search in Project)"));
	plat_print("\r\n");
	plat_print(_("Options:"));
	plat_print("\r\n");
	for(i = 0; options[i]; i += 2)
		option(options[i], options[i + 1], col);
	for(i = 0; plat_options[i]; i += 2)
		option(plat_options[i], plat_options[i + 1], col);
	plat_print("\r\n");
}

/* name:line[:column] as name and the place: 0 if it has none */
static int
split_goto(char *name, pos_t *line, pos_t *col)
{
	char *p, *q;
	pos_t v[2] = { 0, 0 };
	int n = 0, i;

	for(i = 0; i < 2; i++) {
		p = strrchr(name, ':');
		if(p == 0 || p[1] == 0 || (path_sep == '\\' && p == name + 1))
			break;
		for(q = p + 1; *q >= '0' && *q <= '9'; q++)
			;
		if(*q)
			break;
		v[1] = v[0];
		v[0] = 0;
		for(q = p + 1; *q; q++)
			v[0] = v[0] * 10 + (pos_t)(*q - '0');
		*p = 0;
		n++;
	}
	if(n == 0)
		return 0;
	*line = v[0] ? v[0] - 1 : 0;
	*col = n == 2 && v[1] ? v[1] - 1 : 0;
	return 1;
}


/* --lex FILE [LANGUAGE]: each line of FILE, and under it the class of
 * each of its bytes, as the highlighting has them (its language as the
 * editor tells it, or the one named).  For who writes a language: what
 * it makes of a file, without the screen. */
static int
lex_file(const char *name, const char *lang)
{
	static const char cls_char[HL_COUNT] = { '.', 'K', 'T', 'S', 'C', 'N', 'P', 'D' };
	static const char *const cls_name[HL_COUNT] = { N_("text"), N_("keyword"), N_("type, function"),
		N_("string"), N_("comment"), N_("number, constant"), N_("preprocessor"), N_("deleted") };
	char cwd[PATH_MAX_], path[PATH_MAX_], *line = 0, *out = 0;
	unsigned char *cls = 0;
	pos_t ls, le, len, cap = 0;
	int id, state = 0, n, i, o;

	plat_cwd(cwd, sizeof cwd);
	path_join(path, cwd, name);
	path_normalize(path);
	if(file_kind(path) != 1 || !doc_open(path) || nerr) {
		plat_print(plat_name);
		plat_print(_(": cannot open "));
		plat_print(name);
		plat_print("\r\n");
		return 1;
	}
	id = lang ? lang_find(lang) : D->lang;
	if(lang && id == 0 && strcmp(lang, "text") != 0) {
		plat_print(plat_name);
		plat_print(_(": no language named "));
		plat_print(lang);
		plat_print("\r\n");
		return 1;
	}
	plat_print("# ");
	plat_print(name);
	plat_print(": ");
	plat_print(lang_name(id));
	plat_print(" (");
	plat_print(syns[id]->name);
	plat_print(")\r\n#");
	for(i = 0; i < HL_COUNT; i++) {	/* the legend: each class, its letter */
		char c[4] = { ' ', cls_char[i], ' ', 0 };

		plat_print(i ? " " : "");
		plat_print(c);
		plat_print(_(cls_name[i]));
	}
	plat_print("\r\n");
	len = buf_len();
	for(ls = 0; ls < len; ls = le + 1) {
		le = buf_lineend(ls);
		n = (int)(le - ls > 1000000 ? 1000000 : le - ls);
		if((pos_t)n + 3 > cap) {
			cap = (pos_t)n + 3;
			mem_free(line);
			mem_free(out);
			mem_free(cls);
			line = mem_alloc(cap);
			out = mem_alloc(cap);
			cls = mem_alloc(cap);
			if(!line || !out || !cls) {
				plat_print("out of memory\r\n");
				return 1;
			}
		}
		buf_copy(ls, (pos_t)n, line);
		state = syn_line(id, line, n, state, cls);
		/* a letter for each character (its first byte), under it; a tab,
		   a control: shown as a blank */
		for(i = o = 0; i < n; i++) {
			if(((unsigned char)line[i] & 0xC0) != 0x80)
				out[o++] = cls_char[cls[i] < HL_COUNT ? cls[i] : 0];
			if((unsigned char)line[i] < 32)
				line[i] = ' ';
		}
		memcpy(line + n, "\n", 2);
		memcpy(out + o, "\n", 2);
		plat_print(line);
		plat_print(out);
	}
	mem_free(line);
	mem_free(out);
	mem_free(cls);
	return 0;
}

int
text_start(int argc, char **argv)
{
	char cwd[PATH_MAX_], path[PATH_MAX_];
	int i, opts = 1, gnext = 0, isgoto, n;
	pos_t line = 0, col = 0;

	settings_load();
	if(argc >= 3 && strcmp(argv[1], "--lex") == 0)
		return lex_file(argv[2], argc >= 4 ? argv[3] : 0);
	plat_cwd(cwd, sizeof cwd);
	strcpy(project_dir, cwd);
	for(i = 1; i < argc; i++) {
		if(opts) {
			if(strcmp(argv[i], "--") == 0) {
				opts = gnext = 0;
				continue;
			}
			if(strcmp(argv[i], "-g") == 0 || strcmp(argv[i], "--goto") == 0) {
				gnext = 1;
				continue;
			}
			if(strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0 ||
			   strcmp(argv[i], "/?") == 0) {
				usage();
				return 0;
			}
			if(strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--no-line-numbers") == 0) {
				no_line_numbers = 1;
				if(docs)
					D->linenums = 0;
				continue;
			}
			if(strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
				plat_print(plat_name);
				plat_print(_(" version "));
				plat_print("1.0\r\n");
				return 0;
			}
		}
		isgoto = gnext && split_goto(argv[i], &line, &col);
		gnext = 0;
		path_join(path, cwd, argv[i]);
		path_normalize(path);
		/* a folder: the project's (File > Open Project Folder does the same) */
		if(file_kind(path) == 2) {
			project_set(path);
			continue;
		}
		if(doc_open(path)) {
			n = (int)(path_last(path) - path);
			memcpy(project_dir, path, n);
			project_dir[n] = 0;
			if(isgoto)
				cmd_goto(line, col);
		}
	}
	if(docs == 0)
		doc_new();
	project_update();	/* the folder started in, or the one given */
	return -1;
}
