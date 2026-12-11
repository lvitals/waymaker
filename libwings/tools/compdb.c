/*
 * compdb.c -- the compilation database of the editors (compile_commands.json)
 *
 *   LC_ALL=C make -n -B all check | tools/compdb "$(CC)" > compile_commands.json
 *
 * Reads what make would run (make -n: every recipe printed, the recursive
 * makes run, each saying the directory it enters and leaves) and writes, for
 * every source file the compiler is given, the command that builds it and the
 * directory it runs in: the flags each file has, from the Makefiles
 * themselves, with no path written by hand. The arguments are split by the
 * shell, as make has them split when it builds (quotes, backslashes, `...`),
 * in the directory the command runs in. A file built twice keeps its first
 * command.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define ENTERING ": Entering directory '"
#define LEAVING ": Leaving directory '"
/* the source files a compiler is given, by their extension */
static const char *const sourceExtensions[] = { ".c", ".cc", ".cpp", ".cxx", ".m" };

typedef struct {
	char **items;
	size_t count, size;
} Strings;

static void *xrealloc(void *p, size_t size)
{
	p = realloc(p, size);
	if (p == NULL) {
		perror("compdb");
		exit(1);
	}
	return p;
}

static char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;

	return memcpy(xrealloc(NULL, n), s, n);
}

static void push(Strings *list, char *s)
{
	if (list->count == list->size) {
		list->size = list->size ? list->size * 2 : 16;
		list->items = xrealloc(list->items, list->size * sizeof(char *));
	}
	list->items[list->count++] = s;
}

static int contains(const Strings *list, const char *s)
{
	size_t i;

	for (i = 0; i < list->count; i++)
		if (strcmp(list->items[i], s) == 0)
			return 1;
	return 0;
}

static void freeStrings(Strings *list)
{
	while (list->count > 0)
		free(list->items[--list->count]);
}

/* the directory between the quotes of make's message, or NULL when the line is not it */
static char *directoryOf(const char *line, const char *message)
{
	const char *start = strstr(line, message), *end;
	char *dir;

	if (start == NULL)
		return NULL;
	start += strlen(message);
	end = strrchr(start, '\'');
	if (end == NULL)
		return NULL;
	dir = xrealloc(NULL, (size_t)(end - start) + 1);
	memcpy(dir, start, (size_t)(end - start));
	dir[end - start] = '\0';
	return dir;
}

/* the words of a command as the shell splits them, run in dir; 0 when it cannot */
static int splitWords(const char *command, const char *dir, Strings *words)
{
	static const char script[] = "eval \"set -- $1\" && for a do printf '%s\\000' \"$a\"; done";
	int fds[2], status;
	char *out = NULL;
	size_t length = 0, size = 0, i, start;
	ssize_t n;
	pid_t pid;

	if (pipe(fds) != 0)
		return 0;
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return 0;
	}
	if (pid == 0) {
		close(fds[0]);
		if (dup2(fds[1], STDOUT_FILENO) < 0 || chdir(dir) != 0)
			_exit(127);
		execlp("sh", "sh", "-c", script, "sh", command, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	for (;;) {
		if (size - length < 4096) {
			size = size ? size * 2 : 8192;
			out = xrealloc(out, size);
		}
		n = read(fds[0], out + length, size - length);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		length += (size_t)n;
	}
	close(fds[0]);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		free(out);
		return 0;
	}
	for (i = start = 0; i < length; i++)
		if (out[i] == '\0') {
			push(words, xstrdup(out + start));
			start = i + 1;
		}
	free(out);
	return 1;
}

static int isSource(const char *word)
{
	size_t i, n = strlen(word), e;

	for (i = 0; i < sizeof sourceExtensions / sizeof sourceExtensions[0]; i++) {
		e = strlen(sourceExtensions[i]);
		if (n > e && strcmp(word + n - e, sourceExtensions[i]) == 0)
			return 1;
	}
	return 0;
}

/* the source file of a command: an argument with a source's extension that is not -o's */
static const char *sourceOf(const Strings *words)
{
	size_t i;

	for (i = 1; i < words->count; i++) {
		if (strcmp(words->items[i], "-o") == 0) {
			i++;
			continue;
		}
		if (words->items[i][0] != '-' && isSource(words->items[i]))
			return words->items[i];
	}
	return NULL;
}

static void writeString(const char *s)
{
	putchar('"');
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;

		if (c == '"' || c == '\\')
			printf("\\%c", c);
		else if (c < 0x20)
			printf("\\u%04x", c);
		else
			putchar(c);
	}
	putchar('"');
}

/* one entry: the directory, the file (a full path) and the arguments */
static void writeEntry(int first, const char *dir, const char *file, const Strings *words)
{
	size_t i;

	printf("%s\n  { \"directory\": ", first ? "" : ",");
	writeString(dir);
	printf(", \"file\": ");
	writeString(file);
	printf(",\n    \"arguments\": [");
	for (i = 0; i < words->count; i++) {
		if (i > 0)
			printf(", ");
		writeString(words->items[i]);
	}
	printf("] }");
}

/* a line of make -n: its continuations (a backslash at the end) joined */
static char *readCommand(FILE *in)
{
	char *line = NULL, *command = NULL;
	size_t size = 0, length = 0, n;
	ssize_t got;

	while ((got = getline(&line, &size, in)) > 0) {
		n = (size_t)got;
		if (line[n - 1] == '\n')
			line[--n] = '\0';
		command = xrealloc(command, length + n + 1);
		memcpy(command + length, line, n + 1);
		length += n;
		if (length == 0 || command[length - 1] != '\\')
			break;
		command[--length] = '\0';
	}
	free(line);
	return command;
}

int main(int argc, char **argv)
{
	Strings dirs = { 0 }, seen = { 0 }, files = { 0 }, words = { 0 };
	const char *compiler, *source;
	char *command, *dir, *key, *file, *cwd;
	size_t compilerLength;
	int first = 1;

	if (argc != 2 || argv[1][0] == '\0') {
		fprintf(stderr, "usage: LC_ALL=C make -n -B ... | %s <the compiler, as $(CC)>\n", argv[0]);
		return 2;
	}
	compiler = argv[1];
	compilerLength = strlen(compiler);
	cwd = getcwd(NULL, 0);
	if (cwd == NULL) {
		perror("compdb");
		return 1;
	}
	push(&dirs, cwd);
	printf("[");
	while ((command = readCommand(stdin)) != NULL) {
		const char *c = command + strspn(command, " \t");

		if ((dir = directoryOf(command, ENTERING)) != NULL) {
			push(&dirs, dir);
		} else if ((dir = directoryOf(command, LEAVING)) != NULL) {
			free(dir);
			if (dirs.count > 1)
				free(dirs.items[--dirs.count]);
		} else if (strncmp(c, compiler, compilerLength) == 0 && (c[compilerLength] == ' ' ||
			   c[compilerLength] == '\t')) {
			dir = dirs.items[dirs.count - 1];
			key = xrealloc(NULL, strlen(dir) + strlen(c) + 2);
			sprintf(key, "%s\n%s", dir, c);
			if (contains(&seen, key)) {
				free(key);
			} else {
				push(&seen, key);
				if (splitWords(c, dir, &words) && (source = sourceOf(&words)) != NULL) {
					file = xrealloc(NULL, strlen(dir) + strlen(source) + 2);
					if (source[0] == '/')
						strcpy(file, source);
					else
						sprintf(file, "%s/%s", dir, source);
					if (contains(&files, file)) {
						free(file);
					} else {
						writeEntry(first, dir, file, &words);
						first = 0;
						push(&files, file);
					}
				}
				freeStrings(&words);
			}
		}
		free(command);
	}
	printf("\n]\n");
	freeStrings(&dirs);
	freeStrings(&seen);
	freeStrings(&files);
	free(dirs.items);
	free(seen.items);
	free(files.items);
	free(words.items);
	return ferror(stdout) ? 1 : 0;
}
