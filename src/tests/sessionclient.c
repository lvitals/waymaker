/*
 * sessionclient.c -- a window named in an xdg-session-management session,
 * for the tests
 *
 *   sessionclient [-s SESSION] [-R REASON] [-n NAME] [-t TITLE] [-r MS] [-q MS] [-x 1] [-f MS]
 *
 * Asks for the session SESSION (a new one without -s: its identifier
 * printed as "created ID"; "restored" when the compositor had it), for
 * REASON (1 launch, the default; 2 recover; 3 session_restore), and
 * opens a window titled TITLE (S) restored under NAME (main): "toplevel
 * restored" when the compositor knew it. Each configure answered with a
 * buffer of the size asked (300x200 when the compositor leaves it to the
 * client). With -r the window is remade after MS milliseconds, as a GTK
 * program does to change its title bar: the window and its surface
 * destroyed, a new one restored under the same name at once. With -q it
 * quits after MS milliseconds (else it runs until it is ended). With -x
 * the window is in no session (a program without the protocol). With -f
 * the window is fullscreen, its first picture drawn only after MS
 * milliseconds, at the size of the first configure; each size it is told
 * printed ("size WxH"). A client
 * on the wire protocol (no libwayland-client), as wlglobals.c; every line
 * printed is flushed at once.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#define __BSD_VISIBLE 1	/* CMSG_SPACE, CMSG_LEN: the BSDs hide them from POSIX programs */

#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { DISPLAY = 1, REGISTRY = 2, SYNC = 3 };

static int fd;
static uint32_t next_id = 4;
static uint32_t compositor, shm, wm_base, manager, session;
static uint32_t surface, xdg_surface, toplevel, toplevel_session, buffer;
static int pending_w, pending_h;
static const char *title = "S", *name = "main";
static bool nosession;
static uint32_t reason = 1;
static int slow = -1;	/* -f: fullscreen, the first picture that late */
static bool fullscreen;	/* -f: each size drawn printed */

/* a message being written: its words, the size and opcode put in at the end */
struct msg {
	uint32_t w[256];
	int n;
};

static void begin(struct msg *m, uint32_t object)
{
	m->w[0] = object;
	m->n = 2;
}

static void put_u(struct msg *m, uint32_t v)
{
	m->w[m->n++] = v;
}

/* a string; NULL: the null string */
static void put_s(struct msg *m, const char *s)
{
	size_t len, words;

	if (s == NULL) {
		put_u(m, 0);
		return;
	}
	len = strlen(s) + 1;
	words = (len + 3) / 4;
	put_u(m, (uint32_t)len);
	memset(&m->w[m->n], 0, words * 4);
	memcpy(&m->w[m->n], s, len);
	m->n += (int)words;
}

/* the message sent, with a file descriptor when `pass` >= 0 */
static void send_msg(struct msg *m, uint16_t opcode, int pass)
{
	struct iovec iov = { m->w, (size_t)m->n * 4 };
	char control[CMSG_SPACE(sizeof(int))];
	struct msghdr mh;

	m->w[1] = (uint32_t)(m->n * 4) << 16 | opcode;
	memset(&mh, 0, sizeof(mh));
	mh.msg_iov = &iov;
	mh.msg_iovlen = 1;
	if (pass >= 0) {
		struct cmsghdr *c;

		memset(control, 0, sizeof(control));
		mh.msg_control = control;
		mh.msg_controllen = sizeof(control);
		c = CMSG_FIRSTHDR(&mh);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(c), &pass, sizeof(int));
	}
	if (sendmsg(fd, &mh, 0) < 0)
		exit(1);
}

/* a request whose only argument is a new object (or none: new_id 0) */
static uint32_t simple(uint32_t object, uint16_t opcode, bool make)
{
	struct msg m;
	uint32_t id = make ? next_id++ : 0;

	begin(&m, object);
	if (make)
		put_u(&m, id);
	send_msg(&m, opcode, -1);
	return id;
}

static void say(const char *s)
{
	printf("%s\n", s);
	fflush(stdout);
}

/* a buffer of w x h, one color, attached and committed */
static void draw(int w, int h)
{
	char path[64];
	int stride = w * 4, size = stride * h, sfd;
	uint32_t pool, old = buffer;
	struct msg m;
	void *data;

	snprintf(path, sizeof(path), "/sessionclient-%ld-%u", (long)getpid(), next_id);
	sfd = shm_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (sfd < 0)
		exit(1);
	shm_unlink(path);
	if (ftruncate(sfd, size) < 0)
		exit(1);
	data = mmap(NULL, (size_t)size, PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
	if (data != MAP_FAILED) {
		memset(data, 0x80, (size_t)size);
		munmap(data, (size_t)size);
	}
	pool = next_id++;
	begin(&m, shm);
	put_u(&m, pool);
	put_u(&m, (uint32_t)size);
	send_msg(&m, 0, sfd);	/* wl_shm.create_pool */
	close(sfd);
	buffer = next_id++;
	begin(&m, pool);
	put_u(&m, buffer);
	put_u(&m, 0);
	put_u(&m, (uint32_t)w);
	put_u(&m, (uint32_t)h);
	put_u(&m, (uint32_t)stride);
	put_u(&m, 1);	/* XRGB8888 */
	send_msg(&m, 0, -1);	/* wl_shm_pool.create_buffer */
	simple(pool, 1, false);	/* wl_shm_pool.destroy */
	begin(&m, surface);
	put_u(&m, buffer);
	put_u(&m, 0);
	put_u(&m, 0);
	send_msg(&m, 1, -1);	/* wl_surface.attach */
	begin(&m, surface);
	put_u(&m, 0);
	put_u(&m, 0);
	put_u(&m, (uint32_t)w);
	put_u(&m, (uint32_t)h);
	send_msg(&m, 2, -1);	/* wl_surface.damage */
	simple(surface, 6, false);	/* wl_surface.commit */
	if (old)
		simple(old, 0, false);	/* wl_buffer.destroy */
}

/* a window restored under `name`, its first commit made (no buffer) */
static void open_window(void)
{
	struct msg m;

	surface = simple(compositor, 0, true);	/* wl_compositor.create_surface */
	begin(&m, wm_base);
	xdg_surface = next_id++;
	put_u(&m, xdg_surface);
	put_u(&m, surface);
	send_msg(&m, 2, -1);	/* xdg_wm_base.get_xdg_surface */
	toplevel = simple(xdg_surface, 1, true);	/* xdg_surface.get_toplevel */
	begin(&m, toplevel);
	put_s(&m, title);
	send_msg(&m, 2, -1);	/* xdg_toplevel.set_title */
	begin(&m, toplevel);
	put_s(&m, "sessionclient");
	send_msg(&m, 3, -1);	/* xdg_toplevel.set_app_id */
	if (slow >= 0) {
		begin(&m, toplevel);
		put_u(&m, 0);
		send_msg(&m, 11, -1);	/* xdg_toplevel.set_fullscreen */
	}
	if (nosession) {
		simple(surface, 6, false);	/* wl_surface.commit */
		return;
	}
	begin(&m, session);
	toplevel_session = next_id++;
	put_u(&m, toplevel_session);
	put_u(&m, toplevel);
	put_s(&m, name);
	send_msg(&m, 3, -1);	/* xdg_session_v1.restore_toplevel */
	simple(surface, 6, false);	/* wl_surface.commit */
}

/* the window and its surface gone, as GTK does when it unrealizes it */
static void close_window(void)
{
	if (!nosession)
		simple(toplevel_session, 0, false);
	simple(toplevel, 0, false);
	simple(xdg_surface, 0, false);
	simple(surface, 0, false);
	if (buffer)
		simple(buffer, 0, false);
	buffer = 0;
}

static int read_all(void *buf, size_t n)
{
	char *p = buf;

	while (n > 0) {
		ssize_t r = read(fd, p, n);

		if (r <= 0)
			return -1;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void bind_global(uint32_t gname, const char *iface, uint32_t version, uint32_t *id)
{
	struct msg m;

	begin(&m, REGISTRY);
	put_u(&m, gname);
	put_s(&m, iface);
	put_u(&m, version);
	*id = next_id++;
	put_u(&m, *id);
	send_msg(&m, 0, -1);
}

/* one event; -1: the connection is gone */
static int event(void)
{
	uint32_t head[2], body[1024], size, op, obj;

	if (read_all(head, sizeof(head)) < 0)
		return -1;
	obj = head[0];
	size = head[1] >> 16;
	op = head[1] & 0xffff;
	if (size < 8 || size - 8 > sizeof(body) || read_all(body, size - 8) < 0)
		return -1;
	if (obj == DISPLAY && op == 0) {
		fprintf(stderr, "sessionclient: protocol error %u on %u: %s\n", body[1], body[0], (char *)&body[3]);
		exit(2);
	}
	if (obj == REGISTRY && op == 0) {
		const char *iface = (const char *)&body[2];

		if (strcmp(iface, "wl_compositor") == 0)
			bind_global(body[0], iface, 4, &compositor);
		else if (strcmp(iface, "wl_shm") == 0)
			bind_global(body[0], iface, 1, &shm);
		else if (strcmp(iface, "xdg_wm_base") == 0)
			bind_global(body[0], iface, 1, &wm_base);
		else if (strcmp(iface, "xdg_session_manager_v1") == 0)
			bind_global(body[0], iface, 1, &manager);
	} else if (obj == SYNC && op == 0) {
		return 1;	/* the globals all seen */
	} else if (obj == wm_base && op == 0) {
		struct msg m;

		begin(&m, wm_base);
		put_u(&m, body[0]);
		send_msg(&m, 3, -1);	/* pong */
	} else if (obj == session && op == 0) {
		printf("created %.*s\n", (int)body[0] - 1, (const char *)&body[1]);
		fflush(stdout);
	} else if (obj == session && op == 1) {
		say("restored");
	} else if (obj == session && op == 2) {
		say("replaced");
	} else if (obj == toplevel_session && op == 0) {
		say("toplevel restored");
	} else if (obj == toplevel && op == 0) {
		pending_w = (int32_t)body[0];
		pending_h = (int32_t)body[1];
	} else if (obj == xdg_surface && op == 0) {
		struct msg m;

		begin(&m, xdg_surface);
		put_u(&m, body[0]);
		send_msg(&m, 4, -1);	/* ack_configure */
		if (slow > 0) {
			poll(NULL, 0, slow);
			slow = 0;
		}
		if (fullscreen) {
			printf("size %dx%d\n", pending_w, pending_h);
			fflush(stdout);
		}
		draw(pending_w > 0 ? pending_w : 300, pending_h > 0 ? pending_h : 200);
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY"), *id = NULL;
	long long remake = -1, quit = -1, start;
	struct sockaddr_un addr;
	struct msg m;
	int i;

	for (i = 1; i + 1 < argc; i += 2) {
		if (strcmp(argv[i], "-s") == 0)
			id = argv[i + 1];
		else if (strcmp(argv[i], "-n") == 0)
			name = argv[i + 1];
		else if (strcmp(argv[i], "-t") == 0)
			title = argv[i + 1];
		else if (strcmp(argv[i], "-r") == 0)
			remake = atoll(argv[i + 1]);
		else if (strcmp(argv[i], "-q") == 0)
			quit = atoll(argv[i + 1]);
		else if (strcmp(argv[i], "-R") == 0)
			reason = (uint32_t)atoi(argv[i + 1]);
		else if (strcmp(argv[i], "-x") == 0)
			nosession = true;
		else if (strcmp(argv[i], "-f") == 0)
			slow = atoi(argv[i + 1]), fullscreen = true;
	}
	if (dir == NULL || display == NULL)
		return 1;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (display[0] == '/')
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", display);
	else
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", dir, display);
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
		return 1;
	/* wl_display.get_registry and sync, their new ids fixed */
	begin(&m, DISPLAY);
	put_u(&m, REGISTRY);
	send_msg(&m, 1, -1);
	begin(&m, DISPLAY);
	put_u(&m, SYNC);
	send_msg(&m, 0, -1);
	while ((i = event()) == 0)
		;
	if (i < 0 || !compositor || !shm || !wm_base || !manager) {
		say("unavailable");
		return 1;
	}
	if (!nosession) {
		begin(&m, manager);
		session = next_id++;
		put_u(&m, session);
		put_u(&m, reason);
		put_s(&m, id);
		send_msg(&m, 1, -1);	/* get_session */
	}
	open_window();
	start = now_ms();
	for (;;) {
		long long t = now_ms() - start, wait = -1;
		struct pollfd p = { fd, POLLIN, 0 };

		if (remake >= 0 && t >= remake) {
			close_window();
			open_window();
			remake = -1;
			continue;
		}
		if (quit >= 0 && t >= quit)
			break;
		if (remake >= 0)
			wait = remake - t;
		if (quit >= 0 && (wait < 0 || quit - t < wait))
			wait = quit - t;
		if (poll(&p, 1, wait < 0 ? -1 : (int)wait) > 0 && event() < 0)
			break;
	}
	close(fd);
	return 0;
}
