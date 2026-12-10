/*
 * SXStyle.h -- Sextant's style: the value of each CSS property of each element
 *
 * A cascade gathers the style sheets of the three origins (CSS Cascading
 * and Inheritance 5): the user agent's (the rendering of HTML, HTML
 * Standard 15, or a sheet of the embedder's), the user's, the author's
 * (a document's <style> and <link rel="stylesheet">, read through the
 * platform's load). It is made for one medium: the media queries of
 * @media, @import and <link media> are answered by what SXMedia says.
 * The computed style of an element is what the layout (SXLayout.h)
 * reads; an embedder may read it too, a property at a time, as CSS
 * text.
 *
 * Not here yet: what only a running page knows (hover, focus, visited
 * links: nothing matches them), animations and transitions.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef SEXTANT_SXSTYLE_H
#define SEXTANT_SXSTYLE_H

#include <Sextant/SXDOM.h>
#include <Sextant/SXPlatform.h>

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

typedef struct SXCascade SXCascade;
typedef struct SXStyle SXStyle;

typedef enum {
	SXOriginUserAgent,
	SXOriginUser,
	SXOriginAuthor
} SXOrigin;

/* the medium the style is for (Media Queries 4) */
typedef struct {
	const char *type;		/* "screen", "print"...; NULL: matches only "all" */
	double width, height;		/* the viewport (the page area when paged), in CSS px */
	double deviceWidth, deviceHeight;	/* the screen, in px; 0: the viewport's */
	double resolution;		/* device pixels per CSS px; 0: 1 */
	double fontSize;		/* the initial value of font-size in px, for em in queries; 0: 16 */
	int color;			/* bits per color component; 0: monochrome */
	int colorIndex;			/* entries of a color lookup table; 0: none */
	int monochrome;			/* bits per pixel of a monochrome device; 0: not one */
	int grid;			/* a grid device (a terminal) */
	/* a discrete feature's value: "prefers-color-scheme" gives "dark"; NULL when not known. NULL: none known */
	const char *(*feature)(void *data, const char *name);
	void *data;			/* given to feature */
} SXMedia;

/*
 * The style sheets of a page parsed once, for every cascade made of it (a
 * new width or zoom, a style sheet that came): the syntax of each sheet
 * and of its blocks, by their text, and each of their declarations
 * checked against its property's grammar, its shorthand expanded. What
 * depends on the medium and the document (@media, @import, the order of
 * the layers, the base of the URLs, the selectors) each cascade still
 * works out. A page's: free it after the cascades that were given it.
 */
typedef struct SXStyleCache SXStyleCache;

SXStyleCache *SXNewStyleCache(void);
void SXFreeStyleCache(SXStyleCache *cache);

typedef struct {
	SXMedia media;
	/* env(): an environment variable's value as CSS text ("10px"); NULL when it has none. NULL: none has one */
	const char *(*environment)(void *data, const char *name);
	void *data;			/* given to environment */
	/*
	 * Where the engine runs: the bytes of the style sheets @import and
	 * <link> point to (data: URLs the cascade reads itself), the
	 * installed fonts whose metrics ex, ch, cap, ic and line-height:
	 * normal take, the bidi classes :dir() looks at. NULL: none of these
	 * (ex and ch 0.5em, cap and ic 1em, normal 1.2, Values 4, 6.1.1)
	 */
	const SXPlatform *platform;
	/* the page's style sheets parsed once (SXNewStyleCache), for this cascade and the next; NULL: parsed here */
	SXStyleCache *cache;
} SXCascadeOptions;

/* a cascade with no style sheet yet; options may be NULL: no medium (only "all" matches), nothing loaded */
SXCascade *SXNewCascade(const SXCascadeOptions *options);
/* freed with its rules: free the styles computed from it first */
void SXFreeCascade(SXCascade *cascade);

/* a style sheet of an origin from its text (UTF-8); url its address, what its @imports resolve against (may be
 * NULL) */
void SXCascadeAddStyleSheet(SXCascade *cascade, SXOrigin origin, const char *text, const char *url);
/* the author style sheets of a document in tree order, <style> and <link rel="stylesheet"> with their media; url
 * the document's (NULL: none, so only absolute links are read) */
void SXCascadeAddDocumentStyle(SXCascade *cascade, const SXNode *document, const char *url);
/*
 * The rendering of HTML (HTML Standard, 15) for a document: the user
 * agent style sheet (the parts its quirks mode, its being HTML or XML,
 * its encoding call for), the presentational hints of its attributes,
 * and the rules given in prose for each element. Each goes to its origin
 * whether added before the document's own sheets or after.
 */
void SXCascadeAddHTMLStyle(SXCascade *cascade, const SXNode *document);

/* the element itself, or one of its pseudo-elements */
typedef enum {
	SXPseudoNone,
	SXPseudoBefore,
	SXPseudoAfter,
	SXPseudoMarker,
	SXPseudoFirstLine,
	SXPseudoFirstLetter,
	SXPseudoPlaceholder,
	SXPseudoSelection,
	SXPseudoBackdrop
} SXPseudoElement;

/*
 * The computed style of an element, or of one of its pseudo-elements;
 * parent the style it inherits from (its parent element's; the element's
 * own for a pseudo-element), NULL for the root. The style refers to the
 * cascade and to parent: both outlive it.
 */
SXStyle *SXComputeStyle(SXCascade *cascade, const SXNode *element, const SXStyle *parent, SXPseudoElement pseudo);
void SXFreeStyle(SXStyle *style);

/*
 * A property's computed value written as CSS ("block", "16px"),
 * a shorthand's as its longhands' "name: value; ...", a custom property's
 * ("--name") as its tokens: a new string. NULL when there is no such
 * property, or for a custom one, when it has the guaranteed-invalid value.
 */
char *SXStyleValueText(const SXStyle *style, const char *property);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
