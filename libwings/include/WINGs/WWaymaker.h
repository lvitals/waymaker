/*
 * WWaymaker.h -- what a program asks Waymaker on the session bus (src/shot.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WWAYMAKER_H_
#define _WWAYMAKER_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <WINGs/WCapture.h>

/* the answers: 1 done, 0 the user gave up (Escape), -1 no Waymaker to ask (*error) */
#define WM_ASK_DONE 1
#define WM_ASK_CANCELLED 0
#define WM_ASK_FAILED (-1)

typedef struct WMShotWindow {
	unsigned id;
	ShotBox box;
	char title[256], appId[128];
	char identifier[64];	/* in ext-foreign-toplevel-list: captured alone; "": not */
	ShotBox content;	/* without its frame (its frame's box from an older Waymaker) */
	int shown;	/* on the screen now: this workspace, not miniaturized (1 from an older Waymaker) */
} WMShotWindow;

/* what the last answer about a window said besides its box: its frame, its content, its
 * identifier (empty from a Waymaker that does not say) */
typedef struct WMShotAnswer {
	ShotBox frame, content;
	char identifier[64];
} WMShotAnswer;

const WMShotAnswer *wm_ask_last_window(void);

int wm_ask_select_area(ShotBox *box, const char **error);
int wm_ask_select_window(ShotBox *box, char *title, size_t size, const char **error);
int wm_ask_active_window(ShotBox *box, char *title, size_t size, const char **error);
int wm_ask_show_window(unsigned id, ShotBox *box, const char **error);
/* the windows (at most max), the one in front first; their count, -1 on failure */
int wm_ask_windows(WMShotWindow *list, int max, const char **error);
int wm_ask_pointer_output(char *name, size_t size, const char **error);
/* the windows' boxes without their frame from now on (--no-frame) */
void wm_ask_without_frame(int flag);
int wm_ask_without_frame_set(void);
/* the seconds before the capture counted down in Waymaker's OSD */
int wm_ask_countdown(int seconds, const char **error);
/* the notification cards out of the picture while it is copied; taken: the capture sound */
int wm_ask_begin_capture(const char **error);
int wm_ask_end_capture(int taken, const char **error);
/* the file's bytes on the clipboard, kept by Waymaker after wmshot quits */
int wm_ask_keep_clipboard(const char *path, const char *mime, const char **error);
/* the windows of that app_id kept over the others */
int wm_ask_keep_on_top(const char *appId, const char **error);
void wm_ask_close(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
