/*
 * pipewire.h -- a video source for PipeWire, speaking its native protocol
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMCAST_PIPEWIRE_H
#define WMCAST_PIPEWIRE_H

#include <stdint.h>

#define PW_NO_ID 0xffffffffu

typedef struct PWSource PWSource;

/* a buffer of the node: its pixels (32-bit BGRx, stride bytes a row) and, when the consumer
 * took DMA-BUF, the dmabuf they are in (-1 otherwise) */
typedef struct PWBuffer {
	unsigned char *data;
	int stride;
	int dmaFd;
} PWBuffer;

/*
 * Each cycle of the graph: the index of the buffer to send (its pixels
 * written by the caller, see pw_source_buffers), -1 when there is nothing
 * new to send.
 */
typedef int PWFillProc(void *data);
/* the buffers are about to go (another format, other buffers, the end): the
 * last chance to read them */
typedef void PWGoneProc(void *data);

/* connects to the PipeWire daemon of the session and makes a node there that gives
 * width x height video at fps at most, as DMA-BUF (linear) first when dmabuf, else (or
 * when the consumer does not take it) in shared memory; NULL and *error on failure */
PWSource *pw_source_open(const char *name, const char *description, int width, int height, int fps, int dmabuf,
			 PWFillProc *fill, PWGoneProc *gone, void *data, const char **error);
void pw_source_close(PWSource *s);

/* the connection to the daemon (its messages), and the graph's wake-ups (-1 until known) */
int pw_source_fd(PWSource *s);
int pw_source_rt_fd(PWSource *s);
/* the connection readable: its messages handled; 0 when the daemon is gone or refused (*error) */
int pw_source_dispatch(PWSource *s, const char **error);
/* the graph woke the node: one cycle (a frame given when fill has one) */
void pw_source_process(PWSource *s);

/* the node's global id, PW_NO_ID until the daemon said it */
uint32_t pw_source_node_id(PWSource *s);
/* a consumer is linked and runs: frames are wanted */
int pw_source_streaming(PWSource *s);
/* the buffers the daemon gave (at most max), 0 while there are none */
int pw_source_buffers(PWSource *s, PWBuffer *out, int max);
/* changes each time the buffers are made again */
unsigned pw_source_buffers_serial(PWSource *s);
/* around the processor's reads and writes of a buffer's pixels (a dmabuf's caches) */
void pw_source_cpu_begin(PWSource *s, int index);
void pw_source_cpu_end(PWSource *s, int index);
/* the size the consumer took */
void pw_source_size(PWSource *s, int *width, int *height);
/* the state of the node in the graph on the standard error (WMCAST_DEBUG) */
void pw_source_debug(PWSource *s);

#endif
