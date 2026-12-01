/*
  * capture.c -- the pixels of the monitors (wlr-screencopy), as grim takes them
 *
 * A Wayland connection of its own (libwings' wire, no libwayland): the
 * monitors (wl_output, and xdg-output for where they are in the layout),
 * then one zwlr_screencopy_frame_v1 per monitor the box touches, copied
 * into wl_shm buffers: only the part of the box when it is a part of one
 * monitor (capture_output_region, a small area of a large screen). Each
 * one is turned by its monitor's transform, brought to the scale of the
 * sharpest of them and laid where it is in the layout; the box is cut
 * out of that.
 *
 * A compositor that offers no shm format wmshot reads gets a dmabuf of
 * plain memory instead (Linux: /dev/udmabuf over a memfd, linear, read
 * back by mmap; zwp_linux_dmabuf_v1), no GPU library needed;
 * WMSHOT_BUFFER=dmabuf takes it even when shm would do (the tests).
 *
 * Without wlr-screencopy (or WMSHOT_CAPTURE=ext), the same through
 * ext-image-copy-capture-v1 from ext-output-image-capture-source-v1. And a
 * window alone, covered or on another workspace, through
 * ext-foreign-toplevel-image-capture-source-v1: its handle found in
 * ext-foreign-toplevel-list-v1 by the identifier Waymaker gives it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _GNU_SOURCE
#include <WINGs/WCapture.h>

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <WINGs/WUtil.h>
#include "wlwire.h"

#ifdef __linux__
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#include <sys/ioctl.h>
#define HAVE_UDMABUF 1
#endif

/* DRM's fourcc of the two formats wl_shm numbers apart (0 and 1); the others are the same */
#define DRM_ARGB8888 0x34325241u
#define DRM_XRGB8888 0x34325258u
#define MOD_LINEAR 0ull
#define MOD_INVALID 0x00ffffffffffffffull
#define MAX_MODIFIERS 256

/* the wl_shm formats read (the 8-bit ones every compositor offers, and 10-bit monitors) */
#define FMT_ARGB8888 0u
#define FMT_XRGB8888 1u
#define FMT_ABGR8888 0x34324241u
#define FMT_XBGR8888 0x34324258u
#define FMT_ARGB2101010 0x30335241u
#define FMT_XRGB2101010 0x30335258u
#define FMT_ABGR2101010 0x30334241u
#define FMT_XBGR2101010 0x30334258u

#define FLAG_Y_INVERT 1u

typedef struct Output {
	ShotOutput o;
	uint32_t global, id, xdg;
	int haveLogical;
} Output;

#define MAX_TOPLEVELS 256

typedef struct Toplevel {
	uint32_t id;
	char identifier[64];
} Toplevel;

static struct {
	WLConnection *conn;
	uint32_t registry, shm, screencopy, xdgManager;
	unsigned screencopyVersion;
	uint32_t copyManager, outputSources, toplevelSources, toplevelList;	/* ext-image-copy-capture */
	uint32_t dmabuf;	/* zwp_linux_dmabuf_v1 (version 3: its formats and modifiers as events) */
	struct {
		uint32_t format;
		uint64_t modifier;
	} modifiers[MAX_MODIFIERS];
	int nmodifiers;
	Output outputs[SHOT_MAX_OUTPUTS];
	int count;
	Toplevel toplevels[MAX_TOPLEVELS];
	int ntoplevels;
} sc;

/* --- the monitors ----------------------------------------------------------- */

static Output *outputById(uint32_t id)
{
	int i;

	for (i = 0; i < sc.count; i++)
		if (sc.outputs[i].id == id || sc.outputs[i].xdg == id)
			return &sc.outputs[i];
	return NULL;
}

static void copyText(char *dst, size_t size, const char *src)
{
	snprintf(dst, size, "%s", src ? src : "");
}

static void outputHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	Output *out = outputById(id);

	(void)data;
	if (out == NULL)
		return;
	switch (opcode) {
	case 0:	/* geometry(x, y, mm w, mm h, subpixel, make, model, transform) */
		out->o.logical.x = wl_arg_int(args);
		out->o.logical.y = wl_arg_int(args);
		(void)wl_arg_int(args);
		(void)wl_arg_int(args);
		(void)wl_arg_int(args);
		(void)wl_arg_string(args);
		(void)wl_arg_string(args);
		out->o.transform = wl_arg_int(args) & 7;
		break;
	case 1:	/* mode(flags, w, h, refresh) */
		if (wl_arg_uint(args) & 1) {	/* the current one */
			out->o.width = wl_arg_int(args);
			out->o.height = wl_arg_int(args);
		}
		break;
	case 3:	/* scale */
		out->o.scale = wl_arg_int(args);
		break;
	case 4:	/* name */
		copyText(out->o.name, sizeof(out->o.name), wl_arg_string(args));
		break;
	case 5:	/* description */
		copyText(out->o.description, sizeof(out->o.description), wl_arg_string(args));
		break;
	}
}

static void xdgOutputHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	Output *out = outputById(id);

	(void)data;
	if (out == NULL)
		return;
	switch (opcode) {
	case 0:	/* logical_position */
		out->o.logical.x = wl_arg_int(args);
		out->o.logical.y = wl_arg_int(args);
		out->haveLogical |= 1;
		break;
	case 1:	/* logical_size */
		out->o.logical.width = wl_arg_int(args);
		out->o.logical.height = wl_arg_int(args);
		out->haveLogical |= 2;
		break;
	case 3:	/* name */
		if (out->o.name[0] == 0)
			copyText(out->o.name, sizeof(out->o.name), wl_arg_string(args));
		break;
	case 4:	/* description */
		if (out->o.description[0] == 0)
			copyText(out->o.description, sizeof(out->o.description), wl_arg_string(args));
		break;
	}
}

/* --- the windows (ext-foreign-toplevel-list) -------------------------------- */

static void toplevelHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	Toplevel *t = NULL;
	int i;

	(void)data;
	for (i = 0; i < sc.ntoplevels; i++)
		if (sc.toplevels[i].id == id)
			t = &sc.toplevels[i];
	if (t == NULL)
		return;
	if (opcode == 4)	/* identifier */
		copyText(t->identifier, sizeof(t->identifier), wl_arg_string(args));
	else if (opcode == 0)	/* closed */
		t->identifier[0] = 0;
}

static void toplevelListHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	uint32_t handle;

	(void)data;
	(void)id;
	if (opcode != 0 || sc.ntoplevels >= MAX_TOPLEVELS)	/* toplevel(new_id) */
		return;
	handle = wl_arg_uint(args);
	sc.toplevels[sc.ntoplevels].id = handle;
	sc.toplevels[sc.ntoplevels].identifier[0] = 0;
	sc.ntoplevels++;
	wl_conn_set_handler(sc.conn, handle, toplevelHandler, NULL);
}

/* zwp_linux_dmabuf_v1 version 3: the formats and the modifiers the compositor imports */
static void dmabufHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	(void)data;
	(void)id;
	if (opcode == 1 && sc.nmodifiers < MAX_MODIFIERS) {	/* modifier(format, hi, lo) */
		uint32_t format = wl_arg_uint(args), hi = wl_arg_uint(args), lo = wl_arg_uint(args);

		sc.modifiers[sc.nmodifiers].format = format;
		sc.modifiers[sc.nmodifiers].modifier = (uint64_t)hi << 32 | lo;
		sc.nmodifiers++;
	}
}

static uint32_t bind(uint32_t name, const char *iface, uint32_t version, WLEventHandler *handler)
{
	uint32_t id = wl_conn_new_id(sc.conn, handler, NULL);

	wl_conn_send(sc.conn, sc.registry, 0, "usun", name, iface, version, id);
	return id;
}

static void registryHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	uint32_t name, version;
	const char *iface;

	(void)data;
	(void)id;
	if (opcode != 0)
		return;
	name = wl_arg_uint(args);
	iface = wl_arg_string(args);
	version = wl_arg_uint(args);
	if (iface == NULL)
		return;
#define MINV(a, b) ((a) < (b) ? (a) : (b))
	if (strcmp(iface, "wl_shm") == 0) {
		sc.shm = bind(name, iface, 1, NULL);
	} else if (strcmp(iface, "zwlr_screencopy_manager_v1") == 0) {
		sc.screencopyVersion = MINV(version, 3);
		sc.screencopy = bind(name, iface, sc.screencopyVersion, NULL);
	} else if (strcmp(iface, "zwp_linux_dmabuf_v1") == 0 && version >= 3) {
		sc.dmabuf = bind(name, iface, 3, dmabufHandler);
	} else if (strcmp(iface, "ext_image_copy_capture_manager_v1") == 0) {
		sc.copyManager = bind(name, iface, 1, NULL);
	} else if (strcmp(iface, "ext_output_image_capture_source_manager_v1") == 0) {
		sc.outputSources = bind(name, iface, 1, NULL);
	} else if (strcmp(iface, "ext_foreign_toplevel_image_capture_source_manager_v1") == 0) {
		sc.toplevelSources = bind(name, iface, 1, NULL);
	} else if (strcmp(iface, "ext_foreign_toplevel_list_v1") == 0) {
		sc.toplevelList = bind(name, iface, 1, toplevelListHandler);
	} else if (strcmp(iface, "zxdg_output_manager_v1") == 0) {
		sc.xdgManager = bind(name, iface, MINV(version, 3), NULL);
	} else if (strcmp(iface, "wl_output") == 0 && sc.count < SHOT_MAX_OUTPUTS) {
		Output *out = &sc.outputs[sc.count++];

		memset(out, 0, sizeof(*out));
		out->o.scale = 1;
		out->global = name;
		out->id = bind(name, iface, MINV(version, 4), outputHandler);
	}
}

static int compareOutputs(const void *a, const void *b)
{
	const Output *x = a, *y = b;

	if (x->o.logical.y != y->o.logical.y)
		return x->o.logical.y - y->o.logical.y;
	return x->o.logical.x - y->o.logical.x;
}

/* ext-image-copy-capture for the monitors: without wlr-screencopy, or asked (WMSHOT_CAPTURE=ext) */
static int useExt(void)
{
	const char *asked = getenv("WMSHOT_CAPTURE");

	if ((sc.shm == 0 && sc.dmabuf == 0) || sc.copyManager == 0 || sc.outputSources == 0)
		return 0;
	return sc.screencopy == 0 || (asked && strcmp(asked, "ext") == 0);
}

int shot_connect(const char **error)
{
	int i;

	if (sc.conn || (sc.count > 0 && getenv("WMSHOT_TEST_OUTPUTS")))
		return 1;
	/* the tests: monitors made up, "NAME:X,Y,WxH;..." (the panel drawn without a compositor) */
	if (getenv("WMSHOT_TEST_OUTPUTS")) {
		const char *t = getenv("WMSHOT_TEST_OUTPUTS");

		while (*t && sc.count < SHOT_MAX_OUTPUTS) {
			ShotOutput *o = &sc.outputs[sc.count].o;
			int n = 0;

			memset(&sc.outputs[sc.count], 0, sizeof(sc.outputs[sc.count]));
			if (sscanf(t, "%63[^:]:%d,%d,%dx%d%n", o->name, &o->logical.x, &o->logical.y, &o->logical.width,
				   &o->logical.height, &n) != 5 || n == 0)
				break;
			o->width = o->logical.width;
			o->height = o->logical.height;
			o->scale = 1;
			sc.count++;
			t += n;
			if (*t == ';')
				t++;
		}
		if (sc.count > 0)
			return 1;
	}
	sc.conn = wl_conn_open(NULL);
	if (sc.conn == NULL) {
		*error = N_("no Wayland compositor to capture (WAYLAND_DISPLAY)");
		return 0;
	}
	sc.registry = wl_conn_new_id(sc.conn, registryHandler, NULL);
	wl_conn_send(sc.conn, 1, 1, "n", sc.registry);	/* wl_display.get_registry */
	if (wl_conn_roundtrip(sc.conn) < 0 || wl_conn_roundtrip(sc.conn) < 0) {
		*error = N_("the compositor closed the connection");
		shot_disconnect();
		return 0;
	}
	if (useExt() ? sc.copyManager == 0 || sc.outputSources == 0 : sc.screencopy == 0 || (sc.shm == 0 && sc.dmabuf == 0)) {
		*error = N_("the compositor does not let programs capture the screen (wlr-screencopy, "
			 "ext-image-copy-capture)");
		shot_disconnect();
		return 0;
	}
	if (sc.count == 0) {
		*error = N_("no monitor");
		shot_disconnect();
		return 0;
	}
	if (sc.xdgManager) {
		for (i = 0; i < sc.count; i++) {
			sc.outputs[i].xdg = wl_conn_new_id(sc.conn, xdgOutputHandler, NULL);
			wl_conn_send(sc.conn, sc.xdgManager, 1, "no", sc.outputs[i].xdg, sc.outputs[i].id);
		}
		wl_conn_roundtrip(sc.conn);
	}
	/* without xdg-output: guessed from the mode, the scale and the transform, as grim does */
	for (i = 0; i < sc.count; i++) {
		ShotOutput *o = &sc.outputs[i].o;

		if (sc.outputs[i].haveLogical == 3)
			continue;
		if (o->scale < 1)
			o->scale = 1;
		o->logical.width = o->width / o->scale;
		o->logical.height = o->height / o->scale;
		if (o->transform & 1) {
			int t = o->logical.width;

			o->logical.width = o->logical.height;
			o->logical.height = t;
		}
	}
	qsort(sc.outputs, (size_t)sc.count, sizeof(sc.outputs[0]), compareOutputs);
	return 1;
}

void shot_disconnect(void)
{
	if (sc.conn)
		wl_conn_close(sc.conn);
	memset(&sc, 0, sizeof(sc));
}

int shot_output_count(void)
{
	return sc.count;
}

const ShotOutput *shot_output(int i)
{
	return i >= 0 && i < sc.count ? &sc.outputs[i].o : NULL;
}

int shot_find_output(const char *name)
{
	int i;

	for (i = 0; name && i < sc.count; i++)
		if (strcmp(sc.outputs[i].o.name, name) == 0)
			return i;
	return -1;
}

ShotBox shot_layout_box(void)
{
	ShotBox b = { 0, 0, 0, 0 };
	int i, x1 = 0, y1 = 0;

	for (i = 0; i < sc.count; i++) {
		const ShotBox *l = &sc.outputs[i].o.logical;

		if (i == 0 || l->x < b.x)
			b.x = l->x;
		if (i == 0 || l->y < b.y)
			b.y = l->y;
		if (i == 0 || l->x + l->width > x1)
			x1 = l->x + l->width;
		if (i == 0 || l->y + l->height > y1)
			y1 = l->y + l->height;
	}
	b.width = x1 - b.x;
	b.height = y1 - b.y;
	return b;
}

int shot_box_intersect(ShotBox a, ShotBox b, ShotBox *out)
{
	int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
	int x1 = a.x + a.width < b.x + b.width ? a.x + a.width : b.x + b.width;
	int y1 = a.y + a.height < b.y + b.height ? a.y + a.height : b.y + b.height;

	if (x1 <= x0 || y1 <= y0)
		return 0;
	out->x = x0;
	out->y = y0;
	out->width = x1 - x0;
	out->height = y1 - y0;
	return 1;
}

int shot_parse_geometry(const char *text, ShotBox *box)
{
	int x, y, w, h;
	char end;

	if (text == NULL || sscanf(text, "%d,%d %dx%d%c", &x, &y, &w, &h, &end) != 4 || w <= 0 || h <= 0)
		return 0;
	box->x = x;
	box->y = y;
	box->width = w;
	box->height = h;
	return 1;
}

/* --- the pixels ------------------------------------------------------------- */

static int readPixel(const unsigned char *p, unsigned format, unsigned char rgba[4])
{
	uint32_t v = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;

	switch (format) {
	case FMT_ARGB8888:
	case FMT_XRGB8888:
		rgba[0] = (unsigned char)(v >> 16);
		rgba[1] = (unsigned char)(v >> 8);
		rgba[2] = (unsigned char)v;
		rgba[3] = format == FMT_ARGB8888 ? (unsigned char)(v >> 24) : 255;
		return 1;
	case FMT_ABGR8888:
	case FMT_XBGR8888:
		rgba[0] = (unsigned char)v;
		rgba[1] = (unsigned char)(v >> 8);
		rgba[2] = (unsigned char)(v >> 16);
		rgba[3] = format == FMT_ABGR8888 ? (unsigned char)(v >> 24) : 255;
		return 1;
	case FMT_ARGB2101010:
	case FMT_XRGB2101010:
		rgba[0] = (unsigned char)((v >> 22) & 0xff);
		rgba[1] = (unsigned char)((v >> 12) & 0xff);
		rgba[2] = (unsigned char)((v >> 2) & 0xff);
		rgba[3] = format == FMT_ARGB2101010 ? (unsigned char)((v >> 30) * 85) : 255;
		return 1;
	case FMT_ABGR2101010:
	case FMT_XBGR2101010:
		rgba[0] = (unsigned char)((v >> 2) & 0xff);
		rgba[1] = (unsigned char)((v >> 12) & 0xff);
		rgba[2] = (unsigned char)((v >> 22) & 0xff);
		rgba[3] = format == FMT_ABGR2101010 ? (unsigned char)((v >> 30) * 85) : 255;
		return 1;
	}
	return 0;
}

static int formatKnown(unsigned format)
{
	unsigned char px[4] = { 0 }, rgba[4];

	return readPixel(px, format, rgba);
}

/*
 * As grim's render.c: a pixel of the buffer, from its middle, is turned
 * upside down when the compositor says so, rotated by the transform, then
 * mirrored when the transform mirrors; the image upright is the size of the
 * buffer, with width and height swapped for 90 and 270.
 */
RImage *shot_orient(const unsigned char *data, int width, int height, int stride, unsigned format, int transform,
		    int y_invert)
{
	static const int cosines[4] = { 1, 0, -1, 0 }, sines[4] = { 0, 1, 0, -1 };
	int quarter = transform & 3, c = cosines[quarter], s = sines[quarter];
	int fx = (transform & 4) ? -1 : 1, fy = y_invert ? -1 : 1;
	int ow = (quarter & 1) ? height : width, oh = (quarter & 1) ? width : height;
	RImage *img;
	int bx, by;

	if (!formatKnown(format) || width <= 0 || height <= 0)
		return NULL;
	img = RCreateImage((unsigned)ow, (unsigned)oh, 1);
	if (img == NULL)
		return NULL;
	for (by = 0; by < height; by++) {
		const unsigned char *row = data + (size_t)by * (size_t)stride;

		for (bx = 0; bx < width; bx++) {
			/* twice the distance from the middle: whole numbers */
			int u = 2 * bx + 1 - width, v = (2 * by + 1 - height) * fy;
			int ru = (c * u - s * v) * fx, rv = s * u + c * v;
			int dx = (ru + ow - 1) / 2, dy = (rv + oh - 1) / 2;
			unsigned char *d;

			if (dx < 0 || dy < 0 || dx >= ow || dy >= oh)
				continue;
			d = img->data + ((size_t)dy * (size_t)ow + (size_t)dx) * 4;
			readPixel(row + (size_t)bx * 4, format, d);
		}
	}
	return img;
}

/* --- screencopy ------------------------------------------------------------- */

typedef struct Frame {
	Output *out;
	uint32_t id, pool, buffer;
	unsigned format, width, height, stride;
	int haveBuffer, copied, flags, done, failed;
	unsigned char *data;
	size_t size;
	ShotBox region;	/* the part of the monitor copied (logical, in the layout); width 0: all of it */
	/* ext-image-copy-capture */
	uint32_t source, session;
	int transform, sessionDone, stopped;
	unsigned reason;	/* why the frame failed: 1 its buffer no longer fits (a window resized) */
	/* a dmabuf of memory instead of shm: its DRM format, its fds */
	unsigned dmaFormat;
	int dmaOffered, dmaFd, memFd;
	int external;	/* buffer is the caller's (shot_stream_wrap): not destroyed here */
} Frame;

/* the wl_shm number of a DRM format: what readPixel knows */
static unsigned shmOfDrm(unsigned drm)
{
	return drm == DRM_ARGB8888 ? FMT_ARGB8888 : drm == DRM_XRGB8888 ? FMT_XRGB8888 : drm;
}

static int preferDmabuf(void)
{
	const char *asked = getenv("WMSHOT_BUFFER");

	return asked && strcmp(asked, "dmabuf") == 0;
}

/* the compositor imports this format as a linear dmabuf (its modifiers, version 3) */
static int linearImported(unsigned drm)
{
	int i;

	for (i = 0; i < sc.nmodifiers; i++)
		if (sc.modifiers[i].format == drm &&
		    (sc.modifiers[i].modifier == MOD_LINEAR || sc.modifiers[i].modifier == MOD_INVALID))
			return 1;
	return 0;
}

/* a modifier list (ext-image-copy-capture's dmabuf_format) has the linear one */
static int linearListed(const void *array, size_t size)
{
	const unsigned char *p = array;
	size_t i;

	for (i = 0; p && i + 8 <= size; i += 8) {
		uint64_t m;

		memcpy(&m, p + i, 8);
		if (m == MOD_LINEAR)
			return 1;
	}
	return 0;
}

/*
 * The buffer of f as a dmabuf of plain memory: a memfd turned into a dmabuf
 * by /dev/udmabuf, linear, given to the compositor through
 * zwp_linux_dmabuf_v1 (create_immed). Its pixels are read through the
 * memfd's mapping. 0 when the system has no udmabuf.
 */
static int createDmabuf(Frame *f)
{
#ifdef HAVE_UDMABUF
	long page = sysconf(_SC_PAGESIZE);
	struct udmabuf_create create;
	uint32_t params;
	int dev;

	if (sc.dmabuf == 0)
		return 0;
	f->stride = (f->width * 4 + 255) & ~255u;	/* rows as GPUs like them */
	f->size = (size_t)f->stride * f->height;
	if (page > 0)
		f->size = (f->size + (size_t)page - 1) / (size_t)page * (size_t)page;
	f->memFd = memfd_create("wmshot", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (f->memFd < 0 || ftruncate(f->memFd, (off_t)f->size) != 0 ||
	    fcntl(f->memFd, F_ADD_SEALS, F_SEAL_SHRINK) != 0)
		return 0;
	dev = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
	if (dev < 0)
		return 0;
	memset(&create, 0, sizeof(create));
	create.memfd = (uint32_t)f->memFd;
	create.flags = UDMABUF_FLAGS_CLOEXEC;
	create.size = f->size;
	f->dmaFd = ioctl(dev, UDMABUF_CREATE, &create);
	close(dev);
	if (f->dmaFd < 0)
		return 0;
	f->data = mmap(NULL, f->size, PROT_READ, MAP_SHARED, f->memFd, 0);
	if (f->data == MAP_FAILED) {
		f->data = NULL;
		return 0;
	}
	params = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.dmabuf, 1, "n", params);	/* create_params */
	wl_conn_send(sc.conn, params, 1, "huuuuu", f->dmaFd, 0u, 0u, f->stride, 0u, 0u);	/* add: plane 0, linear */
	f->buffer = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, params, 3, "niiuu", f->buffer, (int)f->width, (int)f->height, f->dmaFormat, 0u);
	wl_conn_send(sc.conn, params, 0, "");	/* destroy */
	wl_conn_forget(sc.conn, params);
	f->format = shmOfDrm(f->dmaFormat);
	if (getenv("WMSHOT_DEBUG"))
		fprintf(stderr, "wmshot: a dmabuf of memory, %ux%u, format %08x, stride %u\n", f->width, f->height,
			f->dmaFormat, f->stride);
	return 1;
#else
	(void)f;
	return 0;
#endif
}

/* what the compositor wrote into the dmabuf, seen by the processor */
static void dmabufReadable(Frame *f)
{
#ifdef HAVE_UDMABUF
	struct dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };

	if (f->dmaFd > 0)
		ioctl(f->dmaFd, DMA_BUF_IOCTL_SYNC, &sync);
#else
	(void)f;
#endif
}

static int createShm(size_t size)
{
	static unsigned counter;
	char name[64];
	int fd, tries;

	for (tries = 0; tries < 100; tries++) {
		snprintf(name, sizeof(name), "/wmshot-%ld-%u-%ld", (long)getpid(), counter++, (long)time(NULL));
		fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink(name);
			if (ftruncate(fd, (off_t)size) != 0) {
				close(fd);
				return -1;
			}
			return fd;
		}
		if (errno != EEXIST)
			return -1;
	}
	return -1;
}

/* the buffer the compositor asked for, and the copy into it */
static void startCopy(Frame *f)
{
	int fd;

	if (f->copied || (!f->haveBuffer && !f->dmaOffered))
		return;
	f->copied = 1;
	if (f->dmaOffered && (!f->haveBuffer || preferDmabuf())) {
		/* no shm format read (or dmabuf asked): a dmabuf of memory */
		if (!createDmabuf(f)) {
			f->failed = f->done = 1;
			return;
		}
		wl_conn_send(sc.conn, f->id, 0, "o", f->buffer);	/* copy */
		wl_conn_flush(sc.conn);
		return;
	}
	f->size = (size_t)f->stride * f->height;
	fd = createShm(f->size);
	if (fd < 0) {
		f->failed = f->done = 1;
		return;
	}
	f->data = mmap(NULL, f->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (f->data == MAP_FAILED) {
		f->data = NULL;
		close(fd);
		f->failed = f->done = 1;
		return;
	}
	f->pool = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.shm, 0, "nhi", f->pool, fd, (int)f->size);	/* create_pool */
	close(fd);
	f->buffer = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, f->pool, 0, "niiiiu", f->buffer, 0, (int)f->width, (int)f->height, (int)f->stride,
		     f->format);	/* create_buffer */
	wl_conn_send(sc.conn, f->id, 0, "o", f->buffer);	/* copy */
	wl_conn_flush(sc.conn);
}

static void frameHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	Frame *f = data;
	unsigned format, w, h, stride;

	(void)id;
	switch (opcode) {
	case 0:	/* buffer(format, width, height, stride): one of the shm formats offered */
		format = wl_arg_uint(args);
		w = wl_arg_uint(args);
		h = wl_arg_uint(args);
		stride = wl_arg_uint(args);
		if (!f->haveBuffer && formatKnown(format)) {
			f->format = format;
			f->width = w;
			f->height = h;
			f->stride = stride;
			f->haveBuffer = 1;
		}
		if (sc.screencopyVersion < 3)
			startCopy(f);	/* no buffer_done before version 3 */
		break;
	case 5:	/* linux_dmabuf(format, width, height): a format we read, linear */
		format = wl_arg_uint(args);
		w = wl_arg_uint(args);
		h = wl_arg_uint(args);
		if (!f->dmaOffered && formatKnown(shmOfDrm(format)) && linearImported(format)) {
			f->dmaFormat = format;
			f->dmaOffered = 1;
			if (!f->haveBuffer || preferDmabuf()) {
				f->width = w;
				f->height = h;
			}
		}
		break;
	case 1:	/* flags */
		f->flags = (int)wl_arg_uint(args);
		break;
	case 2:	/* ready */
		f->done = 1;
		break;
	case 3:	/* failed */
		f->failed = f->done = 1;
		break;
	case 6:	/* buffer_done */
		if (!f->haveBuffer && !f->dmaOffered)
			f->failed = f->done = 1;	/* only formats we cannot read */
		else
			startCopy(f);
		break;
	}
}

/* --- ext-image-copy-capture ------------------------------------------------------ */

static void extFrameHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	Frame *f = data;

	(void)id;
	switch (opcode) {
	case 0:	/* transform */
		f->transform = (int)wl_arg_uint(args);
		break;
	case 3:	/* ready */
		f->done = 1;
		break;
	case 4:	/* failed(reason) */
		f->reason = wl_arg_uint(args);
		f->failed = f->done = 1;
		break;
	}
}

static void sessionHandler(void *data, uint32_t id, unsigned opcode, WLArgs *args)
{
	Frame *f = data;
	unsigned format;

	(void)id;
	switch (opcode) {
	case 0:	/* buffer_size(width, height) */
		f->width = wl_arg_uint(args);
		f->height = wl_arg_uint(args);
		break;
	case 1:	/* shm_format: the first one read */
		format = wl_arg_uint(args);
		if (!f->haveBuffer && formatKnown(format)) {
			f->format = format;
			f->haveBuffer = 1;
		}
		break;
	case 3: {	/* dmabuf_format(format, modifiers): a format we read, linear */
		size_t size = 0;
		const void *mods;

		format = wl_arg_uint(args);
		mods = wl_arg_array(args, &size);
		if (!f->dmaOffered && formatKnown(shmOfDrm(format)) && linearListed(mods, size)) {
			f->dmaFormat = format;
			f->dmaOffered = 1;
		}
		break;
	}
	case 4:	/* done: the constraints are known */
		f->sessionDone = 1;
		break;
	case 5:	/* stopped */
		f->stopped = 1;
		f->failed = f->done = 1;
		break;
	}
}

/* the session's constraints known: a buffer of them, attached, damaged whole, captured */
static void extCopy(Frame *f)
{
	int fd;

	if (f->copied || !f->sessionDone)
		return;
	f->copied = 1;
	if ((!f->haveBuffer && !f->dmaOffered) || f->width == 0 || f->height == 0) {
		f->failed = f->done = 1;	/* only formats we cannot read */
		return;
	}
	if (f->dmaOffered && (!f->haveBuffer || preferDmabuf())) {
		if (!createDmabuf(f)) {
			f->failed = f->done = 1;
			return;
		}
		f->id = wl_conn_new_id(sc.conn, extFrameHandler, f);
		wl_conn_send(sc.conn, f->session, 0, "n", f->id);	/* create_frame */
		wl_conn_send(sc.conn, f->id, 1, "o", f->buffer);	/* attach_buffer */
		wl_conn_send(sc.conn, f->id, 2, "iiii", 0, 0, (int)f->width, (int)f->height);
		wl_conn_send(sc.conn, f->id, 3, "");	/* capture */
		wl_conn_flush(sc.conn);
		return;
	}
	f->stride = f->width * 4;
	f->size = (size_t)f->stride * f->height;
	fd = createShm(f->size);
	if (fd < 0 || (f->data = mmap(NULL, f->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
		f->data = NULL;
		if (fd >= 0)
			close(fd);
		f->failed = f->done = 1;
		return;
	}
	f->pool = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.shm, 0, "nhi", f->pool, fd, (int)f->size);
	close(fd);
	f->buffer = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, f->pool, 0, "niiiiu", f->buffer, 0, (int)f->width, (int)f->height, (int)f->stride,
		     f->format);
	f->id = wl_conn_new_id(sc.conn, extFrameHandler, f);
	wl_conn_send(sc.conn, f->session, 0, "n", f->id);	/* create_frame */
	wl_conn_send(sc.conn, f->id, 1, "o", f->buffer);	/* attach_buffer */
	wl_conn_send(sc.conn, f->id, 2, "iiii", 0, 0, (int)f->width, (int)f->height);	/* damage_buffer */
	wl_conn_send(sc.conn, f->id, 3, "");	/* capture */
	wl_conn_flush(sc.conn);
}

/* a session on a source (made by the caller), its frame copied when the constraints come */
static void extStart(Frame *f, int with_cursor)
{
	f->session = wl_conn_new_id(sc.conn, sessionHandler, f);
	wl_conn_send(sc.conn, sc.copyManager, 0, "nou", f->session, f->source, with_cursor ? 1u : 0u);
}

/* the frames of ext-image-copy-capture moved on as their events come; 0: the connection failed */
static int extDispatch(Frame *frames, int n)
{
	int i, pending;

	wl_conn_flush(sc.conn);
	do {
		if (wl_conn_dispatch(sc.conn, 1) < 0)
			return 0;
		for (pending = 0, i = 0; i < n; i++) {
			extCopy(&frames[i]);
			pending += !frames[i].done;
		}
	} while (pending);
	return 1;
}

static void extFree(Frame *f)
{
	if (f->id) {
		wl_conn_send(sc.conn, f->id, 0, "");	/* destroy */
		wl_conn_forget(sc.conn, f->id);
		f->id = 0;
	}
	if (f->session) {
		wl_conn_send(sc.conn, f->session, 1, "");
		wl_conn_forget(sc.conn, f->session);
		f->session = 0;
	}
	if (f->source) {
		wl_conn_send(sc.conn, f->source, 0, "");
		wl_conn_forget(sc.conn, f->source);
		f->source = 0;
	}
}

static void freeFrame(Frame *f)
{
	if (f->session)
		extFree(f);	/* its frame, its session, its source */
	if (f->id) {
		wl_conn_send(sc.conn, f->id, 1, "");	/* destroy */
		wl_conn_forget(sc.conn, f->id);
	}
	if (f->buffer && !f->external) {
		wl_conn_send(sc.conn, f->buffer, 0, "");
		wl_conn_forget(sc.conn, f->buffer);
	}
	if (f->pool) {
		wl_conn_send(sc.conn, f->pool, 1, "");
		wl_conn_forget(sc.conn, f->pool);
	}
	if (f->data)
		munmap(f->data, f->size);
	if (f->dmaFd > 0)
		close(f->dmaFd);
	if (f->memFd > 0)
		close(f->memFd);
	memset(f, 0, sizeof(*f));
}

/* lays img (the whole monitor at its own pixels, or the region of it copied) where its part of
 * box goes in dst */
static void place(RImage *dst, double scale, ShotBox box, const ShotOutput *o, RImage *img, ShotBox region)
{
	ShotBox part;
	int dw, dh, sx, sy, dx, dy, w, h;
	RImage *scaled;

	if (region.width > 0) {
		/* the region is the part of box on this monitor already */
		dw = (int)(region.width * scale + 0.5);
		dh = (int)(region.height * scale + 0.5);
		scaled = dw == img->width && dh == img->height ? RRetainImage(img) :
								 RSmoothScaleImage(img, (unsigned)dw, (unsigned)dh);
		if (scaled == NULL)
			return;
		dx = (int)((region.x - box.x) * scale + 0.5);
		dy = (int)((region.y - box.y) * scale + 0.5);
		RCopyArea(dst, scaled, 0, 0, (unsigned)scaled->width, (unsigned)scaled->height, dx, dy);
		RReleaseImage(scaled);
		return;
	}
	if (!shot_box_intersect(box, o->logical, &part))
		return;
	/* the monitor at the scale of the result */
	dw = (int)(o->logical.width * scale + 0.5);
	dh = (int)(o->logical.height * scale + 0.5);
	if (dw == img->width && dh == img->height)
		scaled = RRetainImage(img);
	else
		scaled = RSmoothScaleImage(img, (unsigned)dw, (unsigned)dh);
	if (scaled == NULL)
		return;
	sx = (int)((part.x - o->logical.x) * scale + 0.5);
	sy = (int)((part.y - o->logical.y) * scale + 0.5);
	dx = (int)((part.x - box.x) * scale + 0.5);
	dy = (int)((part.y - box.y) * scale + 0.5);
	w = (int)(part.width * scale + 0.5);
	h = (int)(part.height * scale + 0.5);
	if (sx + w > scaled->width)
		w = scaled->width - sx;
	if (sy + h > scaled->height)
		h = scaled->height - sy;
	if (w > 0 && h > 0)
		RCopyArea(dst, scaled, sx, sy, (unsigned)w, (unsigned)h, dx, dy);
	RReleaseImage(scaled);
}

RImage *shot_capture(ShotBox box, int with_cursor, double *scaleOut, const char **error)
{
	Frame frames[SHOT_MAX_OUTPUTS];
	int i, n = 0, pending;
	double scale = 1;
	RImage *result = NULL;
	ShotBox part;

	if (sc.conn == NULL && !shot_connect(error))
		return NULL;
	if (sc.conn == NULL) {	/* the monitors made up for the tests: nothing to capture */
		*error = N_("no Wayland compositor to capture (WAYLAND_DISPLAY)");
		return NULL;
	}
	memset(frames, 0, sizeof(frames));
	for (i = 0; i < sc.count; i++) {
		Output *out = &sc.outputs[i];
		double s;

		if (!shot_box_intersect(box, out->o.logical, &part))
			continue;
		frames[n].out = out;
		if (useExt()) {
			frames[n].source = wl_conn_new_id(sc.conn, NULL, NULL);
			wl_conn_send(sc.conn, sc.outputSources, 0, "no", frames[n].source, out->id);	/* create_source */
			extStart(&frames[n], with_cursor);
		} else if (part.width < out->o.logical.width || part.height < out->o.logical.height) {
			/* a part of the monitor: only its pixels copied */
			frames[n].region = part;
			frames[n].id = wl_conn_new_id(sc.conn, frameHandler, &frames[n]);
			wl_conn_send(sc.conn, sc.screencopy, 1, "nioiiii", frames[n].id, with_cursor ? 1 : 0, out->id,
				     part.x - out->o.logical.x, part.y - out->o.logical.y, part.width, part.height);
		} else {
			frames[n].id = wl_conn_new_id(sc.conn, frameHandler, &frames[n]);
			wl_conn_send(sc.conn, sc.screencopy, 0, "nio", frames[n].id, with_cursor ? 1 : 0, out->id);
		}
		s = out->o.logical.width > 0 ? (double)((out->o.transform & 1) ? out->o.height : out->o.width) /
						   out->o.logical.width : 1;
		if (s > scale)
			scale = s;
		n++;
	}
	if (n == 0) {
		*error = N_("no monitor shows that part of the screen");
		return NULL;
	}
	wl_conn_flush(sc.conn);
	if (useExt()) {
		if (!extDispatch(frames, n)) {
			*error = N_("the compositor closed the connection");
			goto out;
		}
	} else {
		do {
			if (wl_conn_dispatch(sc.conn, 1) < 0) {
				*error = N_("the compositor closed the connection");
				goto out;
			}
			for (pending = 0, i = 0; i < n; i++)
				pending += !frames[i].done;
		} while (pending);
	}

	result = RCreateImage((unsigned)(box.width * scale + 0.5), (unsigned)(box.height * scale + 0.5), 1);
	if (result == NULL) {
		*error = N_("out of memory");
		goto out;
	}
	memset(result->data, 0, (size_t)result->width * (size_t)result->height * 4);
	for (i = 0; i < n; i++) {
		RImage *img;

		if (frames[i].failed) {
			*error = N_("the compositor could not copy a monitor");
			RReleaseImage(result);
			result = NULL;
			goto out;
		}
		dmabufReadable(&frames[i]);
		img = shot_orient(frames[i].data, (int)frames[i].width, (int)frames[i].height, (int)frames[i].stride,
				  frames[i].format, frames[i].session ? frames[i].transform : frames[i].out->o.transform,
				  frames[i].flags & FLAG_Y_INVERT);
		if (img == NULL)
			continue;
		place(result, scale, box, &frames[i].out->o, img, frames[i].region);
		RReleaseImage(img);
	}
	if (scaleOut)
		*scaleOut = scale;
out:
	for (i = 0; i < n; i++)
		freeFrame(&frames[i]);
	wl_conn_flush(sc.conn);
	return result;
}

/* --- a window alone ----------------------------------------------------------------- */

int shot_can_capture_windows(void)
{
	return sc.conn && sc.copyManager && sc.toplevelSources && sc.toplevelList && sc.shm;
}

RImage *shot_capture_window(const char *identifier, int with_cursor, const char **error)
{
	Frame f;
	RImage *img = NULL;
	int i;
	uint32_t handle = 0;

	if (sc.conn == NULL && !shot_connect(error))
		return NULL;
	if (sc.conn == NULL) {	/* the monitors made up for the tests: nothing to capture */
		*error = N_("no Wayland compositor to capture (WAYLAND_DISPLAY)");
		return NULL;
	}
	if (!shot_can_capture_windows()) {
		*error = N_("the compositor does not capture a window alone (ext-foreign-toplevel-image-capture-source)");
		return NULL;
	}
	wl_conn_roundtrip(sc.conn);	/* the windows opened since */
	for (i = 0; identifier && *identifier && i < sc.ntoplevels; i++)
		if (strcmp(sc.toplevels[i].identifier, identifier) == 0)
			handle = sc.toplevels[i].id;
	if (handle == 0) {
		*error = N_("that window is not in the list of the compositor");
		return NULL;
	}
	memset(&f, 0, sizeof(f));
	f.source = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.toplevelSources, 0, "no", f.source, handle);	/* create_source */
	extStart(&f, with_cursor);
	if (!extDispatch(&f, 1))
		*error = N_("the compositor closed the connection");
	else if (f.failed)
		*error = N_("the compositor could not copy the window");
	else {
		dmabufReadable(&f);
		img = shot_orient(f.data, (int)f.width, (int)f.height, (int)f.stride, f.format, f.transform, 0);
	}
	freeFrame(&f);
	wl_conn_flush(sc.conn);
	return img;
}

/* --- recording ---------------------------------------------------------------------- */

/* --- a stream: the frames of one source as they come --------------------------------- */

/*
 * The session's frame is captured anew each time the caller took the last
 * one (shot_stream_next): the compositor answers when something changed.
 * A frame whose buffer no longer fits (a window resized: the session said
 * its new size first) is captured again into a buffer of the new size.
 */
struct ShotStream {
	Frame f;
};

static ShotStream *streamStart(uint32_t source, int with_cursor)
{
	ShotStream *s = wmalloc(sizeof(ShotStream));

	memset(s, 0, sizeof(*s));
	s->f.source = source;
	extStart(&s->f, with_cursor);
	wl_conn_flush(sc.conn);	/* the session asked now: the loop only reads */
	return s;
}

ShotStream *shot_stream_monitor(int output, int with_cursor, const char **error)
{
	uint32_t source;

	if (sc.conn == NULL && !shot_connect(error))
		return NULL;
	if (sc.copyManager == 0 || sc.outputSources == 0) {
		*error = N_("the compositor does not record the screen (ext-image-copy-capture)");
		return NULL;
	}
	if (output < 0 || output >= sc.count) {
		*error = N_("no monitor of that name");
		return NULL;
	}
	source = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.outputSources, 0, "no", source, sc.outputs[output].id);
	return streamStart(source, with_cursor);
}

ShotStream *shot_stream_window(const char *identifier, int with_cursor, const char **error)
{
	uint32_t handle = 0, source;
	int i;

	if (sc.conn == NULL && !shot_connect(error))
		return NULL;
	if (!shot_can_capture_windows()) {
		*error = N_("the compositor does not record a window alone (ext-foreign-toplevel-image-capture-source)");
		return NULL;
	}
	wl_conn_roundtrip(sc.conn);
	for (i = 0; identifier && i < sc.ntoplevels; i++)
		if (strcmp(sc.toplevels[i].identifier, identifier) == 0)
			handle = sc.toplevels[i].id;
	if (handle == 0) {
		*error = N_("that window is not in the list of the compositor");
		return NULL;
	}
	source = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.toplevelSources, 0, "no", source, handle);
	return streamStart(source, with_cursor);
}

int shot_stream_fd(void)
{
	return sc.conn ? wl_conn_fd(sc.conn) : -1;
}

/* the buffer of a frame that no longer fits let go: made again at the session's new size */
static void dropBuffer(Frame *f)
{
	if (f->id) {
		wl_conn_send(sc.conn, f->id, 0, "");	/* destroy */
		wl_conn_forget(sc.conn, f->id);
		f->id = 0;
	}
	if (f->buffer && !f->external) {
		wl_conn_send(sc.conn, f->buffer, 0, "");
		wl_conn_forget(sc.conn, f->buffer);
	}
	f->buffer = 0;
	f->external = 0;
	if (f->pool) {
		wl_conn_send(sc.conn, f->pool, 1, "");
		wl_conn_forget(sc.conn, f->pool);
		f->pool = 0;
	}
	if (f->data)
		munmap(f->data, f->size);
	f->data = NULL;
	if (f->dmaFd > 0)
		close(f->dmaFd);
	if (f->memFd > 0)
		close(f->memFd);
	f->dmaFd = f->memFd = 0;
	f->copied = f->done = f->failed = 0;
	f->reason = 0;
}

int shot_stream_dispatch(ShotStream *s, const char **error)
{
	Frame *f = &s->f;

	if (wl_conn_dispatch(sc.conn, 0) < 0) {
		*error = N_("the compositor closed the connection");
		return -1;
	}
	if (f->failed && !f->stopped && (f->reason == 1 || f->external))
		dropBuffer(f);	/* buffer_constraints (the new ones came before), or the caller's buffer
				   refused: a buffer of its own, of the session's constraints */
	if (!f->copied && f->sessionDone) {
		extCopy(f);
		wl_conn_flush(sc.conn);
	}
	if (f->failed) {
		*error = f->stopped ? N_("the compositor stopped the recording (the source is gone)") :
				      N_("the compositor could not copy a frame");
		return -1;
	}
	if (f->done) {
		dmabufReadable(f);
		f->done = 0;
		return 1;
	}
	return 0;
}

const unsigned char *shot_stream_pixels(ShotStream *s, int *width, int *height, int *stride, unsigned *format,
					int *transform)
{
	*width = (int)s->f.width;
	*height = (int)s->f.height;
	*stride = (int)s->f.stride;
	*format = s->f.format;
	*transform = s->f.transform;
	return s->f.data;
}

RImage *shot_stream_image(ShotStream *s)
{
	Frame *f = &s->f;

	return f->data ? shot_orient(f->data, (int)f->width, (int)f->height, (int)f->stride, f->format, f->transform, 0)
		       : NULL;
}

/* a frame captures once: a new one, into the same buffer */
void shot_stream_next(ShotStream *s)
{
	Frame *f = &s->f;

	if (f->id == 0 || f->buffer == 0)
		return;
	wl_conn_send(sc.conn, f->id, 0, "");	/* destroy */
	wl_conn_forget(sc.conn, f->id);
	f->id = wl_conn_new_id(sc.conn, extFrameHandler, f);
	wl_conn_send(sc.conn, f->session, 0, "n", f->id);	/* create_frame */
	wl_conn_send(sc.conn, f->id, 1, "o", f->buffer);	/* attach_buffer */
	wl_conn_send(sc.conn, f->id, 2, "iiii", 0, 0, (int)f->width, (int)f->height);	/* damage_buffer */
	wl_conn_send(sc.conn, f->id, 3, "");	/* capture */
	wl_conn_flush(sc.conn);
}

/* the DRM format the session takes as a linear dmabuf, 0 when none */
unsigned shot_stream_dmabuf_format(ShotStream *s)
{
	return s->f.dmaOffered ? s->f.dmaFormat : 0;
}

/* a linear dmabuf of the caller's, of the session's size and dmabuf format, as a wl_buffer
 * (zwp_linux_dmabuf_v1 create_immed); 0 when the session takes none */
uint32_t shot_stream_wrap(ShotStream *s, int dmaFd, int stride)
{
	Frame *f = &s->f;
	uint32_t params, buffer;

	if (sc.dmabuf == 0 || !f->dmaOffered || f->width == 0 || f->height == 0 || dmaFd < 0)
		return 0;
	params = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, sc.dmabuf, 1, "n", params);	/* create_params */
	wl_conn_send(sc.conn, params, 1, "huuuuu", dmaFd, 0u, 0u, (unsigned)stride, 0u, 0u);	/* add: plane 0, linear */
	buffer = wl_conn_new_id(sc.conn, NULL, NULL);
	wl_conn_send(sc.conn, params, 3, "niiuu", buffer, (int)f->width, (int)f->height, f->dmaFormat, 0u);
	wl_conn_send(sc.conn, params, 0, "");	/* destroy */
	wl_conn_forget(sc.conn, params);
	wl_conn_flush(sc.conn);
	return buffer;
}

/*
 * The next frame captured into buffer (shot_stream_wrap) instead of the
 * stream's own: shot_stream_buffer says it when it comes. 0: into a
 * buffer of its own again. A frame the compositor could not copy into
 * the caller's buffer (or that no longer fits) comes in its own buffer.
 */
void shot_stream_into(ShotStream *s, uint32_t buffer)
{
	Frame *f = &s->f;

	if (buffer == 0 && !f->external)
		return;
	dropBuffer(f);	/* the frame, and the buffer when it is its own */
	wl_conn_flush(sc.conn);
	if (buffer == 0)
		return;	/* shot_stream_dispatch makes its own and captures */
	f->external = 1;
	f->copied = 1;
	f->buffer = buffer;
	f->id = wl_conn_new_id(sc.conn, extFrameHandler, f);
	wl_conn_send(sc.conn, f->session, 0, "n", f->id);	/* create_frame */
	wl_conn_send(sc.conn, f->id, 1, "o", f->buffer);	/* attach_buffer */
	wl_conn_send(sc.conn, f->id, 2, "iiii", 0, 0, (int)f->width, (int)f->height);	/* damage_buffer */
	wl_conn_send(sc.conn, f->id, 3, "");	/* capture */
	wl_conn_flush(sc.conn);
}

/* the caller's buffer the last frame came in, 0 when it came in the stream's own */
uint32_t shot_stream_buffer(ShotStream *s)
{
	return s->f.external ? s->f.buffer : 0;
}

/* a wrapped buffer let go (the stream back to its own when it was capturing into it) */
void shot_stream_unwrap(ShotStream *s, uint32_t buffer)
{
	if (buffer == 0)
		return;
	if (s->f.external && s->f.buffer == buffer)
		shot_stream_into(s, 0);
	wl_conn_send(sc.conn, buffer, 0, "");	/* wl_buffer.destroy */
	wl_conn_forget(sc.conn, buffer);
	wl_conn_flush(sc.conn);
}

void shot_stream_free(ShotStream *s)
{
	if (s == NULL)
		return;
	freeFrame(&s->f);
	wl_conn_flush(sc.conn);
	wfree(s);
}

/*
 * A recording: every 1/fps second the latest picture of the stream goes to
 * sink, the same one again while nothing changes. Ends when sink says so,
 * when *stop is set (a signal), or when the source stops.
 */
static int record(ShotStream *s, int fps, ShotBox crop, int (*sink)(RImage *, void *), void *data,
		  volatile int *stop, const char **error)
{
	RImage *latest = NULL;
	struct timespec start, now;
	long tick = 0, elapsed;
	int ok = 1;

	if (s == NULL)
		return 0;
	clock_gettime(CLOCK_MONOTONIC, &start);
	while (!*stop) {
		struct pollfd pfd = { shot_stream_fd(), POLLIN, 0 };
		long wait;
		int got = shot_stream_dispatch(s, error);

		if (got < 0) {
			ok = latest != NULL;	/* what was recorded is kept */
			break;
		}
		if (got > 0) {
			/* a picture: kept as the latest, the next one asked at once */
			RImage *img = shot_stream_image(s);

			if (img && crop.width > 0) {
				RImage *part = RGetSubImage(img, crop.x, crop.y, (unsigned)crop.width, (unsigned)crop.height);

				RReleaseImage(img);
				img = part;
			}
			if (img) {
				if (latest)
					RReleaseImage(latest);
				latest = img;
			}
			shot_stream_next(s);
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
		elapsed = (now.tv_sec - start.tv_sec) * 1000L + (now.tv_nsec - start.tv_nsec) / 1000000L;
		while (latest && elapsed >= tick * 1000L / fps) {
			if (!sink(latest, data)) {
				*stop = 1;
				break;
			}
			tick++;
		}
		wait = tick * 1000L / fps - elapsed;
		if (wait < 1)
			wait = 1;
		poll(&pfd, 1, (int)wait);
	}
	if (latest)
		RReleaseImage(latest);
	shot_stream_free(s);
	return ok;
}

int shot_record_box(ShotBox box, int with_cursor, int fps, int (*sink)(RImage *, void *), void *data,
		    volatile int *stop, double *scaleOut, const char **error)
{
	Output *out = NULL;
	ShotBox crop;
	double scale;
	int i;

	if (sc.conn == NULL && !shot_connect(error))
		return 0;
	if (sc.copyManager == 0 || sc.outputSources == 0) {
		*error = N_("the compositor does not record the screen (ext-image-copy-capture)");
		return 0;
	}
	for (i = 0; i < sc.count; i++) {
		ShotBox part;

		if (shot_box_intersect(box, sc.outputs[i].o.logical, &part)) {
			if (out) {
				*error = N_("a recording is of one monitor (or a part of it)");
				return 0;
			}
			out = &sc.outputs[i];
			box = part;
		}
	}
	if (out == NULL) {
		*error = N_("no monitor shows that part of the screen");
		return 0;
	}
	scale = out->o.logical.width > 0 ?
			(double)((out->o.transform & 1) ? out->o.height : out->o.width) / out->o.logical.width : 1;
	crop.x = (int)((box.x - out->o.logical.x) * scale + 0.5);
	crop.y = (int)((box.y - out->o.logical.y) * scale + 0.5);
	crop.width = (int)(box.width * scale + 0.5) & ~1;	/* even: the encoders' 4:2:0 */
	crop.height = (int)(box.height * scale + 0.5) & ~1;
	if (scaleOut)
		*scaleOut = scale;
	return record(shot_stream_monitor((int)(out - sc.outputs), with_cursor, error), fps, crop, sink, data, stop,
		      error);
}

int shot_record_window(const char *identifier, int with_cursor, int fps, int (*sink)(RImage *, void *), void *data,
		       volatile int *stop, const char **error)
{
	ShotBox none = { 0, 0, 0, 0 };

	return record(shot_stream_window(identifier, with_cursor, error), fps, none, sink, data, stop, error);
}
