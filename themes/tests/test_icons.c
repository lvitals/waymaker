/*
 * test_icons.c -- every icon of the collection found by its name and drawn
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WINGs.h>
#include <WINGs/WDesktop.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	static const char *const themes[] = { "Waymaker", "Waymaker-Dark" };
	char cwd[2048], path[4096];
	int t, i, bad = 0, total = 0;

	if (argc < 2 || getcwd(cwd, sizeof(cwd)) == NULL)
		return 1;
	snprintf(path, sizeof(path), "%s/%s", cwd, argv[1]);
	setenv("XDG_DATA_DIRS", path, 1);
	setenv("XDG_DATA_HOME", "/nonexistent", 1);
	setenv("HOME", "/nonexistent", 1);
	for (t = 0; t < 2; t++) {
		WMArray *names;

		WMSetIconThemeName(themes[t]);
		names = WMListIconNames(NULL);
		for (i = 0; i < WMGetArrayItemCount(names); i++) {
			const char *name = WMGetFromArray(names, i);
			char *file = WMFindExactIconFile(name, 24, 1);
			RIconColors colors;
			RImage *img;
			int k, ink = 0;

			if (file && strncmp(file, path, strlen(path)) != 0) {
				wfree(file);
				continue;	/* of /usr/share/pixmaps */
			}
			memset(&colors, 0, sizeof(colors));
			colors.text.alpha = colors.background.alpha = colors.accent.alpha = 255;
			img = file ? RLoadIconAtSize(file, 24, 24, &colors) : NULL;
			for (k = 0; img && k < img->width * img->height; k++)
				ink += img->format != RRGBAFormat || img->data[k * 4 + 3] > 64;
			if (ink < 8) {
				fprintf(stderr, "%s: %s not drawn\n", themes[t], name);
				bad++;
			}
			if (img)
				RReleaseImage(img);
			wfree(file);
			total++;
		}
		WMFreeArray(names);
	}
	printf("themes/tests/test_icons.c: %d icons, %d not drawn\n", total, bad);
	return bad || total < 1000;
}
