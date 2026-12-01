/*
 * xdg-desktop-portal-wmcast -- the screen shared by the programs (a video
 * call, a browser's "present"), Waymaker's ScreenCast portal
 *
 * After xdg-desktop-portal-wlr, written anew in C99 on libwings: no
 * libpipewire, no sd-bus, no slurp. A program asks xdg-desktop-portal for
 * the screen; the portal asks the backend waymaker-portals.conf names for
 * org.freedesktop.impl.portal.ScreenCast: this one.
 *
 *   CreateSession   a session is kept (its object answers Close)
 *   SelectSources   what the program accepts: monitors, windows, the
 *                   pointer drawn in or not, a choice to remember
 *   Start           libwings' panel asks the user what to share (the
 *                   monitors as they are placed, what they show, the
 *                   windows on them: wmshot's map); a choice remembered
 *                   (restore_data) is taken again without asking. Then a
 *                   PipeWire node gives the frames and its id is the answer
 *
 * One program, three parts. The bus is served without a display (no
 * argument); each Start runs this program again: --choose opens the panel
 * on the compositor of the moment and prints what was chosen, --stream
 * makes the node (pipewire.c) and gives it the frames of the monitor or
 * the window (ext-image-copy-capture, wmshot's capture.c) until the
 * session is closed (SIGTERM) or the source is gone (the window closed:
 * the session is closed then, Session.Closed).
 *
 *   xdg-desktop-portal-wmcast --choose [--monitors] [--windows] [--cursor] [--app NAME]
 *   xdg-desktop-portal-wmcast --stream monitor NAME|window IDENTIFIER [--cursor] [--fps N]
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _GNU_SOURCE
#include <WINGs/WINGs.h>
#include <WINGs/WScreenMap.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <WINGs/WCapture.h>
#include "pipewire.h"
#include <WINGs/WWaymaker.h>

#define BUS_NAME "org.freedesktop.impl.portal.desktop.wmcast"
#define SCREENCAST "org.freedesktop.impl.portal.ScreenCast"
#define SESSION "org.freedesktop.impl.portal.Session"
#define REQUEST "org.freedesktop.impl.portal.Request"
#define PROPERTIES "org.freedesktop.DBus.Properties"
#define VERSION "5"
#define SESSION_VERSION "1"
#define IDLE_EXIT_MS (120 * 1000)
#define MAX_SESSIONS 16
#define MAX_WINDOWS 128
#define DEFAULT_FPS 30

/* what the program accepts (SelectSources' types) */
#define TYPE_MONITOR 1
#define TYPE_WINDOW 2
/* how it wants the pointer (cursor_mode) */
#define CURSOR_HIDDEN 1
#define CURSOR_EMBEDDED 2

enum { RESPONSE_OK = 0, RESPONSE_CANCELLED = 1, RESPONSE_OTHER = 2 };
enum { EXIT_CHOSEN = 0, EXIT_CANCELLED = 1, EXIT_FAILED = 2, EXIT_GONE = 3 };

static const char *program = "xdg-desktop-portal-wmcast";

/* --- the choice, as the parts say it to each other ---------------------------------------- */

/*
 * One line each: "monitor NAME", "window IDENTIFIER APP_ID", "cursor 0|1",
 * "box X Y W H" (where it is, logical); the stream's "node ID W H" once
 * PipeWire knows its node.
 */

/* --- --choose: the panel ------------------------------------------------------------------- */

static WMShotWindow chosenWindows[MAX_WINDOWS];

static RImage *windowImage(int w, void *data)
{
	const char *error = NULL;

	(void)data;
	if (!shot_can_capture_windows() || !chosenWindows[w].identifier[0])
		return NULL;
	return shot_capture_window(chosenWindows[w].identifier, 0, &error);
}

static int choose(int allow, int cursor, const char *appName)
{
	WMSourceMonitor monitors[SHOT_MAX_OUTPUTS];
	WMSourceWindow windows[MAX_WINDOWS];
	WMSourceChoice c;
	WMScreen *scr;
	const char *error = NULL;
	int i, nmonitors, nwindows = 0, preselect = 0;
	char pointer[64];

	if (!shot_connect(&error)) {
		fprintf(stderr, "%s: %s\n", program, error ? _(error) : "?");
		return EXIT_FAILED;
	}
	nmonitors = shot_output_count();
	for (i = 0; i < nmonitors; i++) {
		const ShotOutput *o = shot_output(i);
		double scale = 1;

		memset(&monitors[i], 0, sizeof(monitors[i]));
		monitors[i].name = o->name;
		monitors[i].description = o->description;
		monitors[i].x = o->logical.x;
		monitors[i].y = o->logical.y;
		monitors[i].width = o->logical.width;
		monitors[i].height = o->logical.height;
		monitors[i].pixelWidth = o->width;
		monitors[i].pixelHeight = o->height;
		/* what it shows, before the panel is on it */
		monitors[i].miniature = shot_capture(o->logical, 0, &scale, &error);
	}
	if (allow & WMSourceAllowWindows) {
		/* the windows a capture of their own reaches: those with an identifier */
		WMShotWindow all[MAX_WINDOWS];
		int n = wm_ask_windows(all, MAX_WINDOWS, &error);

		for (i = 0; i < n; i++)
			if (all[i].identifier[0])
				chosenWindows[nwindows++] = all[i];
		for (i = 0; i < nwindows; i++) {
			memset(&windows[i], 0, sizeof(windows[i]));
			windows[i].title = chosenWindows[i].title;
			windows[i].appId = chosenWindows[i].appId;
			windows[i].x = chosenWindows[i].box.x;
			windows[i].y = chosenWindows[i].box.y;
			windows[i].width = chosenWindows[i].box.width;
			windows[i].height = chosenWindows[i].box.height;
			windows[i].shown = chosenWindows[i].shown;
		}
	}
	/* the monitor under the pointer chosen at first */
	if (wm_ask_pointer_output(pointer, sizeof(pointer), &error) == WM_ASK_DONE && shot_find_output(pointer) >= 0)
		preselect = shot_find_output(pointer);
	scr = WMOpenScreen(NULL);
	if (scr == NULL) {
		fprintf(stderr, "%s: no Wayland display to open a window on\n", program);
		return EXIT_FAILED;
	}
	c = WMRunSourceChooser(scr, NULL, appName, monitors, nmonitors, windows, nwindows, allow,
			       WMScreenMapMonitor, preselect, cursor ? True : False, windowImage, NULL);
	if (c.kind == WMScreenMapMonitor) {
		const ShotOutput *o = shot_output(c.index);

		printf("monitor %s\nbox %d %d %d %d\n", o->name, o->logical.x, o->logical.y, o->logical.width,
		       o->logical.height);
	} else if (c.kind == WMScreenMapWindow) {
		const WMShotWindow *w = &chosenWindows[c.index];

		printf("window %s %s\nbox %d %d %d %d\n", w->identifier, w->appId[0] ? w->appId : "-", w->box.x,
		       w->box.y, w->box.width, w->box.height);
	} else {
		return EXIT_CANCELLED;
	}
	printf("cursor %d\n", c.cursor ? 1 : 0);
	fflush(stdout);
	return EXIT_CHOSEN;
}

/* --- --stream: the frames to PipeWire --------------------------------------------------------- */

static volatile sig_atomic_t stopStream;

static void stopSignal(int sig)
{
	(void)sig;
	stopStream = 1;
}

#define RESEND_MS 1000	/* nothing new: the last picture sent again, a consumer that came late sees it */
#define NODE_BUFFERS 16
#define DRM_XRGB8888 0x34325258u
#define DRM_ARGB8888 0x34325241u

/*
 * The node's buffers, by index: the last two sent (the consumer may still
 * read them), the one captured and not sent yet, the one the compositor
 * writes; any other is free. Zero copy (the consumer took DMA-BUF, the
 * picture fits as it is): the compositor writes straight into the
 * node's dmabufs, a frame always asked into a free one, and a cycle only
 * says which one is ready. Else a picture comes in the stream's own
 * buffer and is copied into a free one.
 */
typedef struct Streamer {
	ShotStream *shot;
	PWSource *pw;
	int fresh;	/* a picture came in the stream's own buffer, not sent yet */
	int resend;	/* the stream (re)started: the last picture wanted at once */
	long sentAt;

	PWBuffer bufs[NODE_BUFFERS];
	int nbufs;
	unsigned serial;	/* of the buffers known (pw_source_buffers_serial) */
	int shown, before;	/* the last two sent; -1 */
	int ready;	/* captured into a buffer of the node, not sent yet; -1 */
	int capturing;	/* the compositor writes into it; -1 */
	int turn;	/* where the search for a free buffer begins */

	int zeroCopy;
	uint32_t wrapped[NODE_BUFFERS];	/* the node's dmabufs as wl_buffers */
	int starved;	/* zero copy: no buffer was free for the next frame */

	unsigned char *last;	/* the last picture, kept when the buffers went; NULL */
	int lastStride, lastHeight;
} Streamer;

static long nowMs(void);

/* the picture in the node's size and format: straight when it fits, else turned and
 * scaled into it, the rest black */
static int convert(Streamer *st, unsigned char *dst, int stride, int width, int height)
{
	int w, h, sstride, transform, y;
	unsigned format;
	const unsigned char *src;

	src = shot_stream_pixels(st->shot, &w, &h, &sstride, &format, &transform);
	if (src == NULL)
		return 0;
	/* ARGB8888 and XRGB8888 are B, G, R, A in memory: BGRx as it is */
	if (transform == 0 && w == width && h == height && (format == 0 || format == 1)) {
		for (y = 0; y < height; y++)
			memcpy(dst + (size_t)y * (size_t)stride, src + (size_t)y * (size_t)sstride, (size_t)width * 4);
	} else {
		RImage *img = shot_stream_image(st->shot), *scaled = NULL;
		int sw, sh, ox, oy, x, step;
		double k;

		memset(dst, 0, (size_t)stride * (size_t)height);
		if (img && img->width > 0 && img->height > 0) {
			k = WMIN((double)width / img->width, (double)height / img->height);
			sw = WMAX(1, (int)(img->width * k + 0.5));
			sh = WMAX(1, (int)(img->height * k + 0.5));
			sw = WMIN(sw, width);
			sh = WMIN(sh, height);
			scaled = (sw == img->width && sh == img->height) ? img : RSmoothScaleImage(img, (unsigned)sw,
												    (unsigned)sh);
			if (scaled) {
				step = scaled->format == RRGBAFormat ? 4 : 3;
				ox = (width - sw) / 2;
				oy = (height - sh) / 2;
				for (y = 0; y < sh; y++) {
					const unsigned char *s = scaled->data + (size_t)y * (size_t)sw * (size_t)step;
					unsigned char *d = dst + (size_t)(y + oy) * (size_t)stride + (size_t)ox * 4;

					for (x = 0; x < sw; x++, s += step, d += 4) {
						d[0] = s[2];
						d[1] = s[1];
						d[2] = s[0];
						d[3] = 255;
					}
				}
			}
		}
		if (scaled && scaled != img)
			RReleaseImage(scaled);
		if (img)
			RReleaseImage(img);
	}
	return 1;
}

static int freeBuffer(Streamer *st)
{
	int k, i;

	for (k = 0; k < st->nbufs; k++) {
		i = (st->turn + k) % st->nbufs;
		if (i == st->shown || i == st->before || i == st->ready || i == st->capturing || st->bufs[i].data == NULL)
			continue;
		st->turn = i + 1;
		return i;
	}
	return -1;
}

/* the compositor may write the next frame: into a free buffer of the node, or its own */
static void captureNext(Streamer *st)
{
	if (st->zeroCopy) {
		int i = freeBuffer(st);

		st->starved = i < 0;
		if (i >= 0) {
			st->capturing = i;
			shot_stream_into(st->shot, st->wrapped[i]);
		}
	} else {
		shot_stream_next(st->shot);
	}
}

static int sent(Streamer *st, int i)
{
	if (i != st->shown) {
		st->before = st->shown;
		st->shown = i;
	}
	st->resend = 0;
	st->sentAt = nowMs();
	if (st->starved)
		captureNext(st);
	return i;
}

static void stopZeroCopy(Streamer *st)
{
	int i;

	for (i = 0; i < NODE_BUFFERS; i++) {
		shot_stream_unwrap(st->shot, st->wrapped[i]);	/* the stream back to its own when capturing */
		st->wrapped[i] = 0;
	}
	if (st->zeroCopy && getenv("WMCAST_DEBUG"))
		fprintf(stderr, "wmcast: zero copy off\n");
	st->zeroCopy = st->starved = 0;
	st->capturing = -1;
}

/* the node's buffers (again): zero copy when the consumer took dmabufs, enough of them, and
 * the session's frames fit them as they are */
static void takeBuffers(Streamer *st)
{
	int i, w, h, sw, sh, sstride, transform;
	unsigned format, dmaFormat;
	const char *asked = getenv("WMCAST_DMABUF");

	stopZeroCopy(st);
	st->serial = pw_source_buffers_serial(st->pw);
	st->nbufs = pw_source_buffers(st->pw, st->bufs, NODE_BUFFERS);
	st->shown = st->before = st->ready = st->capturing = -1;
	st->turn = 0;
	if (st->nbufs < 4 || (asked && strcmp(asked, "0") == 0))
		return;
	pw_source_size(st->pw, &w, &h);
	shot_stream_pixels(st->shot, &sw, &sh, &sstride, &format, &transform);
	dmaFormat = shot_stream_dmabuf_format(st->shot);
	if (transform != 0 || sw != w || sh != h || (dmaFormat != DRM_XRGB8888 && dmaFormat != DRM_ARGB8888))
		return;
	for (i = 0; i < st->nbufs; i++)
		if (st->bufs[i].dmaFd < 0 || (st->wrapped[i] = shot_stream_wrap(st->shot, st->bufs[i].dmaFd,
										  st->bufs[i].stride)) == 0) {
			stopZeroCopy(st);
			return;
		}
	st->zeroCopy = 1;
	if (getenv("WMCAST_DEBUG"))
		fprintf(stderr, "wmcast: zero copy on, %d dmabufs\n", st->nbufs);
	if (!st->fresh)
		captureNext(st);	/* else after the picture waiting is copied */
}

/* the buffers go: the newest picture in them kept, for the next ones */
static void buffersGone(void *data)
{
	Streamer *st = data;
	int i = st->ready >= 0 ? st->ready : st->shown, w, h;

	stopZeroCopy(st);
	if (i >= 0 && i < st->nbufs && st->bufs[i].data) {
		pw_source_size(st->pw, &w, &h);
		free(st->last);
		st->last = malloc((size_t)st->bufs[i].stride * (size_t)h);
		if (st->last) {
			pw_source_cpu_begin(st->pw, i);
			memcpy(st->last, st->bufs[i].data, (size_t)st->bufs[i].stride * (size_t)h);
			pw_source_cpu_end(st->pw, i);
			st->lastStride = st->bufs[i].stride;
			st->lastHeight = h;
		}
	}
	st->nbufs = 0;
	st->shown = st->before = st->ready = st->capturing = -1;
}

/* a cycle of the graph: the buffer to send */
static int fill(void *data)
{
	Streamer *st = data;
	int i, y, w, h, ok;

	if (st->pw == NULL)
		return -1;
	if (st->nbufs == 0 || st->serial != pw_source_buffers_serial(st->pw))
		takeBuffers(st);
	if (st->ready >= 0) {
		i = st->ready;
		st->ready = -1;
		return sent(st, i);
	}
	pw_source_size(st->pw, &w, &h);
	if (st->fresh && (i = freeBuffer(st)) >= 0) {
		pw_source_cpu_begin(st->pw, i);
		ok = convert(st, st->bufs[i].data, st->bufs[i].stride, w, h);
		pw_source_cpu_end(st->pw, i);
		if (ok) {
			st->fresh = 0;
			st->starved = 0;
			sent(st, i);
			captureNext(st);	/* the picture copied: the compositor may write the next one */
			return i;
		}
	}
	if (st->resend || nowMs() - st->sentAt >= RESEND_MS) {
		if (st->shown >= 0)
			return sent(st, st->shown);
		if (st->last && st->lastHeight == h && (i = freeBuffer(st)) >= 0) {
			pw_source_cpu_begin(st->pw, i);
			for (y = 0; y < h; y++)
				memcpy(st->bufs[i].data + (size_t)y * (size_t)st->bufs[i].stride,
				       st->last + (size_t)y * (size_t)st->lastStride,
				       (size_t)WMIN(st->lastStride, st->bufs[i].stride));
			pw_source_cpu_end(st->pw, i);
			return sent(st, i);
		}
	}
	return -1;
}

static long nowMs(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int streamSource(const char *kind, const char *what, int cursor, int fps)
{
	Streamer st;
	PWSource *pw = NULL;
	const char *error = NULL;
	char description[256];
	long started = nowMs();
	int width = 0, height = 0, told = 0, status = EXIT_FAILED, streaming = 0;

	memset(&st, 0, sizeof(st));
	signal(SIGTERM, stopSignal);
	signal(SIGINT, stopSignal);
	signal(SIGPIPE, SIG_IGN);
	if (!shot_connect(&error)) {
		fprintf(stderr, "%s: %s\n", program, error ? error : "?");
		return EXIT_FAILED;
	}
	if (strcmp(kind, "monitor") == 0) {
		st.shot = shot_stream_monitor(shot_find_output(what), cursor, &error);
		snprintf(description, sizeof(description), "Waymaker: %s", what);
	} else {
		st.shot = shot_stream_window(what, cursor, &error);
		snprintf(description, sizeof(description), "Waymaker: a window");
	}
	if (st.shot == NULL) {
		fprintf(stderr, "%s: %s\n", program, error ? error : "?");
		return EXIT_FAILED;
	}
	while (!stopStream) {
		struct pollfd fds[3];
		int n = 0, got, timeout = -1;

		fds[n].fd = shot_stream_fd();
		fds[n++].events = POLLIN;
		if (pw) {
			fds[n].fd = pw_source_fd(pw);
			fds[n++].events = POLLIN;
			if (pw_source_rt_fd(pw) >= 0) {
				fds[n].fd = pw_source_rt_fd(pw);
				fds[n++].events = POLLIN;
			}
		} else {
			timeout = 200;
			if (nowMs() - started > 10000) {
				fprintf(stderr, "%s: the compositor gave no picture\n", program);
				break;
			}
		}
		if (poll(fds, (nfds_t)n, timeout) < 0 && errno != EINTR)
			break;
		got = shot_stream_dispatch(st.shot, &error);
		if (got < 0) {
			fprintf(stderr, "%s: %s\n", program, error ? error : "?");
			status = told ? EXIT_GONE : EXIT_FAILED;
			break;
		}
		if (got > 0 && shot_stream_buffer(st.shot) != 0 && st.capturing >= 0) {
			/* zero copy: the frame is in the node's buffer, the next one asked at once */
			st.ready = st.capturing;
			st.capturing = -1;
			captureNext(&st);
		} else if (got > 0) {
			st.fresh = 1;
			if (st.zeroCopy)
				stopZeroCopy(&st);	/* the compositor put it in the stream's own: it no longer fits */
			if (pw == NULL) {
				/* the first picture says the size of the video */
				int w, h, stride, transform;
				unsigned format, dmaFormat = shot_stream_dmabuf_format(st.shot);
				const char *asked = getenv("WMCAST_DMABUF");

				shot_stream_pixels(st.shot, &w, &h, &stride, &format, &transform);
				width = (transform & 1) ? h : w;
				height = (transform & 1) ? w : h;
				/* DMA-BUF offered when the compositor can write the frames straight into it */
				pw = st.pw = pw_source_open("wmcast", description, width, height, fps,
							    transform == 0 && (dmaFormat == DRM_XRGB8888 ||
									       dmaFormat == DRM_ARGB8888) &&
								    !(asked && strcmp(asked, "0") == 0),
							    fill, buffersGone, &st, &error);
				if (pw == NULL) {
					fprintf(stderr, "%s: %s\n", program, error);
					break;
				}
			}
		}
		if (pw == NULL)
			continue;
		if (n > 1 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) && !pw_source_dispatch(pw, &error)) {
			fprintf(stderr, "%s: %s\n", program, error);
			status = told ? EXIT_GONE : EXIT_FAILED;
			break;
		}
		if (pw_source_buffers_serial(pw) != st.serial && pw_source_buffers(pw, st.bufs, 1) > 0)
			takeBuffers(&st);	/* new buffers: zero copy set up out of the graph's cycle */
		if (n > 2 && (fds[2].revents & POLLIN))
			pw_source_process(pw);
		if (pw_source_streaming(pw) != streaming) {
			streaming = pw_source_streaming(pw);
			st.resend = streaming;	/* a consumer (again): the last picture for it */
		}
		if (getenv("WMCAST_DEBUG")) {
			static long last;

			if (nowMs() - last > 5000) {
				pw_source_debug(pw);
				last = nowMs();
			}
		}
		if (!told && pw_source_node_id(pw) != PW_NO_ID) {
			/* the node is in the graph: its id is the answer to Start */
			printf("node %u %d %d\n", pw_source_node_id(pw), width, height);
			fflush(stdout);
			told = 1;
		}
	}
	if (stopStream)
		status = EXIT_CHOSEN;
	pw_source_close(pw);
	shot_stream_free(st.shot);
	free(st.last);
	shot_disconnect();
	return status;
}

/* --- the portal: the sessions ---------------------------------------------------------------- */

enum { PHASE_IDLE, PHASE_CHOOSING, PHASE_STARTING, PHASE_STREAMING };

typedef struct Session {
	char *path, *appId;
	unsigned types, cursorMode, persist;
	char restore[512];	/* a choice remembered: "monitor NAME" or "window APP_ID" */
	int phase;
	WMDBusMessage *start;	/* answered when the stream runs, or the user gave up */
	char *request;	/* Start's request object: Close comes to it */
	pid_t pid;
	int fd;	/* what the child prints */
	char *buf;
	size_t len, cap;
	/* the choice */
	char kind[16], source[256], appOf[256];
	int box[4], cursor;
} Session;

static Session sessions[MAX_SESSIONS];
static int sessionCount;

static Session *findSession(const char *path)
{
	int i;

	for (i = 0; path && i < sessionCount; i++)
		if (strcmp(sessions[i].path, path) == 0)
			return &sessions[i];
	return NULL;
}

static WMPropList *option(WMPropList *options, const char *key)
{
	WMPropList *k, *v;

	if (options == NULL || !WMIsPLDictionary(options))
		return NULL;
	k = WMCreatePLString(key);
	v = WMGetFromPLDictionary(options, k);
	WMReleasePropList(k);
	return v;
}

static unsigned optionUint(WMPropList *options, const char *key, unsigned fallback)
{
	WMPropList *v = option(options, key);

	return v && WMIsPLString(v) ? (unsigned)strtoul(WMGetFromPLString(v), NULL, 0) : fallback;
}

static void putVariant(WMPropList *dict, const char *key, const char *signature, WMPropList *value)
{
	WMPropList *k = WMCreatePLString(key), *v = WMDBusVariant(signature, value);

	WMPutInPLDictionary(dict, k, v);
	WMReleasePropList(k);
	WMReleasePropList(v);
	WMReleasePropList(value);
}

static WMPropList *number(long n)
{
	char text[32];

	snprintf(text, sizeof(text), "%ld", n);
	return WMCreatePLString(text);
}

static void replyResponse(WMDBus *bus, WMDBusMessage *call, int response, WMPropList *results)
{
	WMPropList *code = number(response), *args;

	if (results == NULL)
		results = WMCreatePLDictionary(NULL, NULL);
	else
		WMRetainPropList(results);
	args = WMCreatePLArray(code, results, NULL);
	WMDBusReply(bus, call, "ua{sv}", args);
	WMReleasePropList(args);
	WMReleasePropList(code);
	WMReleasePropList(results);
}

static void childGone(Session *s)
{
	int status;

	if (s->fd >= 0)
		close(s->fd);
	s->fd = -1;
	if (s->pid > 0) {
		while (waitpid(s->pid, &status, 0) < 0 && errno == EINTR)
			;
	}
	s->pid = 0;
	s->len = 0;
}

static void stopChild(Session *s)
{
	if (s->pid > 0)
		kill(s->pid, SIGTERM);
	childGone(s);
}

static void answerStart(WMDBus *bus, Session *s, int response, WMPropList *results)
{
	if (s->start) {
		replyResponse(bus, s->start, response, results);
		WMDBusFreeMessage(s->start);
		s->start = NULL;
	}
	wfree(s->request);
	s->request = NULL;
}

static void forgetSession(Session *s)
{
	stopChild(s);
	if (s->start)
		WMDBusFreeMessage(s->start);
	wfree(s->path);
	wfree(s->appId);
	wfree(s->request);
	wfree(s->buf);
	*s = sessions[--sessionCount];
}

/* the session closed by us (its source is gone): the portal and the program told */
static void closeSession(WMDBus *bus, Session *s)
{
	WMPropList *empty = WMCreatePLDictionary(NULL, NULL), *args = WMCreatePLArray(empty, NULL);

	WMDBusSignal(bus, s->path, SESSION, "Closed", "a{sv}", args);
	WMReleasePropList(args);
	WMReleasePropList(empty);
	forgetSession(s);
}

/* this program again, its output to the session */
static pid_t runSelf(WMDBus *bus, Session *s, char *const argv[])
{
	int fds[2], i;
	pid_t pid;

	if (pipe(fds) < 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);

		dup2(fds[1], 1);
		if (null >= 0)
			dup2(null, 0);
		close(fds[0]);
		close(fds[1]);
		close(WMDBusFD(bus));
		for (i = 0; i < sessionCount; i++)
			if (sessions[i].fd >= 0)
				close(sessions[i].fd);
		execv("/proc/self/exe", argv);
		execvp(program, argv);
		_exit(EXIT_FAILED);
	}
	close(fds[1]);
	if (pid < 0) {
		close(fds[0]);
		return -1;
	}
	s->pid = pid;
	s->fd = fds[0];
	s->len = 0;
	return pid;
}

/* the choice made: the stream of it started */
static void startStream(WMDBus *bus, Session *s)
{
	char *argv[8];
	int n = 0;

	argv[n++] = (char *)program;
	argv[n++] = "--stream";
	argv[n++] = s->kind;
	argv[n++] = s->source;
	if (s->cursor)
		argv[n++] = "--cursor";
	argv[n] = NULL;
	if (runSelf(bus, s, argv) < 0) {
		answerStart(bus, s, RESPONSE_OTHER, NULL);
		s->phase = PHASE_IDLE;
		return;
	}
	s->phase = PHASE_STARTING;
}

/* the lines of the chooser: what was chosen */
static void readChoice(Session *s)
{
	char *line = s->buf, *end = s->buf + s->len;

	s->kind[0] = s->source[0] = s->appOf[0] = 0;
	s->cursor = 0;
	memset(s->box, 0, sizeof(s->box));
	while (line < end) {
		char *nl = memchr(line, '\n', (size_t)(end - line));

		if (nl == NULL)
			break;
		*nl = 0;
		if (sscanf(line, "monitor %255s", s->source) == 1) {
			strcpy(s->kind, "monitor");
		} else if (sscanf(line, "window %255s %255s", s->source, s->appOf) >= 1) {
			strcpy(s->kind, "window");
		} else if (sscanf(line, "box %d %d %d %d", &s->box[0], &s->box[1], &s->box[2], &s->box[3]) == 4) {
			;
		} else {
			sscanf(line, "cursor %d", &s->cursor);
		}
		line = nl + 1;
	}
}

/* the stream runs: Start answered with its node */
static void streamReady(WMDBus *bus, Session *s, unsigned node, int width, int height)
{
	WMPropList *results = WMCreatePLDictionary(NULL, NULL), *streams = WMCreatePLArray(NULL);
	WMPropList *props = WMCreatePLDictionary(NULL, NULL), *one, *pair, *id;

	putVariant(props, "position", "(ii)", WMCreatePLArray(number(s->box[0]), number(s->box[1]), NULL));
	putVariant(props, "size", "(ii)", WMCreatePLArray(number(s->box[2] > 0 ? s->box[2] : width),
							  number(s->box[3] > 0 ? s->box[3] : height), NULL));
	putVariant(props, "source_type", "u", number(strcmp(s->kind, "window") == 0 ? TYPE_WINDOW : TYPE_MONITOR));
	id = number((long)node);
	one = WMCreatePLArray(id, props, NULL);
	WMAddToPLArray(streams, one);
	putVariant(results, "streams", "a(ua{sv})", streams);
	if (s->persist > 0) {
		/* the choice remembered: the monitor by its name, the window by its program */
		char text[512];

		snprintf(text, sizeof(text), "%s %s", s->kind, strcmp(s->kind, "window") == 0 ? s->appOf : s->source);
		pair = WMCreatePLArray(WMCreatePLString("wmcast"), number(1), WMDBusVariant("s", WMCreatePLString(text)),
				       NULL);
		putVariant(results, "restore_data", "(suv)", pair);
		putVariant(results, "persist_mode", "u", number(s->persist));
	}
	answerStart(bus, s, RESPONSE_OK, results);
	WMReleasePropList(results);
	WMReleasePropList(props);
	WMReleasePropList(one);
	WMReleasePropList(id);
	s->phase = PHASE_STREAMING;
}

/* what a child printed; at its end, the next step */
static void childOutput(WMDBus *bus, Session *s)
{
	char chunk[1024];
	ssize_t r = read(s->fd, chunk, sizeof(chunk));

	if (r < 0 && errno == EINTR)
		return;
	if (r > 0) {
		if (s->len + (size_t)r + 1 > s->cap) {
			s->cap = (s->len + (size_t)r + 1) * 2;
			s->buf = wrealloc(s->buf, s->cap);
		}
		memcpy(s->buf + s->len, chunk, (size_t)r);
		s->len += (size_t)r;
		s->buf[s->len] = 0;
		if (s->phase == PHASE_STARTING) {
			unsigned node;
			int w, h;

			if (strchr(s->buf, '\n') && sscanf(s->buf, "node %u %d %d", &node, &w, &h) == 3)
				streamReady(bus, s, node, w, h);
		}
		return;
	}
	/* the child ended */
	if (s->phase == PHASE_CHOOSING) {
		int status = 0;

		close(s->fd);
		s->fd = -1;
		while (waitpid(s->pid, &status, 0) < 0 && errno == EINTR)
			;
		s->pid = 0;
		if (WIFEXITED(status) && WEXITSTATUS(status) == EXIT_CHOSEN) {
			if (s->buf)
				s->buf[s->len] = 0;
			readChoice(s);
			s->len = 0;
			if (s->kind[0]) {
				startStream(bus, s);
				return;
			}
		}
		answerStart(bus, s, WIFEXITED(status) && WEXITSTATUS(status) == EXIT_CANCELLED ? RESPONSE_CANCELLED
											 : RESPONSE_OTHER,
			    NULL);
		s->phase = PHASE_IDLE;
		return;
	}
	if (s->phase == PHASE_STARTING) {
		childGone(s);
		answerStart(bus, s, RESPONSE_OTHER, NULL);
		s->phase = PHASE_IDLE;
		return;
	}
	/* the stream ended on its own: the window closed, the monitor unplugged */
	childGone(s);
	closeSession(bus, s);
}

/* --- the portal: the calls ----------------------------------------------------------------- */

static WMPropList *callArgs(WMDBus *bus, WMDBusMessage *call, int count, const char *expected)
{
	WMPropList *args = WMDBusMessageArguments(call);

	if (args == NULL || WMGetPropListItemCount(args) < count) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.InvalidArgs", expected);
		if (args)
			WMReleasePropList(args);
		return NULL;
	}
	return args;
}

static const char *argString(WMPropList *args, int i)
{
	WMPropList *v = WMGetFromPLArray(args, i);

	return v && WMIsPLString(v) ? WMGetFromPLString(v) : "";
}

/* CreateSession (handle, session_handle, app_id, options) */
static void createSession(WMDBus *bus, WMDBusMessage *call)
{
	WMPropList *args = callArgs(bus, call, 4, "expected (o, o, s, a{sv})"), *results;
	Session *s;

	if (args == NULL)
		return;
	if (sessionCount >= MAX_SESSIONS) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.LimitsExceeded", "too many screen casts");
		WMReleasePropList(args);
		return;
	}
	s = &sessions[sessionCount++];
	memset(s, 0, sizeof(*s));
	s->path = wstrdup(argString(args, 1));
	s->appId = wstrdup(argString(args, 2));
	s->types = TYPE_MONITOR;
	s->fd = -1;
	results = WMCreatePLDictionary(NULL, NULL);
	putVariant(results, "session_id", "s", WMCreatePLString(s->path));
	replyResponse(bus, call, RESPONSE_OK, results);
	WMReleasePropList(results);
	WMReleasePropList(args);
}

/* SelectSources (handle, session_handle, app_id, options) */
static void selectSources(WMDBus *bus, WMDBusMessage *call)
{
	WMPropList *args = callArgs(bus, call, 4, "expected (o, o, s, a{sv})"), *options, *restore;
	Session *s;

	if (args == NULL)
		return;
	s = findSession(argString(args, 1));
	if (s == NULL) {
		replyResponse(bus, call, RESPONSE_OTHER, NULL);
		WMReleasePropList(args);
		return;
	}
	options = WMGetFromPLArray(args, 3);
	s->types = optionUint(options, "types", TYPE_MONITOR) & (TYPE_MONITOR | TYPE_WINDOW);
	if (s->types == 0)
		s->types = TYPE_MONITOR;
	s->cursorMode = optionUint(options, "cursor_mode", 0);
	s->persist = optionUint(options, "persist_mode", 0);
	s->restore[0] = 0;
	/* (suv): ours, version 1, the choice as a string */
	restore = option(options, "restore_data");
	if (restore && WMIsPLArray(restore) && WMGetPropListItemCount(restore) >= 3 &&
	    strcmp(argString(restore, 0), "wmcast") == 0 && WMIsPLString(WMGetFromPLArray(restore, 2)))
		snprintf(s->restore, sizeof(s->restore), "%s", argString(restore, 2));
	replyResponse(bus, call, RESPONSE_OK, NULL);
	WMReleasePropList(args);
}

/* a choice remembered, still there: the monitor of that name, a window of that program */
static int restoreChoice(Session *s)
{
	char kind[16], what[256];
	const char *error = NULL;

	if (!s->restore[0] || sscanf(s->restore, "%15s %255s", kind, what) != 2)
		return 0;
	if (!shot_connect(&error))
		return 0;
	if (strcmp(kind, "monitor") == 0 && (s->types & TYPE_MONITOR)) {
		int i = shot_find_output(what);

		if (i >= 0) {
			const ShotOutput *o = shot_output(i);

			strcpy(s->kind, "monitor");
			snprintf(s->source, sizeof(s->source), "%s", what);
			s->box[0] = o->logical.x;
			s->box[1] = o->logical.y;
			s->box[2] = o->logical.width;
			s->box[3] = o->logical.height;
		}
	} else if (strcmp(kind, "window") == 0 && (s->types & TYPE_WINDOW)) {
		WMShotWindow all[MAX_WINDOWS];
		int n = wm_ask_windows(all, MAX_WINDOWS, &error), i;

		for (i = 0; i < n; i++)
			if (all[i].identifier[0] && strcmp(all[i].appId, what) == 0) {
				strcpy(s->kind, "window");
				snprintf(s->source, sizeof(s->source), "%s", all[i].identifier);
				snprintf(s->appOf, sizeof(s->appOf), "%s", what);
				s->box[0] = all[i].box.x;
				s->box[1] = all[i].box.y;
				s->box[2] = all[i].box.width;
				s->box[3] = all[i].box.height;
				break;
			}
		wm_ask_close();
	}
	shot_disconnect();
	s->cursor = s->cursorMode != CURSOR_HIDDEN;
	return s->kind[0] != 0;
}

/* Start (handle, session_handle, app_id, parent_window, options) */
static void start(WMDBus *bus, WMDBusMessage *call)
{
	WMPropList *args = callArgs(bus, call, 5, "expected (o, o, s, s, a{sv})");
	Session *s;
	char *argv[10];
	int n = 0;

	if (args == NULL) {
		WMDBusFreeMessage(call);
		return;
	}
	s = findSession(argString(args, 1));
	if (s == NULL || s->phase != PHASE_IDLE) {
		replyResponse(bus, call, RESPONSE_OTHER, NULL);
		WMDBusFreeMessage(call);
		WMReleasePropList(args);
		return;
	}
	s->start = call;
	s->request = wstrdup(argString(args, 0));
	WMReleasePropList(args);
	s->kind[0] = 0;
	if (restoreChoice(s)) {
		startStream(bus, s);
		return;
	}
	argv[n++] = (char *)program;
	argv[n++] = "--choose";
	if (s->types & TYPE_MONITOR)
		argv[n++] = "--monitors";
	if (s->types & TYPE_WINDOW)
		argv[n++] = "--windows";
	if (s->cursorMode != CURSOR_HIDDEN)
		argv[n++] = "--cursor";
	if (s->appId && *s->appId) {
		argv[n++] = "--app";
		argv[n++] = s->appId;
	}
	argv[n] = NULL;
	if (runSelf(bus, s, argv) < 0) {
		answerStart(bus, s, RESPONSE_OTHER, NULL);
		return;
	}
	s->phase = PHASE_CHOOSING;
}

/* Request.Close: Start given up by the program; Session.Close: the screen cast ended */
static void closeCall(WMDBus *bus, WMDBusMessage *call, Bool request)
{
	const char *path = WMDBusMessagePath(call);
	int i;

	for (i = 0; path && i < sessionCount; i++) {
		Session *s = &sessions[i];

		if (request && s->request && strcmp(s->request, path) == 0) {
			stopChild(s);
			answerStart(bus, s, RESPONSE_CANCELLED, NULL);
			s->phase = PHASE_IDLE;
			break;
		}
		if (!request && strcmp(s->path, path) == 0) {
			if (s->start)
				answerStart(bus, s, RESPONSE_CANCELLED, NULL);
			forgetSession(s);
			break;
		}
	}
	WMDBusReply(bus, call, "", NULL);
}

static const char introspection[] =
	"<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
	" \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
	"<node>\n"
	" <interface name=\"" SCREENCAST "\">\n"
	"  <method name=\"CreateSession\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"o\" name=\"session_handle\" direction=\"in\"/><arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
	"<arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <method name=\"SelectSources\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"o\" name=\"session_handle\" direction=\"in\"/><arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
	"<arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <method name=\"Start\"><arg type=\"o\" name=\"handle\" direction=\"in\"/>"
	"<arg type=\"o\" name=\"session_handle\" direction=\"in\"/><arg type=\"s\" name=\"app_id\" direction=\"in\"/>"
	"<arg type=\"s\" name=\"parent_window\" direction=\"in\"/><arg type=\"a{sv}\" name=\"options\" direction=\"in\"/>"
	"<arg type=\"u\" name=\"response\" direction=\"out\"/><arg type=\"a{sv}\" name=\"results\" direction=\"out\"/></method>\n"
	"  <property name=\"AvailableSourceTypes\" type=\"u\" access=\"read\"/>\n"
	"  <property name=\"AvailableCursorModes\" type=\"u\" access=\"read\"/>\n"
	"  <property name=\"version\" type=\"u\" access=\"read\"/>\n"
	" </interface>\n"
	" <interface name=\"" SESSION "\"><method name=\"Close\"/><signal name=\"Closed\"/>"
	"<property name=\"version\" type=\"u\" access=\"read\"/></interface>\n"
	" <interface name=\"" REQUEST "\"><method name=\"Close\"/></interface>\n"
	"</node>\n";

/* the window kinds offered: windows only when the compositor captures them alone */
static unsigned sourceTypes(void)
{
	static unsigned types;

	if (types == 0) {
		const char *error = NULL;

		types = TYPE_MONITOR;
		if (shot_connect(&error)) {
			if (shot_can_capture_windows())
				types |= TYPE_WINDOW;
			shot_disconnect();
		}
	}
	return types;
}

static void properties(WMDBus *bus, WMDBusMessage *call, const char *member)
{
	WMPropList *args = WMDBusMessageArguments(call), *all = WMCreatePLDictionary(NULL, NULL), *out, *v, *k;
	const char *iface = args && WMGetPropListItemCount(args) > 0 ? argString(args, 0) : "";

	if (strcmp(iface, SCREENCAST) == 0) {
		putVariant(all, "AvailableSourceTypes", "u", number((long)sourceTypes()));
		putVariant(all, "AvailableCursorModes", "u", number(CURSOR_HIDDEN | CURSOR_EMBEDDED));
		putVariant(all, "version", "u", WMCreatePLString(VERSION));
	} else if (strcmp(iface, SESSION) == 0) {
		putVariant(all, "version", "u", WMCreatePLString(SESSION_VERSION));
	}
	if (strcmp(member, "GetAll") == 0) {
		out = WMCreatePLArray(all, NULL);
		WMDBusReply(bus, call, "a{sv}", out);
		WMReleasePropList(out);
	} else if (strcmp(member, "Get") == 0 && WMGetPropListItemCount(args) > 1 &&
		   (k = WMGetFromPLArray(args, 1)) && WMIsPLString(k) && (v = WMGetFromPLDictionary(all, k)) != NULL) {
		out = WMCreatePLArray(v, NULL);
		WMDBusReply(bus, call, "v", out);
		WMReleasePropList(out);
	} else if (strcmp(member, "Set") == 0) {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.PropertyReadOnly", "read only");
	} else {
		WMDBusReplyError(bus, call, "org.freedesktop.DBus.Error.UnknownProperty", "no such property");
	}
	WMReleasePropList(all);
	if (args)
		WMReleasePropList(args);
}

static void dispatch(WMDBus *bus, WMDBusMessage *msg)
{
	const char *iface = WMDBusMessageInterface(msg), *member = WMDBusMessageMember(msg);

	if (getenv("WMCAST_DEBUG") && member)
		fprintf(stderr, "%s: %s.%s %s\n", program, iface ? iface : "", member, WMDBusMessagePath(msg));
	if (!WMDBusMessageIsCall(msg) || member == NULL) {
		WMDBusFreeMessage(msg);
		return;
	}
	if ((iface == NULL || strcmp(iface, SCREENCAST) == 0) && strcmp(member, "Start") == 0) {
		start(bus, msg);	/* kept until it is answered */
		return;
	}
	if ((iface == NULL || strcmp(iface, SCREENCAST) == 0) && strcmp(member, "CreateSession") == 0)
		createSession(bus, msg);
	else if ((iface == NULL || strcmp(iface, SCREENCAST) == 0) && strcmp(member, "SelectSources") == 0)
		selectSources(bus, msg);
	else if (iface && strcmp(iface, REQUEST) == 0 && strcmp(member, "Close") == 0)
		closeCall(bus, msg, True);
	else if (iface && strcmp(iface, SESSION) == 0 && strcmp(member, "Close") == 0)
		closeCall(bus, msg, False);
	else if (iface == NULL && strcmp(member, "Close") == 0)
		closeCall(bus, msg, findSession(WMDBusMessagePath(msg)) == NULL);
	else if (iface && strcmp(iface, PROPERTIES) == 0)
		properties(bus, msg, member);
	else if (iface && strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 && strcmp(member, "Introspect") == 0) {
		WMPropList *xml = WMCreatePLString(introspection), *out = WMCreatePLArray(xml, NULL);

		WMDBusReply(bus, msg, "s", out);
		WMReleasePropList(out);
		WMReleasePropList(xml);
	} else if (iface && strcmp(iface, "org.freedesktop.DBus.Peer") == 0 && strcmp(member, "Ping") == 0)
		WMDBusReply(bus, msg, "", NULL);
	else
		WMDBusReplyError(bus, msg, "org.freedesktop.DBus.Error.UnknownMethod", member);
	WMDBusFreeMessage(msg);
}

static int serve(void)
{
	WMDBus *bus;
	long idleSince = nowMs();
	int i;

	signal(SIGPIPE, SIG_IGN);
	bus = WMDBusOpenSession();
	if (bus == NULL) {
		fprintf(stderr, "%s: no D-Bus session bus\n", program);
		return 1;
	}
	if (!WMDBusRequestName(bus, BUS_NAME)) {
		fprintf(stderr, "%s: %s is taken (already running?)\n", program, BUS_NAME);
		return 1;
	}
	for (;;) {
		struct pollfd fds[MAX_SESSIONS + 1];
		Session *of[MAX_SESSIONS + 1];
		int n = 1, timeout = -1, ready;

		fds[0].fd = WMDBusFD(bus);
		fds[0].events = POLLIN;
		for (i = 0; i < sessionCount; i++)
			if (sessions[i].fd >= 0) {
				fds[n].fd = sessions[i].fd;
				fds[n].events = POLLIN;
				of[n++] = &sessions[i];
			}
		if (sessionCount == 0) {
			long left = IDLE_EXIT_MS - (nowMs() - idleSince);

			if (left <= 0)
				break;	/* the bus starts it again when it is asked */
			timeout = (int)left;
		}
		if (WMDBusQueued(bus) > 0)
			timeout = 0;
		ready = poll(fds, (nfds_t)n, timeout);
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready < 0)
			break;
		/* the children first, from the last: a session forgotten moves the last into its place */
		for (i = n - 1; i > 0; i--)
			if (fds[i].revents & (POLLIN | POLLHUP | POLLERR))
				childOutput(bus, of[i]);
		if (fds[0].revents & (POLLHUP | POLLERR) && !(fds[0].revents & POLLIN) && WMDBusQueued(bus) == 0)
			break;
		if ((fds[0].revents & POLLIN) || WMDBusQueued(bus) > 0) {
			WMDBusMessage *msg = WMDBusRead(bus);

			if (msg == NULL)
				break;	/* the bus is gone */
			dispatch(bus, msg);
		}
		if (sessionCount > 0 || ready > 0)
			idleSince = nowMs();
	}
	while (sessionCount > 0)
		forgetSession(&sessions[0]);
	WMDBusClose(bus);
	return 0;
}

static void usage(FILE *f)
{
	fprintf(f, "usage: %s\n"
		   "       %s --choose [--monitors] [--windows] [--cursor] [--app NAME]\n"
		   "       %s --stream monitor NAME|window IDENTIFIER [--cursor] [--fps N]\n\n"
		   "Waymaker's screen cast for xdg-desktop-portal (org.freedesktop.impl.portal.ScreenCast),\n"
		   "started by the session bus. --choose asks what to share (libwings' panel) and prints it;\n"
		   "--stream gives a monitor or a window to PipeWire and prints its node.\n",
		program, program, program);
}

int main(int argc, char **argv)
{
	int i;

	if (argc < 2)
		return serve();
	if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
		usage(stdout);
		return 0;
	}
	if (strcmp(argv[1], "--choose") == 0) {
		int allow = 0, cursor = 0;
		const char *app = NULL;

		for (i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--monitors") == 0)
				allow |= WMSourceAllowMonitors;
			else if (strcmp(argv[i], "--windows") == 0)
				allow |= WMSourceAllowWindows;
			else if (strcmp(argv[i], "--cursor") == 0)
				cursor = 1;
			else if (strcmp(argv[i], "--app") == 0 && i + 1 < argc)
				app = argv[++i];
		}
		if (allow == 0)
			allow = WMSourceAllowMonitors | WMSourceAllowWindows;
		WMSetApplicationID("wmcast");
		WMInitializeApplication("WMCast", &argc, argv);
		return choose(allow, cursor, app);
	}
	if (strcmp(argv[1], "--stream") == 0 && argc >= 4) {
		int cursor = 0, fps = DEFAULT_FPS;

		for (i = 4; i < argc; i++) {
			if (strcmp(argv[i], "--cursor") == 0)
				cursor = 1;
			else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc)
				fps = atoi(argv[++i]);
		}
		if (strcmp(argv[2], "monitor") != 0 && strcmp(argv[2], "window") != 0) {
			usage(stderr);
			return EXIT_FAILED;
		}
		return streamSource(argv[2], argv[3], cursor, fps);
	}
	usage(stderr);
	return EXIT_FAILED;
}
