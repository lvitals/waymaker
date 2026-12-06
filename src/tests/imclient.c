/*
 * imclient.c -- an input method of a few lines, for the tests
 *
 *   imclient TEXT [GRAB]
 *
 * Binds zwp_input_method_manager_v2 and the seat, asks for the input
 * method and waits for a text field to activate it: then writes TEXT
 * into it (commit_string, commit with the serial of the dones seen).
 * With GRAB it first grabs the keyboard and writes TEXT only after a key
 * comes to it (that key not given back: the program never sees it).
 * Prints "unavailable" when another input method has the seat. On the
 * wire protocol, as wlglobals.c.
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

enum { DISPLAY = 1, REGISTRY = 2, CALLBACK = 3, SEAT = 4, MANAGER = 5, IM = 6, GRAB = 7 };

static int fd;

static int send_msg(uint32_t object, uint16_t opcode, const uint32_t *args, size_t nargs)
{
	uint32_t msg[64];

	if (nargs > 62)
		return -1;
	msg[0] = object;
	msg[1] = (uint32_t)((nargs + 2) * 4) << 16 | opcode;
	memcpy(msg + 2, args, nargs * 4);
	return write(fd, msg, (nargs + 2) * 4) == (ssize_t)((nargs + 2) * 4) ? 0 : -1;
}

/* a string argument: its length with the 0, the bytes padded to 4; the words written */
static size_t put_string(uint32_t *at, const char *s)
{
	size_t len = strlen(s) + 1, words = (len + 3) / 4;

	at[0] = (uint32_t)len;
	memset(at + 1, 0, words * 4);
	memcpy(at + 1, s, len);
	return 1 + words;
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

static void bind_global(uint32_t name, const char *iface, uint32_t version, uint32_t id)
{
	uint32_t args[32];
	size_t n = 0;

	args[n++] = name;
	n += put_string(args + n, iface);
	args[n++] = version;
	args[n++] = id;
	send_msg(REGISTRY, 0, args, n);
}

int main(int argc, char **argv)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
	const char *text = argc > 1 ? argv[1] : "";
	int grab = argc > 2, active = 0, written = 0, keyed = 0;
	uint32_t seatName = 0, managerName = 0, dones = 0, head[2], body[1024];
	struct sockaddr_un addr;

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
	{
		uint32_t a = REGISTRY, b = CALLBACK;

		send_msg(DISPLAY, 1, &a, 1);	/* get_registry */
		send_msg(DISPLAY, 0, &b, 1);	/* sync */
	}
	for (;;) {
		uint32_t size, opcode;

		if (read_all(head, sizeof(head)) < 0)
			return 1;
		size = head[1] >> 16;
		opcode = head[1] & 0xffff;
		if (size < 8 || size - 8 > sizeof(body) || read_all(body, size - 8) < 0)
			return 1;
		if (head[0] == REGISTRY && opcode == 0) {
			const char *iface = (const char *)&body[2];

			if (strcmp(iface, "wl_seat") == 0)
				seatName = body[0];
			else if (strcmp(iface, "zwp_input_method_manager_v2") == 0)
				managerName = body[0];
		} else if (head[0] == CALLBACK && opcode == 0) {
			uint32_t args[2];

			if (seatName == 0 || managerName == 0) {
				puts("no input method manager");
				return 1;
			}
			bind_global(seatName, "wl_seat", 1, SEAT);
			bind_global(managerName, "zwp_input_method_manager_v2", 1, MANAGER);
			args[0] = SEAT;
			args[1] = IM;
			send_msg(MANAGER, 0, args, 2);	/* get_input_method(seat, id) */
		} else if (head[0] == IM) {
			switch (opcode) {
			case 0:	/* activate */
				active = 1;
				break;
			case 1:	/* deactivate */
				active = 0;
				break;
			case 5:	/* done */
				dones++;
				if (active && grab && !keyed && !written) {
					uint32_t id = GRAB;

					send_msg(IM, 5, &id, 1);	/* grab_keyboard */
					written = -1;	/* waits for a key */
				} else if (active && !written && (!grab || keyed)) {
					uint32_t args[64];
					size_t n = put_string(args, text);

					send_msg(IM, 0, args, n);	/* commit_string */
					send_msg(IM, 3, &dones, 1);	/* commit(serial) */
					written = 1;
					puts("written");
					fflush(stdout);
				}
				break;
			case 6:	/* unavailable */
				puts("unavailable");
				return 0;
			}
		} else if (head[0] == GRAB && opcode == 1 && body[3] == 1 && written == -1) {
			/* key(serial, time, key, state): pressed, taken; the text written */
			uint32_t args[64];
			size_t n = put_string(args, text);

			keyed = 1;
			send_msg(IM, 0, args, n);
			send_msg(IM, 3, &dones, 1);
			written = 1;
			puts("written");
			fflush(stdout);
		}
	}
}
