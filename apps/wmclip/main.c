/*
 * wmclip -- the clipboard from the command line: copied from a pipe,
 * pasted into one, watched
 *
 *   wmclip copy [TEXT...]     the text given, else the standard input
 *   wmclip paste              what is on it, to the standard output
 *   wmclip paste --list-types its types
 *   wmclip watch COMMAND...   COMMAND run at each change, given it
 *   wmclip clear              nothing on it
 *
 * --primary: the primary selection (what is selected) instead. The type
 * of what is copied is the one given (--type), else the one its bytes
 * say (shared-mime-info's magic, else text or binary); a text is offered
 * under each name a text is pasted as.
 *
 * A copy outlives wmclip: Waymaker keeps it (KeepClipboard, src/shot.c);
 * on another compositor, or for the primary selection, wmclip serves it
 * in the background until another program copies (--foreground: not in
 * the background; Waymaker keeps it when wmclip quits). --paste-once:
 * served by wmclip, taken off once pasted, and marked secret, so that
 * neither Waymaker nor a clipboard manager reads (spends) or keeps it. Spoken through
 * ext-data-control-v1 (else wlr-data-control), with no window (WClipboard.h).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WClipboard.h>
#include <WINGs/WDesktop.h>
#include <WINGs/WUtil.h>
#include <WINGs/WWaymaker.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define VERSION "1.0"
#define MAX_TYPES 16

/* the names a text is offered and asked as: the one of Wayland's programs first, then X11's */
static const char *const textNames[] = { "text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT",
					 NULL };
/* a copy marked secret (a password manager's): not kept, not shown */
static const char secretHint[] = "x-kde-passwordManagerHint";

static const char *program = "wmclip";

typedef struct {
	int primary, once, foreground, trim, list;
	const char *type;
} Options;

static void usage(FILE *f)
{
	fputs(_("Usage: wmclip copy [OPTIONS] [TEXT...]\n"
		"       wmclip paste [OPTIONS]\n"
		"       wmclip watch [OPTIONS] COMMAND [ARG...]\n"
		"       wmclip clear [OPTIONS]\n"
		"The clipboard of Waymaker from the command line.\n"
		"\n"
		"  copy                     put TEXT on it (else the standard input)\n"
		"  paste                    write what is on it to the standard output\n"
		"  watch                    run COMMAND at each change, what is on it on its\n"
		"                           standard input (CLIPBOARD_STATE: data, nil or sensitive)\n"
		"  clear                    nothing on it\n"
		"\n"
		"Options:\n"
		"  -p, --primary            the primary selection (what is selected) instead\n"
		"  -t, --type TYPE          copy: the type (else the one its bytes say);\n"
		"                           paste, watch: the type wanted ('text', 'image': any of them)\n"
		"  -l, --list-types         paste: its types, one a line\n"
		"  -n, --trim-newline       copy: without the newline at its end\n"
		"  -o, --paste-once         copy: taken off after it is pasted once (never kept)\n"
		"  -f, --foreground         copy: served by wmclip, not in the background\n"
		"  -h, --help               this help\n"
		"  -v, --version            the version\n"),
	      f);
}

static void fail(const char *what)
{
	fprintf(stderr, "%s: %s\n", program, what);
}

/* ------------------------------------------------------------------ */
/* The bytes                                                          */
/* ------------------------------------------------------------------ */

static int readAll(int fd, unsigned char **data, size_t *size)
{
	unsigned char *buf = NULL;
	size_t n = 0, cap = 0;
	ssize_t got;

	for (;;) {
		if (n == cap) {
			cap = cap ? cap * 2 : 1 << 16;
			buf = wrealloc(buf, cap);
		}
		got = read(fd, buf + n, cap - n);
		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0) {
			wfree(buf);
			return 0;
		}
		if (got == 0)
			break;
		n += (size_t)got;
	}
	*data = buf;
	*size = n;
	return 1;
}

static int writeAll(int fd, const unsigned char *data, size_t size)
{
	size_t done = 0;
	ssize_t n;

	while (done < size) {
		n = write(fd, data + done, size - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return 0;
		done += (size_t)n;
	}
	return 1;
}

static int isTextName(const char *type)
{
	int i;

	if (strncmp(type, "text/", 5) == 0)
		return 1;
	for (i = 0; textNames[i]; i++)
		if (strcmp(type, textNames[i]) == 0)
			return 1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Copy                                                               */
/* ------------------------------------------------------------------ */

/* the bytes in a file of the session's runtime directory, kept by Waymaker, the file removed */
static int keepByWaymaker(const unsigned char *data, size_t size, const char *type)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR"), *ignored = NULL;
	char *path = wstrprintf("%s/wmclip-XXXXXX", runtime && *runtime ? runtime : "/tmp");
	int fd = mkstemp(path), ok = 0;

	if (fd >= 0) {
		ok = writeAll(fd, data, size);
		close(fd);
		ok = ok && wm_ask_keep_clipboard(path, type, &ignored) == WM_ASK_DONE;
		unlink(path);
	}
	wfree(path);
	wm_ask_close();
	return ok;
}

/* served until another program copies (or it was pasted, once) */
static int serve(WMClipboard *c, int primary)
{
	while (WMClipboardOwned(c, primary))
		if (WMClipboardDispatch(c, 1) < 0)
			return 0;
	return 1;
}

static int copy(const Options *o, int argc, char **argv)
{
	unsigned char *data = NULL;
	size_t size = 0;
	char *sniffed = NULL;
	const char *types[MAX_TYPES], *type, *error = NULL;
	WMClipboard *c;
	int i, n = 0, ok;

	if (argc > 0) {	/* the words given, a space between them */
		char *text = wstrdup(argv[0]);

		for (i = 1; i < argc; i++)
			text = wstrappend(wstrappend(text, " "), argv[i]);
		data = (unsigned char *)text;
		size = strlen(text);
	} else if (!readAll(0, &data, &size)) {
		fail(_("the standard input cannot be read"));
		return 1;
	}
	if (o->trim && size > 0 && data[size - 1] == '\n')
		size -= size > 1 && data[size - 2] == '\r' ? 2 : 1;
	type = o->type ? o->type : (sniffed = WMMimeTypeOfBytes(data, size));
	/* the type, then (a text) each name a text is pasted as */
	types[n++] = type;
	if (isTextName(type))
		for (i = 0; textNames[i] && n < MAX_TYPES - 1; i++)
			if (strcmp(textNames[i], type) != 0)
				types[n++] = textNames[i];
	types[n] = NULL;

	/* kept by Waymaker: nothing left running */
	if (!o->primary && !o->once && !o->foreground && keepByWaymaker(data, size, type)) {
		wfree(sniffed);
		wfree(data);
		return 0;
	}
	if ((c = WMOpenClipboard(&error)) == NULL) {
		fail(_(error));
		wfree(sniffed);
		wfree(data);
		return 1;
	}
	if (o->primary && !WMClipboardHasPrimary(c)) {
		fail(_("the compositor has no primary selection for programs without a window"));
		ok = 0;
	} else if (!WMClipboardOffer(c, o->primary, types, data, size,
					    o->once ? WMClipboardOnce | WMClipboardSecret : 0)) {
		fail(_("the compositor did not take it"));
		ok = 0;
	} else if (o->foreground) {
		ok = serve(c, o->primary);
	} else {
		pid_t pid = fork();

		if (pid < 0) {
			ok = serve(c, o->primary);
		} else if (pid > 0) {
			_exit(0);	/* the child serves it, on the same connection */
		} else {
			int null = open("/dev/null", O_RDWR);

			setsid();
			if (chdir("/") != 0)	/* not keeping the folder it was run in busy */
				fail(strerror(errno));
			if (null >= 0) {
				dup2(null, 0);
				dup2(null, 1);
				if (null > 1)
					close(null);
			}
			ok = serve(c, o->primary);
		}
	}
	WMCloseClipboard(c);
	wfree(sniffed);
	wfree(data);
	return ok ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Paste                                                              */
/* ------------------------------------------------------------------ */

/*
 * The type to ask for: the one wanted (a media alone, "text" or "image":
 * the first of it), else a text, else the first with a media; NULL: none
 */
static const char *chooseType(WMClipboard *c, int primary, const char *wanted)
{
	int count = WMClipboardTypeCount(c, primary), i, j;
	size_t len;

	if (wanted) {
		for (i = 0; i < count; i++)
			if (strcmp(WMClipboardType(c, primary, i), wanted) == 0)
				return WMClipboardType(c, primary, i);
		if (strchr(wanted, '/') == NULL) {
			len = strlen(wanted);
			if (strcmp(wanted, "text") == 0)	/* the names of a text first: the best of them */
				for (j = 0; textNames[j]; j++)
					for (i = 0; i < count; i++)
						if (strcmp(WMClipboardType(c, primary, i), textNames[j]) == 0)
							return WMClipboardType(c, primary, i);
			for (i = 0; i < count; i++)
				if (strncmp(WMClipboardType(c, primary, i), wanted, len) == 0 &&
				    WMClipboardType(c, primary, i)[len] == '/')
					return WMClipboardType(c, primary, i);
		}
		return NULL;
	}
	for (j = 0; textNames[j]; j++)
		for (i = 0; i < count; i++)
			if (strcmp(WMClipboardType(c, primary, i), textNames[j]) == 0)
				return WMClipboardType(c, primary, i);
	for (i = 0; i < count; i++)
		if (strchr(WMClipboardType(c, primary, i), '/') && strcmp(WMClipboardType(c, primary, i), secretHint) != 0)
			return WMClipboardType(c, primary, i);
	return count > 0 ? WMClipboardType(c, primary, 0) : NULL;
}

static int isSecret(WMClipboard *c, int primary)
{
	int i;

	for (i = 0; i < WMClipboardTypeCount(c, primary); i++)
		if (strcmp(WMClipboardType(c, primary, i), secretHint) == 0)
			return 1;
	return 0;
}

/* what is on it in that type, copied to fd */
static int pasteTo(WMClipboard *c, int primary, const char *type, int out)
{
	unsigned char buf[65536];
	int in = WMClipboardReceive(c, primary, type), ok = 1;
	ssize_t n;

	if (in < 0)
		return 0;
	for (;;) {
		n = read(in, buf, sizeof buf);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		if (!writeAll(out, buf, (size_t)n)) {
			ok = 0;
			break;
		}
	}
	close(in);
	return ok && n == 0;
}

static int paste(const Options *o)
{
	const char *error = NULL, *type;
	WMClipboard *c = WMOpenClipboard(&error);
	int i, ok = 1;

	if (c == NULL) {
		fail(_(error));
		return 1;
	}
	if (WMClipboardTypeCount(c, o->primary) == 0) {
		fail(o->primary ? _("nothing is selected") : _("nothing is on the clipboard"));
		ok = 0;
	} else if (o->list) {
		for (i = 0; i < WMClipboardTypeCount(c, o->primary); i++)
			printf("%s\n", WMClipboardType(c, o->primary, i));
	} else if ((type = chooseType(c, o->primary, o->type)) == NULL) {
		fail(_("it is not offered in that type (wmclip paste --list-types)"));
		ok = 0;
	} else if (!pasteTo(c, o->primary, type, 1)) {
		fail(_("the program that copied it did not give it"));
		ok = 0;
	}
	WMCloseClipboard(c);
	return ok ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* Watch                                                              */
/* ------------------------------------------------------------------ */

/* the command, what is on it (in that type) on its standard input; not waited for */
static void runCommand(WMClipboard *c, int primary, const char *wanted, char **argv)
{
	const char *type = chooseType(c, primary, wanted), *state;
	int in = -1;
	pid_t pid;

	if (WMClipboardTypeCount(c, primary) == 0)
		state = "nil";
	else if (isSecret(c, primary))
		state = "sensitive";
	else
		state = "data";
	if (type && strcmp(state, "data") == 0)
		in = WMClipboardReceive(c, primary, type);
	pid = fork();
	if (pid == 0) {
		int null = in < 0 ? open("/dev/null", O_RDONLY) : in;

		if (null >= 0 && null != 0) {
			dup2(null, 0);
			close(null);
		}
		setenv("CLIPBOARD_STATE", state, 1);
		if (type)
			setenv("CLIPBOARD_TYPE", type, 1);
		else
			unsetenv("CLIPBOARD_TYPE");
		execvp(argv[0], argv);
		fprintf(stderr, "%s: %s: %s\n", program, argv[0], strerror(errno));
		_exit(127);
	}
	if (pid < 0)
		fail(strerror(errno));
	if (in >= 0)
		close(in);
}

static int watch(const Options *o, char **argv)
{
	const char *error = NULL;
	WMClipboard *c = WMOpenClipboard(&error);
	struct sigaction sa;
	unsigned seen;

	if (c == NULL) {
		fail(_(error));
		return 1;
	}
	if (o->primary && !WMClipboardHasPrimary(c)) {
		fail(_("the compositor has no primary selection for programs without a window"));
		WMCloseClipboard(c);
		return 1;
	}
	/* the commands run are not waited for: none left a zombie */
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = SIG_IGN;
	sa.sa_flags = SA_NOCLDWAIT;
	sigaction(SIGCHLD, &sa, NULL);
	seen = WMClipboardChanges(c, o->primary);
	runCommand(c, o->primary, o->type, argv);	/* what is on it now */
	for (;;) {
		if (WMClipboardDispatch(c, 1) < 0) {
			fail(_("the compositor closed the connection"));
			break;
		}
		if (WMClipboardChanges(c, o->primary) != seen) {
			seen = WMClipboardChanges(c, o->primary);
			runCommand(c, o->primary, o->type, argv);
		}
	}
	WMCloseClipboard(c);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Clear                                                              */
/* ------------------------------------------------------------------ */

static int clear(const Options *o)
{
	const char *error = NULL;
	WMClipboard *c = WMOpenClipboard(&error);
	int ok;

	if (c == NULL) {
		fail(_(error));
		return 1;
	}
	ok = WMClipboardClear(c, o->primary);
	if (!ok)
		fail(_("the compositor did not take it"));
	WMCloseClipboard(c);
	return ok ? 0 : 1;
}

/* ------------------------------------------------------------------ */

extern const WMCatalog WMClipCatalogs[];

int main(int argc, char **argv)
{
	Options o;
	const char *command;
	int i;

	memset(&o, 0, sizeof o);
	WMAddCatalogs(WMClipCatalogs);	/* the texts in the language of the session */
	signal(SIGPIPE, SIG_IGN);	/* a reader gone: write fails, wmclip goes on */
	if (argc < 2) {
		usage(stderr);
		return 2;
	}
	command = argv[1];
	if (strcmp(command, "-h") == 0 || strcmp(command, "--help") == 0) {
		usage(stdout);
		return 0;
	}
	if (strcmp(command, "-v") == 0 || strcmp(command, "--version") == 0) {
		printf("wmclip %s\n", VERSION);
		return 0;
	}
	for (i = 2; i < argc; i++) {
		const char *a = argv[i];

		if (strcmp(a, "--") == 0) {
			i++;
			break;
		}
		if (a[0] != '-' || a[1] == 0)
			break;
		if (strcmp(a, "-p") == 0 || strcmp(a, "--primary") == 0) {
			o.primary = 1;
		} else if (strcmp(a, "-t") == 0 || strcmp(a, "--type") == 0) {
			if (i + 1 >= argc) {
				fail(_("--type wants a type"));
				return 2;
			}
			o.type = argv[++i];
		} else if (strcmp(a, "-l") == 0 || strcmp(a, "--list-types") == 0) {
			o.list = 1;
		} else if (strcmp(a, "-n") == 0 || strcmp(a, "--trim-newline") == 0) {
			o.trim = 1;
		} else if (strcmp(a, "-o") == 0 || strcmp(a, "--paste-once") == 0) {
			o.once = 1;
		} else if (strcmp(a, "-f") == 0 || strcmp(a, "--foreground") == 0) {
			o.foreground = 1;
		} else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			usage(stdout);
			return 0;
		} else {
			fprintf(stderr, _("%s: unknown option %s\n"), program, a);
			usage(stderr);
			return 2;
		}
	}
	if (strcmp(command, "copy") == 0)
		return copy(&o, argc - i, argv + i);
	if (i < argc && strcmp(command, "watch") != 0) {
		fprintf(stderr, _("%s: %s takes no %s\n"), program, command, argv[i]);
		return 2;
	}
	if (strcmp(command, "paste") == 0)
		return paste(&o);
	if (strcmp(command, "clear") == 0)
		return clear(&o);
	if (strcmp(command, "watch") == 0) {
		if (i >= argc) {
			fail(_("watch wants a command"));
			return 2;
		}
		return watch(&o, argv + i);
	}
	fprintf(stderr, _("%s: unknown command %s\n"), program, command);
	usage(stderr);
	return 2;
}
