/*
 * test_mime.c -- the types of files and the programs that open them
 *
 * In folders of its own (XDG_DATA_HOME, XDG_DATA_DIRS, XDG_CONFIG_HOME,
 * XDG_CONFIG_DIRS under a temporary folder): globs, subclasses,
 * mimeapps.list files, a mimeinfo.cache and .desktop files written here.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WDesktop.h>
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char root[256];

static void writeFile(const char *rel, const char *text)
{
	char path[512], *slash;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	for (slash = strchr(path + strlen(root) + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
		*slash = 0;
		mkdir(path, 0700);
		*slash = '/';
	}
	f = fopen(path, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static char *at(const char *rel)
{
	static char path[512];

	snprintf(path, sizeof(path), "%s/%s", root, rel);
	return path;
}

static void app(const char *id, const char *mimeTypes)
{
	char rel[256], text[512];

	snprintf(rel, sizeof(rel), "sys/applications/%s", id);
	snprintf(text, sizeof(text),
		 "[Desktop Entry]\nType=Application\nName=%s\nExec=/bin/true %%F\nMimeType=%s\n", id, mimeTypes);
	writeFile(rel, text);
}

static void setUp(void)
{
	char sys[300], home[300];

	snprintf(root, sizeof(root), "/tmp/wmfiles-test-XXXXXX");
	if (mkdtemp(root) == NULL) {
		perror("mkdtemp");
		exit(1);
	}
	snprintf(sys, sizeof(sys), "%s/sys", root);
	snprintf(home, sizeof(home), "%s/home", root);
	setenv("XDG_DATA_HOME", home, 1);
	setenv("XDG_DATA_DIRS", sys, 1);
	snprintf(home, sizeof(home), "%s/config", root);
	setenv("XDG_CONFIG_HOME", home, 1);
	snprintf(sys, sizeof(sys), "%s/etc", root);
	setenv("XDG_CONFIG_DIRS", sys, 1);
	setenv("XDG_CURRENT_DESKTOP", "Waymaker", 1);
	unsetenv("XDG_DATA_DIRS_EXTRA");

	writeFile("sys/mime/globs2",
		  "# comment\n"
		  "50:text/plain:*.txt\n"
		  "50:image/png:*.png\n"
		  "50:application/x-compressed-tar:*.tar.gz\n"
		  "50:application/gzip:*.gz\n"
		  "50:text/x-csrc:*.c\n"
		  "50:text/x-c++src:*.C:cs\n"
		  "60:text/x-makefile:makefile\n"
		  "40:text/x-readme:readme*\n"
		  "50:application/x-shellscript:*.sh\n");
	writeFile("home/mime/globs2", "50:text/markdown:*.md\n");
	writeFile("sys/mime/icons", "text/x-csrc:my-c-icon\n");
	writeFile("sys/mime/generic-icons", "application/x-shellscript:text-x-script\ntext/x-csrc:text-x-script\n");
	writeFile("sys/mime/image/png.xml",
		  "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
		  "<mime-type xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\" type=\"image/png\">\n"
		  "  <comment>PNG image</comment>\n"
		  "  <comment xml:lang=\"pt\">imagem PNG</comment>\n"
		  "  <comment xml:lang=\"pt-BR\">Imagem PNG</comment>\n"
		  "  <comment xml:lang=\"de\">PNG-Bild</comment>\n"
		  "  <comment xml:lang=\"fr\">image PNG &amp; co</comment>\n"
		  "</mime-type>\n");
	writeFile("sys/mime/subclasses", "application/x-shellscript text/plain\napplication/x-compressed-tar application/gzip\n"
		  "text/x-script application/x-executable\n");

	app("viewer.desktop", "image/png;");
	app("painter.desktop", "image/png;");
	app("editor.desktop", "text/plain;");
	app("archiver.desktop", "application/gzip;");
	app("cached.desktop", "");
	app("ide.desktop", "text/x-csrc;");
	/* installed, its program not: a handler left by a program removed */
	writeFile("sys/applications/gone.desktop", "[Desktop Entry]\nType=Application\nName=gone\n"
		  "TryExec=/nonexistent/gone\nExec=/nonexistent/gone %U\nNoDisplay=true\nMimeType=image/png;\n");
	writeFile("sys/applications/mimeinfo.cache", "[MIME Cache]\ntext/markdown=cached.desktop;\n");
	writeFile("sys/applications/mimeapps.list", "[Default Applications]\nimage/png=viewer.desktop;\n");
	writeFile("config/mimeapps.list",
		  "[Default Applications]\nimage/png=missing.desktop;gone.desktop;painter.desktop;\n"
		  "[Removed Associations]\ntext/x-csrc=ide.desktop;\n");

	writeFile("files/notes.txt", "some text\n");
	writeFile("files/README", "read me\n");
	writeFile("files/data.bin", "");
	{
		FILE *f = fopen(at("files/data.bin"), "wb");

		fwrite("\x7f" "ELF\0\0\1\2", 1, 8, f);
		fclose(f);
	}
	writeFile("files/plain", "no extension, but text\n");
	writeFile("files/Makefile", "all:\n");
	writeFile("files/x.tar.gz", "");
	writeFile("files/main.c", "int main;\n");
	writeFile("files/Main.C", "class A;\n");
	writeFile("files/MAIN.TXT", "upper case\n");
	writeFile("files/run.sh", "#!/bin/sh\n");
	writeFile("files/doc.md", "# doc\n");

	/* another name of a type, and a program that names the type so */
	writeFile("sys/mime/aliases", "application/x-pdf application/pdf\n");
	app("reader.desktop", "application/x-pdf;");
	{
		/* mime/magic: a rule, one with a rule under it, a mask over a range of offsets, a word of two bytes */
		static const char magic[] =
			"MIME-Magic\0\n"
			"[60:application/x-executable]\n>0=\0\4\x7f" "ELF\n"
			"[50:application/x-thing]\n>0=\0\4THNG\n1>4=\0\2v2\n"
			"[40:image/x-masked]\n>2=\0\2\xab\xcd&\xff\x0f+4\n"
			"[30:application/x-word]\n>0=\0\2\x12\x34~2\n";
		FILE *f;

		writeFile("sys/mime/magic", "");
		f = fopen(at("sys/mime/magic"), "wb");
		fwrite(magic, 1, sizeof(magic) - 1, f);
		fclose(f);
		writeFile("files/thing2", "THNGv2 and more");
		writeFile("files/thing1", "THNGv1 and more");
		f = fopen(at("files/masked"), "wb");
		fwrite("\0\0\0\xab\x3d", 1, 5, f);
		fclose(f);
		{
			/* the word in the order of this machine's */
			const unsigned short w = 0x1234;

			f = fopen(at("files/word"), "wb");
			fwrite(&w, 1, 2, f);
			fclose(f);
		}
	}
}

static void checkType(const char *rel, const char *want)
{
	char *type = WMMimeTypeOfFile(at(rel));

	CHECK_STR(type, want);
	wfree(type);
}

static void testTypes(void)
{
	checkType("files", "inode/directory");
	checkType("files/notes.txt", "text/plain");
	checkType("files/MAIN.TXT", "text/plain");	/* the case does not count... */
	checkType("files/Main.C", "text/x-c++src");	/* ...unless the pattern says so */
	checkType("files/main.c", "text/x-csrc");
	checkType("files/x.tar.gz", "application/x-compressed-tar");	/* the longest pattern */
	checkType("files/Makefile", "text/x-makefile");	/* the whole name, before any wildcard */
	checkType("files/README", "text/x-readme");
	checkType("files/doc.md", "text/markdown");	/* the home's globs too */
	checkType("files/plain", "text/plain");	/* no pattern: by its bytes */
	checkType("files/data.bin", "application/x-executable");	/* no pattern: its magic */
}

/* by mime/magic when the name says nothing: the rule under another must match too; masks, offsets, words */
static void testMagic(void)
{
	checkType("files/thing2", "application/x-thing");
	checkType("files/thing1", "text/plain");	/* its rule under the first does not match */
	checkType("files/masked", "image/x-masked");
	checkType("files/word", "application/x-word");
}

/* the other names of a type (mime/aliases): the same type, its programs */
static void testAliases(void)
{
	char *t = WMMimeCanonicalType("application/x-pdf");
	WMDesktopEntry *e;

	CHECK_STR(t, "application/pdf");
	wfree(t);
	t = WMMimeCanonicalType("image/png");
	CHECK_STR(t, "image/png");
	wfree(t);
	CHECK(WMMimeTypeIsA("application/x-pdf", "application/pdf"));
	e = WMDefaultApplicationForMimeType("application/pdf");
	CHECK(e != NULL);
	if (e)
		CHECK_STR(WMDesktopEntryID(e), "reader.desktop");
}

static void testParents(void)
{
	WMArray *p = WMMimeParentTypes("application/x-shellscript");

	CHECK_INT((int)WMGetArrayItemCount(p), 1);
	CHECK_STR(WMGetFromArray(p, 0), "text/plain");
	WMFreeArray(p);
	/* several parents, the declared ones first, plain text for any text after them */
	p = WMMimeParentTypes("text/x-script");
	CHECK_INT((int)WMGetArrayItemCount(p), 2);
	CHECK_STR(WMGetFromArray(p, 0), "application/x-executable");
	CHECK_STR(WMGetFromArray(p, 1), "text/plain");
	WMFreeArray(p);
	p = WMMimeParentTypes("text/plain");
	CHECK_INT((int)WMGetArrayItemCount(p), 0);
	WMFreeArray(p);
	p = WMMimeParentTypes("image/png");
	CHECK_INT((int)WMGetArrayItemCount(p), 0);
	WMFreeArray(p);
	/* however far */
	CHECK(WMMimeTypeIsA("text/x-script", "text/plain"));
	CHECK(WMMimeTypeIsA("text/x-script", "application/x-executable"));
	CHECK(WMMimeTypeIsA("application/x-compressed-tar", "application/gzip"));
	CHECK(WMMimeTypeIsA("image/png", "image/png"));
	CHECK(!WMMimeTypeIsA("image/png", "text/plain"));
}

static const char *appFor(const char *type)
{
	WMDesktopEntry *e = WMDefaultApplicationForMimeType(type);

	return e ? WMDesktopEntryID(e) : "(none)";
}

static void testApplications(void)
{
	/* the user's default, its first ids not installed or their program not found skipped, before the system's */
	CHECK_STR(appFor("image/png"), "painter.desktop");
	/* no default: the one that says it opens it */
	CHECK_STR(appFor("text/plain"), "editor.desktop");
	/* the cache */
	CHECK_STR(appFor("text/markdown"), "cached.desktop");
	/* the kind of a kind: a script is text, a .tar.gz a gzip */
	CHECK_STR(appFor("application/x-shellscript"), "editor.desktop");
	CHECK_STR(appFor("application/x-compressed-tar"), "archiver.desktop");
	/* removed by the user: its kind's program instead */
	CHECK_STR(appFor("text/x-csrc"), "editor.desktop");
	CHECK_STR(appFor("video/x-nothing"), "(none)");
}

static void testDesktopList(void)
{
	/* the desktop's own list before the plain one */
	writeFile("config/waymaker-mimeapps.list", "[Default Applications]\nimage/png=viewer.desktop;\n");
	CHECK_STR(appFor("image/png"), "viewer.desktop");
}

static char *readAll(const char *rel)
{
	static char buf[4096];
	FILE *f = fopen(at(rel), "r");
	size_t n = 0;

	if (f) {
		n = fread(buf, 1, sizeof(buf) - 1, f);
		fclose(f);
	}
	buf[n] = 0;
	return buf;
}

static void testApplicationList(void)
{
	WMArray *list = WMApplicationsForMimeType("image/png");

	/* the desktop's own default (testDesktopList), then the user's file's; each once */
	CHECK_INT((int)WMGetArrayItemCount(list), 2);
	CHECK_STR(WMDesktopEntryID(WMGetFromArray(list, 0)), "viewer.desktop");
	CHECK_STR(WMDesktopEntryID(WMGetFromArray(list, 1)), "painter.desktop");
	WMFreeArray(list);
	/* a script: those of text after its own (none) */
	list = WMApplicationsForMimeType("application/x-shellscript");
	CHECK_INT((int)WMGetArrayItemCount(list), 1);
	CHECK_STR(WMDesktopEntryID(WMGetFromArray(list, 0)), "editor.desktop");
	WMFreeArray(list);
	list = WMApplicationsForMimeType("video/x-nothing");
	CHECK_INT((int)WMGetArrayItemCount(list), 0);
	WMFreeArray(list);
}

static void testSetDefault(void)
{
	char config2[300], *text;

	/* into the user's file, the other lines kept */
	CHECK(WMSetDefaultApplicationForMimeType("text/plain", "ide.desktop"));
	CHECK_STR(appFor("text/plain"), "ide.desktop");
	text = readAll("config/mimeapps.list");
	CHECK(strstr(text, "image/png=missing.desktop;gone.desktop;painter.desktop;\n") != NULL);
	CHECK(strstr(text, "[Removed Associations]\ntext/x-csrc=ide.desktop;\n") != NULL);
	/* again: the same line replaced, not another one */
	CHECK(WMSetDefaultApplicationForMimeType("text/plain", "editor.desktop"));
	CHECK_STR(appFor("text/plain"), "editor.desktop");
	text = readAll("config/mimeapps.list");
	CHECK(strstr(text, "text/plain=ide.desktop;") == NULL);
	CHECK(strstr(strstr(text, "text/plain=editor.desktop;") + 1, "text/plain=") == NULL);
	/* the desktop's own file gives image/png a default: written there, so that it counts */
	CHECK(WMSetDefaultApplicationForMimeType("image/png", "painter.desktop"));
	CHECK_STR(appFor("image/png"), "painter.desktop");
	CHECK(strstr(readAll("config/waymaker-mimeapps.list"), "image/png=painter.desktop;") != NULL);
	/* no file yet: made, with its folder */
	snprintf(config2, sizeof(config2), "%s/config2/sub", root);
	setenv("XDG_CONFIG_HOME", config2, 1);
	CHECK(WMSetDefaultApplicationForMimeType("text/plain", "ide.desktop"));
	CHECK_STR(readAll("config2/sub/mimeapps.list"), "[Default Applications]\ntext/plain=ide.desktop;\n");
	CHECK_STR(appFor("text/plain"), "ide.desktop");
	snprintf(config2, sizeof(config2), "%s/config", root);
	setenv("XDG_CONFIG_HOME", config2, 1);
}

static void testDefaultTerminal(void)
{
	char *line;

	writeFile("sys/applications/term.desktop", "[Desktop Entry]\nType=Application\nName=Term\nExec=term --new %U\n"
		  "Categories=TerminalEmulator;\n");
	writeFile("config/xdg-terminals.list", "# mine\nmissing.desktop\nide.desktop:new-window\n");
	WMRescanApplications();
	/* the first installed one, its action left out */
	CHECK_STR(WMDesktopEntryID(WMDefaultTerminal()), "ide.desktop");
	/* another: first, the rest of the list kept */
	CHECK(WMSetDefaultTerminal("term.desktop"));
	CHECK_STR(WMDesktopEntryID(WMDefaultTerminal()), "term.desktop");
	CHECK_STR(readAll("config/xdg-terminals.list"), "term.desktop\n# mine\nmissing.desktop\nide.desktop:new-window\n");
	line = WMTerminalCommandLine();
	CHECK_STR(line, "term --new");
	wfree(line);
	/* the one listed already moves, not twice */
	CHECK(WMSetDefaultTerminal("ide.desktop"));
	CHECK_STR(readAll("config/xdg-terminals.list"), "ide.desktop\nterm.desktop\n# mine\nmissing.desktop\n");
	/* none chosen: wterm */
	writeFile("config/xdg-terminals.list", "");
	line = WMTerminalCommandLine();
	CHECK_STR(line, "wterm");
	wfree(line);
}

static void checkName(const char *name, const char *want)
{
	char *type = WMMimeTypeOfName(name);

	if (want == NULL)
		CHECK(type == NULL);
	else
		CHECK_STR(type, want);
	wfree(type);
}

static void testTypesByName(void)
{
	checkName("notes.txt", "text/plain");
	checkName("dir/MAIN.TXT", "text/plain");
	checkName("Main.C", "text/x-c++src");
	checkName("main.c", "text/x-csrc");
	checkName("a.b.tar.gz", "application/x-compressed-tar");	/* every ext it ends with, the longest */
	checkName("x.gz", "application/gzip");
	checkName("Makefile", "text/x-makefile");
	checkName("README.first", "text/x-readme");	/* a pattern with a wildcard elsewhere */
	checkName("plain", NULL);	/* the name says nothing: no file read */
	checkName("dot.", NULL);
}

/* the names of type joined by spaces */
static char *iconNames(const char *type)
{
	static char out[512];
	WMArray *names = WMMimeTypeIconNames(type);
	int i;

	out[0] = 0;
	for (i = 0; i < WMGetArrayItemCount(names); i++) {
		if (i)
			strcat(out, " ");
		strncat(out, WMGetFromArray(names, i), sizeof(out) - strlen(out) - 2);
	}
	WMFreeArray(names);
	return out;
}

static void testIconNames(void)
{
	/* the icon mime/icons gives, the type's own, the generic one, those of its kinds, the media's */
	CHECK_STR(iconNames("text/x-csrc"), "my-c-icon text-x-csrc text-x-script text-plain text-x-generic");
	CHECK_STR(iconNames("application/x-shellscript"),
		  "application-x-shellscript text-x-script text-plain application-x-generic");
	CHECK_STR(iconNames("image/png"), "image-png image-x-generic");
}

static void testComments(void)
{
	WMSetLanguage("pt_BR");
	CHECK_STR(WMMimeTypeComment("image/png"), "Imagem PNG");
	WMSetLanguage("pt_PT");
	CHECK_STR(WMMimeTypeComment("image/png"), "imagem PNG");	/* the language without the country */
	WMSetLanguage("fr");
	CHECK_STR(WMMimeTypeComment("image/png"), "image PNG & co");
	WMSetLanguage("ja");
	CHECK_STR(WMMimeTypeComment("image/png"), "PNG image");	/* none of the language: the plain one */
	CHECK(WMMimeTypeComment("text/x-none") == NULL);
	CHECK(WMMimeTypeComment("../../etc/passwd") == NULL);
	WMSetLanguage(NULL);
}

int main(void)
{
	setUp();
	RUN(testTypes);
	RUN(testMagic);
	RUN(testAliases);
	RUN(testParents);
	RUN(testTypesByName);
	RUN(testIconNames);
	RUN(testComments);
	RUN(testApplications);
	RUN(testDesktopList);
	RUN(testApplicationList);
	RUN(testSetDefault);
	RUN(testDefaultTerminal);
	{
		char cmd[300];

		snprintf(cmd, sizeof(cmd), "rm -r '%s'", root);
		if (strncmp(root, "/tmp/wmfiles-test-", 18) == 0 && system(cmd) != 0)
			fprintf(stderr, "%s left behind\n", root);
	}
	return testsDone();
}
