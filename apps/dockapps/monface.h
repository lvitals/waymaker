/*
 * monface.h -- the pictures of waycpugraph, waymemgraph and waynetwork
 *
 * Drawn as wayclock's: dark VFD panels in a bezel, cyan segments (the
 * seven and fourteen segment font of segment.c), amber and red when a
 * value is high. Each has a tile for the Dock (a graph and its numbers)
 * and a window opened by a click, as htop shows the system: every core,
 * memory in its parts, every network interface, and the programs that use
 * the most of it.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_MONFACE_H
#define WAYMAKER_APPS_MONFACE_H

#include <WINGs/WCanvas.h>
#include "look.h"
#include "sysmon.h"

#define MON_WINDOW_WIDTH 540
#define MON_PROGRAM_ROWS 12
/* the narrowest the windows can be laid out (the names of the programs cut, the
 * columns nearer); the network's text and its graphs need more */
#define MON_MIN_WIDTH 440
#define MON_NET_MIN_WIDTH 500

/* text in the segment font, x at the left, y at the baseline; returns where it ends */
double mon_text(Canvas *cv, const SegmentParam *p, double x, double y, double advance, uint32_t color,
		const char *s);
/* the same, a font's text of the look at the left (align < 0), middle (0) or right (> 0) of the cells' room */
double mon_text_aligned(Canvas *cv, const SegmentParam *p, double x, double y, double advance, int align,
			uint32_t color, const char *s);
/* the color of a use: cyan, amber from 60%, red from 85% */
uint32_t mon_level_color(double percent);

void monface_cpu_tile(Canvas *cv, const SysCpu *c);
void monface_mem_tile(Canvas *cv, const SysMem *m);
void monface_net_tile(Canvas *cv, const SysNet *n);
/* waybluetooth's tile: the adapter there, on, searching; the devices connected, which of them is shown
 * (0 the first), its name and battery (-1: none told) */
void monface_bt_tile(Canvas *cv, int present, int powered, int searching, int connected, int shownIndex,
		     const char *name, int battery);

/* the windows' heights for what they show */
unsigned monface_cpu_height(const SysCpu *c);
unsigned monface_mem_height(void);
unsigned monface_net_height(int interfaces);
/* what the windows need at least, a few programs (more fill a taller window): the
 * network's for these interfaces */
unsigned monface_cpu_min_height(const SysCpu *c);
unsigned monface_mem_min_height(void);
unsigned monface_net_min_height(int interfaces);

void monface_cpu_window(Canvas *cv, const SysCpu *c, const SysProcs *p);
void monface_mem_window(Canvas *cv, const SysMem *m, const SysProcs *p);
void monface_net_window(Canvas *cv, const SysNet *n, const SysProcs *p);

/* the list of programs as the last window drew it: its panel in pixels of the canvas, the
 * first program shown, how many the panel holds and how many there are */
typedef struct {
	double x, y, width, height;
	int first, visible, total;
} MonList;
const MonList *monface_programs(void);
/* the first program to list (kept in range when drawn) */
void monface_programs_scroll(int first);
/* the room its scroller takes at the right, in pixels of the canvas: the columns end before it
 * when the list scrolls */
void monface_programs_room(double pixels, int left);	/* the scroller's room, at the left or the right */
/* the program chosen in the list, by name (the list is sorted again at every read); "" or NULL: none */
void monface_programs_choose(const char *name);
const char *monface_programs_chosen(void);
/* the program of the row at x, y (pixels of the canvas) in the last drawing: its index, -1 none */
int monface_program_at(double x, double y);

/* asks before a program is killed, over the window drawn (as htop asks): the signal, its first
 * process and how many it has, the button lit (0 Yes, 1 No), why it failed ("" or NULL: not) */
void monface_kill_dialog(Canvas *cv, const char *name, int pid, int count, int focus, const char *error);
/* the button of the last dialog at x, y (pixels of the canvas): 0 Yes, 1 No, -1 none */
int monface_kill_button_at(double x, double y);

/* the address drawn at x, y (pixels of the canvas) by the last monface_net_window, NULL: none */
#define MON_NET_ADDRESSES 16
const char *monface_net_address_at(double x, double y);
/* the address shown chosen (its background lit, to copy it); NULL: none */
void monface_net_choose(const char *address);

#endif
