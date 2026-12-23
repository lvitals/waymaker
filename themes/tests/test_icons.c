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
	/*
	 * What the session and the panels of libwings ask by name, found in the
	 * Waymaker icons under a theme without them: by the exact name, before a
	 * shorter one ("list-remove-user" a person, not the bare minus of "list-remove")
	 */
	{
		static const char *const asked[] = { "system-log-out", "system-shutdown", "system-suspend",
						     "system-hibernate", "system-reboot", "document-revert",
						     "list-remove-user", "image-remove", "wdm-avatar-unknown",
						     "network-wireless-forget", "network-vpn-remove", "network-wireless-encrypted", "network-vpn", "document-error",
						     "view-reveal-symbolic", "wmshot-crop-symbolic" };

		WMSetIconThemeName("hicolor");
		for (i = 0; i < (int)(sizeof(asked) / sizeof(asked[0])); i++) {
			char *file = WMFindIconFile(asked[i], 48, 1);
			const char *base = file ? strrchr(file, '/') : NULL;

			if (base == NULL || strncmp(base + 1, asked[i], strlen(asked[i])) != 0 ||
			    strcmp(base + 1 + strlen(asked[i]), ".svg") != 0) {
				fprintf(stderr, "%s: found as %s\n", asked[i], file ? file : "nothing");
				bad++;
			}
			wfree(file);
		}
	}
	printf("themes/tests/test_icons.c: %d icons, %d not drawn or not found\n", total, bad);
	return bad || total < 1000;
}
