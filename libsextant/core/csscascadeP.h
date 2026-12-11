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
 * the HTML style attribute; @scope (Cascade 6), @container (sizes from
 * the caller's layout), @starting-style, @page and its margin boxes, and
 * the at-rules of descriptors (@font-face, @keyframes, @counter-style...)
 * kept for those who use them. Sorted as 6.1 says: origin and importance,
 * the style attribute before rules, layers (the reverse for !important),
 * specificity, scope proximity, order of appearance; "revert" and "revert-layer" rolled
 * back; then defaulting (7): inherited properties from the parent,
 * the others their initial value, "initial", "inherit", "unset".
 * Custom properties (CSS Custom Properties 1; registered by @property)
 * are worked out first, with var() between them and their cycles; then
 * var(), env() and attr() in the other values are substituted and the
 * values checked again (invalid at computed-value time: unset).
 *
 * A style holds the computed values (csscomputeP.h). The animation and
 * transition origins are not there yet. The media queries are evaluated against the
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
#include <Sextant/SXLayout.h>
#include <Sextant/SXStyle.h>

typedef enum {
	W_CSSOriginUserAgent,
	W_CSSOriginUser,
	W_CSSOriginAuthor
} W_CSSOrigin;

typedef struct SXStyle W_CSSStyle;

typedef struct {
	W_CSSMediaEnvironment media;
	/* env(): the value of an environment variable as CSS text ("10px"), NULL when it has none */
	const char *(*environment)(void *data, const char *name);
	void *data;
	/* @container: the size of a container's content box in px (an element whose container-type is size or
	 * inline-size), each below 0 while not known; NULL: none known */
	void (*containerSize)(void *data, const W_DomNode *element, double *width, double *height);
	/*
	 * Where the engine runs (SXPlatform.h): the bytes of the style
	 * sheets of @import and <link> (data: URLs the cascade reads itself),
	 * the installed fonts whose metrics ex, cap, ch, ic and line-height:
	 * normal take (none known: ex and ch 0.5em, cap and ic 1em, normal
	 * 1.2, Values 4, 6.1.1), what matching asks (:dir()). NULL: none of
	 * these
	 */
	const struct SXPlatform *platform;
	/* what only the running page knows (hover, focus, states): its fields are copied into each matching's;
	 * NULL: none */
	const W_CSSMatchContext *state;
	/* the page's style sheets parsed once, kept from cascade to cascade (SXStyle.h); NULL: none */
	struct SXStyleCache *cache;
} W_CSSCascadeOptions;

typedef struct SXStyleCache W_CSSStyleCache;

W_CSSStyleCache *W_NewCSSStyleCache(void);
void W_FreeCSSStyleCache(W_CSSStyleCache *cache);

typedef struct SXCascade W_CSSCascade;

/* options may be NULL (no media, no loading, no environment) */
W_CSSCascade *W_NewCSSCascade(const W_CSSCascadeOptions *options);
/* the media the cascade was made for (its options') */
const W_CSSMediaEnvironment *W_CSSCascadeMedia(const W_CSSCascade *cascade);
void W_FreeCSSCascade(W_CSSCascade *cascade);

/* a style sheet of the origin, url its address (for its @imports; may be NULL) */
void W_CSSCascadeAddText(W_CSSCascade *cascade, W_CSSOrigin origin, const char *text, const char *url);
/* the author style sheets of a document, in tree order: <style> and <link rel="stylesheet"> (by the loader),
 * with their media; base the document's url (may be NULL) */
void W_CSSCascadeAddDocument(W_CSSCascade *cascade, const W_DomNode *document, const char *base);
/*
 * The rendering of HTML (HTML Standard, 15) for document: the user agent
 * style sheet (the parts its quirks mode, its being HTML or XML, its
 * encoding call for), the presentational hints, and the rules given in
 * prose for each HTML element. Before the document's own sheets or after:
 * each goes to its origin, the hints to the author level under every
 * author layer, with zero specificity (Cascade 5, 6.1).
 */
void W_CSSCascadeAddHTMLStyle(W_CSSCascade *cascade, const W_DomNode *document);

/*
 * The style of an element (pseudo W_CSSNoPseudoElement), or of one of its
 * pseudo-elements; parent the style of the element it inherits from (its
 * parent's; the element's own for a pseudo-element), NULL for the root.
 * The style refers to the cascade's rules and to parent: both outlive it.
 */
W_CSSStyle *W_CSSComputeStyle(W_CSSCascade *cascade, const W_DomNode *element, const W_CSSStyle *parent,
			      W_CSSPseudoElement pseudo);
/*
 * Whether a rule may give the element's pseudo-element a value: 0 when
 * none can, its style then only inherited and initial values (its
 * content none for ::before and ::after), so it need not be computed.
 */
int W_CSSCascadeMayMatchPseudo(W_CSSCascade *cascade, const W_DomNode *element, W_CSSPseudoElement pseudo);
/* the same with the rules of @starting-style too: the style before the element's first one (Transitions 2, 3) */
W_CSSStyle *W_CSSComputeStartingStyle(W_CSSCascade *cascade, const W_DomNode *element, const W_CSSStyle *parent,
				      W_CSSPseudoElement pseudo);

/* in a page's style (W_CSSComputePageStyle), the descriptors of @page (size, page-orientation, marks, bleed) are
 * read as custom properties of their name: W_CSSStyleCustomProperty(style, "size") */

/* a page's pseudo-classes (Paged Media 3, 4.2) */
enum {
	W_CSSPageFirst = SXPageFirst, W_CSSPageLeft = SXPageLeft, W_CSSPageRight = SXPageRight, W_CSSPageBlank = SXPageBlank
};

/* the style of @page for a page: page its name (NULL: none), pseudos those it has; margin one of its margin boxes
 * ("top-left", its parent the page's style) or NULL for the page itself (its parent the root element's) */
W_CSSStyle *W_CSSComputePageStyle(W_CSSCascade *cascade, const char *page, unsigned pseudos, const char *margin,
				  const W_CSSStyle *parent);
void W_FreeCSSStyle(W_CSSStyle *style);
/* the style a style inherits from (W_CSSComputeStyle's parent), NULL the root's or a page's */
const W_CSSStyle *W_CSSStyleParent(const W_CSSStyle *style);

/*
 * A property's computed value in the style (by W_CSSPropertyIndex; a
 * longhand: csscomputeP.h): never NULL; "initial" kept as the keyword when
 * the initial value is one only prose gives
 */
const W_CSSValueList *W_CSSStyleValue(const W_CSSStyle *style, int property);
/* a custom property's ("--name"); NULL: the guaranteed-invalid value */
const W_CSSValueList *W_CSSStyleCustomProperty(const W_CSSStyle *style, const char *name);
/* a property's value written back (W_CSSValuesText; a shorthand: its longhands' "name: value; ..."), a new string
 * (SX_Free); NULL: no such property */
char *W_CSSStyleValueText(const W_CSSStyle *style, const char *property);


/* ---- At-rules of descriptors ---- */

typedef struct {
	char *name;			/* a descriptor's, a property's (a keyframe's: longhands, a pending shorthand) */
	W_CSSValueList value;
} W_CSSDescriptorValue;

/* a keyframe of @keyframes: its offsets (0 to 1; with ranges[i] a <timeline-range-name>, NULL none) and values */
typedef struct {
	double *offsets;
	char **ranges;
	int offsetCount;
	W_CSSDescriptorValue *values;
	int count;
} W_CSSKeyframe;

/* @font-face, @counter-style, @font-palette-values, @position-try, @view-transition, @keyframes... */
typedef struct {
	char *atRule;			/* lowercase, without the "@" */
	char *name;			/* the one its prelude gives (a counter style's, keyframes'); NULL: none */
	W_CSSDescriptorValue *descriptors;	/* those valid for it, the last of a name kept */
	int count;
	W_CSSKeyframe *keyframes;
	int keyframeCount;
} W_CSSAtRuleBlock;

/* the blocks of an at-rule ("font-face") that apply, in the cascade's order (origin, layer, appearance): *blocks a
 * new array (SX_Free) of the cascade's blocks */
int W_CSSCascadeAtRules(W_CSSCascade *cascade, const char *atRule, const W_CSSAtRuleBlock ***blocks);
/* the block of the at-rule and name that wins (the last in that order): @keyframes, @counter-style...; NULL none */
const W_CSSAtRuleBlock *W_CSSCascadeNamedAtRule(W_CSSCascade *cascade, const char *atRule, const char *name);
void W_FreeCSSKeyframe(W_CSSKeyframe *keyframe);
void W_FreeCSSAtRuleBlock(W_CSSAtRuleBlock *block);

#endif
