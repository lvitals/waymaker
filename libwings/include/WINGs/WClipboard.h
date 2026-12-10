/*
 * WClipboard.h -- the clipboard for a program without a window
 * (ext-data-control-v1, else zwlr-data-control-v1)
 *
 * What is on the clipboard (or the primary selection), its types, its
 * bytes in a type; and something put on it, served from the caller's
 * bytes until another program copies. A connection of its own, no window:
 * the changes come as events on WMClipboardFd.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WCLIPBOARD_H_
#define _WCLIPBOARD_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

typedef struct WMClipboard WMClipboard;

/* connected to the compositor, what is on the clipboard known; NULL (and *error) when it
 * offers neither protocol */
WMClipboard *WMOpenClipboard(const char **error);
void WMCloseClipboard(WMClipboard *c);
/* the connection, to wait on; WMClipboardDispatch once it is readable */
int WMClipboardFd(WMClipboard *c);
/* the events read (blocking until one comes, if block) and acted on: -1 the connection lost */
int WMClipboardDispatch(WMClipboard *c, int block);
/* the primary selection there too (zwlr-data-control-v1 before version 2 has none) */
int WMClipboardHasPrimary(WMClipboard *c);

/*
 * What is on it (primary: the primary selection): counted up at each
 * change; its types (0: empty); a pipe its bytes in that type come
 * through, to read to its end (-1: not offered). The program that copied
 * writes them: never one's own bytes, read from the same thread.
 */
unsigned WMClipboardChanges(WMClipboard *c, int primary);
int WMClipboardTypeCount(WMClipboard *c, int primary);
const char *WMClipboardType(WMClipboard *c, int primary, int i);
int WMClipboardReceive(WMClipboard *c, int primary, const char *type);

/* how what is put on it is offered */
enum {
	WMClipboardOnce = 1,	/* taken off after it is pasted once */
	WMClipboardSecret = 2	/* marked secret (x-kde-passwordManagerHint): not kept, not read by those that
				 * keep the clipboard (Waymaker, the clipboard managers), so Once is not spent on them */
};

/*
 * The bytes put on it, offered as each of types (NULL ended): written to
 * each program that pastes, from WMClipboardDispatch, while they are its
 * (data is the caller's until then); flags: WMClipboardOnce,
 * WMClipboardSecret. 0 on failure.
 */
int WMClipboardOffer(WMClipboard *c, int primary, const char *const *types, const void *data, size_t size,
		     int flags);
/* still on it: no other program copied since */
int WMClipboardOwned(WMClipboard *c, int primary);
/* nothing on it */
int WMClipboardClear(WMClipboard *c, int primary);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
