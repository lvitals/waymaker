/*
 * cssselectorP.h -- selectors (private; cssselector.c)
 *
 * Selectors Level 4, the selectors of CSS1, CSS 2.1 and CSS3 included:
 * a selector list read from the component values of csssyntax.c (the
 * prelude of a style rule, a query's text), each complex selector's
 * specificity (17), the selector matched against an element of the tree
 * of dom.c (from its subject leftwards, giving up early where no other
 * element can match, as browsers do), and a selector list written back
 * as CSSOM serializes it (6.7.2 of CSSOM).
 *
 * Besides Selectors 4: the pseudo-elements of CSS Pseudo-Elements 4, the
 * nesting selector "&" of CSS Nesting, and the shadow tree selectors of
 * CSS Scoping (:host, :host(), :host-context(), ::slotted(), ::part())
 * and :state() of the HTML Standard, read so that a rule holding one is
 * not dropped; the tree has no shadow trees and no custom elements, so
 * they match nothing. The pseudo-classes the HTML Standard defines
 * (4.16.3: links, forms, :defined, :dir(), :heading...) match by what the
 * document says; what only a running page knows (hovering, focus, a
 * visited link, a form's validity, playing media) comes from the
 * W_CSSMatchContext.
 *
 * A selector that is not valid is not given: the parse returns NULL. In
 * the forgiving lists of :is() and :where(), an item that is not valid
 * is dropped and its text kept, to be written back.
 *
 * Memory is the engine's (webbaseP.h): the C library's, freed with free();
 * running out of it aborts.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSSELECTORP_H
#define WINGS_CSSSELECTORP_H

#include "cssP.h"
#include "domP.h"

/* ------------------------------------------------------------------ */
/* What a selector is made of                                         */
/* ------------------------------------------------------------------ */

typedef struct W_CSSSelectorList W_CSSSelectorList;
typedef struct W_CSSCompound W_CSSCompound;

typedef enum {
	W_CSSTypeSelector,		/* E, ns|E */
	W_CSSUniversalSelector,		/* *, ns|* */
	W_CSSIDSelector,		/* #id */
	W_CSSClassSelector,		/* .class */
	W_CSSAttributeSelector,		/* [att], [att=val]... */
	W_CSSPseudoClassSelector,	/* :hover, :nth-child()... */
	W_CSSNestingSelector,		/* & */
	W_CSSAnchorSelector		/* the element :has() is matched for: the left end of its relative selectors,
					 * never written */
} W_CSSSimpleSelectorType;

/* the namespace a type, universal or attribute selector asks for */
typedef enum {
	W_CSSAnyNamespace,		/* "*|", or no prefix where no default namespace applies */
	W_CSSNoNamespace,		/* "|", or an attribute without a prefix */
	W_CSSInNamespace		/* a prefix's, or the default namespace */
} W_CSSNamespaceMatch;

typedef enum {
	W_CSSAttributeExists,		/* [att] */
	W_CSSAttributeEquals,		/* [att=val] */
	W_CSSAttributeIncludes,		/* [att~=val] */
	W_CSSAttributeDashMatch,	/* [att|=val] */
	W_CSSAttributePrefix,		/* [att^=val] */
	W_CSSAttributeSuffix,		/* [att$=val] */
	W_CSSAttributeSubstring		/* [att*=val] */
} W_CSSAttributeOperator;

typedef enum {
	W_CSSCaseByDocument,		/* the document language's: ASCII case-insensitive for some HTML attributes */
	W_CSSCaseInsensitive,		/* [att=val i] */
	W_CSSCaseSensitive		/* [att=val s] */
} W_CSSAttributeCase;

typedef enum {
	/* logical (4) */
	W_CSSPseudoIs, W_CSSPseudoWhere, W_CSSPseudoNot, W_CSSPseudoHas,
	/* tree-structural (14) */
	W_CSSPseudoRoot, W_CSSPseudoEmpty, W_CSSPseudoScope,
	W_CSSPseudoFirstChild, W_CSSPseudoLastChild, W_CSSPseudoOnlyChild,
	W_CSSPseudoFirstOfType, W_CSSPseudoLastOfType, W_CSSPseudoOnlyOfType,
	W_CSSPseudoNthChild, W_CSSPseudoNthLastChild, W_CSSPseudoNthOfType, W_CSSPseudoNthLastOfType,
	/* linguistic (7) */
	W_CSSPseudoLang, W_CSSPseudoDir,
	/* location (8) */
	W_CSSPseudoAnyLink, W_CSSPseudoLink, W_CSSPseudoVisited, W_CSSPseudoTarget,
	/* user action (9) */
	W_CSSPseudoHover, W_CSSPseudoActive, W_CSSPseudoFocus, W_CSSPseudoFocusVisible, W_CSSPseudoFocusWithin,
	/* input (13), as the HTML Standard defines them */
	W_CSSPseudoEnabled, W_CSSPseudoDisabled, W_CSSPseudoReadOnly, W_CSSPseudoReadWrite,
	W_CSSPseudoPlaceholderShown, W_CSSPseudoDefault, W_CSSPseudoChecked, W_CSSPseudoIndeterminate,
	W_CSSPseudoValid, W_CSSPseudoInvalid, W_CSSPseudoInRange, W_CSSPseudoOutOfRange,
	W_CSSPseudoRequired, W_CSSPseudoOptional, W_CSSPseudoUserValid, W_CSSPseudoUserInvalid,
	W_CSSPseudoAutofill,
	/* the HTML Standard's others */
	W_CSSPseudoDefined, W_CSSPseudoHeading, W_CSSPseudoOpen, W_CSSPseudoModal, W_CSSPseudoPopoverOpen,
	W_CSSPseudoFullscreen, W_CSSPseudoPictureInPicture,
	W_CSSPseudoPlaying, W_CSSPseudoPaused, W_CSSPseudoSeeking, W_CSSPseudoBuffering, W_CSSPseudoStalled,
	W_CSSPseudoMuted, W_CSSPseudoVolumeLocked,
	W_CSSPseudoState,
	/* CSS Scoping */
	W_CSSPseudoHost, W_CSSPseudoHostContext,
	W_CSSPseudoClassCount
} W_CSSPseudoClass;

typedef enum {
	W_CSSNoPseudoElement,
	W_CSSPseudoBefore, W_CSSPseudoAfter, W_CSSPseudoFirstLine, W_CSSPseudoFirstLetter, W_CSSPseudoMarker,
	W_CSSPseudoPlaceholder, W_CSSPseudoSelection, W_CSSPseudoTargetText, W_CSSPseudoSpellingError,
	W_CSSPseudoGrammarError, W_CSSPseudoFileSelectorButton, W_CSSPseudoBackdrop, W_CSSPseudoDetailsContent,
	W_CSSPseudoHighlight,		/* ::highlight(name) */
	W_CSSPseudoPart,		/* ::part(name...) */
	W_CSSPseudoSlotted,		/* ::slotted(compound) */
	W_CSSPseudoElementCount
} W_CSSPseudoElement;

typedef struct {
	W_CSSSimpleSelectorType type;
	/* a type selector's local name, an id, a class, an attribute's name (UTF-8, as written) */
	char *name;
	char *lowerName;		/* name in ASCII lowercase: what HTML elements of HTML documents match */
	/* a type, universal or attribute selector's namespace */
	W_CSSNamespaceMatch namespaceMatch;
	char *namespaceURI;		/* W_CSSInNamespace */
	char *prefix;			/* the prefix as written ("" for "|", "*" for "*|"); NULL when none was */
	/* an attribute selector's */
	W_CSSAttributeOperator op;
	char *value;
	W_CSSAttributeCase attributeCase;
	/* a pseudo-class's */
	W_CSSPseudoClass pseudo;
	long a, b;			/* :nth-*(): An+B */
	W_CSSSelectorList *argument;	/* :is(), :where(), :not(), :has(), :nth-child(of S), :host(), :host-context() */
	char **strings;			/* :lang() ranges, :dir() and :state() idents */
	char *quoted;			/* ... each one written as a string (1) or an ident (0) */
	int stringCount;
	long *levels;			/* :heading(): the levels */
	int levelCount;
	const W_CSSSelectorList *nestingParent;	/* "&": the selectors of the rule it is nested in (not owned); NULL:
						 * :scope */
} W_CSSSimpleSelector;

typedef enum {
	W_CSSDescendant,		/* "a b" */
	W_CSSChild,			/* "a > b" */
	W_CSSNextSibling,		/* "a + b" */
	W_CSSSubsequentSibling		/* "a ~ b" */
} W_CSSCombinator;

struct W_CSSCompound {
	W_CSSSimpleSelector *simple;
	int count, capacity;
	W_CSSCombinator combinator;	/* between this compound and the one on its left */
};

/* a pseudo-element at the end of a selector, and the pseudo-classes that follow it ("::part(x):hover") */
typedef struct {
	W_CSSPseudoElement kind;
	int legacy;			/* written with one colon (":before") */
	char **names;			/* ::part()'s names, ::highlight()'s one */
	int nameCount;
	W_CSSSelectorList *argument;	/* ::slotted()'s compound, one selector of one compound */
	W_CSSCompound after;		/* the pseudo-classes after it */
} W_CSSPseudoElementSelector;

typedef struct {
	W_CSSCompound *compounds;	/* from the subject (0) leftwards */
	int count, capacity;
	W_CSSPseudoElementSelector *pseudoElements;	/* in their order: "::part(x)::before" has two */
	int pseudoElementCount;
	unsigned specificity;		/* W_CSS_SPECIFICITY() */
	int relative;			/* a relative selector (in :has()): compounds[count - 1] is the anchor */
} W_CSSSelector;

/* an item of a forgiving list (:is(), :where()) that was not valid: dropped, its text kept */
typedef struct {
	char *text;
	int index;			/* written before selectors[index] */
} W_CSSForgivenSelector;

struct W_CSSSelectorList {
	W_CSSSelector *selectors;
	int count, capacity;
	W_CSSForgivenSelector *forgiven;
	int forgivenCount;
};

/* specificity (17): three components, each held to W_CSS_SPECIFICITY_MAX, compared as one number */
#define W_CSS_SPECIFICITY_BITS 10
#define W_CSS_SPECIFICITY_MAX ((1u << W_CSS_SPECIFICITY_BITS) - 1)
#define W_CSS_SPECIFICITY(a, b, c) \
	(((unsigned)(a) << (2 * W_CSS_SPECIFICITY_BITS)) | ((unsigned)(b) << W_CSS_SPECIFICITY_BITS) | (unsigned)(c))
#define W_CSS_SPECIFICITY_A(s) ((s) >> (2 * W_CSS_SPECIFICITY_BITS))
#define W_CSS_SPECIFICITY_B(s) (((s) >> W_CSS_SPECIFICITY_BITS) & W_CSS_SPECIFICITY_MAX)
#define W_CSS_SPECIFICITY_C(s) ((s) & W_CSS_SPECIFICITY_MAX)

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

/* a prefix of @namespace (CSS Namespaces 3) */
typedef struct {
	const char *prefix;
	const char *uri;
} W_CSSNamespacePrefix;

typedef struct {
	const char *defaultNamespace;	/* @namespace without a prefix; NULL: none */
	const W_CSSNamespacePrefix *prefixes;
	int prefixCount;
	/* a nested style rule's (CSS Nesting 3.1): the selectors of the rule it is in, what "&" stands for. A
	 * selector without "&" is relative to them ("> a" is "& > a"). NULL: "&" is :scope */
	const W_CSSSelectorList *parent;
	int nested;
	/* in @scope (Cascade 6, 2.5): a selector with :scope, as one with "&", is not made relative */
	int scoped;
} W_CSSSelectorOptions;

/*
 * values (whitespace around allowed), from source, read as a
 * <selector-list>; options may be NULL (no namespaces, not nested). NULL
 * when they are not one.
 */
W_CSSSelectorList *W_ParseCSSSelectorList(const W_CSSSource *source, const W_CSSValueList *values,
					  const W_CSSSelectorOptions *options);
/* a selector list's text, as W_ParseCSSComponentValues would read it */
W_CSSSelectorList *W_ParseCSSSelectorText(const char *text, const W_CSSSelectorOptions *options);
void W_FreeCSSSelectorList(W_CSSSelectorList *list);

/* the list written back (CSSOM 6.7.2), a new string (SX_Free) */
char *W_CSSSelectorListText(const W_CSSSelectorList *list);

/* the pseudo-element a selector is for (W_CSSNoPseudoElement: the element), the first of a chain */
W_CSSPseudoElement W_CSSSelectorPseudoElement(const W_CSSSelector *selector);

/* ------------------------------------------------------------------ */
/* Matching                                                           */
/* ------------------------------------------------------------------ */

/*
 * What a selector is matched with besides the tree. W_InitCSSMatchContext
 * fills in what the tree says; the rest is for the caller to set.
 */
struct W_WebPlatform;

typedef struct W_CSSMatchContext {
	/* the document: from the tree */
	int html;			/* an HTML document: names of HTML elements matched in lowercase */
	W_DomQuirksMode mode;		/* quirks: ids and classes matched ASCII case-insensitively */
	const char *language;		/* the document's language when no element gives one: its pragma-set
					 * default language (<meta http-equiv="content-language">), else NULL;
					 * the caller may put the transport's there */
	/* what only the running page knows: NULL, none */
	const W_DomNode *scope;		/* :scope; NULL: the root element */
	const W_DomNode *target;	/* :target, the element the URL's fragment points to */
	const W_DomNode *hover;		/* under the pointer: it and its ancestors match :hover */
	const W_DomNode *active;	/* being activated: it and its ancestors match :active */
	const W_DomNode *focus;		/* :focus; its ancestors match :focus-within */
	int focusVisible;		/* the focus is shown: :focus-visible */
	/* where the engine runs (webplatformP.h): the bidi classes the auto directionality looks for (:dir()); NULL:
	 * no character is strong, so dir=auto is ltr */
	const struct W_WebPlatform *platform;
	/* the other states (a visited link, a form control's validity, an open popover, playing media...): 1 when
	 * the element is in it, 0 when not, -1 to go by the document; NULL: all by the document, where these are
	 * never matched */
	int (*state)(void *data, const W_DomNode *element, W_CSSPseudoClass pseudo);
	void *data;
	const W_DomNode *anchor;	/* private: the element :has() is matched for */
} W_CSSMatchContext;

/* context zeroed, then the document node is in (when it is in one) read: HTML or XML, quirks, language */
void W_InitCSSMatchContext(W_CSSMatchContext *context, const W_DomNode *node);

/* the selector matches element (for a selector with a pseudo-element: element is its originating element) */
int W_CSSSelectorMatches(const W_CSSSelector *selector, const W_DomNode *element, const W_CSSMatchContext *context);
/* one of the list's selectors without a pseudo-element matches element (DOM's Element.matches) */
int W_CSSSelectorListMatches(const W_CSSSelectorList *list, const W_DomNode *element,
			     const W_CSSMatchContext *context);

/* the first element under root (not root itself) in tree order that the list matches (DOM's querySelector) */
W_DomNode *W_CSSQuerySelector(const W_DomNode *root, const W_CSSSelectorList *list,
			      const W_CSSMatchContext *context);
/* all of them, in tree order: *elements a new array (SX_Free) of *count */
void W_CSSQuerySelectorAll(const W_DomNode *root, const W_CSSSelectorList *list, const W_CSSMatchContext *context,
			   W_DomNode ***elements, int *count);

#endif
