/*
 * cssmediaP.h -- media queries and @supports conditions (private;
 * cssmedia.c)
 *
 * Media Queries Level 4 (and the features of Level 5) read from the
 * component values of csssyntax.c and evaluated against an environment
 * the caller describes: the media type, the viewport, the device, and
 * the discrete features (prefers-color-scheme, hover, ...) by a
 * callback. A query is true, false or unknown (3.3): what is not
 * understood (a feature nobody gives, <general-enclosed>) is unknown,
 * and unknown is false at the top. A query that does not parse is "not
 * all" (3.2), the others of its list unharmed.
 *
 * @supports (CSS Conditional 3, 4 and 5): a declaration is supported
 * when its value is valid for its property (cssgrammar.c), selector()
 * when the selector parses (cssselector.c); font-tech(), font-format()
 * and what is not understood are not.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSMEDIAP_H
#define WINGS_CSSMEDIAP_H

#include "cssP.h"

typedef struct {
	const char *type;		/* "screen", "print"...; NULL: matches only "all" */
	double width, height;		/* the viewport (the page box when paged), in px */
	double deviceWidth, deviceHeight;	/* the screen, in px; 0: the viewport's */
	double resolution;		/* dppx; 0: 1 */
	double fontSize;		/* the initial value of font-size, in px, for em in queries (1.3); 0: 16 */
	int color;			/* bits per color component; 0: monochrome */
	int colorIndex;			/* entries of a color lookup table; 0: none */
	int monochrome;			/* bits per pixel of a monochrome device; 0: not one */
	int grid;			/* a grid device (a terminal) */
	/* a discrete feature's value ("prefers-color-scheme" gives "dark"): NULL when unknown. NULL: all unknown */
	const char *(*feature)(void *data, const char *name);
	void *data;
	int container;			/* private: a container query's (inline-size, block-size; unknown sizes below 0) */
} W_CSSMediaEnvironment;

/* a <media-query-list> (an empty one is true, 2.1) */
int W_CSSMediaListMatches(const W_CSSValueList *queries, const W_CSSMediaEnvironment *environment);
/* the same from text ("screen and (min-width: 40em)") */
int W_CSSMediaTextMatches(const char *text, const W_CSSMediaEnvironment *environment);
/* the list parses (each query of it): for an editor */
int W_CSSMediaListValid(const W_CSSValueList *queries);

/* a container (Containment 3, 6) as a query sees it */
typedef struct {
	double width, height;		/* its content box, in px; below 0: unknown (not laid out) */
	double fontSize;		/* for em in the query; 0: 16 */
	/* style(...): its contents (a declaration, or a custom property's name) against the container: 1, 0, -1
	 * unknown */
	int (*style)(void *data, const W_CSSValueList *query);
	void *data;
} W_CSSContainerQuery;

/* a <container-condition> */
int W_CSSContainerMatches(const W_CSSValueList *condition, const W_CSSContainerQuery *query);

/* a <supports-condition>: the prelude of @supports */
int W_CSSSupports(const W_CSSValueList *condition);
/* the argument of supports() in @import: a condition, or a declaration alone */
int W_CSSSupportsImport(const W_CSSValueList *arguments);

#endif
