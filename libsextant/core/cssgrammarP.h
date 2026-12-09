/*
 * cssgrammarP.h -- the grammars of CSS values: whether a declaration is
 * valid for its property (private; cssgrammar.c)
 *
 * The value definition syntax of CSS Values and Units 4 (2: keywords,
 * literals, <types> with their ranges, <'property'> and <function()>
 * references, functional notations and blocks, juxtaposition, &&, ||, |,
 * [ ], and the multipliers * + ? {A,B} # ! with the rules of the commas
 * between optional terms) read into a tree, and the component values of
 * csssyntax.c matched against it, every way the grammar allows.
 *
 * The grammars are the specifications' (cssdefinitionsP.h: webref). The
 * types the specifications define in prose are code here: numbers and
 * the dimensions with their units, percentages, strings, idents and
 * <custom-ident>, <dashed-ident>, <url>, <declaration-value>,
 * <any-value>, <hex-color>, and <color> by csscolor.c. The math functions
 * (calc(), min(), max(), clamp(), round(), mod(), rem(), the
 * trigonometric and exponential ones, abs(), sign()) are read wherever a
 * number, dimension or percentage may be, and their type computed as
 * Values 4 says (10.9), so that calc(1px + 2) or a length where a number
 * goes is refused.
 *
 * A declaration is valid when its value matches its property's grammar,
 * is a CSS-wide keyword alone, or holds an arbitrary substitution function
 * (var(), env(), attr(), if()): such a value is only checked when it is
 * substituted (Values 5, 6.1). A custom property ("--name") takes any
 * value. A matching that would take too long or go too deep (a hostile
 * file) is a value refused.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSGRAMMARP_H
#define WINGS_CSSGRAMMARP_H

#include "cssP.h"
#include "cssdefinitionsP.h"

typedef enum {
	W_CSSValueInvalid,
	W_CSSValueValid,		/* matches the grammar */
	W_CSSValueWideKeyword,		/* initial, inherit, unset, revert, revert-layer */
	W_CSSValuePending,		/* holds var() or another substitution function: checked once substituted */
	W_CSSValueCustom		/* of a custom property */
} W_CSSValueValidity;

/* the value of a declaration of the property (its name as written: matched ASCII case-insensitively, but a custom
 * property's) */
W_CSSValueValidity W_CSSPropertyValueValidity(const char *property, const W_CSSValueList *value);
/* a known property (or a custom one) */
int W_CSSIsProperty(const char *property);
/* the value of a descriptor of an at-rule (its name without the "@") */
int W_CSSDescriptorValueValid(const char *atRule, const char *descriptor, const W_CSSValueList *value);
/* values against a grammar written in the value definition syntax ("<length> | auto") */
int W_CSSValueMatchesSyntax(const char *syntax, const W_CSSValueList *value);

/* whether a property's grammar (a syntax's) holds the type ("color") somewhere */
int W_CSSPropertyTakesType(int property, const char *type);
int W_CSSSyntaxTakesType(const char *syntax, const char *type);
/* a unit (any case): 1 absolute, *canonical the unit of its type ("px", "deg", "s", "hz", "dppx", "fr", "db", "st")
 * and *factor what one is in it; 2 a relative length (em, vw, cqi...); 0 not a unit */
int W_CSSUnitInfo(const char *unit, const char **canonical, double *factor);


/* ---- Properties and their shorthands ---- */

/* the index of a property in W_CSSProperties (a legacy alias: of the property it is one of), -1 when there is none */
int W_CSSPropertyIndex(const char *name);
int W_CSSIsShorthand(int property);
/* the longhands a shorthand sets, down to those that are no shorthand (a longhand: itself); the count put in out */
int W_CSSLonghands(int property, int *out, int max);

typedef struct {
	int property;
	W_CSSValueList value;
} W_CSSLonghandValue;

/*
 * A valid value of a shorthand as the values of its longhands: each part
 * of the value to the longhand its grammar names there, or to the one
 * whose grammar takes it; the sides of a box ({1,4}) by the rule of CSS
 * 2.1 8.3; lists of layers (background, transition) layer by layer; a
 * longhand left out "initial", a CSS-wide keyword to them all. 0 when the
 * value is not one; *longhands a new array (W_FreeCSSLonghandValues).
 * What a specification says of a shorthand in prose alone (flex: none is
 * 0 0 auto) is not known.
 */
int W_CSSExpandShorthand(int property, const W_CSSValueList *value, W_CSSLonghandValue **longhands, int *count);
void W_FreeCSSLonghandValues(W_CSSLonghandValue *longhands, int count);

#endif
