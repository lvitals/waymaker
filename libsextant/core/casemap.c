/*
 * casemap.c -- the case mappings of Unicode (casemapP.h): a binary search
 * in the full mappings, then in the simple ones
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "casemapP.h"

#include <stddef.h>

static const W_FullCase *findFull(unsigned cp)
{
	int lo = 0, hi = W_FullCaseCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (W_FullCases[mid].cp == cp)
			return &W_FullCases[mid];
		if (W_FullCases[mid].cp < cp)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

static const W_SimpleCase *findSimple(unsigned cp)
{
	int lo = 0, hi = W_SimpleCaseCount - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (W_SimpleCases[mid].cp == cp)
			return &W_SimpleCases[mid];
		if (W_SimpleCases[mid].cp < cp)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

int W_CaseMap(unsigned cp, W_CaseKind kind, unsigned out[W_CASE_MAX])
{
	const W_FullCase *f = findFull(cp);
	const W_SimpleCase *s;
	unsigned to;

	if (f) {
		int n = 0;

		while (n < W_CASE_MAX && f->map[kind][n] != 0) {
			out[n] = f->map[kind][n];
			n++;
		}
		if (n > 0)
			return n;
	}
	s = findSimple(cp);
	to = s == NULL ? 0 : kind == W_CaseUpper ? s->upper : kind == W_CaseLower ? s->lower : s->title;
	/* no titlecase of its own: its uppercase (UnicodeData.txt, field 14 empty) */
	if (s && kind == W_CaseTitle && to == 0)
		to = s->upper;
	out[0] = to ? to : cp;
	return 1;
}
