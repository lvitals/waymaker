/*
 * mkcursors.c -- the cursors of Waymaker written as an Xcursor theme
 *
 *   mkcursors [-dark] DIR      DIR/<name> for each cursor, at 24, 32, 48, 64
 *                              and 96 pixels (the sizes WPrefs offers), the
 *                              other names linked to them; -dark: the cursors
 *                              of the dark themes (a dark body, a light edge)
 *   mkcursors [-dark] -png DIR each cursor at 48 pixels as DIR/<name>.png, to
 *                              look at
 *
 * The drawings are libwings' (cursors.c); the themes Makefile runs this
 * into share/icons/Waymaker/cursors and share/icons/Waymaker-Dark/cursors.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WCursors.h>

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
	static const int sizes[] = { 24, 32, 48, 64, 96 };
	int dark = argc > 1 && strcmp(argv[1], "-dark") == 0;

	argc -= dark;
	argv += dark;
	if (argc == 3 && strcmp(argv[1], "-png") == 0) {
		int i, bad = 0;

		for (i = 0; i < WMCursorCount(); i++) {
			char path[4096];
			RImage *img = WMRenderCursor(WMCursorName(i), 48, 0, dark, NULL, NULL);

			snprintf(path, sizeof(path), "%s/%s.png", argv[2], WMCursorName(i));
			if (img == NULL || !RSaveImage(img, path, "PNG"))
				bad++;
			if (img)
				RReleaseImage(img);
		}
		return bad != 0;
	}
	if (argc != 2) {
		fprintf(stderr, "usage: mkcursors [-dark] DIR | mkcursors [-dark] -png DIR\n");
		return 2;
	}
	if (!WMWriteCursorTheme(argv[1], sizes, (int)(sizeof(sizes) / sizeof(sizes[0])), dark)) {
		fprintf(stderr, "mkcursors: %s not written\n", argv[1]);
		return 1;
	}
	return 0;
}
