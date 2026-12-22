/*
 * pipewire.c -- a video source for PipeWire, speaking its native protocol
 *
 * No libpipewire: the protocol is spoken here, on the daemon's socket
 * ($XDG_RUNTIME_DIR/pipewire-0). A message is a header of four 32-bit
 * words (the object, the opcode << 24 | the size, a sequence number, how
 * many file descriptors came with it) and a body that is one SPA POD
 * structure; file descriptors travel as SCM_RIGHTS and a POD Fd holds
 * the index of one among those of its message.
 *
 * The source is a client-node: the core makes it (create_object
 * "client-node"), it says it has one output port and what that port
 * gives (raw video, BGRx, its size, at most fps), and the daemon does the
 * rest: the session manager links it to the program that asked for the
 * screen, the format is set on the port, the daemon allocates the buffers
 * (shared memory) and tells where they are.
 *
 * DMA-BUF: offered first (BGRx, the linear modifier, mandatory) when the
 * caller can fill dmabufs. A consumer that takes it makes the port say it
 * allocates (CAN_ALLOC_BUFFERS): the daemon sends buffers with their metas
 * and chunks but no data, a memfd is made for each, a dmabuf over it
 * (/dev/udmabuf: plain memory, linear), and port_buffers gives them back.
 *
 * The graph is driven by another node (node.want-driver: the daemon's
 * dummy driver when nothing else drives a video graph). Each cycle it
 * wakes this node through an eventfd; the node puts a buffer in the io
 * area of each link (status HAVE_DATA and the buffer's id, in the half of
 * an async area the consumer reads at the next cycle), marks its own
 * activation finished and wakes the nodes that wait on it (their pending
 * count down to zero: their eventfd written). The activations are
 * shared memory too; they are changed with the compiler's atomic
 * builtins, as other processes change them at the same time.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _GNU_SOURCE
#define __BSD_VISIBLE 1	/* SOCK_CLOEXEC, CMSG_SPACE, MSG_DONTWAIT: the BSDs hide them from POSIX programs */
#include "pipewire.h"

#include <errno.h>
#include <fcntl.h>
#ifdef __linux__
#include <linux/dma-buf.h>
#include <linux/udmabuf.h>
#define HAVE_UDMABUF 1	/* elsewhere: no DMA-BUF offered, shared memory alone */
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* --- the numbers of the protocol (spa/ and pipewire/ headers) ---------------------- */

#define POD_NONE 1
#define POD_BOOL 2
#define POD_ID 3
#define POD_INT 4
#define POD_LONG 5
#define POD_STRING 8
#define POD_RECTANGLE 10
#define POD_FRACTION 11
#define POD_STRUCT 14
#define POD_OBJECT 15
#define POD_FD 18
#define POD_CHOICE 19

#define CHOICE_NONE 0
#define CHOICE_RANGE 1
#define CHOICE_ENUM 3
#define CHOICE_FLAGS 4

#define OBJ_FORMAT 0x40003
#define OBJ_BUFFERS 0x40004
#define OBJ_META 0x40005
#define OBJ_IO 0x40006

#define PARAM_ENUM_FORMAT 3
#define PARAM_FORMAT 4
#define PARAM_BUFFERS 5
#define PARAM_META 6
#define PARAM_IO 7

#define FORMAT_MEDIA_TYPE 1
#define FORMAT_MEDIA_SUBTYPE 2
#define FORMAT_VIDEO_FORMAT 0x20001
#define FORMAT_VIDEO_MODIFIER 0x20002
#define FORMAT_VIDEO_SIZE 0x20003
#define FORMAT_VIDEO_FRAMERATE 0x20004
#define FORMAT_VIDEO_MAX_FRAMERATE 0x20005
#define MEDIA_VIDEO 2
#define SUBTYPE_RAW 1
#define VIDEO_BGRX 8
#define VIDEO_BGRA 12

#define BUFFERS_BUFFERS 1
#define BUFFERS_BLOCKS 2
#define BUFFERS_SIZE 3
#define BUFFERS_STRIDE 4
#define BUFFERS_DATATYPE 6
#define META_TYPE 1
#define META_SIZE 2
#define META_HEADER 1
#define IO_ID 1
#define IO_SIZE 2

#define DATA_MEMPTR 1
#define DATA_MEMFD 2
#define DATA_DMABUF 3
#define DATA_MEMID 4
#define DATA_FLAG_READABLE 1
#define DATA_FLAG_MAPPABLE 8

#define PROP_FLAG_MANDATORY 8	/* both sides have it, or the format does not match */
#define MOD_LINEAR 0
#define BUFFERS_FLAG_ALLOC 1	/* the node makes the buffers' data itself */
#define PORT_FLAG_CAN_ALLOC_BUFFERS 4

#define IO_BUFFERS 1
#define IO_ASYNC_BUFFERS 10

#define COMMAND_SUSPEND 0
#define COMMAND_PAUSE 1
#define COMMAND_START 2

#define STATUS_NEED_DATA 1
#define STATUS_HAVE_DATA 2

#define PARAM_INFO_SERIAL 1
#define PARAM_INFO_READ 2
#define PARAM_INFO_WRITE 4

#define NODE_FLAG_RT 1

/* the objects of the connection: the core and the client are there from the start */
#define CORE_ID 0
#define CLIENT_ID 1
#define NODE_PROXY_ID 2

#define CORE_HELLO 1
#define CORE_SYNC 2
#define CORE_PONG 3
#define CORE_CREATE_OBJECT 6
#define CORE_VERSION 4

#define CORE_EV_INFO 0
#define CORE_EV_DONE 1
#define CORE_EV_PING 2
#define CORE_EV_ERROR 3
#define CORE_EV_BOUND_ID 5
#define CORE_EV_ADD_MEM 6
#define CORE_EV_REMOVE_MEM 7
#define CORE_EV_BOUND_PROPS 8

#define CLIENT_UPDATE_PROPERTIES 2

#define NODE_UPDATE 2
#define NODE_PORT_UPDATE 3
#define NODE_SET_ACTIVE 4
#define NODE_PORT_BUFFERS 6
#define NODE_VERSION 6
#define NODE_UPDATE_PARAMS 1
#define NODE_UPDATE_INFO 2

#define NODE_EV_TRANSPORT 0
#define NODE_EV_SET_IO 2
#define NODE_EV_COMMAND 4
#define NODE_EV_PORT_SET_PARAM 7
#define NODE_EV_PORT_USE_BUFFERS 8
#define NODE_EV_PORT_SET_IO 9
#define NODE_EV_SET_ACTIVATION 10

/* struct pw_node_activation (pipewire/private.h, version 1): the fields used */
#define ACT_STATUS 0
#define ACT_STATE_STATUS 8	/* state[0].status */
#define ACT_STATE_PENDING 16	/* state[0].pending */
#define ACT_SIGNAL_TIME 32
#define ACT_AWAKE_TIME 40
#define ACT_FINISH_TIME 48
#define ACT_CLIENT_VERSION 540
#define ACT_SERVER_VERSION 544
#define ACT_ACTIVE_DRIVER 548	/* active_driver_id */
#define CLOCK_ID 4	/* struct spa_io_position: clock.id */
#define CLOCK_CYCLE 148	/* clock.cycle */
#define IO_POSITION 7
#define ACT_NOT_TRIGGERED 0
#define ACT_TRIGGERED 1
#define ACT_AWAKE 2
#define ACT_FINISHED 3
#define ACT_INACTIVE 4

#define MAX_FDS 28
#define MAX_MEMS 128
#define MAX_PEERS 32
#define MAX_IOS 32
#define MAX_BUFFERS 16
#define MAX_METAS 8
#define BUFFERS_WANTED 4

/* --- the PODs: written --------------------------------------------------------------- */

typedef struct Pod {
	unsigned char *data;
	size_t len, cap;
	size_t stack[16];
	int depth;
} Pod;

static void podGrow(Pod *b, size_t n)
{
	if (b->len + n <= b->cap)
		return;
	while (b->len + n > b->cap)
		b->cap = b->cap ? b->cap * 2 : 1024;
	b->data = realloc(b->data, b->cap);
	if (b->data == NULL)
		abort();
}

static void podBytes(Pod *b, const void *p, size_t n)
{
	podGrow(b, n);
	memcpy(b->data + b->len, p, n);
	b->len += n;
}

static void podU32(Pod *b, uint32_t v)
{
	podBytes(b, &v, 4);
}

static void podPad(Pod *b)
{
	static const unsigned char zero[8];

	if (b->len % 8)
		podBytes(b, zero, 8 - b->len % 8);
}

static void podHead(Pod *b, uint32_t size, uint32_t type)
{
	podU32(b, size);
	podU32(b, type);
}

static void podInt(Pod *b, int32_t v)
{
	podHead(b, 4, POD_INT);
	podBytes(b, &v, 4);
	podPad(b);
}

static void podId(Pod *b, uint32_t v)
{
	podHead(b, 4, POD_ID);
	podU32(b, v);
	podPad(b);
}

static void podBool(Pod *b, int v)
{
	podHead(b, 4, POD_BOOL);
	podU32(b, v ? 1 : 0);
	podPad(b);
}

static void podLong(Pod *b, int64_t v)
{
	podHead(b, 8, POD_LONG);
	podBytes(b, &v, 8);
}

/* the index of a file descriptor among those sent with the message */
static void podFd(Pod *b, int64_t index)
{
	podHead(b, 8, POD_FD);
	podBytes(b, &index, 8);
}

static void podString(Pod *b, const char *s)
{
	size_t n = strlen(s) + 1;

	podHead(b, (uint32_t)n, POD_STRING);
	podBytes(b, s, n);
	podPad(b);
}

static void podRect(Pod *b, uint32_t w, uint32_t h)
{
	podHead(b, 8, POD_RECTANGLE);
	podU32(b, w);
	podU32(b, h);
}

static void podFraction(Pod *b, uint32_t num, uint32_t denom)
{
	podHead(b, 8, POD_FRACTION);
	podU32(b, num);
	podU32(b, denom);
}

static void podPush(Pod *b, uint32_t type)
{
	b->stack[b->depth++] = b->len;
	podHead(b, 0, type);
}

static void podPushObject(Pod *b, uint32_t type, uint32_t id)
{
	podPush(b, POD_OBJECT);
	podU32(b, type);
	podU32(b, id);
}

static void podPop(Pod *b)
{
	size_t at = b->stack[--b->depth];
	uint32_t size = (uint32_t)(b->len - at - 8);

	memcpy(b->data + at, &size, 4);
}

static void podPropFlags(Pod *b, uint32_t key, uint32_t flags)
{
	podU32(b, key);
	podU32(b, flags);
}

static void podProp(Pod *b, uint32_t key)
{
	podPropFlags(b, key, 0);
}

/* a choice of n values of one type, each of size bytes */
static void podChoice(Pod *b, uint32_t choice, uint32_t type, uint32_t size, const void *values, int n)
{
	podHead(b, (uint32_t)(16 + size * (uint32_t)n), POD_CHOICE);
	podU32(b, choice);
	podU32(b, 0);
	podHead(b, size, type);
	podBytes(b, values, size * (size_t)n);
	podPad(b);
}

static void podDict(Pod *b, const char *const *items)
{
	int n;

	for (n = 0; items[2 * n]; n++)
		;
	podPush(b, POD_STRUCT);
	podInt(b, n);
	for (n = 0; items[2 * n]; n++) {
		podString(b, items[2 * n]);
		podString(b, items[2 * n + 1]);
	}
	podPop(b);
}

/* --- the PODs: read ------------------------------------------------------------------ */

typedef struct Prs {
	const unsigned char *p, *end;
	int bad;
} Prs;

/* the next POD: its body, its type and size; NULL (and bad) past the end */
static const unsigned char *prsNext(Prs *r, uint32_t *type, uint32_t *size)
{
	uint32_t s, t;
	const unsigned char *body;

	if (r->bad || r->end - r->p < 8) {
		r->bad = 1;
		return NULL;
	}
	memcpy(&s, r->p, 4);
	memcpy(&t, r->p + 4, 4);
	body = r->p + 8;
	if ((size_t)(r->end - body) < s) {
		r->bad = 1;
		return NULL;
	}
	r->p = body + ((s + 7u) & ~7u);
	if (r->p > r->end)
		r->p = r->end;
	*type = t;
	*size = s;
	return body;
}

static uint32_t prsU32(Prs *r)
{
	uint32_t t, s, v = 0;
	const unsigned char *b = prsNext(r, &t, &s);

	if (b && s >= 4 && (t == POD_INT || t == POD_ID || t == POD_BOOL))
		memcpy(&v, b, 4);
	else
		r->bad = 1;
	return v;
}

static int64_t prsLong(Prs *r)
{
	uint32_t t, s;
	int64_t v = 0;
	const unsigned char *b = prsNext(r, &t, &s);

	if (b && s >= 8 && (t == POD_LONG || t == POD_FD))
		memcpy(&v, b, 8);
	else
		r->bad = 1;
	return v;
}

/* the whole POD (header and body) and its size, for an object kept as it is */
static const unsigned char *prsPod(Prs *r, uint32_t *type, uint32_t *total)
{
	const unsigned char *start = r->p;
	uint32_t s;

	if (prsNext(r, type, &s) == NULL)
		return NULL;
	*total = 8 + s;
	return start;
}

/* into a structure */
static Prs prsStruct(Prs *r)
{
	Prs in = { NULL, NULL, 1 };
	uint32_t t, s;
	const unsigned char *b = prsNext(r, &t, &s);

	if (b && t == POD_STRUCT) {
		in.p = b;
		in.end = b + s;
		in.bad = 0;
	} else {
		r->bad = 1;
	}
	return in;
}

/* a property of an object (whole POD at obj): its value's body, type and size; the first
 * value of a choice */
static const unsigned char *objectProp(const unsigned char *obj, uint32_t key, uint32_t *type, uint32_t *size)
{
	uint32_t osize, k, vs, vt;
	const unsigned char *p, *end;

	memcpy(&osize, obj, 4);
	p = obj + 16;	/* the header, the object's type and id */
	end = obj + 8 + osize;
	while (end - p >= 16) {
		memcpy(&k, p, 4);
		memcpy(&vs, p + 8, 4);
		memcpy(&vt, p + 12, 4);
		if ((size_t)(end - p - 16) < vs)
			return NULL;
		if (k == key) {
			const unsigned char *v = p + 16;

			if (vt == POD_CHOICE && vs >= 16) {
				memcpy(&vt, v + 12, 4);
				memcpy(size, v + 8, 4);
				*type = vt;
				return v + 16;
			}
			*type = vt;
			*size = vs;
			return v;
		}
		p += 16 + ((vs + 7u) & ~7u);
	}
	return NULL;
}

/* --- the connection ------------------------------------------------------------------ */

typedef struct Mem {
	uint32_t id;
	int fd;
} Mem;

typedef struct Map {
	unsigned char *base;	/* as mmap gave it */
	size_t len;
	unsigned char *ptr;	/* the offset asked */
} Map;

typedef struct Peer {
	uint32_t id;
	Map map;
	int fd;
} Peer;

typedef struct Io {
	uint32_t mix;
	Map map;
	uint32_t size;
} Io;

typedef struct Buffer {
	Map map;	/* its metas, its chunk, and its data when MemPtr */
	Map dataMap;	/* its data when in a memory of its own */
	unsigned char *data, *chunk, *header;
	uint32_t maxsize;
	int stride;
	int memFd, dmaFd;	/* made here (DMA-BUF): the memfd, the dmabuf over it; -1 otherwise */
} Buffer;

struct PWSource {
	int fd;
	Pod out;
	int outFds[MAX_FDS], noutFds;
	uint32_t seq;
	unsigned char *in;
	size_t inLen, inCap;
	int inFds[MAX_FDS * 4], ninFds;

	uint32_t nodeId;
	char name[128], description[256];
	int width, height, fps;
	PWFillProc *fill;
	PWGoneProc *gone;
	void *fillData;
	int dmabufOffered;	/* DMA-BUF offered first */
	int dmabuf;	/* the format set is the DMA-BUF one: the buffers are made here */
	unsigned buffersSerial;

	Mem mems[MAX_MEMS];
	int nmems;
	Map activation;
	Map position;	/* the driver's (SPA_IO_Position): its clock, its cycle */
	int rtRead, rtWrite;
	Peer peers[MAX_PEERS];
	int npeers;
	Io ios[MAX_IOS];
	int nios;
	Buffer buffers[MAX_BUFFERS];
	int nbuffers;
	uint64_t frames;

	unsigned char *format;	/* the Format set, as it came; NULL: none */
	uint32_t formatSize;
	uint32_t serialFormat, serialBuffers;
	int started;
	const char *error;
};

static void closeFd(int *fd)
{
	if (*fd >= 0)
		close(*fd);
	*fd = -1;
}

static void unmap(Map *m)
{
	if (m->base)
		munmap(m->base, m->len);
	memset(m, 0, sizeof(*m));
}

static int memFd(PWSource *s, uint32_t id)
{
	int i;

	for (i = 0; i < s->nmems; i++)
		if (s->mems[i].id == id)
			return s->mems[i].fd;
	return -1;
}

/* a part of a memory of the daemon, mapped */
static int mapFd(int fd, uint32_t offset, uint32_t size, Map *m)
{
	long page = sysconf(_SC_PAGESIZE);
	uint32_t start = (uint32_t)(offset - offset % (uint32_t)page);
	void *p;

	memset(m, 0, sizeof(*m));
	if (fd < 0 || size == 0)
		return 0;
	m->len = size + (offset - start);
	p = mmap(NULL, m->len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, start);
	if (p == MAP_FAILED) {
		m->len = 0;
		return 0;
	}
	m->base = p;
	m->ptr = m->base + (offset - start);
	return 1;
}

static int mapMem(PWSource *s, uint32_t id, uint32_t offset, uint32_t size, Map *m)
{
	return mapFd(memFd(s, id), offset, size, m);
}

/* a message begun: its body is built in s->out after a header written at the end */
static size_t begin(PWSource *s)
{
	size_t at = s->out.len;

	podGrow(&s->out, 16);
	s->out.len += 16;
	return at;
}

static void end(PWSource *s, size_t at, uint32_t id, uint32_t opcode, int nfds)
{
	uint32_t h[4];

	h[0] = id;
	h[1] = opcode << 24 | (uint32_t)(s->out.len - at - 16);
	h[2] = s->seq++;
	h[3] = (uint32_t)nfds;
	memcpy(s->out.data + at, h, sizeof(h));
}

static int flush(PWSource *s)
{
	size_t done = 0;

	while (done < s->out.len) {
		struct iovec iov = { s->out.data + done, s->out.len - done };
		struct msghdr msg;
		union {
			char buf[CMSG_SPACE(sizeof(int) * MAX_FDS)];
			struct cmsghdr align;
		} ctl;
		ssize_t n;

		memset(&msg, 0, sizeof(msg));
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		if (s->noutFds > 0) {
			struct cmsghdr *c;

			memset(&ctl, 0, sizeof(ctl));
			msg.msg_control = ctl.buf;
			msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)s->noutFds);
			c = CMSG_FIRSTHDR(&msg);
			c->cmsg_level = SOL_SOCKET;
			c->cmsg_type = SCM_RIGHTS;
			c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)s->noutFds);
			memcpy(CMSG_DATA(c), s->outFds, sizeof(int) * (size_t)s->noutFds);
		}
		n = sendmsg(s->fd, &msg, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return 0;
		}
		s->noutFds = 0;
		done += (size_t)n;
	}
	s->out.len = 0;
	return 1;
}

/* --- what the source says ------------------------------------------------------------ */

/* the stride of a row made here: as GPUs like them */
static int dmabufStride(PWSource *s)
{
	return (s->width * 4 + 255) & ~255;
}

/* what the port gives: with a modifier (linear: DMA-BUF), BGRx alone, whose pixels are
 * the compositor's XRGB8888; or without (shared memory) */
static void enumFormat(PWSource *s, Pod *b, int modifier)
{
	uint32_t formats[3] = { VIDEO_BGRX, VIDEO_BGRX, VIDEO_BGRA };
	uint32_t rates[6] = { (uint32_t)s->fps, 1, 1, 1, (uint32_t)s->fps, 1 };

	podPushObject(b, OBJ_FORMAT, PARAM_ENUM_FORMAT);
	podProp(b, FORMAT_MEDIA_TYPE);
	podId(b, MEDIA_VIDEO);
	podProp(b, FORMAT_MEDIA_SUBTYPE);
	podId(b, SUBTYPE_RAW);
	podProp(b, FORMAT_VIDEO_FORMAT);
	if (modifier) {
		podId(b, VIDEO_BGRX);
		podPropFlags(b, FORMAT_VIDEO_MODIFIER, PROP_FLAG_MANDATORY);
		podLong(b, MOD_LINEAR);
	} else {
		podChoice(b, CHOICE_ENUM, POD_ID, 4, formats, 3);
	}
	podProp(b, FORMAT_VIDEO_SIZE);
	podRect(b, (uint32_t)s->width, (uint32_t)s->height);
	podProp(b, FORMAT_VIDEO_FRAMERATE);
	podFraction(b, 0, 1);	/* a variable rate: a frame when something changed */
	podProp(b, FORMAT_VIDEO_MAX_FRAMERATE);
	podChoice(b, CHOICE_RANGE, POD_FRACTION, 8, rates, 3);
	podPop(b);
}

static void bufferParams(PWSource *s, Pod *b)
{
	int32_t counts[3] = { BUFFERS_WANTED, 2, MAX_BUFFERS };
	int32_t types[2] = { (1 << DATA_MEMPTR) | (1 << DATA_MEMFD), 0 };
	int stride = s->width * 4;

	if (s->dmabuf) {
		/* made here: the one the compositor writes, the one ready, the two the consumer may read */
		counts[0] = 6;
		counts[1] = 4;
		types[0] = 1 << DATA_DMABUF;
		stride = dmabufStride(s);
	}

	podPushObject(b, OBJ_BUFFERS, PARAM_BUFFERS);
	podProp(b, BUFFERS_BUFFERS);
	podChoice(b, CHOICE_RANGE, POD_INT, 4, counts, 3);
	podProp(b, BUFFERS_BLOCKS);
	podInt(b, 1);
	podProp(b, BUFFERS_SIZE);
	podInt(b, stride * s->height);
	podProp(b, BUFFERS_STRIDE);
	podInt(b, stride);
	podProp(b, BUFFERS_DATATYPE);
	types[1] = types[0];
	podChoice(b, CHOICE_FLAGS, POD_INT, 4, types, 2);
	podPop(b);
}

static void metaParams(Pod *b)
{
	podPushObject(b, OBJ_META, PARAM_META);
	podProp(b, META_TYPE);
	podId(b, META_HEADER);
	podProp(b, META_SIZE);
	podInt(b, 32);	/* struct spa_meta_header */
	podPop(b);
}

static void ioParams(Pod *b)
{
	podPushObject(b, OBJ_IO, PARAM_IO);
	podProp(b, IO_ID);
	podId(b, IO_BUFFERS);
	podProp(b, IO_SIZE);
	podInt(b, 8);	/* struct spa_io_buffers */
	podPop(b);
}

/* the port: what it can give, and once a format is set, that format and its buffers */
static void portUpdate(PWSource *s)
{
	Pod *b = &s->out;
	size_t at = begin(s);
	int nparams = (s->format ? 5 : 3) + (s->dmabufOffered ? 1 : 0);
	const char *const props[] = { "port.name", "video_out", NULL };

	podPush(b, POD_STRUCT);
	podInt(b, 1);	/* direction: output */
	podInt(b, 0);	/* port 0 */
	podInt(b, NODE_UPDATE_PARAMS | NODE_UPDATE_INFO);
	podInt(b, nparams);
	if (s->dmabufOffered)
		enumFormat(s, b, 1);	/* first: the one taken when the consumer can */
	enumFormat(s, b, 0);
	metaParams(b);
	ioParams(b);
	if (s->format) {
		podBytes(b, s->format, s->formatSize);
		podPad(b);
		bufferParams(s, b);
	}
	podPush(b, POD_STRUCT);	/* spa_port_info */
	podLong(b, 0xf);	/* flags, rate, props, params */
	podLong(b, s->dmabuf ? PORT_FLAG_CAN_ALLOC_BUFFERS : 0);
	podInt(b, 0);
	podInt(b, 1);
	podInt(b, 1);
	podString(b, props[0]);
	podString(b, props[1]);
	podInt(b, 5);
	podId(b, PARAM_ENUM_FORMAT);
	podInt(b, PARAM_INFO_READ);
	podId(b, PARAM_META);
	podInt(b, PARAM_INFO_READ);
	podId(b, PARAM_IO);
	podInt(b, PARAM_INFO_READ);
	podId(b, PARAM_FORMAT);
	podInt(b, (int32_t)(PARAM_INFO_WRITE | (s->format ? PARAM_INFO_READ : 0) | s->serialFormat));
	podId(b, PARAM_BUFFERS);
	podInt(b, (int32_t)((s->format ? PARAM_INFO_READ : 0) | s->serialBuffers));
	podPop(b);
	podPop(b);
	end(s, at, NODE_PROXY_ID, NODE_PORT_UPDATE, 0);
}

static void nodeUpdate(PWSource *s)
{
	Pod *b = &s->out;
	size_t at = begin(s);

	podPush(b, POD_STRUCT);
	podInt(b, NODE_UPDATE_PARAMS | NODE_UPDATE_INFO);
	podInt(b, 0);
	podPush(b, POD_STRUCT);	/* spa_node_info */
	podInt(b, 0);	/* inputs at most */
	podInt(b, 1);	/* outputs at most */
	podLong(b, 0x1 | 0x4);	/* flags, params */
	podLong(b, NODE_FLAG_RT);
	podInt(b, 0);	/* props: given at creation */
	podInt(b, 0);	/* params: none on the node */
	podPop(b);
	podPop(b);
	end(s, at, NODE_PROXY_ID, NODE_UPDATE, 0);
}

/* --- the buffers ---------------------------------------------------------------------- */

static void clearBuffers(PWSource *s)
{
	int i;

	if (s->nbuffers > 0 && s->gone)
		s->gone(s->fillData);
	for (i = 0; i < s->nbuffers; i++) {
		unmap(&s->buffers[i].map);
		unmap(&s->buffers[i].dataMap);
		closeFd(&s->buffers[i].memFd);
		closeFd(&s->buffers[i].dmaFd);
	}
	memset(s->buffers, 0, sizeof(s->buffers));
	for (i = 0; i < MAX_BUFFERS; i++)
		s->buffers[i].memFd = s->buffers[i].dmaFd = -1;
	s->nbuffers = 0;
	s->buffersSerial++;
}

/*
 * The data of a buffer made here: a memfd, mapped for the processor, and
 * over it a dmabuf (/dev/udmabuf: plain memory, linear) for the consumer
 * and the compositor. 0 when the system has no udmabuf: the memfd alone.
 */
static int allocData(PWSource *s, Buffer *buf)
{
#ifdef HAVE_UDMABUF
	long page = sysconf(_SC_PAGESIZE);
	size_t size;
	struct udmabuf_create create;
	int dev;

	buf->stride = dmabufStride(s);
	size = (size_t)buf->stride * (size_t)s->height;
	if (page > 0)
		size = (size + (size_t)page - 1) / (size_t)page * (size_t)page;
	buf->memFd = memfd_create("wmcast", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (buf->memFd < 0 || ftruncate(buf->memFd, (off_t)size) != 0 ||
	    fcntl(buf->memFd, F_ADD_SEALS, F_SEAL_SHRINK) != 0 || !mapFd(buf->memFd, 0, (uint32_t)size, &buf->dataMap)) {
		closeFd(&buf->memFd);
		return -1;
	}
	buf->data = buf->dataMap.ptr;
	buf->maxsize = (uint32_t)size;
	dev = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
	if (dev < 0)
		return 0;
	memset(&create, 0, sizeof(create));
	create.memfd = (uint32_t)buf->memFd;
	create.flags = UDMABUF_FLAGS_CLOEXEC;
	create.size = size;
	buf->dmaFd = ioctl(dev, UDMABUF_CREATE, &create);
	close(dev);
	return buf->dmaFd >= 0;
#else
	(void)s;
	(void)buf;
	return -1;
#endif
}

/* the buffers' data made here, told to the daemon (client_node.port_buffers): a dmabuf
 * each, or the memfd when there is no udmabuf */
static void portBuffers(PWSource *s, uint32_t mix, uint32_t n)
{
	Pod *b = &s->out;
	size_t at;
	uint32_t i;

	if (s->out.len)
		flush(s);	/* the fds go with this message alone */
	at = begin(s);
	podPush(b, POD_STRUCT);
	podInt(b, 1);	/* direction: output */
	podInt(b, 0);	/* port 0 */
	podInt(b, (int32_t)mix);
	podInt(b, (int32_t)n);
	for (i = 0; i < n; i++) {
		Buffer *buf = &s->buffers[i];
		int dma = buf->dmaFd >= 0;

		podInt(b, 1);	/* one data */
		podId(b, dma ? DATA_DMABUF : DATA_MEMFD);
		podFd(b, s->noutFds);
		podInt(b, DATA_FLAG_READABLE | DATA_FLAG_MAPPABLE);
		podInt(b, 0);	/* mapoffset */
		podInt(b, (int32_t)buf->maxsize);
		s->outFds[s->noutFds++] = dma ? buf->dmaFd : buf->memFd;
	}
	podPop(b);
	end(s, at, NODE_PROXY_ID, NODE_PORT_BUFFERS, s->noutFds);
	flush(s);
}

static void useBuffers(PWSource *s, Prs *r)
{
	uint32_t n, i, j, flags, mix;
	int alloc, failed = 0;

	(void)prsU32(r);	/* direction */
	(void)prsU32(r);	/* port */
	mix = prsU32(r);
	flags = prsU32(r);
	n = prsU32(r);
	alloc = (flags & BUFFERS_FLAG_ALLOC) != 0;
	clearBuffers(s);
	for (i = 0; i < n && !r->bad; i++) {
		Buffer *buf = i < MAX_BUFFERS ? &s->buffers[i] : NULL;
		uint32_t memId = prsU32(r), offset = prsU32(r), size = prsU32(r), nmetas = prsU32(r), ndatas;
		uint32_t at = 0, metaType[MAX_METAS], metaSize[MAX_METAS];

		for (j = 0; j < nmetas && !r->bad; j++) {
			uint32_t t = prsU32(r), sz = prsU32(r);

			if (j < MAX_METAS) {
				metaType[j] = t;
				metaSize[j] = sz;
			}
		}
		if (buf && !mapMem(s, memId, offset, size, &buf->map))
			buf = NULL;
		for (j = 0; j < nmetas && j < MAX_METAS; j++) {
			if (buf && metaType[j] == META_HEADER && metaSize[j] >= 32)
				buf->header = buf->map.ptr + at;
			at += (metaSize[j] + 7u) & ~7u;
		}
		if (buf)
			buf->chunk = buf->map.ptr + at;	/* the chunk of the first data */
		ndatas = prsU32(r);
		if (alloc && ndatas != 1)
			failed = 1;
		for (j = 0; j < ndatas && !r->bad; j++) {
			uint32_t type = prsU32(r), dataId = prsU32(r), dflags = prsU32(r);
			uint32_t mapoffset = prsU32(r), maxsize = prsU32(r);

			(void)dflags;
			if (buf == NULL || j > 0)
				continue;
			if (alloc) {
				/* type: the kinds the consumer takes; the data is made here */
				if (!(type & (1u << DATA_DMABUF) || type & (1u << DATA_MEMFD)) || allocData(s, buf) < 0)
					failed = 1;
				continue;
			}
			buf->maxsize = maxsize;
			buf->stride = s->width * 4;
			if (type == DATA_MEMPTR && dataId + maxsize <= size)
				buf->data = buf->map.ptr + dataId;
			else if (type == DATA_MEMID && mapMem(s, dataId, mapoffset, maxsize, &buf->dataMap))
				buf->data = buf->dataMap.ptr;
		}
		if (buf == NULL && alloc)
			failed = 1;
		if (buf && buf->data)
			s->nbuffers = (int)i + 1;
	}
	if (alloc) {
		if (failed || r->bad || n > MAX_BUFFERS || s->nbuffers != (int)n) {
			s->error = "PipeWire: the buffers could not be made";
			return;
		}
		portBuffers(s, mix, n);
	}
	if (getenv("WMCAST_DEBUG"))
		fprintf(stderr, "wmcast: %u buffers given, %d mapped, %s\n", n, s->nbuffers,
			alloc ? (s->nbuffers > 0 && s->buffers[0].dmaFd >= 0 ? "dmabufs made here" : "memfds made here")
			      : "shared memory");

}

/* --- the cycle ------------------------------------------------------------------------ */

static uint64_t nowNs(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static uint32_t *act32(unsigned char *a, size_t off)
{
	return (uint32_t *)(void *)(a + off);
}

static uint64_t *act64(unsigned char *a, size_t off)
{
	return (uint64_t *)(void *)(a + off);
}

/* a buffer given to every link: in the half of the io area the consumer reads next */
static int produce(PWSource *s, uint32_t cycle)
{
	uint32_t id = PW_NO_ID, status = STATUS_NEED_DATA;
	int i, index;

	if (s->started && s->format && s->nbuffers > 0 && s->fill &&
	    (index = s->fill(s->fillData)) >= 0 && index < s->nbuffers && s->buffers[index].data) {
		Buffer *b = &s->buffers[index];
		uint32_t size = (uint32_t)(b->stride * s->height);

		if (size <= b->maxsize) {
			uint32_t chunk[4] = { 0, size, (uint32_t)b->stride, 0 };

			memcpy(b->chunk, chunk, sizeof(chunk));
			if (b->header) {
				uint32_t hf[2] = { 0, 0 };
				int64_t pts = (int64_t)nowNs(), dts = 0;
				uint64_t seq = s->frames;

				memcpy(b->header, hf, 8);
				memcpy(b->header + 8, &pts, 8);
				memcpy(b->header + 16, &dts, 8);
				memcpy(b->header + 24, &seq, 8);
			}
			s->frames++;
			id = (uint32_t)index;
			status = STATUS_HAVE_DATA;
		}
	}
	for (i = 0; i < s->nios; i++) {
		Io *io = &s->ios[i];
		uint32_t *slot = (uint32_t *)(void *)io->map.ptr;

		if (slot == NULL)
			continue;
		if (io->size >= 16)
			slot += 2 * ((cycle & 1) ^ 1);
		slot[0] = status;
		slot[1] = id;
	}
	return (int)status;
}

/* the nodes that wait on this one: woken when it was the last they waited for */
static void triggerPeers(PWSource *s, uint64_t now)
{
	int i;

	for (i = 0; i < s->npeers; i++) {
		unsigned char *p = s->peers[i].map.ptr;
		int32_t *pending = (int32_t *)(void *)(p + ACT_STATE_PENDING);
		uint64_t one = 1;

		if (__sync_sub_and_fetch(pending, 1) != 0)
			continue;
		if (*act32(p, ACT_SERVER_VERSION) < 1) {
			*act32(p, ACT_STATUS) = ACT_TRIGGERED;
		} else if (!__sync_bool_compare_and_swap(act32(p, ACT_STATUS), ACT_NOT_TRIGGERED, ACT_TRIGGERED)) {
			continue;
		}
		*act64(p, ACT_SIGNAL_TIME) = now;
		if (write(s->peers[i].fd, &one, sizeof(one)) < 0)
			continue;
	}
}

/*
 * Started: the node is in the graph, its activation FINISHED so that the
 * driver may trigger it; paused: INACTIVE, the driver passes it by, and
 * the nodes waiting on it in the cycle that runs are woken now.
 */
static void setRunning(PWSource *s, int on)
{
	unsigned char *a = s->activation.ptr;
	uint64_t dummy;

	s->started = on;
	if (a == NULL)
		return;
	if (on) {
		while (s->rtRead >= 0 && read(s->rtRead, &dummy, sizeof(dummy)) == (ssize_t)sizeof(dummy))
			;	/* a wake-up from before */
		__sync_lock_test_and_set(act32(a, ACT_STATUS), ACT_FINISHED);
	} else {
		uint32_t old = __sync_lock_test_and_set(act32(a, ACT_STATUS), ACT_INACTIVE);

		if (old == ACT_TRIGGERED || old == ACT_AWAKE)
			triggerPeers(s, nowNs());
	}
}

void pw_source_process(PWSource *s)
{
	unsigned char *a = s->activation.ptr;
	uint64_t cmd, now;
	int status;

	if (s->rtRead < 0 || read(s->rtRead, &cmd, sizeof(cmd)) != (ssize_t)sizeof(cmd) || a == NULL)
		return;
	if (!__sync_bool_compare_and_swap(act32(a, ACT_STATUS), ACT_TRIGGERED, ACT_AWAKE))
		return;
	*act64(a, ACT_AWAKE_TIME) = nowNs();
	status = produce(s, s->position.ptr ? *act32(s->position.ptr, CLOCK_CYCLE) : 0);
	if (getenv("WMCAST_DEBUG") && (s->frames % 30) == 1 && status == STATUS_HAVE_DATA)
		fprintf(stderr, "wmcast: frame %lu, %d peers, %d ios\n", (unsigned long)s->frames, s->npeers, s->nios);
	*act32(a, ACT_STATE_STATUS) = (uint32_t)status;
	now = nowNs();
	if (!__sync_bool_compare_and_swap(act32(a, ACT_STATUS), ACT_AWAKE, ACT_FINISHED))
		return;
	*act64(a, ACT_FINISH_TIME) = now;
	triggerPeers(s, now);
}

/* --- the events ------------------------------------------------------------------------ */

static int takeFd(PWSource *s, const int *fds, int nfds, int64_t index)
{
	int fd;

	(void)s;
	if (index < 0 || index >= nfds)
		return -1;
	fd = fds[index];
	return fd;
}

static void pong(PWSource *s, uint32_t id, uint32_t seq)
{
	size_t at = begin(s);

	podPush(&s->out, POD_STRUCT);
	podInt(&s->out, (int32_t)id);
	podInt(&s->out, (int32_t)seq);
	podPop(&s->out);
	end(s, at, CORE_ID, CORE_PONG, 0);
}

static void coreEvent(PWSource *s, uint32_t opcode, Prs *r, int *fds, int nfds)
{
	uint32_t id, seq, res, type;

	switch (opcode) {
	case CORE_EV_PING:
		id = prsU32(r);
		seq = prsU32(r);
		if (!r->bad)
			pong(s, id, seq);
		break;
	case CORE_EV_ERROR: {
		uint32_t t, sz;
		const unsigned char *msg;
		static char text[256];

		id = prsU32(r);
		seq = prsU32(r);
		res = prsU32(r);
		msg = prsNext(r, &t, &sz);
		snprintf(text, sizeof(text), "PipeWire: object %u: %s (%d)", id,
			 msg && t == POD_STRING ? (const char *)msg : "?", (int)res);
		/* the core's own error ends the connection; a link that failed does not end the node */
		if (id == CORE_ID)
			s->error = text;
		else if (getenv("WMCAST_DEBUG"))
			fprintf(stderr, "%s\n", text);
		break;
	}
	case CORE_EV_BOUND_ID:
	case CORE_EV_BOUND_PROPS:
		id = prsU32(r);
		seq = prsU32(r);	/* the global id */
		if (!r->bad && id == NODE_PROXY_ID)
			s->nodeId = seq;
		break;
	case CORE_EV_ADD_MEM: {
		int64_t index;
		int fd;

		id = prsU32(r);
		type = prsU32(r);
		index = prsLong(r);
		(void)prsU32(r);	/* flags */
		(void)type;
		fd = takeFd(s, fds, nfds, index);
		if (r->bad || fd < 0 || s->nmems >= MAX_MEMS)
			break;
		s->mems[s->nmems].id = id;
		s->mems[s->nmems].fd = fd;
		s->nmems++;
		fds[index] = -1;	/* kept */
		break;
	}
	case CORE_EV_REMOVE_MEM: {
		int i;

		id = prsU32(r);
		for (i = 0; i < s->nmems; i++)
			if (s->mems[i].id == id) {
				closeFd(&s->mems[i].fd);
				s->mems[i] = s->mems[--s->nmems];
				break;
			}
		break;
	}
	}
}

static void setActivation(PWSource *s, Prs *r, int *fds, int nfds)
{
	uint32_t node = prsU32(r);
	int64_t index = prsLong(r);
	uint32_t memId = prsU32(r), offset = prsU32(r), size = prsU32(r);
	int i, fd;

	if (r->bad)
		return;
	for (i = 0; i < s->npeers; i++)
		if (s->peers[i].id == node) {
			unmap(&s->peers[i].map);
			closeFd(&s->peers[i].fd);
			s->peers[i] = s->peers[--s->npeers];
			break;
		}
	fd = takeFd(s, fds, nfds, index);
	if (memId == PW_NO_ID || node == s->nodeId || s->npeers >= MAX_PEERS || fd < 0)
		return;
	if (!mapMem(s, memId, offset, size, &s->peers[s->npeers].map))
		return;
	s->peers[s->npeers].id = node;
	s->peers[s->npeers].fd = fd;
	fds[index] = -1;
	s->npeers++;
}

static void portSetIo(PWSource *s, Prs *r)
{
	uint32_t mix, id, memId, offset, size;
	int i;

	(void)prsU32(r);	/* direction */
	(void)prsU32(r);	/* port */
	mix = prsU32(r);
	id = prsU32(r);
	memId = prsU32(r);
	offset = prsU32(r);
	size = prsU32(r);
	if (r->bad || (id != IO_BUFFERS && id != IO_ASYNC_BUFFERS))
		return;
	for (i = 0; i < s->nios; i++)
		if (s->ios[i].mix == mix) {
			unmap(&s->ios[i].map);
			s->ios[i] = s->ios[--s->nios];
			break;
		}
	if (memId == PW_NO_ID || s->nios >= MAX_IOS || size < 8)
		return;
	if (mapMem(s, memId, offset, size, &s->ios[s->nios].map)) {
		s->ios[s->nios].mix = mix;
		s->ios[s->nios].size = size;
		s->nios++;
	}
}

/* the format the consumer took: its size kept, the buffers it needs said */
static void portSetParam(PWSource *s, Prs *r)
{
	uint32_t id, type, total, t, sz;
	const unsigned char *param, *v;

	(void)prsU32(r);	/* direction */
	(void)prsU32(r);	/* port */
	id = prsU32(r);
	(void)prsU32(r);	/* flags */
	param = prsPod(r, &type, &total);
	if (r->bad || id != PARAM_FORMAT)
		return;
	free(s->format);
	s->format = NULL;
	clearBuffers(s);
	s->dmabuf = 0;
	if (param && type == POD_OBJECT) {
		/* a modifier: the DMA-BUF format (linear, the only one offered) */
		s->dmabuf = s->dmabufOffered && objectProp(param, FORMAT_VIDEO_MODIFIER, &t, &sz) != NULL;
		if ((v = objectProp(param, FORMAT_VIDEO_SIZE, &t, &sz)) && t == POD_RECTANGLE && sz >= 8) {
			uint32_t wh[2];

			memcpy(wh, v, 8);
			if (wh[0] > 0 && wh[1] > 0) {
				s->width = (int)wh[0];
				s->height = (int)wh[1];
			}
		}
		s->format = malloc(total);
		if (s->format) {
			memcpy(s->format, param, total);
			s->formatSize = total;
		}
	}
	s->serialFormat ^= PARAM_INFO_SERIAL;
	s->serialBuffers ^= PARAM_INFO_SERIAL;
	portUpdate(s);
}

static void nodeEvent(PWSource *s, uint32_t opcode, Prs *r, int *fds, int nfds)
{
	switch (opcode) {
	case NODE_EV_SET_IO: {
		/* the driver's position: this node runs under that driver from now on */
		uint32_t id = prsU32(r), memId = prsU32(r), offset = prsU32(r), size = prsU32(r);

		if (r->bad || id != IO_POSITION)
			break;
		unmap(&s->position);
		if (memId != PW_NO_ID && size >= CLOCK_CYCLE + 4 && mapMem(s, memId, offset, size, &s->position) &&
		    s->activation.ptr)
			*act32(s->activation.ptr, ACT_ACTIVE_DRIVER) = *act32(s->position.ptr, CLOCK_ID);
		break;
	}
	case NODE_EV_TRANSPORT: {
		int64_t ri = prsLong(r), wi = prsLong(r);
		uint32_t memId = prsU32(r), offset = prsU32(r), size = prsU32(r);

		if (r->bad)
			break;
		closeFd(&s->rtRead);
		closeFd(&s->rtWrite);
		unmap(&s->activation);
		s->rtRead = takeFd(s, fds, nfds, ri);
		s->rtWrite = takeFd(s, fds, nfds, wi);
		if (ri >= 0 && ri < nfds)
			fds[ri] = -1;
		if (wi >= 0 && wi < nfds)
			fds[wi] = -1;
		if (s->rtRead >= 0)
			fcntl(s->rtRead, F_SETFL, fcntl(s->rtRead, F_GETFL) | O_NONBLOCK);
		if (mapMem(s, memId, offset, size, &s->activation))
			*act32(s->activation.ptr, ACT_CLIENT_VERSION) = 1;
		break;
	}
	case NODE_EV_COMMAND: {
		uint32_t type, total, objType, cmd;
		const unsigned char *c = prsPod(r, &type, &total);

		if (c == NULL || type != POD_OBJECT || total < 16)
			break;
		memcpy(&objType, c + 8, 4);
		memcpy(&cmd, c + 12, 4);
		if (getenv("WMCAST_DEBUG"))
			fprintf(stderr, "wmcast: command %u\n", cmd);
		if (cmd == COMMAND_START)
			setRunning(s, 1);
		else if (cmd == COMMAND_PAUSE || cmd == COMMAND_SUSPEND)
			setRunning(s, 0);
		(void)objType;
		break;
	}
	case NODE_EV_PORT_SET_PARAM:
		portSetParam(s, r);
		break;
	case NODE_EV_PORT_USE_BUFFERS:
		useBuffers(s, r);
		break;
	case NODE_EV_PORT_SET_IO:
		portSetIo(s, r);
		break;
	case NODE_EV_SET_ACTIVATION:
		setActivation(s, r, fds, nfds);
		break;
	}
}

/* the messages read, each with the fds that came for it */
static int readMessages(PWSource *s)
{
	char ctlbuf[CMSG_SPACE(sizeof(int) * MAX_FDS)];
	struct iovec iov;
	struct msghdr msg;
	struct cmsghdr *c;
	ssize_t n;
	size_t off = 0;

	if (s->inCap - s->inLen < 65536) {
		s->inCap = s->inLen + 65536;
		s->in = realloc(s->in, s->inCap);
		if (s->in == NULL)
			return 0;
	}
	iov.iov_base = s->in + s->inLen;
	iov.iov_len = s->inCap - s->inLen;
	memset(&msg, 0, sizeof(msg));
	msg.msg_iov = &iov;
	msg.msg_iovlen = 1;
	msg.msg_control = ctlbuf;
	msg.msg_controllen = sizeof(ctlbuf);
	n = recvmsg(s->fd, &msg, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
	if (n == 0)
		return 0;
	if (n < 0)
		return errno == EAGAIN || errno == EINTR;
	s->inLen += (size_t)n;
	for (c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c))
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
			int k, count = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));

			for (k = 0; k < count; k++) {
				int fd;

				memcpy(&fd, CMSG_DATA(c) + k * sizeof(int), sizeof(int));
				if (s->ninFds < (int)(sizeof(s->inFds) / sizeof(s->inFds[0])))
					s->inFds[s->ninFds++] = fd;
				else
					close(fd);
			}
		}
	while (s->inLen - off >= 16) {
		uint32_t h[4], size, nfds;
		int fds[MAX_FDS], k;
		Prs r;

		memcpy(h, s->in + off, sizeof(h));
		size = h[1] & 0xffffff;
		nfds = h[3];
		if (s->inLen - off < 16 + (size_t)size)
			break;
		if (nfds > MAX_FDS || (int)nfds > s->ninFds)
			return 0;
		memcpy(fds, s->inFds, sizeof(int) * nfds);
		memmove(s->inFds, s->inFds + nfds, sizeof(int) * (size_t)(s->ninFds - (int)nfds));
		s->ninFds -= (int)nfds;
		r.p = s->in + off + 16;
		r.end = r.p + size;
		r.bad = 0;
		{
			Prs body = prsStruct(&r);

			if (!body.bad) {
				if (h[0] == CORE_ID)
					coreEvent(s, h[1] >> 24, &body, fds, (int)nfds);
				else if (h[0] == NODE_PROXY_ID)
					nodeEvent(s, h[1] >> 24, &body, fds, (int)nfds);
			}
		}
		for (k = 0; k < (int)nfds; k++)	/* the fds no one kept */
			if (fds[k] >= 0)
				close(fds[k]);
		off += 16 + size;
	}
	memmove(s->in, s->in + off, s->inLen - off);
	s->inLen -= off;
	return 1;
}

int pw_source_dispatch(PWSource *s, const char **error)
{
	if (!readMessages(s)) {
		*error = s->error ? s->error : "PipeWire closed the connection";
		return 0;
	}
	if (s->error) {
		*error = s->error;
		return 0;
	}
	if (s->out.len && !flush(s)) {
		*error = "PipeWire: the connection failed";
		return 0;
	}
	return 1;
}

/* --- the source ------------------------------------------------------------------------ */

static int connectDaemon(void)
{
	const char *dir = getenv("PIPEWIRE_RUNTIME_DIR"), *name = getenv("PIPEWIRE_REMOTE");
	struct sockaddr_un addr;
	int fd;

	if (dir == NULL || *dir == 0)
		dir = getenv("XDG_RUNTIME_DIR");
	if (name == NULL || *name == 0)
		name = "pipewire-0";
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (name[0] == '/')
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", name);
	else if (dir)
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", dir, name);
	else
		return -1;
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	return fd;
}

PWSource *pw_source_open(const char *name, const char *description, int width, int height, int fps, int dmabuf,
			 PWFillProc *fill, PWGoneProc *gone, void *data, const char **error)
{
	PWSource *s;
	Pod *b;
	size_t at;
	char pid[32];
	int i;

	if (width <= 0 || height <= 0) {
		*error = "PipeWire: no size to give";
		return NULL;
	}
	s = calloc(1, sizeof(PWSource));
	if (s == NULL) {
		*error = "out of memory";
		return NULL;
	}
	s->rtRead = s->rtWrite = -1;
	s->nodeId = PW_NO_ID;
	for (i = 0; i < MAX_BUFFERS; i++)
		s->buffers[i].memFd = s->buffers[i].dmaFd = -1;
#ifdef HAVE_UDMABUF
	s->dmabufOffered = dmabuf;
#else
	(void)dmabuf;
#endif
	s->gone = gone;
	s->width = width;
	s->height = height;
	s->fps = fps > 0 ? fps : 30;
	s->fill = fill;
	s->fillData = data;
	snprintf(s->name, sizeof(s->name), "%s", name);
	snprintf(s->description, sizeof(s->description), "%s", description ? description : name);
	s->fd = connectDaemon();
	if (s->fd < 0) {
		*error = "PipeWire is not running (no pipewire-0 socket)";
		free(s);
		return NULL;
	}
	b = &s->out;
	snprintf(pid, sizeof(pid), "%ld", (long)getpid());

	at = begin(s);	/* core.hello */
	podPush(b, POD_STRUCT);
	podInt(b, CORE_VERSION);
	podPop(b);
	end(s, at, CORE_ID, CORE_HELLO, 0);
	{
		const char *const props[] = { "application.name", "wmcast", "application.process.binary",
					      "xdg-desktop-portal-wmcast", "application.process.id", pid, NULL };

		at = begin(s);	/* client.update_properties */
		podPush(b, POD_STRUCT);
		podDict(b, props);
		podPop(b);
		end(s, at, CLIENT_ID, CLIENT_UPDATE_PROPERTIES, 0);
	}
	{
		const char *const props[] = { "node.name", s->name, "node.description", s->description,
					      "media.class", "Video/Source", "media.role", "Screen",
					      "node.want-driver", "true", NULL };

		at = begin(s);	/* core.create_object */
		podPush(b, POD_STRUCT);
		podString(b, "client-node");
		podString(b, "PipeWire:Interface:ClientNode");
		podInt(b, NODE_VERSION);
		podDict(b, props);
		podInt(b, NODE_PROXY_ID);
		podPop(b);
		end(s, at, CORE_ID, CORE_CREATE_OBJECT, 0);
	}
	nodeUpdate(s);
	portUpdate(s);
	at = begin(s);	/* client_node.set_active */
	podPush(b, POD_STRUCT);
	podBool(b, 1);
	podPop(b);
	end(s, at, NODE_PROXY_ID, NODE_SET_ACTIVE, 0);
	if (!flush(s)) {
		*error = "PipeWire: the connection failed";
		pw_source_close(s);
		return NULL;
	}
	return s;
}

void pw_source_close(PWSource *s)
{
	int i;

	if (s == NULL)
		return;
	clearBuffers(s);
	for (i = 0; i < s->npeers; i++) {
		unmap(&s->peers[i].map);
		closeFd(&s->peers[i].fd);
	}
	for (i = 0; i < s->nios; i++)
		unmap(&s->ios[i].map);
	for (i = 0; i < s->nmems; i++)
		closeFd(&s->mems[i].fd);
	for (i = 0; i < s->ninFds; i++)
		close(s->inFds[i]);
	unmap(&s->activation);
	unmap(&s->position);
	closeFd(&s->rtRead);
	closeFd(&s->rtWrite);
	closeFd(&s->fd);
	free(s->format);
	free(s->out.data);
	free(s->in);
	free(s);
}

void pw_source_debug(PWSource *s)
{
	unsigned char *a = s->activation.ptr;
	int i;

	if (a == NULL)
		return;
	fprintf(stderr, "wmcast: act status %u state %d req %d pend %d cycle %u srv %u drv %u/%u peers",
		*act32(a, ACT_STATUS), *(int32_t *)(void *)(a + 8), *(int32_t *)(void *)(a + 12),
		*(int32_t *)(void *)(a + 16), (s->position.ptr ? *act32(s->position.ptr, CLOCK_CYCLE) : 0), *act32(a, ACT_SERVER_VERSION),
		*act32(a, 548), *act32(a, 552));
	for (i = 0; i < s->npeers; i++)
		fprintf(stderr, " %u(st %u req %d pend %d)", s->peers[i].id, *act32(s->peers[i].map.ptr, 0),
			*(int32_t *)(void *)(s->peers[i].map.ptr + 12), *(int32_t *)(void *)(s->peers[i].map.ptr + 16));
	fprintf(stderr, " rt %d\n", s->rtRead);
}

int pw_source_fd(PWSource *s)
{
	return s->fd;
}

int pw_source_rt_fd(PWSource *s)
{
	return s->rtRead;
}

uint32_t pw_source_node_id(PWSource *s)
{
	return s->nodeId;
}

int pw_source_streaming(PWSource *s)
{
	return s->started && s->format && s->nbuffers > 0;
}

int pw_source_buffers(PWSource *s, PWBuffer *out, int max)
{
	int i;

	for (i = 0; i < s->nbuffers && i < max; i++) {
		out[i].data = s->buffers[i].data;
		out[i].stride = s->buffers[i].stride;
		out[i].dmaFd = s->buffers[i].dmaFd;
	}
	return i;
}

unsigned pw_source_buffers_serial(PWSource *s)
{
	return s->buffersSerial;
}

#ifdef HAVE_UDMABUF
static void cpuAccess(PWSource *s, int index, uint64_t flags)
{
	struct dma_buf_sync sync;

	if (index < 0 || index >= s->nbuffers || s->buffers[index].dmaFd < 0)
		return;
	sync.flags = flags | DMA_BUF_SYNC_RW;
	ioctl(s->buffers[index].dmaFd, DMA_BUF_IOCTL_SYNC, &sync);
}

void pw_source_cpu_begin(PWSource *s, int index)
{
	cpuAccess(s, index, DMA_BUF_SYNC_START);
}

void pw_source_cpu_end(PWSource *s, int index)
{
	cpuAccess(s, index, DMA_BUF_SYNC_END);
}
#else
void pw_source_cpu_begin(PWSource *s, int index)
{
	(void)s;
	(void)index;
}

void pw_source_cpu_end(PWSource *s, int index)
{
	(void)s;
	(void)index;
}
#endif

void pw_source_size(PWSource *s, int *width, int *height)
{
	*width = s->width;
	*height = s->height;
}
