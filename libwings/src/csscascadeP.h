/*
 * csscascadeP.h -- the cascade: the value of each property of each
 * element (private; csscascade.c)
 *
 * CSS Cascading and Inheritance Level 5 (which holds the cascade of CSS1,
 * CSS 2.1 and Level 3 and 4) over the style sheets of the three origins:
 * the rules read by csssyntax.c, their selectors by cssselector.c (CSS
 * Nesting: nested style rules, the declarations around them in their
 * order), @import (by the caller's loader, with its layer, supports()
 * and media), @media and @supports (cssmedia.c), @layer (named, nested,
 * anonymous), @namespace, @property; the declarations valid by their
 * property's grammar (cssgrammar.c), shorthands set as their longhands,
 * the HTML style attribute. Sorted as 6.1 says: origin and importance,
 * the style attribute before rules, layers (the reverse for !important),
 * specificity, order of appearance; "revert" and "revert-layer" rolled
 * back; then defaulting (7): inherited properties from the parent,
 * the others their initial value, "initial", "inherit", "unset".
 * Custom properties (CSS Custom Properties 1; registered by @property)
 * are worked out first, with var() between them and their cycles; then
 * var(), env() and attr() in the other values are substituted and the
 * values checked again (invalid at computed-value time: unset).
 *
 * What a style holds are those values: what computing each property
 * (absolute lengths, colors) does with them is not done here. @scope,
 * @container (it needs the layout), @starting-style and the animation
 * origins are not read yet. The media queries are evaluated against the
 * environment given when the style sheets are added.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSCASCADEP_H
#define WINGS_CSSCASCADEP_H

#include "cssP.h"
#include "cssgrammarP.h"
#include "cssmediaP.h"
#include "cssselectorP.h"
#include "domP.h"

typedef enum {
	W_CSSOriginUserAgent,
	W_CSSOriginUser,
	W_CSSOriginAuthor
} W_CSSOrigin;

typedef struct {
	W_CSSMediaEnvironment media;
	/* a style sheet of @import or <link>: its text (wmalloc, decoded: W_DecodeCSSStylesheet), NULL when it
	 * cannot be had. url as written, base the url of the sheet or document it is in (NULL: none) */
	char *(*load)(void *data, const char *url, const char *base);
	/* env(): the value of an environment variable as CSS text ("10px"), NULL when it has none */
	const char *(*environment)(void *data, const char *name);
	void *data;
	/* what only the running page knows (hover, focus, states): its fields are copied into each matching's;
	 * NULL: none */
	const W_CSSMatchContext *state;
} W_CSSCascadeOptions;

typedef struct W_CSSCascade W_CSSCascade;
typedef struct W_CSSStyle W_CSSStyle;

/* options may be NULL (no media, no loading, no environment) */
W_CSSCascade *W_NewCSSCascade(const W_CSSCascadeOptions *options);
void W_FreeCSSCascade(W_CSSCascade *cascade);

/* a style sheet of the origin, url its address (for its @imports; may be NULL) */
void W_CSSCascadeAddText(W_CSSCascade *cascade, W_CSSOrigin origin, const char *text, const char *url);
/* the author style sheets of a document, in tree order: <style> and <link rel="stylesheet"> (by the loader),
 * with their media; base the document's url (may be NULL) */
void W_CSSCascadeAddDocument(W_CSSCascade *cascade, const W_DomNode *document, const char *base);

/*
 * The style of an element (pseudo W_CSSNoPseudoElement), or of one of its
 * pseudo-elements; parent the style of the element it inherits from (its
 * parent's; the element's own for a pseudo-element), NULL for the root.
 * The style refers to the cascade's rules and to parent: both outlive it.
 */
W_CSSStyle *W_CSSComputeStyle(W_CSSCascade *cascade, const W_DomNode *element, const W_CSSStyle *parent,
			      W_CSSPseudoElement pseudo);
void W_FreeCSSStyle(W_CSSStyle *style);

/*
 * A property's value in the style (by W_CSSPropertyIndex; a longhand):
 * never NULL; "initial" kept as the keyword when the initial value is
 * one only prose gives
 */
const W_CSSValueList *W_CSSStyleValue(const W_CSSStyle *style, int property);
/* a custom property's ("--name"); NULL: the guaranteed-invalid value */
const W_CSSValueList *W_CSSStyleCustomProperty(const W_CSSStyle *style, const char *name);
/* a property's value written back (W_CSSValuesText; a shorthand: its longhands' "name: value; ..."), a new string
 * (wfree); NULL: no such property */
char *W_CSSStyleValueText(const W_CSSStyle *style, const char *property);

#endif
