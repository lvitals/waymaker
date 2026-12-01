/*
 * sessions.c -- the sessions offered: libwings' list of them (WDesktop.h),
 * the X ones only when xinit is there to run them
 *
 * The daemon looks a session up by its id again before running it: the
 * greeter only says which one, never what to run.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _POSIX_C_SOURCE 200809L
#include "wdm.h"

#include <WINGs/WCmdRun.h>

WMArray *wdm_sessions(int wayland, int xorg)
{
	return WMReadDesktopSessions(wayland != 0, xorg && cmd_have("xinit"));
}
