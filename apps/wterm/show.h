/*
 * show.h -- wterm -show: pictures shown in the terminal it runs in
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WTERM_SHOW_H
#define WTERM_SHOW_H

/* each file (NULL ended) to standard output with the kitty graphics protocol; 1 if one was not read */
int showPictures(char **files);

#endif
