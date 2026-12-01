/*
 * wlglobals.c -- the globals a Wayland compositor offers, one per line
 *
 *   wlglobals          interface and version of each, as wl_registry says
 *
 * A client of a few lines on the wire protocol (no libwayland-client):
 * wl_display.get_registry, then wl_display.sync, and the wl_registry.global
 * events until the callback is done. The tests run it inside Waymaker to
 * see which protocols it serves.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum { DISPLAY = 1, REGISTRY = 2, CALLBACK = 3 };

/* a request with one new_id argument */
static int request(int fd, uint32_t object, uint16_t opcode, uint32_t new_id)
{
	uint32_t msg[3] = { object, (uint32_t)12 << 16 | opcode, new_id };

	return write(fd, msg, sizeof(msg)) == (ssize_t)sizeof(msg) ? 0 : -1;
}

static int read_all(int fd, void *buf, size_t n)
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

int main(void)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	struct sockaddr_un addr;
	uint32_t head[2], body[1024];
	int fd;

	if (dir == NULL || display == NULL) {
		fprintf(stderr, "wlglobals: no XDG_RUNTIME_DIR or WAYLAND_DISPLAY\n");
		return 1;
	}
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (display[0] == '/')
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", display);
	else
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/%s", dir, display);
	fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("wlglobals");
		return 1;
	}
	if (request(fd, DISPLAY, 1, REGISTRY) < 0 || request(fd, DISPLAY, 0, CALLBACK) < 0)
		return 1;
	for (;;) {
		uint32_t size, opcode;

		if (read_all(fd, head, sizeof(head)) < 0)
			return 1;
		size = head[1] >> 16;
		opcode = head[1] & 0xffff;
		if (size < 8 || size - 8 > sizeof(body) || read_all(fd, body, size - 8) < 0)
			return 1;
		if (head[0] == CALLBACK && opcode == 0)
			break;	/* every global before the sync was answered */
		if (head[0] == REGISTRY && opcode == 0 && size >= 20) {
			/* name, interface (length with its 0, padded to 4), version */
			uint32_t len = body[1], words = (len + 3) / 4;

			if (len > 0 && 2 + words < (size - 8) / 4)
				printf("%.*s %u\n", (int)(len - 1), (const char *)&body[2], body[2 + words]);
		}
	}
	close(fd);
	return 0;
}
