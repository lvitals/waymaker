/*
 * vt.c -- the virtual terminals the screens and the sessions are on
 *
 * Linux (<linux/vt.h>), FreeBSD and DragonFly (<sys/consio.h>), NetBSD and
 * OpenBSD (wscons' USL calls, <dev/wscons/wsdisplay_usl_io.h>) have the
 * same calls: which terminal is free (VT_OPENQRY), which shows
 * (VT_GETSTATE / VT_GETACTIVE), show another (VT_ACTIVATE, VT_WAITACTIVE).
 * Their terminals: /dev/ttyN, /dev/ttyvN, /dev/ttyEN, /dev/ttyCN, numbered
 * from 1 here as Linux numbers them. Elsewhere there is one terminal: 0
 * and nothing switched; the compositor takes the seat through seatd.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#if defined(__linux__)
#define _GNU_SOURCE
#endif
#include "wdm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__linux__)
#include <linux/vt.h>
#define HAVE_VT 1
#define CONSOLE "/dev/tty0"
#define VT_PATH "/dev/tty%d"
#elif defined(__FreeBSD__) || defined(__DragonFly__)
#include <sys/consio.h>
#define HAVE_VT 1
#define CONSOLE "/dev/ttyv0"
#define VT_PATH "/dev/ttyv%x"	/* ttyv0 is the first: numbers from 1, as Linux */
#define VT_PATH_OFFSET 1
#elif defined(__NetBSD__)
#include <dev/wscons/wsdisplay_usl_io.h>
#define HAVE_VT 1
#define CONSOLE "/dev/ttyE0"
#define VT_PATH "/dev/ttyE%d"
#define VT_PATH_OFFSET 1
#elif defined(__OpenBSD__)
#include <dev/wscons/wsdisplay_usl_io.h>
#define HAVE_VT 1
#define CONSOLE "/dev/ttyC0"
#define VT_PATH "/dev/ttyC%x"
#define VT_PATH_OFFSET 1
#endif

#ifndef VT_PATH_OFFSET
#define VT_PATH_OFFSET 0
#endif

#define TTY_MODE (O_RDWR | O_NOCTTY | O_CLOEXEC)

static int console(void)
{
#ifdef HAVE_VT
	return open(CONSOLE, TTY_MODE);
#else
	return -1;
#endif
}

int wdm_vt_free(void)
{
#ifdef HAVE_VT
	int fd = console(), vt = -1;

	if (fd < 0)
		return -1;
	if (ioctl(fd, VT_OPENQRY, &vt) < 0)
		vt = -1;
	close(fd);
	return vt;
#else
	return -1;
#endif
}

int wdm_vt_open(int vt)
{
#ifdef HAVE_VT
	char path[32];

	if (vt <= 0)
		return -1;
	snprintf(path, sizeof(path), VT_PATH, vt - VT_PATH_OFFSET);
	return open(path, TTY_MODE);
#else
	(void)vt;
	return -1;
#endif
}

/* show another terminal without waiting for it (the program holding the one shown may take its time) */
void wdm_vt_switch(int vt)
{
#ifdef HAVE_VT
	int fd = console();

	if (fd >= 0 && vt > 0)
		ioctl(fd, VT_ACTIVATE, vt);
	if (fd >= 0)
		close(fd);
#else
	(void)vt;
#endif
}

/*
 * A program has taken the terminal over (VT_PROCESS: the seat manager for a
 * compositor that took control of its session, or an X server): it draws
 * there once it is shown. Until then, showing it would show the console.
 */
int wdm_vt_controlled(int vt)
{
#ifdef HAVE_VT
	struct vt_mode mode;
	int fd = wdm_vt_open(vt), controlled = 0;

	if (fd < 0)
		return 0;
	if (ioctl(fd, VT_GETMODE, &mode) == 0)
		controlled = mode.mode == VT_PROCESS;
	close(fd);
	return controlled;
#else
	(void)vt;
	return 0;
#endif
}

/*
 * FreeBSD refuses to show a terminal nobody has open (EINVAL): the session's,
 * free until its program opens it, is held open until it is shown.
 */
void wdm_vt_activate(int vt)
{
#ifdef HAVE_VT
	int fd = console(), held = wdm_vt_open(vt);

	if (fd < 0 || vt <= 0) {
		if (fd >= 0)
			close(fd);
		if (held >= 0)
			close(held);
		return;
	}
	if (ioctl(fd, VT_ACTIVATE, vt) == 0)
		while (ioctl(fd, VT_WAITACTIVE, vt) < 0 && errno == EINTR)
			;
	close(fd);
	if (held >= 0)
		close(held);
#else
	(void)vt;
#endif
}

int wdm_vt_active(void)
{
#if defined(__linux__)
	struct vt_stat st;
	int fd = console(), vt = -1;

	if (fd < 0)
		return -1;
	if (ioctl(fd, VT_GETSTATE, &st) == 0)
		vt = st.v_active;
	close(fd);
	return vt;
#elif defined(HAVE_VT)
	int fd = console(), vt = -1;

	if (fd < 0)
		return -1;
	if (ioctl(fd, VT_GETACTIVE, &vt) < 0)
		vt = -1;
	close(fd);
	return vt;
#else
	return -1;
#endif
}

/*
 * logind (or elogind) lets a compositor take a terminal not shown while
 * another keeps the one shown: the login screen stays until the session
 * draws. seatd (the BSDs, Linux without logind) has one active compositor
 * per seat, bound to the terminal shown when it connects: another is
 * refused ("seat is VT-bound and has an active client") until that one is
 * switched away from. There, the next terminal is shown first.
 */
int wdm_vt_shared(void)
{
	struct stat st;

	return stat("/run/systemd/seats", &st) == 0 && S_ISDIR(st.st_mode);
}
