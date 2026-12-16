/*
 * test_core.c -- the layers under the text: a file loaded, edited, its
 * edits undone and redone, saved; its language known and its lines lexed
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/core/buf.h"
#include "../src/lang/lang.h"

/* what a mode names itself */
const char plat_name[] = "test_core";
const char *const plat_options[] = { 0 };

static int failed, checks;

#define CHECK(c) do { checks++; if (!(c)) { failed++; fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #c); } } while (0)

static char *text(void)
{
	char *s = malloc(buf_len() + 1);

	buf_copy(0, buf_len(), s);
	s[buf_len()] = 0;
	return s;
}

static void write_file(const char *path, const char *s)
{
	FILE *f = fopen(path, "w");

	fputs(s, f);
	fclose(f);
}

int main(void)
{
	char dir[] = "/tmp/wmedit-test-XXXXXX", path[256], *s;
	struct buf b;
	unsigned char cls[64];
	FILE *f;
	int lang;

	if (mkdtemp(dir) == NULL)
		return 1;
	snprintf(path, sizeof(path), "%s/hello.c", dir);
	write_file(path, "int main(void)\n{\n\treturn 0;\n}\n");

	memset(&b, 0, sizeof(b));
	B = &b;
	buf_init();
	CHECK(buf_load(path, ENC_AUTO) == B_OK);
	CHECK(buf_len() == 30);
	CHECK(buf_lines() == 5);
	CHECK(buf_lineoff(2) == 17);
	CHECK(!buf_dirty(B));

	/* typed, undone, redone */
	buf_begin();
	CHECK(buf_replace(buf_lineoff(2) + 8, 1, "42", 2, 0, U_OTHER));
	s = text();
	CHECK(strcmp(s, "int main(void)\n{\n\treturn 42;\n}\n") == 0);
	free(s);
	CHECK(buf_dirty(B));
	buf_undo(0);
	s = text();
	CHECK(strcmp(s, "int main(void)\n{\n\treturn 0;\n}\n") == 0);
	free(s);
	buf_undo(1);
	CHECK(buf_save(path) == B_OK);
	CHECK(!buf_dirty(B));
	{
		char got[64] = "";

		f = fopen(path, "r");
		CHECK(f && fgets(got, sizeof(got), f));
		CHECK(f && fgets(got, sizeof(got), f) && fgets(got, sizeof(got), f));
		CHECK(strcmp(got, "\treturn 42;\n") == 0);
		if (f)
			fclose(f);
	}
	buf_free();

	/* the language, by the name; a line lexed */
	lang = lang_detect(path);
	CHECK(lang != 0 && strcmp(lang_name(lang), "C") == 0);
	syn_line(lang, "int x = 1; /* c */", 18, 0, cls);
	CHECK(cls[0] == HL_TYPE || cls[0] == HL_KEYWORD);
	CHECK(cls[8] == HL_NUMBER);
	CHECK(cls[12] == HL_COMMENT);
	CHECK(lang_find("python") != 0);

	/* a large file (over 4 GB, sparse): mapped, not read; a line far in
	 * found, an edit at its end, without the bytes copied */
	{
		char big[256];
		FILE *g;
		long long size = (long long)5 << 30;

		snprintf(big, sizeof(big), "%s/big.txt", dir);
		g = fopen(big, "w");
		if (g && fseeko(g, size - 6, SEEK_SET) == 0 && fputs("\nlast\n", g) >= 0) {
			fclose(g);
			memset(&b, 0, sizeof(b));
			B = &b;
			buf_init();
			CHECK(buf_load(big, ENC_UTF8) == B_OK);
			CHECK(B->mapped);
			CHECK(buf_len() == (pos_t)size);
			CHECK(buf_char(buf_len() - 5) == 'l');
			buf_begin();
			CHECK(buf_replace(buf_len() - 1, 0, "!", 1, 0, U_OTHER));
			CHECK(buf_len() == (pos_t)size + 1);
			buf_free();
		} else if (g) {
			fclose(g);
		}
		unlink(big);
	}
	unlink(path);
	rmdir(dir);
	printf("%-30s %d checks, %d failed\n", __FILE__, checks, failed);
	return failed != 0;
}
