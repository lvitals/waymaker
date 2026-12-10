/*
 * WCapture.h -- the pixels of the monitors (wlr-screencopy), as grim takes them
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCAPTURE_H_
#define _WCAPTURE_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stdint.h>
#include <wraster.h>

#define SHOT_MAX_OUTPUTS 16

typedef struct ShotBox {
	int x, y, width, height;
} ShotBox;

typedef struct ShotOutput {
	char name[64], description[128];
	ShotBox logical;	/* where it is in the layout, in logical pixels */
	int width, height;	/* its mode, in pixels of the device */
	int transform;	/* wl_output's: 0 normal, 1-3 rotated, 4-7 mirrored */
	int scale;
} ShotOutput;

/* connects to the compositor; False (and *error) when it cannot capture */
int shot_connect(const char **error);
void shot_disconnect(void);
int shot_output_count(void);
const ShotOutput *shot_output(int i);
/* the box around every monitor */
ShotBox shot_layout_box(void);
/* the monitor called name, -1 when none */
int shot_find_output(const char *name);

/*
 * The part of the layout under box, in the pixels of the sharpest monitor
 * it touches (*scale: those pixels per logical pixel). Parts no monitor
 * shows are transparent. NULL and *error on failure.
 */
RImage *shot_capture(ShotBox box, int with_cursor, double *scale, const char **error);
/* the compositor captures a window alone (covered, on another workspace) */
int shot_can_capture_windows(void);
/* that window (its identifier in ext-foreign-toplevel-list), at its own pixels */
RImage *shot_capture_window(const char *identifier, int with_cursor, const char **error);

/*
 * A recording: every 1/fps second the latest picture of the box (on one
 * monitor; its sides even) or of the window goes to sink, until sink
 * answers 0, *stop is set or the source stops. 0 and *error on failure.
 */
int shot_record_box(ShotBox box, int with_cursor, int fps, int (*sink)(RImage *, void *), void *data,
		    volatile int *stop, double *scale, const char **error);
int shot_record_window(const char *identifier, int with_cursor, int fps, int (*sink)(RImage *, void *), void *data,
		       volatile int *stop, const char **error);

/*
 * A stream, for a program's own poll loop (a screen cast): the frames of
 * one monitor or one window as the compositor gives them (when something
 * changed). shot_stream_fd in the poll; shot_stream_dispatch when it is
 * readable answers 1 when a new picture is there, kept until
 * shot_stream_next asks the next one; -1 (and *error) when the source
 * stopped. A window resized goes on at its new size.
 */
typedef struct ShotStream ShotStream;

ShotStream *shot_stream_monitor(int output, int with_cursor, const char **error);
ShotStream *shot_stream_window(const char *identifier, int with_cursor, const char **error);
int shot_stream_fd(void);
int shot_stream_dispatch(ShotStream *s, const char **error);
/* the picture as the compositor wrote it (a wl_shm format; turned by transform) */
const unsigned char *shot_stream_pixels(ShotStream *s, int *width, int *height, int *stride, unsigned *format,
					int *transform);
/* the picture upright, RGBA: new */
RImage *shot_stream_image(ShotStream *s);
void shot_stream_next(ShotStream *s);
/*
 * Zero copy: the frames captured straight into the caller's linear
 * dmabufs (each of the session's size, in shot_stream_dmabuf_format, a
 * DRM format; 0 when the session takes none). shot_stream_wrap makes a
 * buffer of one, shot_stream_into captures the next frame into it (in
 * place of shot_stream_next; 0: into the stream's own again), and
 * shot_stream_buffer says the buffer a frame came in: 0 when the
 * compositor put it in the stream's own (the caller's no longer fits,
 * or was refused).
 */
unsigned shot_stream_dmabuf_format(ShotStream *s);
uint32_t shot_stream_wrap(ShotStream *s, int dmaFd, int stride);
void shot_stream_unwrap(ShotStream *s, uint32_t buffer);
void shot_stream_into(ShotStream *s, uint32_t buffer);
uint32_t shot_stream_buffer(ShotStream *s);
void shot_stream_free(ShotStream *s);

/* --- the pieces, for the tests ------------------------------------------- */

/* the buffer of a monitor (32-bit pixels of a wl_shm format) as it shows,
 * turned by its transform and upright: a new RGBA image */
RImage *shot_orient(const unsigned char *data, int width, int height, int stride, unsigned format, int transform,
		    int y_invert);
/* intersection; False when empty */
int shot_box_intersect(ShotBox a, ShotBox b, ShotBox *out);
/* "X,Y WxH" (slurp's format) */
int shot_parse_geometry(const char *text, ShotBox *box);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
