/*
 * previewview.h -- a file shown as it is, not opened: the finder's preview
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PREVIEWVIEW_H
#define PREVIEWVIEW_H

#include "editview.h"
#include "../text/project.h"

typedef struct PreviewView PreviewView;

PreviewView *PVCreate(WMWidget *parent);
void PVSetFont(PreviewView *pv, WMFont *font);
void PVSetPalette(PreviewView *pv, const struct palette *pal);
/* path (NULL: none) with line in the middle, marked when mark */
void PVShow(PreviewView *pv, const char *path, pos_t line, Bool mark);

#endif
