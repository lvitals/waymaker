/*
 * files.c -- where a screenshot goes: the settings, the file, the clipboard, the notification
 *
 *   $XDG_CONFIG_HOME/waymaker/WMShot, a property list (every key optional):
 *   {
 *     SaveDirectory = "~/Pictures/Screenshots";   (XDG_PICTURES_DIR/Screenshots)
 *     FileNameFormat = "Screenshot from %Y-%m-%d %H-%M-%S.png";
 *     LineSize = 5;  TextSize = 20;  PaintMode = brush;
 *     EarlyExit = NO;  FillShape = NO;  AutoSave = NO;
 *     CustomColor = "#c17d11";  Transparent = NO;  Transparency = 50;
 *     CaptureCursor = NO;  Notify = YES;
 *     ImageFormat = png;  JpegQuality = 90;      (png, jpeg, ppm: as grim's -t, -q)
 *     TextFont = "Sans:bold";  TextOutline = YES;  ShowPanel = YES;
 *     ShareCommand = "curl -F file=@%f https://example.org";   (%f: the file saved)
 *     OcrLanguages = "eng+por";                               (tesseract's -l)
 *     CaretBlink = YES;  CaretBlinkTime = 530;  CaretShape = bar;   (bar, underline, block)
 *   }
 *
 * The clipboard of Wayland belongs to a program while it runs: Waymaker
 * keeps the image after wmshot quits (KeepClipboard, from a file read at
 * once); on another compositor wmclip does, when there is one; else
 * wmshot offers it itself while it runs.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "editor.h"
#include <WINGs/WWaymaker.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <WINGs/WDesktop.h>

/* --- the settings -------------------------------------------------------------- */

static WMPropList *configValue(WMPropList *dict, const char *key)
{
	WMPropList *k, *v;

	if (dict == NULL || !WMIsPLDictionary(dict))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(dict, k);
	WMReleasePropList(k);
	return v && WMIsPLString(v) ? v : NULL;
}

static const char *configString(WMPropList *dict, const char *key)
{
	WMPropList *v = configValue(dict, key);

	return v ? WMGetFromPLString(v) : NULL;
}

static int configInt(WMPropList *dict, const char *key, int fallback, int lo, int hi)
{
	const char *s = configString(dict, key);
	int v = s ? atoi(s) : fallback;

	return v < lo ? lo : v > hi ? hi : v;
}

static int configBool(WMPropList *dict, const char *key, int fallback)
{
	const char *s = configString(dict, key);

	if (s == NULL)
		return fallback;
	return strcasecmp(s, "YES") == 0 || strcasecmp(s, "Y") == 0 || strcasecmp(s, "true") == 0 ||
	       strcmp(s, "1") == 0;
}

static PaintTool toolNamed(const char *name, PaintTool fallback)
{
	static const char *const names[TOOL_COUNT] = { "brush", "text",	  "rectangle",   "ellipse",
						       "arrow", "line",	  "blur",	 "crop",
						       "highlighter", "step", "pixelate", "select" };
	int i;

	for (i = 0; name && i < TOOL_COUNT; i++)
		if (strcasecmp(name, names[i]) == 0)
			return (PaintTool)i;
	return fallback;
}

static int caretShapeNamed(const char *name)
{
	if (name && strcasecmp(name, "underline") == 0)
		return SHOT_CARET_UNDERLINE;
	if (name && strcasecmp(name, "block") == 0)
		return SHOT_CARET_BLOCK;
	return SHOT_CARET_BAR;
}

static uint32_t colorNamed(const char *text, uint32_t fallback)
{
	unsigned r, g, b;

	if (text && sscanf(text, "#%02x%02x%02x", &r, &g, &b) == 3)
		return r << 16 | g << 8 | b;
	if (text && sscanf(text, "rgba(%u,%u,%u", &r, &g, &b) == 3)	/* swappy's */
		return (r & 0xff) << 16 | (g & 0xff) << 8 | (b & 0xff);
	return fallback;
}

static char *configPath(void)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");

	if (xdg && *xdg)
		return wstrprintf("%s/waymaker/WMShot", xdg);
	return wstrprintf("%s/.config/waymaker/WMShot", home ? home : ".");
}

void shot_config_load(ShotConfig *cfg)
{
	char *path = configPath(), *pictures;
	WMPropList *dict = WMReadPropListFromFile(path);
	const char *dir;

	wfree(path);
	memset(cfg, 0, sizeof(*cfg));
	dir = configString(dict, "SaveDirectory");
	if (dir && *dir) {
		cfg->saveDirectory = wexpandpath(dir);
	} else {
		pictures = WMUserDirectory("PICTURES", "Pictures");
		cfg->saveDirectory = wstrprintf("%s/Screenshots", pictures);
		wfree(pictures);
	}
	cfg->fileNameFormat = wstrdup(configString(dict, "FileNameFormat") ? configString(dict, "FileNameFormat") :
										"Screenshot from %Y-%m-%d %H-%M-%S.png");
	cfg->lineSize = configInt(dict, "LineSize", 5, 1, 50);
	cfg->textSize = configInt(dict, "TextSize", 20, 10, 50);
	cfg->paintMode = toolNamed(configString(dict, "PaintMode"), TOOL_BRUSH);
	cfg->earlyExit = configBool(dict, "EarlyExit", 0);
	cfg->fillShape = configBool(dict, "FillShape", 0);
	cfg->autoSave = configBool(dict, "AutoSave", 0);
	cfg->customColor = colorNamed(configString(dict, "CustomColor"), 0xc17d11);
	cfg->transparent = configBool(dict, "Transparent", 0);
	cfg->transparency = configInt(dict, "Transparency", 50, 5, 95);
	cfg->captureCursor = configBool(dict, "CaptureCursor", 0);
	cfg->notify = configBool(dict, "Notify", 1);
	cfg->textFont = configString(dict, "TextFont") && *configString(dict, "TextFont") ?
				wstrdup(configString(dict, "TextFont")) : NULL;
	cfg->textOutline = configBool(dict, "TextOutline", 1);
	cfg->showPanel = configBool(dict, "ShowPanel", 1);
	cfg->format = shot_format_named(configString(dict, "ImageFormat")) ?
			      wstrdup(shot_format_named(configString(dict, "ImageFormat"))) : NULL;
	cfg->quality = configInt(dict, "JpegQuality", 90, 1, 100);
	cfg->shareCommand = configString(dict, "ShareCommand") && *configString(dict, "ShareCommand") ?
				    wstrdup(configString(dict, "ShareCommand")) : NULL;
	cfg->ocrLanguages = configString(dict, "OcrLanguages") && *configString(dict, "OcrLanguages") ?
				    wstrdup(configString(dict, "OcrLanguages")) : NULL;
	cfg->caretBlink = configBool(dict, "CaretBlink", 1);
	cfg->caretBlinkTime = configInt(dict, "CaretBlinkTime", 530, 200, 1500);
	cfg->caretShape = caretShapeNamed(configString(dict, "CaretShape"));
	if (dict)
		WMReleasePropList(dict);
}

static void mkdirs(const char *dir)
{
	char *path = wstrdup(dir), *p;

	for (p = path + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(path, 0755);
			*p = '/';
		}
	mkdir(path, 0755);
	wfree(path);
}

char *shot_config_new_path(const ShotConfig *cfg)
{
	char name[512], *path;
	time_t now = time(NULL);
	struct tm tm;
	int n;

	localtime_r(&now, &tm);
	if (strftime(name, sizeof(name), cfg->fileNameFormat, &tm) == 0)
		strftime(name, sizeof(name), "Screenshot from %Y-%m-%d %H-%M-%S.png", &tm);
	if (cfg->format) {
		/* the extension of the format asked, in place of the one of FileNameFormat */
		const char *ext = strcmp(cfg->format, "jpeg") == 0 ? ".jpg" : strcmp(cfg->format, "ppm") == 0 ? ".ppm" : ".png";
		char *dot = strrchr(name, '.');

		if (dot && strchr(dot, '/') == NULL && strlen(dot) <= 5)
			*dot = 0;
		if (strlen(name) + strlen(ext) < sizeof(name))
			strcat(name, ext);
	}
	mkdirs(cfg->saveDirectory);
	path = wstrprintf("%s/%s", cfg->saveDirectory, name);
	/* two in the same second: the second one numbered */
	for (n = 2; access(path, F_OK) == 0 && n < 1000; n++) {
		char *dot = strrchr(name, '.');

		wfree(path);
		if (dot)
			path = wstrprintf("%s/%.*s (%d)%s", cfg->saveDirectory, (int)(dot - name), name, n, dot);
		else
			path = wstrprintf("%s/%s (%d)", cfg->saveDirectory, name, n);
	}
	return path;
}

/* --- the file -------------------------------------------------------------------- */

static int writeAll(int fd, const unsigned char *data, size_t size)
{
	while (size > 0) {
		ssize_t n = write(fd, data, size);

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return 0;
		data += n;
		size -= (size_t)n;
	}
	return 1;
}

const char *shot_format_named(const char *name)
{
	if (name == NULL)
		return NULL;
	if (strcasecmp(name, "png") == 0)
		return "png";
	if (strcasecmp(name, "jpeg") == 0 || strcasecmp(name, "jpg") == 0)
		return "jpeg";
	if (strcasecmp(name, "ppm") == 0)
		return "ppm";
	return NULL;
}

const char *shot_format_of(const ShotConfig *cfg, const char *path)
{
	const char *dot = path ? strrchr(path, '.') : NULL;

	if (cfg && cfg->format)
		return cfg->format;
	if (dot && strchr(dot, '/') == NULL && shot_format_named(dot + 1))
		return shot_format_named(dot + 1);
	return "png";
}

/* P6, as grim writes it: no alpha, a translucent pixel over black */
static unsigned char *encodePPM(RImage *img, size_t *size)
{
	char head[64];
	int n = snprintf(head, sizeof(head), "P6\n%d %d\n255\n", img->width, img->height);
	size_t i, count = (size_t)img->width * (size_t)img->height;
	int bpp = img->format == RRGBAFormat ? 4 : 3;
	unsigned char *out = malloc((size_t)n + count * 3), *d;
	const unsigned char *s = img->data;

	if (out == NULL)
		return NULL;
	memcpy(out, head, (size_t)n);
	for (i = 0, d = out + n; i < count; i++, s += bpp, d += 3) {
		unsigned a = bpp == 4 ? s[3] : 255;

		d[0] = (unsigned char)(s[0] * a / 255);
		d[1] = (unsigned char)(s[1] * a / 255);
		d[2] = (unsigned char)(s[2] * a / 255);
	}
	*size = (size_t)n + count * 3;
	return out;
}

int shot_save_image(RImage *img, const char *path, const ShotConfig *cfg, const char **error)
{
	const char *format = shot_format_of(cfg, strcmp(path, "-") == 0 ? NULL : path);
	unsigned char *data;
	size_t size = 0;
	int fd, ok;

	if (strcmp(format, "jpeg") == 0)
		data = RSaveJPEGToMemory(img, cfg ? cfg->quality : 90, &size);
	else if (strcmp(format, "ppm") == 0)
		data = encodePPM(img, &size);
	else
		data = RSavePNGToMemory(img, &size);
	if (data == NULL) {
		*error = N_("the image cannot be encoded");
		return 0;
	}
	if (strcmp(path, "-") == 0) {
		ok = writeAll(1, data, size);
		free(data);
		if (!ok)
			*error = N_("the standard output cannot be written");
		return ok;
	}
	{
		char *dir = wstrdup(path), *slash = strrchr(dir, '/');

		if (slash && slash != dir) {
			*slash = 0;
			mkdirs(dir);
		}
		wfree(dir);
	}
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		free(data);
		*error = strerror(errno);
		return 0;
	}
	ok = writeAll(fd, data, size);
	if (close(fd) != 0)
		ok = 0;
	free(data);
	if (!ok)
		*error = N_("the file cannot be written");
	return ok;
}

/* --- the clipboard --------------------------------------------------------------- */

static unsigned char *clipData;
static size_t clipSize;
static char clipType[64];

static WMData *convertClip(WMView *view, WMSelectionType selection, const char *mime, void *cdata)
{
	(void)view;
	(void)selection;
	(void)cdata;
	if (clipData == NULL || mime == NULL)
		return NULL;
	/* a text is offered as text whatever its charset is called */
	if (strcmp(mime, clipType) != 0 && !(strncmp(clipType, "text/", 5) == 0 && strncmp(mime, "text/plain", 10) == 0) &&
	    !(strncmp(clipType, "text/", 5) == 0 && (strcmp(mime, "UTF8_STRING") == 0 || strcmp(mime, "TEXT") == 0)))
		return NULL;
	return WMCreateDataWithBytes(clipData, (unsigned)clipSize);
}

static void lostClip(WMView *view, WMSelectionType selection, void *cdata)
{
	(void)view;
	(void)selection;
	(void)cdata;
	free(clipData);
	clipData = NULL;
	clipSize = 0;
}

static int haveProgram(const char *name)
{
	char *p = wfindfile(getenv("PATH"), name);

	if (p == NULL)
		return 0;
	wfree(p);
	return 1;
}

/* wmclip takes the bytes from a pipe and keeps them on the clipboard */
static int wmclipCopy(const unsigned char *data, size_t size, const char *mime)
{
	int fds[2], status;
	pid_t pid;
	void (*old)(int);

	if (pipe(fds) != 0)
		return 0;
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return 0;
	}
	if (pid == 0) {
		dup2(fds[0], 0);
		close(fds[0]);
		close(fds[1]);
		execlp("wmclip", "wmclip", "copy", "--type", mime, (char *)NULL);
		_exit(127);
	}
	close(fds[0]);
	old = signal(SIGPIPE, SIG_IGN);
	status = writeAll(fds[1], data, size);
	close(fds[1]);
	signal(SIGPIPE, old);
	/* wmclip forks itself to keep serving the clipboard: its first process ends */
	if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
		return 0;
	return 1;
}

/* the bytes in a file of the session's runtime directory, kept by Waymaker, the file removed */
static int keepByWaymaker(const unsigned char *data, size_t size, const char *mime)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR"), *ignored = NULL;
	char *path = wstrprintf("%s/wmshot-clip-XXXXXX", runtime && *runtime ? runtime : "/tmp");
	int fd = mkstemp(path), ok = 0;

	if (fd >= 0) {
		ok = writeAll(fd, data, size);
		close(fd);
		ok = ok && wm_ask_keep_clipboard(path, mime, &ignored) == WM_ASK_DONE;
		unlink(path);
	}
	wfree(path);
	return ok;
}

int shot_copy_data(const unsigned char *data, size_t size, const char *mime, WMView *owner, const char **error)
{
	static const char *const imageTypes[] = { "image/png", NULL };
	static const char *const textTypes[] = { "text/plain;charset=utf-8", "text/plain", "UTF8_STRING", NULL };
	static WMSelectionProcs procs = { convertClip, lostClip, NULL };

	if (keepByWaymaker(data, size, mime))
		return 1;
	if (haveProgram("wmclip") && wmclipCopy(data, size, mime))
		return 1;
	if (owner == NULL) {
		*error = N_("no Waymaker, nor wmclip, to keep it on the clipboard");
		return 0;
	}
	free(clipData);
	clipData = malloc(size ? size : 1);
	if (clipData == NULL) {
		*error = N_("out of memory");
		return 0;
	}
	memcpy(clipData, data, size);
	clipSize = size;
	snprintf(clipType, sizeof(clipType), "%s", mime);
	WMCreateSelectionHandlerWithTypes(owner, WMSelectionClipboard, &procs, NULL,
					  strncmp(mime, "text/", 5) == 0 ? textTypes : imageTypes);
	return 2;
}

int shot_copy_png(RImage *img, WMView *owner, const char **error)
{
	size_t size = 0;
	unsigned char *png = RSavePNGToMemory(img, &size);
	int r;

	if (png == NULL) {
		*error = N_("the image cannot be encoded");
		return 0;
	}
	r = shot_copy_data(png, size, "image/png", owner, error);
	free(png);
	return r;
}

/* --- the text in the picture (OCR), the command that shares it ------------------------------ */

/* the picture in a file of the session's runtime directory: new path, the file the caller's */
char *shot_temporary_png(RImage *img)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char *path = wstrprintf("%s/wmshot-XXXXXX", runtime && *runtime ? runtime : "/tmp"), *png;
	int fd = mkstemp(path);
	unsigned char *data;
	size_t size = 0;
	int ok;

	if (fd < 0) {
		wfree(path);
		return NULL;
	}
	data = RSavePNGToMemory(img, &size);
	ok = data && writeAll(fd, data, size);
	free(data);
	close(fd);
	png = ok ? wstrconcat(path, ".png") : NULL;	/* tesseract and others read by the extension */
	if (png && rename(path, png) != 0) {
		wfree(png);
		png = NULL;
	}
	if (png == NULL)
		unlink(path);
	wfree(path);
	return png;
}

int shot_can_read_text(void)
{
	return haveProgram("tesseract");
}

/* what tesseract reads in the picture (OcrLanguages: -l eng+por...): new string, NULL when nothing */
char *shot_read_text(RImage *img, const ShotConfig *cfg, const char **error)
{
	char *png, buf[4096], *text = NULL;
	size_t len = 0;
	int fds[2], status;
	ssize_t n;
	pid_t pid;

	if (!shot_can_read_text()) {
		*error = N_("tesseract is not installed");
		return NULL;
	}
	if ((png = shot_temporary_png(img)) == NULL) {
		*error = N_("the picture cannot be written for tesseract");
		return NULL;
	}
	if (pipe(fds) != 0) {
		unlink(png);
		wfree(png);
		*error = N_("no pipe");
		return NULL;
	}
	pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_WRONLY);

		dup2(fds[1], 1);
		if (null >= 0)
			dup2(null, 2);	/* its messages about the page */
		close(fds[0]);
		close(fds[1]);
		if (cfg && cfg->ocrLanguages && *cfg->ocrLanguages)
			execlp("tesseract", "tesseract", png, "stdout", "-l", cfg->ocrLanguages, (char *)NULL);
		else
			execlp("tesseract", "tesseract", png, "stdout", (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	while (pid > 0 && (n = read(fds[0], buf, sizeof(buf))) > 0) {
		text = wrealloc(text, len + (size_t)n + 1);
		memcpy(text + len, buf, (size_t)n);
		len += (size_t)n;
		text[len] = 0;
	}
	close(fds[0]);
	if (pid > 0)
		waitpid(pid, &status, 0);
	unlink(png);
	wfree(png);
	/* the blank lines and the form feed tesseract ends with */
	while (text && len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\f' || text[len - 1] == ' '))
		text[--len] = 0;
	if (text == NULL || len == 0) {
		wfree(text);
		*error = pid < 0 ? N_("tesseract cannot be run") : N_("no text found in the picture");
		return NULL;
	}
	return text;
}

/* ShareCommand run with the file: %f its path (quoted), else the path added at the end */
int shot_share(const ShotConfig *cfg, const char *path, const char **error)
{
	char *quoted, *line;
	const char *p, *mark;
	size_t i, n = strlen(path);
	pid_t pid;

	if (cfg->shareCommand == NULL || *cfg->shareCommand == 0) {
		*error = N_("no ShareCommand in the settings");
		return 0;
	}
	quoted = wmalloc(4 * n + 3);
	p = path;
	quoted[0] = '\'';
	for (i = 1; *p; p++) {
		if (*p == '\'') {
			memcpy(quoted + i, "'\\''", 4);
			i += 4;
		} else {
			quoted[i++] = *p;
		}
	}
	quoted[i++] = '\'';
	quoted[i] = 0;
	mark = strstr(cfg->shareCommand, "%f");
	if (mark)
		line = wstrprintf("%.*s%s%s", (int)(mark - cfg->shareCommand), cfg->shareCommand, quoted, mark + 2);
	else
		line = wstrprintf("%s %s", cfg->shareCommand, quoted);
	wfree(quoted);
	pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			setsid();
			execl("/bin/sh", "sh", "-c", line, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
	wfree(line);
	if (pid < 0) {
		*error = N_("the command cannot be run");
		return 0;
	}
	return 1;
}

static const char *selfPathOf(void);

/* the picture pinned by another wmshot, which removes the file once read */
int shot_pin_apart(RImage *img, const char **error)
{
	char *png = shot_temporary_png(img);
	pid_t pid;

	if (png == NULL) {
		*error = N_("the picture cannot be written");
		return 0;
	}
	pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			setsid();
			execlp(selfPathOf(), "wmshot", "--pin", "--file", png, "--remove-file", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
	wfree(png);
	return pid > 0;
}

/* --- the notification ------------------------------------------------------------- */

static const char *selfPath = "wmshot";

static const char *selfPathOf(void)
{
	return selfPath;
}

void shot_set_program(const char *argv0)
{
	if (argv0 && strchr(argv0, '/'))
		selfPath = argv0;
}

static void addString(WMPropList *array, const char *text)
{
	WMPropList *s = WMCreatePLString(text);

	WMAddToPLArray(array, s);
	WMReleasePropList(s);
}

/*
 * A program run apart, not waited for (its child is reaped by init); token
 * (NULL: none): of the click that asked for it, its window comes forward.
 */
static void runApart(const char *const argv[], const char *token)
{
	pid_t pid = fork();

	if (pid == 0) {
		if (fork() == 0) {
			if (token && *token) {
				setenv("XDG_ACTIVATION_TOKEN", token, 1);
				setenv("DESKTOP_STARTUP_ID", token, 1);
			}
			execvp(argv[0], (char *const *)argv);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

/* file:// and the path, its bytes outside the unreserved ones and '/' %-escaped */
static char *fileURI(const char *path)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t n = strlen(path);
	char *uri = wmalloc(8 + 3 * n), *d = uri;
	const unsigned char *s;

	strcpy(d, "file://");
	d += 7;
	for (s = (const unsigned char *)path; *s; s++) {
		if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("/-._~", *s)) {
			*d++ = (char)*s;
		} else {
			*d++ = '%';
			*d++ = hex[*s >> 4];
			*d++ = hex[*s & 15];
		}
	}
	*d = 0;
	return uri;
}

#define REPLY_MS 5000	/* a service that does not answer is not waited for longer (one the bus starts may never) */

/* the answer to the call serial; NULL: none in time, or the bus gone. The messages between are left */
static WMDBusMessage *replyTo(WMDBus *bus, unsigned serial)
{
	struct timespec begin, now;

	clock_gettime(CLOCK_MONOTONIC, &begin);
	while (serial) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		WMDBusMessage *m;
		long left;

		clock_gettime(CLOCK_MONOTONIC, &now);
		left = REPLY_MS - ((now.tv_sec - begin.tv_sec) * 1000L + (now.tv_nsec - begin.tv_nsec) / 1000000L);
		if (WMDBusQueued(bus) == 0 && (left <= 0 || poll(&pfd, 1, (int)left) <= 0))
			return NULL;
		if ((m = WMDBusRead(bus)) == NULL)
			return NULL;
		if (WMDBusMessageReplySerial(m) == serial)
			return m;
		WMDBusFreeMessage(m);
	}
	return NULL;
}

/*
 * The file manager shows the folder with the file chosen (FileManager1),
 * else the folder opens. A window of its own each time, also when it runs
 * already, brought forward by the token of the click.
 */
static void showInFolder(WMDBus *bus, const char *path, const char *token)
{
	char *uri = fileURI(path), *dir = wstrdup(path), *slash = strrchr(dir, '/');
	WMPropList *u = WMCreatePLString(uri), *uris = WMCreatePLArray(u, NULL);
	WMPropList *startup = WMCreatePLString(token ? token : "");
	WMPropList *args = WMCreatePLArray(uris, startup, NULL);
	unsigned serial = WMDBusCall(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
				     "org.freedesktop.FileManager1", "ShowItems", "ass", args);
	WMDBusMessage *m = replyTo(bus, serial);
	int shown = m && !WMDBusMessageIsError(m);

	if (m)
		WMDBusFreeMessage(m);
	if (!shown) {
		const char *argv[] = { "xdg-open", dir, NULL };

		if (slash && slash != dir)
			*slash = 0;
		runApart(argv, token);
	}
	WMReleasePropList(args);
	WMReleasePropList(uris);
	WMReleasePropList(startup);
	WMReleasePropList(u);
	wfree(uri);
	wfree(dir);
}

static void actionInvoked(WMDBus *bus, const char *key, const char *path, const char *token)
{
	if (strcmp(key, "default") == 0 || strcmp(key, "open") == 0) {
		const char *argv[] = { "xdg-open", path, NULL };

		runApart(argv, token);
	} else if (strcmp(key, "edit") == 0) {
		/* drawn on again, saved over itself */
		const char *argv[] = { selfPath, "--file", path, "-o", path, NULL };

		runApart(argv, token);
	} else if (strcmp(key, "folder") == 0) {
		showInFolder(bus, path, token);
	}
}

/* the id the server gave the notification sent as serial; 0: none */
static unsigned notificationId(WMDBus *bus, unsigned serial)
{
	unsigned id = 0;
	WMDBusMessage *m = replyTo(bus, serial);

	if (m) {
		WMPropList *out = WMDBusMessageArguments(m);

		if (!WMDBusMessageIsError(m) && out && WMGetPropListItemCount(out) > 0 &&
		    WMIsPLString(WMGetFromPLArray(out, 0)))
			id = (unsigned)strtoul(WMGetFromPLString(WMGetFromPLArray(out, 0)), NULL, 10);
		if (out)
			WMReleasePropList(out);
		WMDBusFreeMessage(m);
	}
	return id;
}

/*
 * The buttons of the card answered until it closes, a minute at most. The
 * server sends the token of the click (ActivationToken) before the action:
 * what the action opens comes forward with it.
 */
static void waitForAction(WMDBus *bus, unsigned id, const char *path)
{
	time_t end = time(NULL) + 60;
	char *token = NULL;

	while (time(NULL) < end) {
		struct pollfd pfd = { WMDBusFD(bus), POLLIN, 0 };
		WMDBusMessage *m;
		WMPropList *args;
		const char *member;
		Bool done = False;

		if (WMDBusQueued(bus) == 0 && poll(&pfd, 1, 1000) <= 0)
			continue;
		if ((m = WMDBusRead(bus)) == NULL)
			break;
		member = WMDBusMessageMember(m);
		args = WMDBusMessageIsSignal(m) ? WMDBusMessageArguments(m) : NULL;
		if (args && WMGetPropListItemCount(args) >= 1 && WMIsPLString(WMGetFromPLArray(args, 0)) &&
		    (unsigned)strtoul(WMGetFromPLString(WMGetFromPLArray(args, 0)), NULL, 10) == id && member) {
			const char *second = WMGetPropListItemCount(args) >= 2 && WMIsPLString(WMGetFromPLArray(args, 1)) ?
					     WMGetFromPLString(WMGetFromPLArray(args, 1)) : NULL;

			if (strcmp(member, "ActivationToken") == 0 && second) {
				wfree(token);
				token = wstrdup(second);
			} else if (strcmp(member, "ActionInvoked") == 0 && second) {
				actionInvoked(bus, second, path, token);
				done = True;
			} else if (strcmp(member, "NotificationClosed") == 0) {
				done = True;
			}
		}
		if (args)
			WMReleasePropList(args);
		WMDBusFreeMessage(m);
		if (done)
			break;
	}
	wfree(token);
}

/*
 * "Screenshot saved", the picture on the card, and its buttons: Open,
 * Edit, Show in Folder. A process of its own waits for them (wmshot itself
 * may have quit by then, as Waymaker or wmclip keeps the clipboard), until the card
 * closes, a minute at most.
 */
void shot_notify_saved(const char *path, RImage *thumbnail)
{
	WMDBus *bus;
	WMPropList *args, *hints, *key, *value, *variant, *actions, *rule, *ruleArgs;
	const char *name = strrchr(path, '/');
	unsigned serial;
	pid_t pid;
	char *full;

	(void)thumbnail;
	full = path[0] == '/' ? wstrdup(path) : NULL;
	if (full == NULL) {
		char cwd[4096];

		full = getcwd(cwd, sizeof(cwd)) ? wstrprintf("%s/%s", cwd, path) : wstrdup(path);
	}
	pid = fork();
	if (pid < 0) {
		wfree(full);
		return;
	}
	if (pid > 0) {
		/* the waiting child of a child: init reaps it, this one is waited now */
		waitpid(pid, NULL, 0);
		wfree(full);
		return;
	}
	if (fork() != 0)
		_exit(0);
	setsid();
	wcloseinherited(-1);	/* else its window stays on the screen after it quit */
	{
		int fd = open("/dev/null", O_RDWR);

		if (fd >= 0) {
			dup2(fd, 0);
			dup2(fd, 1);	/* a pipe reading wmshot's output ends when wmshot does */
			if (fd > 1)
				close(fd);
		}
	}
	bus = WMDBusOpenSession();
	if (bus == NULL)
		_exit(0);
	rule = WMCreatePLString("type='signal',interface='org.freedesktop.Notifications'");
	ruleArgs = WMCreatePLArray(rule, NULL);
	WMDBusCall(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s",
		   ruleArgs);
	key = WMCreatePLString("image-path");
	value = WMCreatePLString(full);
	variant = WMDBusVariant("s", value);
	hints = WMCreatePLDictionary(key, variant, NULL);
	actions = WMCreatePLArray(NULL);
	addString(actions, "default");
	addString(actions, _("Open"));
	addString(actions, "open");
	addString(actions, _("Open"));
	addString(actions, "edit");
	addString(actions, _("Edit"));
	addString(actions, "folder");
	addString(actions, _("Show in Folder"));
	args = WMCreatePLArray(NULL);
	addString(args, "wmshot");	/* app_name */
	addString(args, "0");	/* replaces_id */
	addString(args, "wmshot");	/* app_icon: its own (data/icons/wmshot.svg) */
	addString(args, _("Screenshot saved"));
	addString(args, name ? name + 1 : full);
	WMAddToPLArray(args, actions);
	WMAddToPLArray(args, hints);
	addString(args, "-1");	/* the server's time: the cards are out of the next capture (BeginCapture) */
	serial = WMDBusCall(bus, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
			    "org.freedesktop.Notifications", "Notify", "susssasa{sv}i", args);
	serial = notificationId(bus, serial);
	if (serial)
		waitForAction(bus, serial, full);
	WMDBusClose(bus);
	_exit(0);
}
