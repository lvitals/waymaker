/*
 * checkexports.c -- libwings.so exports what its public headers declare, and all of it
 *
 *   checkexports -i OUT header...      a file including each header (for the preprocessor)
 *   checkexports PUBLIC SO ARCHIVE      PUBLIC: that file after the preprocessor
 *
 * The names of the headers are read after the preprocessor (their comments name internals
 * too). The shared library must export none of the others: the names inside (W_ of
 * WINGsP.h and the others) stay hidden. And it must hide none of them that the archive
 * defines: a public function hidden because the file that defines it does not see its
 * declaration. The symbols are read from the ELF files themselves (the dynamic symbols of
 * the library, the global ones of each object of the archive). Names reserved to the
 * compiler (__, or _ and a capital: a sanitizer's, for one) belong to no header and are
 * left out of what the library exports; so are _init and _fini, which the start files of
 * some systems (FreeBSD) put in every shared library.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char **names;
	size_t count, room;
} Names;

static const char *file;

static void die(const char *what)
{
	fprintf(stderr, "checkexports: %s: %s\n", file, what);
	exit(2);
}

static void add(Names *n, const char *s, size_t len)
{
	char *copy;

	if (n->count == n->room) {
		n->room = n->room ? n->room * 2 : 1024;
		n->names = realloc(n->names, n->room * sizeof(char *));
		if (n->names == NULL)
			die("out of memory");
	}
	copy = malloc(len + 1);
	if (copy == NULL)
		die("out of memory");
	memcpy(copy, s, len);
	copy[len] = 0;
	n->names[n->count++] = copy;
}

static int compare(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* sorted, each once */
static void settle(Names *n)
{
	size_t i, kept = 0;

	if (n->count == 0)
		return;
	qsort(n->names, n->count, sizeof(char *), compare);
	for (i = 1; i < n->count; i++) {
		if (strcmp(n->names[i], n->names[kept]) == 0)
			free(n->names[i]);
		else
			n->names[++kept] = n->names[i];
	}
	n->count = kept + 1;
}

static void freeNames(Names *n)
{
	size_t i;

	for (i = 0; i < n->count; i++)
		free(n->names[i]);
	free(n->names);
}

static int has(const Names *n, const char *s)
{
	return n->count > 0 && bsearch(&s, n->names, n->count, sizeof(char *), compare) != NULL;
}

static unsigned char *readAll(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf;
	long len;

	file = path;
	if (f == NULL || fseek(f, 0, SEEK_END) != 0)
		die("cannot be read");
	len = ftell(f);
	if (len < 0 || fseek(f, 0, SEEK_SET) != 0)
		die("cannot be read");
	buf = malloc((size_t)len + 1);
	if (buf == NULL || fread(buf, 1, (size_t)len, f) != (size_t)len)
		die("cannot be read");
	buf[len] = 0;
	fclose(f);
	*size = (size_t)len;
	return buf;
}

/* --- the preprocessed headers: every identifier in them ------------------------------------ */

static int startsName(int c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int inName(int c)
{
	return startsName(c) || (c >= '0' && c <= '9');
}

static void readPublic(const char *path, Names *public)
{
	size_t size, i = 0;
	unsigned char *src = readAll(path, &size);

	while (i < size) {
		size_t start = i;

		if (startsName(src[i])) {
			while (i < size && inName(src[i]))
				i++;
			add(public, (const char *)src + start, i - start);
		} else if (inName(src[i])) {
			while (i < size && inName(src[i]))	/* a number, 0x1F too */
				i++;
		} else {
			i++;
		}
	}
	free(src);
	settle(public);
}

/* --- ELF: the symbols of a shared library or of an object ---------------------------------- */

enum { SHT_SYMTAB = 2, SHT_DYNSYM = 11 };
enum { SHN_UNDEF = 0, SHN_ABS = 0xfff1, SHN_COMMON = 0xfff2 };
enum { STB_LOCAL = 0, STB_GLOBAL = 1 };

typedef struct {
	const unsigned char *data;
	size_t size;
	int wide, big;	/* 64-bit; big-endian */
} Elf;

static unsigned long long field(const Elf *e, size_t at, int bytes)
{
	unsigned long long v = 0;
	int i;

	if (at + (size_t)bytes > e->size)
		die("an ELF file cut short");
	for (i = 0; i < bytes; i++)
		v |= (unsigned long long)e->data[at + (size_t)(e->big ? bytes - 1 - i : i)] << (8 * i);
	return v;
}

/* the address-sized field of the class */
static unsigned long long word(const Elf *e, size_t at)
{
	return field(e, at, e->wide ? 8 : 4);
}

static int isElf(const unsigned char *data, size_t size)
{
	return size >= 52 && memcmp(data, "\177ELF", 4) == 0;
}

/*
 * The symbols of the table of that type: a dynamic one (the library), every one defined
 * and not local; the object's own (the archive), the global ones defined in a section
 * of it (not absolute, not common).
 */
static void elfSymbols(const unsigned char *data, size_t size, int type, Names *out)
{
	Elf e;
	size_t shoff, shentsize, shnum, s;

	e.data = data;
	e.size = size;
	e.wide = data[4] == 2;
	e.big = data[5] == 2;
	shoff = (size_t)word(&e, e.wide ? 0x28 : 0x20);
	shentsize = (size_t)field(&e, e.wide ? 0x3A : 0x2E, 2);
	shnum = (size_t)field(&e, e.wide ? 0x3C : 0x30, 2);
	for (s = 0; s < shnum; s++) {
		size_t sh = shoff + s * shentsize, str, off, len, ent, link, i;

		if (field(&e, sh + 4, 4) != (unsigned long long)type)
			continue;
		off = (size_t)word(&e, sh + (e.wide ? 24 : 16));
		len = (size_t)word(&e, sh + (e.wide ? 32 : 20));
		link = (size_t)field(&e, sh + (e.wide ? 40 : 24), 4);
		ent = (size_t)word(&e, sh + (e.wide ? 56 : 36));
		str = (size_t)word(&e, shoff + link * shentsize + (e.wide ? 24 : 16));
		if (ent == 0)
			die("an ELF symbol table without entries");
		for (i = ent; i + ent <= len; i += ent) {	/* the first one is no symbol */
			size_t sym = off + i, name = (size_t)field(&e, sym, 4), end;
			unsigned info = (unsigned)field(&e, sym + (e.wide ? 4 : 12), 1);
			unsigned shndx = (unsigned)field(&e, sym + (e.wide ? 6 : 14), 2);
			unsigned bind = info >> 4;

			if (shndx == SHN_UNDEF || bind == STB_LOCAL)
				continue;
			if (type == SHT_SYMTAB && (bind != STB_GLOBAL || shndx == SHN_ABS || shndx == SHN_COMMON))
				continue;
			if (str + name >= size)
				die("an ELF symbol name out of the file");
			for (end = str + name; end < size && data[end]; end++)
				;
			if (end > str + name)
				add(out, (const char *)data + str + name, end - (str + name));
		}
	}
}

static void readLibrary(const char *path, Names *exported)
{
	size_t size, i, kept = 0;
	unsigned char *data = readAll(path, &size);

	if (!isElf(data, size))
		die("not an ELF file");
	elfSymbols(data, size, SHT_DYNSYM, exported);
	free(data);
	for (i = 0; i < exported->count; i++) {
		const char *s = exported->names[i];

		if ((s[0] == '_' && (s[1] == '_' || (s[1] >= 'A' && s[1] <= 'Z'))) ||
		    strcmp(s, "_init") == 0 || strcmp(s, "_fini") == 0)
			free(exported->names[i]);
		else
			exported->names[kept++] = exported->names[i];
	}
	exported->count = kept;
	settle(exported);
}

/* an ar archive: each object in it (the symbol and name tables are no ELF files: skipped) */
static void readArchive(const char *path, Names *defined)
{
	size_t size, at = 8;
	unsigned char *data = readAll(path, &size);

	if (size < 8 || memcmp(data, "!<arch>\n", 8) != 0)
		die("not an ar archive");
	while (at + 60 <= size) {
		char digits[11];
		size_t len, skip = 0;

		memcpy(digits, data + at + 48, 10);
		digits[10] = 0;
		len = (size_t)strtoul(digits, NULL, 10);
		if (memcmp(data + at, "#1/", 3) == 0) {	/* a long name before the data */
			char nameLen[14];

			memcpy(nameLen, data + at + 3, 13);
			nameLen[13] = 0;
			skip = (size_t)strtoul(nameLen, NULL, 10);
		}
		at += 60;
		if (at + len > size || skip > len)
			die("an archive cut short");
		if (isElf(data + at + skip, len - skip))
			elfSymbols(data + at + skip, len - skip, SHT_SYMTAB, defined);
		file = path;
		at += len + (len & 1);
	}
	free(data);
	settle(defined);
}

/* --- the checks ------------------------------------------------------------------------------ */

static int writeIncludes(const char *out, int count, char **headers)
{
	FILE *f = fopen(out, "w");
	int i;

	file = out;
	if (f == NULL)
		die("cannot be written");
	for (i = 0; i < count; i++)
		fprintf(f, "#include \"%s\"\n", headers[i]);
	if (fclose(f) != 0)
		die("cannot be written");
	return 0;
}

/* what the library exports and no header declares; what a header declares and the library hides */
static int check(const Names *public, const Names *exported, const Names *defined)
{
	size_t i;
	int failed = 0;

	for (i = 0; i < exported->count; i++)
		if (!has(public, exported->names[i])) {
			puts(exported->names[i]);
			failed = 1;
		}
	if (failed) {
		puts("libwings.so exports names no public header declares");
		return 1;
	}
	for (i = 0; i < defined->count; i++)
		if (has(public, defined->names[i]) && !has(exported, defined->names[i])) {
			puts(defined->names[i]);
			failed = 1;
		}
	if (failed) {
		puts("libwings.so hides a public name: its file does not include the header that declares it");
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	Names public = { NULL, 0, 0 }, exported = { NULL, 0, 0 }, defined = { NULL, 0, 0 };
	int status;

	if (argc >= 3 && strcmp(argv[1], "-i") == 0)
		return writeIncludes(argv[2], argc - 3, argv + 3);
	if (argc != 4) {
		fprintf(stderr, "usage: checkexports -i OUT header...\n"
			"       checkexports PUBLIC SHARED-LIBRARY ARCHIVE\n");
		return 2;
	}
	readPublic(argv[1], &public);
	readLibrary(argv[2], &exported);
	readArchive(argv[3], &defined);
	status = check(&public, &exported, &defined);
	freeNames(&public);
	freeNames(&exported);
	freeNames(&defined);
	return status;
}
