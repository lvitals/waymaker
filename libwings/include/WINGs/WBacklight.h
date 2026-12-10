/*
 * WBacklight.h -- the light of the screen and of the keyboard
 *
 * The screen's backlight the firmware gives (else the platform's, else the
 * GPU's), the keyboard's the LED whose function is kbd_backlight
 * ("devicename::kbd_backlight"), as the kernel names them in /sys/class.
 * Set by writing /sys when the user may, else through systemd-logind
 * (busctl ... SetBrightness), which lets the user of the session do it.
 * Without /sys (the BSDs): FreeBSD's backlight(8), else wsconsctl(8) of
 * OpenBSD and NetBSD, whichever answers. Nothing is linked. The screen is
 * never set black.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WBACKLIGHT_H_
#define _WBACKLIGHT_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>
#include <WINGs/WUtil.h>

typedef enum { WMLightScreen, WMLightKeyboard } WMLightKind;

/* its device under /sys/class/backlight or /sys/class/leds and its largest value; False: none there
 * (WMLightGet and WMLightSet still reach it through the system's programs) */
Bool WMLightFind(WMLightKind kind, char *device, size_t size, int *max);
/* its brightness now, in percent; -1: none */
int WMLightGet(WMLightKind kind);
/* how many steps it has (a keyboard often 3), 0: none */
int WMLightSteps(WMLightKind kind);
/* set in percent (the screen at 1% at least); False when neither /sys nor logind took it */
Bool WMLightSet(WMLightKind kind, int percent);

/* tests: a directory standing for / */
void W_SetBacklightRoot(const char *root);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
