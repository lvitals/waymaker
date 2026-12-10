/*
 * convert.c -- the formats read through a program of the system
 *
 * Lossy JPEG XL (djxl of libjxl; the lossless one: jxl.c), then AVIF, HEIC and
 * the TIFF files tiff.c does not read: JPEG or fax compressed, YCbCr...
 * (ImageMagick's magick, or convert): the file is turned into a PAM
 * in $XDG_CACHE_HOME/waymaker, read and removed. Nothing is linked: when no
 * such program is installed these formats are not read. (A PAM: nothing to
 * compress and uncompress, the alpha kept.)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "rasterP.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* the program's output to /dev/null; true when it ended well and made the file */
static int run(char *const argv[], const char *out)
{
	pid_t pid = fork();
	struct stat st;

	if (pid < 0)
		return 0;
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);

		if (null >= 0) {
			dup2(null, 0);
			dup2(null, 1);
			dup2(null, 2);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	/* a SIGCHLD ignored by the program reaps it first: the file tells */
	while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
		;
	return stat(out, &st) == 0 && st.st_size > 0;
}

static void makeDirs(char *path)
{
	char *s;

	for (s = path + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(path, 0700);
			*s = '/';
		}
	mkdir(path, 0700);
}

RImage *R_LoadConverted(const char *file, const char *format)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
	char dir[1024], out[1100], in0[1100], pngOut[1110];
	RImage *img = NULL;
	int made = 0;

	if (cache && *cache)
		snprintf(dir, sizeof(dir), "%s/waymaker", cache);
	else
		snprintf(dir, sizeof(dir), "%s/.cache/waymaker", home ? home : "/tmp");
	makeDirs(dir);
	snprintf(out, sizeof(out), "%s/convert-%ld.pam", dir, (long)getpid());
	unlink(out);
	if (strcmp(format, "JXL") == 0) {
		char *argv[] = { "djxl", (char *)file, out, "--bits_per_sample=8", NULL };

		made = run(argv, out);
	}
	if (!made) {
		/* the first frame of an animation, as an 8-bit PAM */
		char *magick[] = { "magick", in0, "-depth", "8", pngOut, NULL };
		char *convert[] = { "convert", in0, "-depth", "8", pngOut, NULL };

		snprintf(in0, sizeof(in0), "%s[0]", file);
		snprintf(pngOut, sizeof(pngOut), "pam:%s", out);
		made = run(magick, out) || run(convert, out);
	}
	if (made)
		img = R_LoadPNM(out);
	unlink(out);
	if (img == NULL)
		RErrorCode = RERR_BADFORMAT;
	return img;
}
