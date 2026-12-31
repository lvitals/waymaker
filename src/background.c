/*
 * background.c -- the workspace background (Window Maker's WorkspaceBack)
 *
 * As Window Maker writes it in its domain:
 *   (solid, "rgb:50/50/75")             a color (#rrggbb and names too)
 *   (hgradient, from, to)               horizontal, vgradient vertical,
 *   (dgradient, from, to)               dgradient diagonal (and the others
 *                                       of texture.c in libwings)
 *   (fpixmap, "/file.jpg", color)       an image filling the output, cut
 *                                       around what stands out in it,
 *   (spixmap, "/file.png", color)       scaled to it (Stretch),
 *   (cpixmap, "/file.png", color)       centered on the color,
 *   (tpixmap, "/file.png", color)       tiled, or
 *   (mpixmap, "/file.png", color)       as large as it fits (Fit)
 * The color under everything is the rectangle the scene always had, set at
 * once; a gradient or an image is a buffer over it, one per output, made
 * by a child process (a JPEG of 20 megapixels takes seconds to read): the
 * old one stays until the new one is there, then the new one fades in over
 * it. What is made is kept in the cache (~/.cache/waymaker/back-*.pam),
 * named by the texture, the file's date and the size: the next time
 * (the next login) it is read at once, no child, and the monitors come on
 * with it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>

#include <WINGs/WINGs.h>
#include <wraster.h>

#define MAX_BACKS 8
#define FADE_MS 400	/* a new background fades in over the old one */
#define FADE_FRAME_MS 16
#define CACHE_PREFIX "back-"

static struct {
	struct wm_server *server;
	struct wlr_scene_buffer *nodes[MAX_BACKS];	/* what is shown (fading in) */
	char shownFiles[MAX_BACKS][1024];	/* made of these, at these places */
	struct wlr_box shownBoxes[MAX_BACKS];
	int count;
	struct wlr_scene_buffer *old[MAX_BACKS];	/* what was, fading out under them */
	int oldCount;
	struct wl_event_source *fadeTimer;
	struct timespec fadeStart;
	bool shown;	/* a picture was shown once: the next ones fade in */
	bool pictures;	/* the texture has pictures (not a color alone) */
	char *key;	/* what is shown (or being made): the texture and the outputs */
	pid_t child;	/* making the pictures */
	struct wl_event_source *source;	/* its pipe */
	bool pending;	/* asked again meanwhile */
	struct wlr_box jobBoxes[MAX_BACKS];
	char jobFiles[MAX_BACKS][1024];	/* in the cache */
	int jobCount;
} back;

static const char *item(WMPropList *array, int i)
{
	WMPropList *v = i < WMGetPropListItemCount(array) ? WMGetFromPLArray(array, i) : NULL;

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
}

static RColor color_of(const char *spec, int r, int g, int b)
{
	RColor c = { (unsigned char)r, (unsigned char)g, (unsigned char)b, 255 };

	if (spec && !RParseColor(spec, &c)) {
		c.red = (unsigned char)r;
		c.green = (unsigned char)g;
		c.blue = (unsigned char)b;
	}
	c.alpha = 255;
	return c;
}

/* an RImage as premultiplied ARGB for the scene, written into the buffer itself */
static struct wlr_buffer *buffer_of(RImage *img)
{
	int x, y, bpp = img->format == RRGBAFormat ? 4 : 3;
	struct wlr_buffer *buffer;
	uint32_t *pixels;
	size_t stride;

	buffer = frame_buffer_new((int)img->width, (int)img->height, &pixels, &stride);
	if (buffer == NULL)
		return NULL;
	for (y = 0; y < img->height; y++) {
		const unsigned char *p = img->data + (size_t)y * img->width * bpp;
		uint32_t *row = (uint32_t *)((unsigned char *)pixels + (size_t)y * stride);

		for (x = 0; x < img->width; x++, p += bpp) {
			unsigned a = bpp == 4 ? p[3] : 255u;

			row[x] = (uint32_t)a << 24 | (uint32_t)(p[0] * a / 255) << 16 | (uint32_t)(p[1] * a / 255) << 8 |
				 (uint32_t)(p[2] * a / 255);
		}
	}
	return buffer;
}

static void cache_dir(char *dir, size_t size)
{
	const char *cache = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");

	if (cache && *cache)
		snprintf(dir, size, "%s/waymaker", cache);
	else
		snprintf(dir, size, "%s/.cache/waymaker", home ? home : "/tmp");
}

static uint64_t fnv(uint64_t h, const void *data, size_t n)
{
	const unsigned char *p = data;

	while (n--)
		h = (h ^ *p++) * 0x100000001b3ULL;
	return h;
}

/*
 * The picture of the texture at a size, in the cache: named by the
 * texture, the date and the size of its file (another picture under the
 * same name is another one), and the size asked
 */
static void cache_file(WMPropList *def, int w, int h, char *out, size_t size)
{
	char dir[900], *desc = WMGetPropListDescription(def, False);
	/* the 2: a filled picture is cut around its subject now, not at its middle */
	uint64_t hash = fnv(0xcbf29ce484222325ULL ^ 2, desc, strlen(desc));
	const char *file = WMIsPLArray(def) ? item(def, 1) : NULL;
	struct stat st;

	wfree(desc);
	if (file && *file == '/' && stat(file, &st) == 0) {
		hash = fnv(hash, &st.st_mtime, sizeof(st.st_mtime));
		hash = fnv(hash, &st.st_size, sizeof(st.st_size));
	}
	cache_dir(dir, sizeof(dir));
	snprintf(out, size, "%s/" CACHE_PREFIX "%016llx-%dx%d.pam", dir, (unsigned long long)hash, w, h);
}

/* in the child: each picture not in the cache yet made into it (one for the outputs of one size) */
static void render_job(WMPropList *def)
{
	char dir[900], *s;
	int i;

	cache_dir(dir, sizeof(dir));
	for (s = dir + 1; *s; s++)
		if (*s == '/') {
			*s = 0;
			mkdir(dir, 0700);
			*s = '/';
		}
	mkdir(dir, 0700);
	for (i = 0; i < back.jobCount; i++) {
		RImage *img;
		char tmp[1100];

		if (access(back.jobFiles[i], R_OK) == 0)
			continue;
		img = WMRenderTexture(def, (unsigned)back.jobBoxes[i].width, (unsigned)back.jobBoxes[i].height);
		snprintf(tmp, sizeof(tmp), "%s.%ld.part", back.jobFiles[i], (long)getpid());
		if (img && RSaveImage(img, tmp, "PAM"))
			rename(tmp, back.jobFiles[i]);
		else
			unlink(tmp);
		if (img)
			RReleaseImage(img);
	}
	/*
	 * The cache keeps this background, at the sizes of the monitors not
	 * here now too (unplugged, back tomorrow); nothing of the ones before
	 */
	{
		const char *name = strrchr(back.jobFiles[0], '/') + 1;
		size_t texture = strlen(CACHE_PREFIX) + 16;	/* the prefix and the hash (cache_file) */
		DIR *d = opendir(dir);
		struct dirent *e;

		while (d && (e = readdir(d)) != NULL) {
			char path[1200];
			if (strncmp(e->d_name, CACHE_PREFIX, strlen(CACHE_PREFIX)) != 0)
				continue;
			snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
			if (strncmp(e->d_name, name, texture) != 0 && strstr(e->d_name, ".part") == NULL)
				unlink(path);
		}
		if (d)
			closedir(d);
	}
}

/* --- the fade: the new pictures over the old ones, from transparent to opaque --- */

static void drop_old(void)
{
	int i;

	for (i = 0; i < back.oldCount; i++)
		wlr_scene_node_destroy(&back.old[i]->node);
	back.oldCount = 0;
}

static void fade_end(void)
{
	int i;

	if (back.fadeTimer) {
		wl_event_source_remove(back.fadeTimer);
		back.fadeTimer = NULL;
	}
	drop_old();
	for (i = 0; i < back.count; i++)
		wlr_scene_buffer_set_opacity(back.nodes[i], 1);
}

static int fade_step(void *data)
{
	struct timespec now;
	double t;
	float in;
	int i;

	(void)data;
	clock_gettime(CLOCK_MONOTONIC, &now);
	t = ((now.tv_sec - back.fadeStart.tv_sec) * 1000.0 + (now.tv_nsec - back.fadeStart.tv_nsec) / 1e6) / FADE_MS;
	if (t >= 1) {
		fade_end();
		return 0;
	}
	t = t * t * (3 - 2 * t);	/* slow at both ends */
	in = (float)t;
	for (i = 0; i < back.count; i++)
		wlr_scene_buffer_set_opacity(back.nodes[i], in);
	/* the old ones under new ones stay whole (a cross-fade); alone (a color now) they fade out */
	for (i = 0; i < back.oldCount; i++)
		wlr_scene_buffer_set_opacity(back.old[i], back.count > 0 ? 1 : 1 - in);
	wl_event_source_timer_update(back.fadeTimer, FADE_FRAME_MS);
	return 0;
}

/* a monitor on: somebody sees the change (at the start they wait for their background) */
static bool seen(void)
{
	struct wm_output *output;

	wl_list_for_each(output, &back.server->outputs, link)
		if (!output->unset && output->wlr_output->enabled)
			return true;
	return false;
}

/*
 * What was shown fades out under what comes (nothing: the color); at once
 * the first time, without animations, or with no monitor on yet: their
 * first frame has the whole picture, not the start of a fade
 */
static void fade_in(void)
{
	if (!back.shown || !seen() || defaults_bool("DisableAnimations", false) || (back.count == 0 && back.oldCount == 0)) {
		fade_end();
		return;
	}
	if (back.fadeTimer == NULL)
		back.fadeTimer = wl_event_loop_add_timer(wl_display_get_event_loop(back.server->display), fade_step, NULL);
	if (back.fadeTimer == NULL) {
		fade_end();
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &back.fadeStart);
	fade_step(NULL);
}

/* the shown ones become the old ones (a fade still running ends first) */
static void retire_shown(void)
{
	int i;

	fade_end();
	for (i = 0; i < back.count; i++)
		back.old[i] = back.nodes[i];
	back.oldCount = back.count;
	back.count = 0;
}

/* the pictures made: over the color, fading in over the old ones */
static void job_done(void)
{
	int i;

	/* the same files at the same places: nothing to change */
	if (back.count == back.jobCount && back.count > 0) {
		bool same = true;

		for (i = 0; i < back.count && same; i++)
			same = strcmp(back.shownFiles[i], back.jobFiles[i]) == 0 &&
			       back.shownBoxes[i].x == back.jobBoxes[i].x && back.shownBoxes[i].y == back.jobBoxes[i].y;
		if (same)
			return;
	}
	retire_shown();
	for (i = 0; i < back.jobCount && back.count < MAX_BACKS; i++) {
		RImage *img = RLoadImage(back.jobFiles[i], 0);
		struct wlr_buffer *buffer;
		struct wlr_scene_buffer *node;

		if (img == NULL)
			continue;
		buffer = buffer_of(img);
		RReleaseImage(img);
		if (buffer == NULL)
			continue;
		node = wlr_scene_buffer_create(back.server->backdrop, buffer);
		wlr_buffer_drop(buffer);
		if (node == NULL)
			continue;
		wlr_scene_node_set_position(&node->node, back.jobBoxes[i].x, back.jobBoxes[i].y);
		snprintf(back.shownFiles[back.count], sizeof(back.shownFiles[0]), "%s", back.jobFiles[i]);
		back.shownBoxes[back.count] = back.jobBoxes[i];
		back.nodes[back.count++] = node;
	}
	fade_in();
	if (back.count > 0)
		back.shown = true;
}

static void start_job(void);

static int job_pipe(int fd, uint32_t mask, void *data)
{
	char c;

	(void)mask;
	(void)data;
	if (read(fd, &c, 1) > 0)
		return 0;	/* (it writes nothing: the end of the pipe tells) */
	wl_event_source_remove(back.source);
	back.source = NULL;
	close(fd);
	waitpid(back.child, NULL, 0);
	back.child = 0;
	/* a color alone asked meanwhile: these are not wanted any more */
	if (!back.pictures) {
		back.pending = false;
		output_background_ready(back.server);
		return 0;
	}
	/* shown even when it changed meanwhile (the monitors turned on): better than the color alone */
	job_done();
	if (back.pending) {
		back.pending = false;
		start_job();	/* then the one for what it is now */
		if (back.child == 0)
			output_background_ready(back.server);
		return 0;
	}
	output_background_ready(back.server);
	return 0;
}

bool background_ready(void)
{
	return back.child == 0 && !back.pending;
}

static void start_job(void)
{
	WMPropList *def = defaults_get("WorkspaceBack");
	struct wm_output *output;
	int fds[2], i;
	bool cached = true;
	pid_t pid;

	back.jobCount = 0;
	output_plan(back.server);
	wl_list_for_each(output, &back.server->outputs, link) {
		struct wlr_box box;

		/*
		 * Not on yet (at the start, or our terminal not shown yet): the
		 * picture made where and as large as it will be, there when the
		 * monitor turns on rather than a second after
		 */
		if (output->unset)
			box = output->planned;
		else
			wlr_output_layout_get_box(back.server->output_layout, output->wlr_output, &box);
		if (box.width > 0 && box.height > 0 && back.jobCount < MAX_BACKS)
			back.jobBoxes[back.jobCount++] = box;
	}
	if (def == NULL || back.jobCount == 0)
		return;
	for (i = 0; i < back.jobCount; i++) {
		cache_file(def, back.jobBoxes[i].width, back.jobBoxes[i].height, back.jobFiles[i], sizeof(back.jobFiles[i]));
		cached = cached && access(back.jobFiles[i], R_OK) == 0;
	}
	/* made before (the last login, the same picture): read now, a few milliseconds */
	if (cached) {
		job_done();
		return;
	}
	if (pipe(fds) < 0)
		return;
	pid = fork();
	if (pid == 0) {
		/* reading a JPEG of 20 megapixels takes seconds: not on the screen's time */
		close(fds[0]);
		render_job(def);
		_exit(0);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return;
	}
	back.child = pid;
	back.source = wl_event_loop_add_fd(wl_display_get_event_loop(back.server->display), fds[0],
					   WL_EVENT_READABLE | WL_EVENT_HANGUP, job_pipe, NULL);
}

/* WorkspaceBack read again: the color under all at once, the picture when it is made */
void background_apply(struct wm_server *server)
{
	WMPropList *def = defaults_get("WorkspaceBack");
	const char *type = def && WMIsPLArray(def) ? item(def, 0) : NULL;
	RColor under = { 0x50, 0x50, 0x75, 255 };
	struct wm_output *output;
	char *desc = def ? WMGetPropListDescription(def, False) : NULL, key[4096];
	size_t len;

	back.server = server;
	/* nothing to do when neither it nor the outputs changed (any key saved brings us here) */
	snprintf(key, sizeof(key), "%s", desc ? desc : "");
	wl_list_for_each(output, &server->outputs, link) {
		struct wlr_box box;

		if (output->unset)
			box = output->planned;
		else
			wlr_output_layout_get_box(server->output_layout, output->wlr_output, &box);
		len = strlen(key);
		snprintf(key + len, sizeof(key) - len, " %d,%d,%d,%d", box.x, box.y, box.width, box.height);
	}
	if (desc)
		wfree(desc);
	if (back.key && strcmp(back.key, key) == 0)
		return;
	free(back.key);
	back.key = strdup(key);

	if (type && (strcasecmp(type, "solid") == 0 || strcasecmp(type + 1, "pixmap") == 0))
		under = color_of(item(def, strcasecmp(type, "solid") == 0 ? 1 : 2), 0x50, 0x50, 0x75);
	else if (def && WMIsPLString(def))
		under = color_of(WMGetFromPLString(def), 0x50, 0x50, 0x75);
	{
		const float c[4] = { under.red / 255.0f, under.green / 255.0f, under.blue / 255.0f, 1.0f };

		wlr_scene_rect_set_color(server->background, c);
	}
	back.pictures = !(type == NULL || strcasecmp(type, "solid") == 0);
	if (!back.pictures) {
		/* a color alone: the pictures fade out over it */
		retire_shown();
		fade_in();
		if (back.child)
			back.pending = false;
		return;
	}
	if (back.child) {
		back.pending = true;	/* one at a time: the last one asked follows */
		return;
	}
	start_job();
}
