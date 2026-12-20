/*
 * grapheme.h -- the grapheme clusters of Unicode (UAX #29) inside libwings
 * (private): the table of what each code point is to them. What others use
 * is wutf8_next_grapheme and wutf8_prev_grapheme (WUtil.h).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef W_GRAPHEME_H
#define W_GRAPHEME_H

/* Grapheme_Cluster_Break */
enum {
	W_GCB_OTHER, W_GCB_CR, W_GCB_LF, W_GCB_CONTROL, W_GCB_EXTEND, W_GCB_ZWJ, W_GCB_RI, W_GCB_PREPEND,
	W_GCB_SPACING_MARK, W_GCB_L, W_GCB_V, W_GCB_T, W_GCB_LV, W_GCB_LVT
};

/* Indic_Conjunct_Break */
enum { W_INCB_NONE, W_INCB_LINKER, W_INCB_CONSONANT, W_INCB_EXTEND };

typedef struct {
	unsigned lo, hi;
	unsigned char gcb;	/* W_GCB_... */
	unsigned char pictographic;	/* Extended_Pictographic */
	unsigned char incb;	/* W_INCB_... */
} W_GraphemeRange;

extern const W_GraphemeRange W_GraphemeRanges[];	/* graphemeclass.c (tools/gengrapheme) */
extern const int W_GraphemeRangeCount;

/* the start of the cluster pos is in (pos itself at a boundary); s holds len bytes */
int W_GraphemeStart(const char *s, int len, int pos);

#endif
