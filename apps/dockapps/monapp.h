/*
 * monapp.h -- what waycpugraph, waymemgraph and waynetwork share
 *
 * The tile in the Dock shows the graph and its numbers; a click opens (and
 * closes) the window with everything, as htop: the programs there are read
 * only while it shows, the network connections only for waynetwork's.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_MONAPP_H
#define WAYMAKER_APPS_MONAPP_H

typedef enum { MON_CPU, MON_MEM, MON_NET } MonKind;

#include <WINGs/WINGs.h>

int monapp_run(int argc, char **argv, MonKind kind);
/* optional, before monapp_run: the middle button on the tile (waynetwork: its settings) */
void monapp_set_middle_click(void (*action)(WMScreen *scr));

#endif
