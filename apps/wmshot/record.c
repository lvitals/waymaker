/*
 * record.c -- the screen recorded to a file (wmshot --record FILE)
 *
 * The frames come from capture.c (ext-image-copy-capture, the latest
 * picture every 1/fps second). They go to ffmpeg when it is installed,
 * raw RGBA through a pipe, the format of the file chosen by ffmpeg from
 * its name (.mp4, .webm, .mkv...); without ffmpeg, or for a file named
 * .y4m, wmshot writes YUV4MPEG2 itself (4:2:0, BT.601), which every
 * player and editor reads, and ffmpeg turns into anything later.
 *
 * The recording ends after --duration seconds, or with Ctrl+C, SIGINT or
 * SIGTERM (pkill -INT wmshot); the file is complete either way. ffmpeg
 * runs in a process group of its own, out of the reach of that signal.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "record.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <WINGs/WUtil.h>

struct ShotRecorder {
	FILE *out;	/* the y4m file, or the pipe to ffmpeg */
	pid_t ffmpeg;
	int width, height, fps;
	long frames, limit;	/* limit: the frames of --duration; 0: none */
	unsigned char *planes;	/* y4m: Y, U, V of one frame */
	RImage *scaled;	/* a frame of another size brought to the first one's */
};

static int haveFfmpeg(void)
{
	char *p = wfindfile(getenv("PATH"), "ffmpeg");

	if (p == NULL)
		return 0;
	wfree(p);
	return 1;
}

static int endsWith(const char *s, const char *tail)
{
	size_t n = strlen(s), m = strlen(tail);

	return n >= m && strcasecmp(s + n - m, tail) == 0;
}

static pid_t startFfmpeg(const char *path, int w, int h, int fps, FILE **pipeOut)
{
	char size[32], rate[16];
	int fds[2];
	pid_t pid;

	snprintf(size, sizeof(size), "%dx%d", w, h);
	snprintf(rate, sizeof(rate), "%d", fps);
	if (pipe(fds) != 0)
		return -1;
	pid = fork();
	if (pid == 0) {
		/* a group of its own: the SIGINT that ends the recording (Ctrl+C, ScreenRecordKey) is
		 * wmshot's alone, and ffmpeg ends the file when the pipe closes */
		setpgid(0, 0);
		dup2(fds[0], 0);
		close(fds[0]);
		close(fds[1]);
		execlp("ffmpeg", "ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pixel_format",
		       "rgba", "-video_size", size, "-framerate", rate, "-i", "-", "-pix_fmt", "yuv420p", path,
		       (char *)NULL);
		_exit(127);
	}
	close(fds[0]);
	if (pid < 0) {
		close(fds[1]);
		return -1;
	}
	*pipeOut = fdopen(fds[1], "wb");
	return pid;
}

ShotRecorder *shot_recorder_open(const char *path, int width, int height, int fps, double seconds,
				 const char **error)
{
	ShotRecorder *r;

	if (width < 2 || height < 2) {
		*error = N_("nothing to record");
		return NULL;
	}
	r = wmalloc(sizeof(*r));
	memset(r, 0, sizeof(*r));
	r->width = width & ~1;
	r->height = height & ~1;
	r->fps = fps;
	r->limit = seconds > 0 ? (long)(seconds * fps + 0.5) : 0;
	signal(SIGPIPE, SIG_IGN);
	if (!endsWith(path, ".y4m") && haveFfmpeg()) {
		r->ffmpeg = startFfmpeg(path, r->width, r->height, fps, &r->out);
		if (r->ffmpeg < 0 || r->out == NULL) {
			*error = N_("ffmpeg cannot be started");
			wfree(r);
			return NULL;
		}
		return r;
	}
	if (!endsWith(path, ".y4m"))
		fprintf(stderr, "wmshot: no ffmpeg: %s written as YUV4MPEG2 (y4m)\n", path);
	r->out = strcmp(path, "-") == 0 ? stdout : fopen(path, "wb");
	if (r->out == NULL) {
		*error = strerror(errno);
		wfree(r);
		return NULL;
	}
	fprintf(r->out, "YUV4MPEG2 W%d H%d F%d:1 Ip A1:1 C420jpeg XYSCSS=420JPEG\n", r->width, r->height, fps);
	r->planes = wmalloc((size_t)r->width * (size_t)r->height * 3 / 2);
	return r;
}

/* BT.601, the levels of video (16-235), the chroma of each 2x2 square averaged */
static void toYUV420(const RImage *img, int w, int h, unsigned char *planes)
{
	unsigned char *Y = planes, *U = planes + (size_t)w * (size_t)h, *V = U + (size_t)(w / 2) * (size_t)(h / 2);
	int bpp = img->format == RRGBAFormat ? 4 : 3, x, y;

	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++) {
			const unsigned char *p = img->data + ((size_t)y * (size_t)img->width + (size_t)x) * (size_t)bpp;

			Y[(size_t)y * (size_t)w + (size_t)x] = (unsigned char)((66 * p[0] + 129 * p[1] + 25 * p[2] + 128) / 256 + 16);
		}
	for (y = 0; y < h / 2; y++)
		for (x = 0; x < w / 2; x++) {
			int r = 0, g = 0, b = 0, dy, dx;

			for (dy = 0; dy < 2; dy++)
				for (dx = 0; dx < 2; dx++) {
					const unsigned char *p = img->data + ((size_t)(2 * y + dy) * (size_t)img->width +
									      (size_t)(2 * x + dx)) * (size_t)bpp;

					r += p[0];
					g += p[1];
					b += p[2];
				}
			r /= 4;
			g /= 4;
			b /= 4;
			U[(size_t)y * (size_t)(w / 2) + (size_t)x] = (unsigned char)((-38 * r - 74 * g + 112 * b + 128) / 256 + 128);
			V[(size_t)y * (size_t)(w / 2) + (size_t)x] = (unsigned char)((112 * r - 94 * g - 18 * b + 128) / 256 + 128);
		}
}

int shot_recorder_frame(RImage *img, void *data)
{
	ShotRecorder *r = data;
	RImage *frame = img;
	size_t row;
	int y, ok = 1;

	if (r->limit && r->frames >= r->limit)
		return 0;
	if (img->width < r->width || img->height < r->height) {
		/* a window grown smaller: brought to the size the recording started with */
		if (r->scaled)
			RReleaseImage(r->scaled);
		r->scaled = RScaleImage(img, (unsigned)r->width, (unsigned)r->height);
		if (r->scaled == NULL)
			return 0;
		frame = r->scaled;
	}
	if (r->ffmpeg > 0) {
		/* rows of RGBA, the frame's own width cut to the recording's */
		RImage *rgba = frame;

		if (frame->format != RRGBAFormat) {
			rgba = RCreateImage((unsigned)frame->width, (unsigned)frame->height, 1);
			if (rgba == NULL)
				return 0;
			RCombineArea(rgba, frame, 0, 0, (unsigned)frame->width, (unsigned)frame->height, 0, 0);
		}
		row = (size_t)r->width * 4;
		for (y = 0; y < r->height && ok; y++)
			ok = fwrite(rgba->data + (size_t)y * (size_t)rgba->width * 4, 1, row, r->out) == row;
		if (rgba != frame)
			RReleaseImage(rgba);
	} else {
		size_t size = (size_t)r->width * (size_t)r->height * 3 / 2;

		toYUV420(frame, r->width, r->height, r->planes);
		ok = fputs("FRAME\n", r->out) >= 0 && fwrite(r->planes, 1, size, r->out) == size;
	}
	if (!ok)
		return 0;
	r->frames++;
	return !(r->limit && r->frames >= r->limit);
}

int shot_recorder_close(ShotRecorder *r)
{
	int ok = 1, status;

	if (r == NULL)
		return 0;
	if (r->out && r->out != stdout && fclose(r->out) != 0)
		ok = 0;
	if (r->out == stdout)
		fflush(stdout);
	if (r->ffmpeg > 0) {
		while (waitpid(r->ffmpeg, &status, 0) < 0 && errno == EINTR)
			;
		ok = ok && WIFEXITED(status) && WEXITSTATUS(status) == 0;
	}
	if (r->scaled)
		RReleaseImage(r->scaled);
	wfree(r->planes);
	ok = ok && r->frames > 0;
	wfree(r);
	return ok;
}
