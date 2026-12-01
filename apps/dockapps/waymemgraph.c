/*
 * waymemgraph.c -- Memory in the Dock, and as htop shows it in its window
 *
 * Now the graph and its
 * numbers in wayclock's segments, and a window with everything (monapp.c,
 * monface.c, sysmon.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "monapp.h"

int main(int argc, char **argv)
{
	return monapp_run(argc, argv, MON_MEM);
}
