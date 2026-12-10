/*
 * casemapP.h -- the case mappings of Unicode (3.13): upper, lower and
 * title case of a code point, full (one code point to several, as ß to
 * SS) where SpecialCasing.txt gives one without conditions, else simple
 * (private; casemap.c, its tables casemapdata.c made by tools/gencasemap)
 *
 * The mappings with conditions (Final_Sigma, those of a language: Turkish
 * and Lithuanian i) are not here.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CASEMAPP_H
#define WINGS_CASEMAPP_H

/* the most code points one maps to */
#define W_CASE_MAX 3

typedef enum { W_CaseUpper, W_CaseLower, W_CaseTitle } W_CaseKind;

/* cp in a case into out: how many code points (1 when it maps to itself) */
int W_CaseMap(unsigned cp, W_CaseKind kind, unsigned out[W_CASE_MAX]);

/* ---- the tables (casemapdata.c) ---- */

/* a simple mapping of each kind; 0: the code point itself */
typedef struct {
	unsigned cp, upper, lower, title;
} W_SimpleCase;

/* a full mapping of each kind (W_CaseUpper, W_CaseLower, W_CaseTitle), its code points after the last 0 */
typedef struct {
	unsigned cp;
	unsigned map[3][W_CASE_MAX];
} W_FullCase;

extern const W_SimpleCase W_SimpleCases[];
extern const int W_SimpleCaseCount;
extern const W_FullCase W_FullCases[];
extern const int W_FullCaseCount;

#endif
