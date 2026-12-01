/*
 * fakesysctl.c -- sysctl(8) for the tests: its nodes are the files of a directory
 *
 *   fakesysctl -n NAME      the file NAME of $FAKE_SYSCTL_DIR printed
 *   fakesysctl NAME=VALUE   VALUE written to it, when the node exists
 *
 * A node that is not there fails, as the system's sysctl does.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_SIZE 1024
#define LINE_SIZE 512

static int nodePath(char *path, size_t size, const char *name, size_t len)
{
	const char *dir = getenv("FAKE_SYSCTL_DIR");

	if (dir == NULL)
		return 0;
	snprintf(path, size, "%s/%.*s", dir, (int)len, name);
	return 1;
}

static int show(const char *name)
{
	char path[PATH_SIZE], line[LINE_SIZE];
	FILE *f;

	if (!nodePath(path, sizeof(path), name, strlen(name)) || (f = fopen(path, "r")) == NULL) {
		fprintf(stderr, "sysctl: unknown oid '%s'\n", name);
		return EXIT_FAILURE;
	}
	while (fgets(line, sizeof(line), f))
		fputs(line, stdout);
	fclose(f);
	return EXIT_SUCCESS;
}

static int set(const char *assignment)
{
	const char *eq = strchr(assignment, '=');
	char path[PATH_SIZE];
	FILE *f;

	if (eq == NULL || !nodePath(path, sizeof(path), assignment, (size_t)(eq - assignment)) ||
	    (f = fopen(path, "r")) == NULL) {
		fprintf(stderr, "sysctl: unknown oid '%s'\n", assignment);
		return EXIT_FAILURE;
	}
	fclose(f);
	if ((f = fopen(path, "w")) == NULL)
		return EXIT_FAILURE;
	fprintf(f, "%s\n", eq + 1);
	return fclose(f) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(int argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], "-n") == 0)
		return show(argv[2]);
	if (argc == 2)
		return set(argv[1]);
	fprintf(stderr, "usage: fakesysctl -n NAME | NAME=VALUE\n");
	return EXIT_FAILURE;
}
