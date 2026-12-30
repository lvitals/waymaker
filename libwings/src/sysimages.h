/*
 * sysimages.h -- built-in images of the toolkit
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_SYSIMAGES_H
#define W_SYSIMAGES_H

typedef struct W_SysImage {
	const char *const *rows;	/* 4 color code, see sysimages.c */
	int width, height;
	int masked;	/* '=' is transparent */
} W_SysImage;

enum {
	W_SYSIMG_CHECK_ON,
	W_SYSIMG_CHECK_OFF,
	W_SYSIMG_RADIO_ON,
	W_SYSIMG_RADIO_OFF,
	W_SYSIMG_TRISTATE_ON,
	W_SYSIMG_TRISTATE_OFF,
	W_SYSIMG_TRISTATE_TRI,
	W_SYSIMG_BUTTON_ARROW,
	W_SYSIMG_BUTTON_ARROW_PUSHED,
	W_SYSIMG_SCROLLER_DIMPLE,
	W_SYSIMG_ARROW_UP,
	W_SYSIMG_ARROW_UP_HI,
	W_SYSIMG_ARROW_DOWN,
	W_SYSIMG_ARROW_DOWN_HI,
	W_SYSIMG_ARROW_LEFT,
	W_SYSIMG_ARROW_LEFT_HI,
	W_SYSIMG_ARROW_RIGHT,
	W_SYSIMG_ARROW_RIGHT_HI,
	W_SYSIMG_POPUP_INDICATOR,
	W_SYSIMG_PULLDOWN_INDICATOR,
	W_SYSIMG_CHECK_MARK,
	W_SYSIMG_SLIDE_OFF,
	W_SYSIMG_SLIDE_ON,
	W_SYSIMG_SLIDE_OFF_DIM,	/* disabled */
	W_SYSIMG_SLIDE_ON_DIM,
	W_SYSIMG_COUNT
};

extern const W_SysImage W_SysImages[W_SYSIMG_COUNT];

char **W_ImagesXPM(void);
char **W_DefaultIconXPM(void);

#endif
