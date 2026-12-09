/*
 * htmlparser.c -- the tree construction of the HTML Living Standard (13.2.6)
 *
 * The tokens of htmltokenizer.c made into a document (domP.h) as the
 * standard says browsers make it: the insertion modes, each written as
 * the standard writes it, the stack of open elements and its scopes, the
 * list of active formatting elements (the Noah's Ark clause, its
 * reconstruction, the adoption agency algorithm), foster parenting of
 * what is misplaced in tables, templates, the quirks modes the DOCTYPE
 * sets, and the rules of foreign content (SVG and MathML), their names
 * and attributes given their case and namespaces. The fragment parsing
 * algorithm (13.4) parses markup for a context element.
 *
 * Characters come from the tokenizer in runs and are processed one by
 * one, as the standard's character tokens; the text inserted is kept
 * pending and given to the tree when another node comes (13.2.6.1).
 *
 * What a browser with scripts does at </script> and with the sanitizer
 * is not here: no script runs, and parsing goes on.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "htmlP.h"
#include "domP.h"

#include "webbaseP.h"

#include <string.h>

#define OUTER_LOOP_LIMIT 8	/* the adoption agency's outer loop runs at most so many times */
#define INNER_LOOP_LIMIT 3	/* past this many steps of its inner loop, formatting elements are let go */
#define NOAHS_ARK_LIMIT 3	/* the same formatting element kept at most so many times after the last marker */
#define REPLACEMENT_CHARACTER 0xFFFD
#define STACK_FIRST_CAPACITY 32

typedef enum {
	Initial, BeforeHTML, BeforeHead, InHead, InHeadNoscript, AfterHead, InBody, Text, InTable, InTableText,
	InCaption, InColumnGroup, InTableBody, InRow, InCell, InTemplate, AfterBody, InFrameset, AfterFrameset,
	AfterAfterBody, AfterAfterFrameset,
	ModeCount
} Mode;

typedef struct {
	const char *name, *value;
	W_DomAttributeNamespace ns;
} Attribute;

/* a token as the tree construction sees it: names adjusted in foreign content, one character at a time */
typedef struct {
	W_HTMLTokenType type;
	const char *name;
	Attribute *attributes;
	int attributeCount;
	int selfClosing;
	const char *publicId, *systemId;
	int forceQuirks;
	const char *data;
	size_t length;
	unsigned character;
} Token;

/* a formatting element's token, kept to make the element again */
typedef struct {
	char *name;
	Attribute *attributes;
	int attributeCount;
} SavedToken;

typedef struct {
	W_DomNode *element;	/* NULL: a marker */
	SavedToken token;
} Formatting;

typedef struct {
	char *s;
	size_t n, capacity;
} Buffer;

/*
 * The names the scopes and the stack are asked about most: how many HTML
 * elements of each are open is counted, so that one that is not answers
 * at once, not after the whole stack has been walked (a page of 100 000
 * nested divs would ask 100 000 times whether a p is in button scope).
 */
/* names in arrays, not pointers, which a shared library would relocate in every program */
#define TRACKED_NAME_SIZE 9	/* the longest ("optgroup") and its NUL */
static const char trackedNames[][TRACKED_NAME_SIZE] = {
	"p", "li", "dd", "dt", "button", "select", "table", "template", "ruby", "form", "caption", "tr", "td", "th",
	"tbody", "thead", "tfoot", "h1", "h2", "h3", "h4", "h5", "h6", "option", "optgroup", "nobr", "body", "html",
	"applet", "marquee", "object", "a", "colgroup", "frameset", "head"
};
#define TRACKED_COUNT ((int)(sizeof(trackedNames) / sizeof(trackedNames[0])))

typedef struct {
	W_DomNode *document;
	W_HTMLTokenizer *tokenizer;
	int open[TRACKED_COUNT];	/* the HTML elements of each tracked name in the stack */
	Mode mode, originalMode;
	W_DomNode **stack;
	int depth, stackCapacity;
	Formatting *formatting;
	int formattingCount, formattingCapacity;
	Mode *templateModes;
	int templateCount, templateCapacity;
	W_DomNode *head, *form, *context;
	/* elements left out of the tree (a second root, the body a frameset replaces): freed at the end, unless
	 * put back in it */
	W_DomNode **detached;
	int detachedCount, detachedCapacity;
	int framesetOk, fosterParenting, scripting, ignoreNextLineFeed, stopped;
	Buffer tableCharacters;	/* the pending table character tokens */
	int tableNonSpace;
	/* the pending text: where it goes and what it is */
	W_DomNode *pendingParent, *pendingReference;
	Buffer pendingText;
	int hasPending;
} Parser;

static void dispatch(Parser *p, Token *t);
static void (*const modeRules[ModeCount])(Parser *, Token *);
static void inBody(Parser *p, Token *t);
static void inHead(Parser *p, Token *t);
static void inTable(Parser *p, Token *t);
static void inTemplate(Parser *p, Token *t);

/* ------------------------------------------------------------------ */
/* Small things                                                       */
/* ------------------------------------------------------------------ */

static void put(Buffer *b, const char *s, size_t n)
{
	if (b->n + n + 1 > b->capacity) {
		b->capacity = b->capacity ? b->capacity : STACK_FIRST_CAPACITY;
		while (b->n + n + 1 > b->capacity)
			b->capacity *= 2;
		b->s = SX_Realloc(b->s, b->capacity);
	}
	memcpy(b->s + b->n, s, n);
	b->n += n;
	b->s[b->n] = 0;
}

static void putCodePoint(Buffer *b, unsigned c)
{
	char u[4];
	size_t n;

	if (c < 0x80) {
		u[0] = (char)c;
		n = 1;
	} else if (c < 0x800) {
		u[0] = (char)(0xC0 | c >> 6);
		u[1] = (char)(0x80 | (c & 0x3F));
		n = 2;
	} else if (c < 0x10000) {
		u[0] = (char)(0xE0 | c >> 12);
		u[1] = (char)(0x80 | (c >> 6 & 0x3F));
		u[2] = (char)(0x80 | (c & 0x3F));
		n = 3;
	} else {
		u[0] = (char)(0xF0 | c >> 18);
		u[1] = (char)(0x80 | (c >> 12 & 0x3F));
		u[2] = (char)(0x80 | (c >> 6 & 0x3F));
		u[3] = (char)(0x80 | (c & 0x3F));
		n = 4;
	}
	put(b, u, n);
}

/* the next code point of UTF-8 text at *at */
static unsigned nextCodePoint(const char *s, size_t length, size_t *at)
{
	unsigned c = 0;
	int n = SX_Utf8Decode(s + *at, length - *at, &c);

	*at += n > 0 ? (size_t)n : 1;
	return n > 0 ? c : REPLACEMENT_CHARACTER;
}

static int isWhitespace(unsigned c)
{
	return c == '\t' || c == '\n' || c == '\f' || c == '\r' || c == ' ';
}

/* name is one of the names of a list ending with NULL */
static int oneOf(const char *name, const char *const *list)
{
	for (; *list; list++)
		if (strcmp(name, *list) == 0)
			return 1;
	return 0;
}

#define ONE_OF(name, ...) oneOf(name, (const char *const[]){ __VA_ARGS__, NULL })

/*
 * A static list of names is one array of characters, each name ended by
 * a NUL and the list by an empty name ("dd\0" "dt\0"): no pointers, so a
 * shared library loads it as it is, without relocating it in every
 * program.
 */
static int inNames(const char *name, const char *names)
{
	for (; *names; names += strlen(names) + 1)
		if (strcmp(name, names) == 0)
			return 1;
	return 0;
}

static int lowerEquals(const char *a, const char *b)
{
	for (; *a && *b; a++, b++) {
		char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;

		if (x != y)
			return 0;
	}
	return *a == *b;
}

static int startsWithIgnoringCase(const char *s, const char *prefix)
{
	for (; *prefix; s++, prefix++) {
		char x = *s >= 'A' && *s <= 'Z' ? (char)(*s + 32) : *s;
		char y = *prefix >= 'A' && *prefix <= 'Z' ? (char)(*prefix + 32) : *prefix;

		if (x != y)
			return 0;
	}
	return 1;
}

static int isStart(const Token *t, const char *name)
{
	return t->type == W_HTMLTokenStartTag && strcmp(t->name, name) == 0;
}

static int isEnd(const Token *t, const char *name)
{
	return t->type == W_HTMLTokenEndTag && strcmp(t->name, name) == 0;
}

static int isSpaceCharacter(const Token *t)
{
	return t->type == W_HTMLTokenCharacters && isWhitespace(t->character);
}

static const char *attributeOf(const Token *t, const char *name)
{
	for (int i = 0; i < t->attributeCount; i++)
		if (t->attributes[i].ns == W_DomAttributeNoNamespace && strcmp(t->attributes[i].name, name) == 0)
			return t->attributes[i].value;
	return NULL;
}

static void parseError(Parser *p)
{
	(void)p;	/* the tree construction's errors are not reported: the tokenizer's are */
}

/* ------------------------------------------------------------------ */
/* Elements by kind                                                   */
/* ------------------------------------------------------------------ */

static int isElement(const W_DomNode *n, W_DomNamespace ns, const char *name)
{
	return n && n->type == W_DomElement && n->ns == ns && strcmp(n->name, name) == 0;
}

static int isHTML(const W_DomNode *n, const char *name)
{
	return isElement(n, W_DomNamespaceHTML, name);
}

static int isHTMLOneOf(const W_DomNode *n, const char *const *list)
{
	return n && n->type == W_DomElement && n->ns == W_DomNamespaceHTML && oneOf(n->name, list);
}

static int isHTMLInNames(const W_DomNode *n, const char *names)
{
	return n && n->type == W_DomElement && n->ns == W_DomNamespaceHTML && inNames(n->name, names);
}

#define IS_HTML_ONE_OF(n, ...) isHTMLOneOf(n, (const char *const[]){ __VA_ARGS__, NULL })

static int isMathMLTextIntegrationPoint(const W_DomNode *n)
{
	return n && n->type == W_DomElement && n->ns == W_DomNamespaceMathML
	       && ONE_OF(n->name, "mi", "mo", "mn", "ms", "mtext");
}

static int isHTMLIntegrationPoint(const W_DomNode *n)
{
	if (n == NULL || n->type != W_DomElement)
		return 0;
	if (n->ns == W_DomNamespaceMathML && strcmp(n->name, "annotation-xml") == 0) {
		const char *encoding = W_DomAttributeValue(n, "encoding");

		return encoding && (lowerEquals(encoding, "text/html") || lowerEquals(encoding, "application/xhtml+xml"));
	}
	return n->ns == W_DomNamespaceSVG && ONE_OF(n->name, "foreignObject", "desc", "title");
}

/* the special category (13.2.4.2) */
static int isSpecial(const W_DomNode *n)
{
	static const char html[] =
		"address\0" "applet\0" "area\0" "article\0" "aside\0" "base\0" "basefont\0" "bgsound\0" "blockquote\0" "body\0"
		"br\0" "button\0" "caption\0" "center\0" "col\0" "colgroup\0" "dd\0" "details\0" "dir\0" "div\0" "dl\0" "dt\0"
		"embed\0" "fieldset\0" "figcaption\0" "figure\0" "footer\0" "form\0" "frame\0" "frameset\0" "h1\0" "h2\0" "h3\0"
		"h4\0" "h5\0" "h6\0" "head\0" "header\0" "hgroup\0" "hr\0" "html\0" "iframe\0" "img\0" "input\0" "keygen\0" "li\0"
		"link\0" "listing\0" "main\0" "marquee\0" "menu\0" "meta\0" "nav\0" "noembed\0" "noframes\0" "noscript\0"
		"object\0" "ol\0" "p\0" "param\0" "plaintext\0" "pre\0" "script\0" "search\0" "section\0" "select\0" "source\0"
		"style\0" "summary\0" "table\0" "tbody\0" "td\0" "template\0" "textarea\0" "tfoot\0" "th\0" "thead\0" "title\0"
		"tr\0" "track\0" "ul\0" "wbr\0" "xmp\0";

	if (n == NULL || n->type != W_DomElement)
		return 0;
	if (n->ns == W_DomNamespaceHTML)
		return inNames(n->name, html);
	if (n->ns == W_DomNamespaceMathML)
		return ONE_OF(n->name, "mi", "mo", "mn", "ms", "mtext", "annotation-xml");
	return ONE_OF(n->name, "foreignObject", "desc", "title");
}

/* ------------------------------------------------------------------ */
/* The stack of open elements                                         */
/* ------------------------------------------------------------------ */

static W_DomNode *current(const Parser *p)
{
	return p->depth ? p->stack[p->depth - 1] : NULL;
}

static W_DomNode *adjustedCurrent(const Parser *p)
{
	return p->context && p->depth == 1 ? p->context : current(p);
}

static int trackedIndex(const char *name)
{
	for (int i = 0; i < TRACKED_COUNT; i++)
		if (strcmp(trackedNames[i], name) == 0)
			return i;
	return -1;
}

/* an element in or out of the stack: the count of its name */
static void countOpen(Parser *p, const W_DomNode *element, int change)
{
	int i;

	if (element->ns == W_DomNamespaceHTML && (i = trackedIndex(element->name)) >= 0)
		p->open[i] += change;
}

/* no HTML element of the names is open: known without walking the stack (0 when one is not tracked) */
static int noneOpen(const Parser *p, const char *const *names)
{
	for (; *names; names++) {
		int i = trackedIndex(*names);

		if (i < 0 || p->open[i] > 0)
			return 0;
	}
	return 1;
}

static void push(Parser *p, W_DomNode *element)
{
	countOpen(p, element, 1);
	if (p->depth == p->stackCapacity) {
		p->stackCapacity = p->stackCapacity ? p->stackCapacity * 2 : STACK_FIRST_CAPACITY;
		p->stack = SX_Realloc(p->stack, sizeof(W_DomNode *) * (size_t)p->stackCapacity);
	}
	p->stack[p->depth++] = element;
}

static void pop(Parser *p)
{
	if (p->depth)
		countOpen(p, p->stack[--p->depth], -1);
}

static int stackIndex(const Parser *p, const W_DomNode *element)
{
	for (int i = p->depth - 1; i >= 0; i--)
		if (p->stack[i] == element)
			return i;
	return -1;
}

static void removeFromStack(Parser *p, const W_DomNode *element)
{
	int i = stackIndex(p, element);

	if (i < 0)
		return;
	countOpen(p, p->stack[i], -1);
	memmove(p->stack + i, p->stack + i + 1, sizeof(W_DomNode *) * (size_t)(p->depth - i - 1));
	p->depth--;
}

static void insertInStack(Parser *p, int at, W_DomNode *element)
{
	push(p, element);
	memmove(p->stack + at + 1, p->stack + at, sizeof(W_DomNode *) * (size_t)(p->depth - 1 - at));
	p->stack[at] = element;
}

static int hasHTMLInStack(const Parser *p, const char *name)
{
	int tracked = trackedIndex(name);

	if (tracked >= 0)
		return p->open[tracked] > 0;
	for (int i = 0; i < p->depth; i++)
		if (isHTML(p->stack[i], name))
			return 1;
	return 0;
}

/* the parser is parsing template contents: a template is open, or is the fragment's context */
static int parsingTemplateContents(const Parser *p)
{
	return hasHTMLInStack(p, "template") || isHTML(p->context, "template");
}

/* pop until an HTML element of the name has been popped */
static void popUntil(Parser *p, const char *name)
{
	while (p->depth) {
		W_DomNode *n = current(p);

		pop(p);
		if (isHTML(n, name))
			return;
	}
}

static void popUntilOneOf(Parser *p, const char *const *names)
{
	while (p->depth) {
		W_DomNode *n = current(p);

		pop(p);
		if (isHTMLOneOf(n, names))
			return;
	}
}

static void popUntilElement(Parser *p, const W_DomNode *element)
{
	while (p->depth) {
		W_DomNode *n = current(p);

		pop(p);
		if (n == element)
			return;
	}
}

typedef enum { ScopeDefault, ScopeListItem, ScopeButton, ScopeTable } Scope;

/* node ends the scope (13.2.4.2) */
static int endsScope(const W_DomNode *n, Scope scope)
{
	if (scope == ScopeTable)
		return IS_HTML_ONE_OF(n, "html", "table", "template");
	if (scope == ScopeListItem && IS_HTML_ONE_OF(n, "ol", "ul"))
		return 1;
	if (scope == ScopeButton && isHTML(n, "button"))
		return 1;
	if (n->ns == W_DomNamespaceHTML)
		return ONE_OF(n->name, "applet", "caption", "html", "table", "td", "th", "marquee", "object", "select",
			      "template");
	if (n->ns == W_DomNamespaceMathML)
		return ONE_OF(n->name, "mi", "mo", "mn", "ms", "mtext", "annotation-xml");
	return ONE_OF(n->name, "foreignObject", "desc", "title");
}

/* an HTML element of one of the names in the scope */
static int inScopeOneOf(const Parser *p, const char *const *names, Scope scope)
{
	if (noneOpen(p, names))
		return 0;
	for (int i = p->depth - 1; i >= 0; i--) {
		if (isHTMLOneOf(p->stack[i], names))
			return 1;
		if (endsScope(p->stack[i], scope))
			return 0;
	}
	return 0;
}

static int inScope(const Parser *p, const char *name, Scope scope)
{
	return inScopeOneOf(p, (const char *const[]){ name, NULL }, scope);
}

static int elementInScope(const Parser *p, const W_DomNode *element)
{
	for (int i = p->depth - 1; i >= 0; i--) {
		if (p->stack[i] == element)
			return 1;
		if (endsScope(p->stack[i], ScopeDefault))
			return 0;
	}
	return 0;
}

static const char impliedEndTags[] =
	"dd\0" "dt\0" "li\0" "optgroup\0" "option\0" "p\0" "rb\0" "rp\0" "rt\0" "rtc\0";

/* generate implied end tags, except for the HTML elements named except (NULL: none) */
static void generateImpliedEndTags(Parser *p, const char *except)
{
	while (isHTMLInNames(current(p), impliedEndTags) && !(except && isHTML(current(p), except)))
		pop(p);
}

static void generateAllImpliedEndTagsThoroughly(Parser *p)
{
	while (IS_HTML_ONE_OF(current(p), "caption", "colgroup", "dd", "dt", "li", "optgroup", "option", "p", "rb",
			      "rp", "rt", "rtc", "tbody", "td", "tfoot", "th", "thead", "tr"))
		pop(p);
}

/* ------------------------------------------------------------------ */
/* Inserting nodes                                                    */
/* ------------------------------------------------------------------ */

/* the appropriate place for inserting a node (13.2.6.1): its parent and the child it goes before (NULL: last) */
static void appropriatePlace(Parser *p, W_DomNode *override, W_DomNode **parent, W_DomNode **reference)
{
	W_DomNode *target = override ? override : current(p);

	*reference = NULL;
	if (p->fosterParenting && IS_HTML_ONE_OF(target, "table", "tbody", "tfoot", "thead", "tr")) {
		int lastTemplate = -1, lastTable = -1;

		for (int i = p->depth - 1; i >= 0; i--) {
			if (lastTemplate < 0 && isHTML(p->stack[i], "template"))
				lastTemplate = i;
			if (lastTable < 0 && isHTML(p->stack[i], "table"))
				lastTable = i;
		}
		if (lastTemplate < 0 && lastTable < 0) {
			*parent = p->stack[0];	/* fragment case */
			return;
		}
		if (lastTemplate > lastTable) {
			target = p->stack[lastTemplate];
		} else if (p->stack[lastTable]->parent) {
			target = p->stack[lastTable]->parent;
			*reference = p->stack[lastTable];
		} else {
			target = p->stack[lastTable - 1];
		}
	}
	if (isHTML(target, "template")) {
		target = target->content;
		*reference = NULL;
	}
	*parent = target;
}

static int hasElementChild(const W_DomNode *n)
{
	for (const W_DomNode *c = n->first; c; c = c->next)
		if (c->type == W_DomElement)
			return 1;
	return 0;
}

/* flush pending text: the text given to the tree, joined to a text node just before where it goes */
static void flushPendingText(Parser *p)
{
	W_DomNode *previous;

	if (!p->hasPending)
		return;
	p->hasPending = 0;
	previous = p->pendingReference ? p->pendingReference->previous : p->pendingParent->last;
	if (previous && previous->type == W_DomText)
		W_DomAppendData(previous, p->pendingText.s, p->pendingText.n);
	else
		W_DomInsertBefore(p->pendingParent, W_NewDomText(p->pendingText.s, p->pendingText.n), p->pendingReference);
	p->pendingText.n = 0;
}

/* insert a character */
static void insertCharacter(Parser *p, unsigned c)
{
	W_DomNode *parent, *reference;

	appropriatePlace(p, NULL, &parent, &reference);
	if (p->hasPending && (p->pendingParent != parent || p->pendingReference != reference))
		flushPendingText(p);
	if (parent->type == W_DomDocument)
		return;
	if (!p->hasPending) {
		p->hasPending = 1;
		p->pendingParent = parent;
		p->pendingReference = reference;
		p->pendingText.n = 0;
	}
	putCodePoint(&p->pendingText, c);
}

/* a node put at the appropriate place, or in parent when one is given */
static void insertNodeAt(Parser *p, W_DomNode *node, W_DomNode *parent)
{
	W_DomNode *target = parent, *reference = NULL;

	flushPendingText(p);
	if (target == NULL)
		appropriatePlace(p, NULL, &target, &reference);
	W_DomInsertBefore(target, node, reference);
}

static void insertComment(Parser *p, const Token *t, W_DomNode *parent)
{
	insertNodeAt(p, W_NewDomComment(t->data, t->length), parent);
}

static void insertProcessingInstruction(Parser *p, const Token *t, W_DomNode *parent)
{
	insertNodeAt(p, W_NewDomProcessingInstruction(t->name, t->data, t->length), parent);
}

static W_DomNode *createElement(const Token *t, W_DomNamespace ns)
{
	W_DomNode *e = W_NewDomElement(t->name, ns);

	for (int i = 0; i < t->attributeCount; i++)
		W_DomAddAttribute(e, t->attributes[i].name, t->attributes[i].value, t->attributes[i].ns);
	return e;
}

static void keepDetached(Parser *p, W_DomNode *element)
{
	if (p->detachedCount == p->detachedCapacity) {
		p->detachedCapacity = p->detachedCapacity ? p->detachedCapacity * 2 : STACK_FIRST_CAPACITY;
		p->detached = SX_Realloc(p->detached, sizeof(W_DomNode *) * (size_t)p->detachedCapacity);
	}
	p->detached[p->detachedCount++] = element;
}

/* insert an element at the adjusted insertion location, if it can go there: a document has one element */
static void insertElement(Parser *p, W_DomNode *element, W_DomNode *parent, W_DomNode *reference)
{
	if (parent->type == W_DomDocument && hasElementChild(parent)) {
		keepDetached(p, element);
		return;
	}
	W_DomInsertBefore(parent, element, reference);
}

/* insert a foreign element: made for the token, put in place, pushed */
static W_DomNode *insertForeign(Parser *p, const Token *t, W_DomNamespace ns)
{
	W_DomNode *element = createElement(t, ns), *parent, *reference;

	flushPendingText(p);
	appropriatePlace(p, NULL, &parent, &reference);
	insertElement(p, element, parent, reference);
	push(p, element);
	return element;
}

static W_DomNode *insertHTML(Parser *p, const Token *t)
{
	return insertForeign(p, t, W_DomNamespaceHTML);
}

/* an HTML element for a start tag of that name with no attributes */
static W_DomNode *insertHTMLNamed(Parser *p, const char *name)
{
	Token t;

	memset(&t, 0, sizeof(t));
	t.type = W_HTMLTokenStartTag;
	t.name = name;
	return insertHTML(p, &t);
}

/* the generic raw text and RCDATA element parsing algorithms */
static void parseText(Parser *p, const Token *t, W_HTMLTokenizerState state)
{
	insertHTML(p, t);
	W_SetHTMLTokenizerState(p->tokenizer, state);
	p->originalMode = p->mode;
	p->mode = Text;
}

/* ------------------------------------------------------------------ */
/* The list of active formatting elements                             */
/* ------------------------------------------------------------------ */

static void saveToken(SavedToken *s, const Token *t)
{
	s->name = SX_Strdup(t->name);
	s->attributeCount = t->attributeCount;
	s->attributes = t->attributeCount ? SX_Alloc(sizeof(Attribute) * (size_t)t->attributeCount) : NULL;
	for (int i = 0; i < t->attributeCount; i++) {
		s->attributes[i].name = SX_Strdup(t->attributes[i].name);
		s->attributes[i].value = SX_Strdup(t->attributes[i].value);
		s->attributes[i].ns = t->attributes[i].ns;
	}
}

static void freeSavedToken(SavedToken *s)
{
	for (int i = 0; i < s->attributeCount; i++) {
		SX_Free((char *)s->attributes[i].name);
		SX_Free((char *)s->attributes[i].value);
	}
	SX_Free(s->attributes);
	SX_Free(s->name);
	memset(s, 0, sizeof(*s));
}

/* the token of a saved one, to make the element again */
static Token tokenOf(const SavedToken *s)
{
	Token t;

	memset(&t, 0, sizeof(t));
	t.type = W_HTMLTokenStartTag;
	t.name = s->name;
	t.attributes = s->attributes;
	t.attributeCount = s->attributeCount;
	return t;
}

static void insertFormattingEntry(Parser *p, int at, W_DomNode *element, const SavedToken *token)
{
	if (p->formattingCount == p->formattingCapacity) {
		p->formattingCapacity = p->formattingCapacity ? p->formattingCapacity * 2 : STACK_FIRST_CAPACITY;
		p->formatting = SX_Realloc(p->formatting, sizeof(Formatting) * (size_t)p->formattingCapacity);
	}
	memmove(p->formatting + at + 1, p->formatting + at, sizeof(Formatting) * (size_t)(p->formattingCount - at));
	p->formatting[at].element = element;
	if (token)
		p->formatting[at].token = *token;
	else
		memset(&p->formatting[at].token, 0, sizeof(SavedToken));
	p->formattingCount++;
}

static void removeFormattingEntry(Parser *p, int at)
{
	freeSavedToken(&p->formatting[at].token);
	memmove(p->formatting + at, p->formatting + at + 1, sizeof(Formatting) * (size_t)(p->formattingCount - at - 1));
	p->formattingCount--;
}

static int formattingIndex(const Parser *p, const W_DomNode *element)
{
	for (int i = p->formattingCount - 1; i >= 0; i--)
		if (p->formatting[i].element == element)
			return i;
	return -1;
}

static void insertMarker(Parser *p)
{
	insertFormattingEntry(p, p->formattingCount, NULL, NULL);
}

static int sameAttributes(const SavedToken *a, const Token *b)
{
	if (a->attributeCount != b->attributeCount)
		return 0;
	for (int i = 0; i < a->attributeCount; i++) {
		int found = 0;

		for (int k = 0; k < b->attributeCount && !found; k++)
			found = a->attributes[i].ns == b->attributes[k].ns
				&& strcmp(a->attributes[i].name, b->attributes[k].name) == 0
				&& strcmp(a->attributes[i].value, b->attributes[k].value) == 0;
		if (!found)
			return 0;
	}
	return 1;
}

/* push onto the list of active formatting elements, the Noah's Ark clause kept */
static void pushFormatting(Parser *p, W_DomNode *element, const Token *t)
{
	SavedToken saved;
	int same = 0, earliest = -1;

	for (int i = p->formattingCount - 1; i >= 0 && p->formatting[i].element; i--) {
		const Formatting *f = &p->formatting[i];

		if (strcmp(f->token.name, t->name) == 0 && f->element->ns == element->ns && sameAttributes(&f->token, t)) {
			same++;
			earliest = i;
		}
	}
	if (same >= NOAHS_ARK_LIMIT)
		removeFormattingEntry(p, earliest);
	saveToken(&saved, t);
	insertFormattingEntry(p, p->formattingCount, element, &saved);
}

/* reconstruct the active formatting elements */
static void reconstructFormatting(Parser *p)
{
	int i;

	if (p->formattingCount == 0)
		return;
	i = p->formattingCount - 1;
	if (p->formatting[i].element == NULL || stackIndex(p, p->formatting[i].element) >= 0)
		return;
	/* rewind to the first entry not open: after a marker or an open element */
	while (i > 0 && p->formatting[i - 1].element && stackIndex(p, p->formatting[i - 1].element) < 0)
		i--;
	for (; i < p->formattingCount; i++) {
		Token t = tokenOf(&p->formatting[i].token);

		p->formatting[i].element = insertHTML(p, &t);
	}
}

static void clearFormattingToLastMarker(Parser *p)
{
	while (p->formattingCount) {
		int marker = p->formatting[p->formattingCount - 1].element == NULL;

		removeFormattingEntry(p, p->formattingCount - 1);
		if (marker)
			return;
	}
}

/* ------------------------------------------------------------------ */
/* The insertion mode                                                 */
/* ------------------------------------------------------------------ */

static void resetInsertionMode(Parser *p)
{
	for (int i = p->depth - 1; i >= 0; i--) {
		W_DomNode *node = p->stack[i];
		int last = i == 0;

		if (last && p->context)
			node = p->context;
		if (IS_HTML_ONE_OF(node, "td", "th") && !last) {
			p->mode = InCell;
			return;
		}
		if (isHTML(node, "tr")) {
			p->mode = InRow;
			return;
		}
		if (IS_HTML_ONE_OF(node, "tbody", "thead", "tfoot")) {
			p->mode = InTableBody;
			return;
		}
		if (isHTML(node, "caption")) {
			p->mode = InCaption;
			return;
		}
		if (isHTML(node, "colgroup")) {
			p->mode = InColumnGroup;
			return;
		}
		if (isHTML(node, "table")) {
			p->mode = InTable;
			return;
		}
		if (isHTML(node, "template")) {
			p->mode = p->templateCount ? p->templateModes[p->templateCount - 1] : InTemplate;
			return;
		}
		if (isHTML(node, "head") && !last) {
			p->mode = InHead;
			return;
		}
		if (isHTML(node, "body")) {
			p->mode = InBody;
			return;
		}
		if (isHTML(node, "frameset")) {
			p->mode = InFrameset;
			return;
		}
		if (isHTML(node, "html")) {
			p->mode = p->head ? AfterHead : BeforeHead;
			return;
		}
		if (last) {
			p->mode = InBody;
			return;
		}
	}
}

static void pushTemplateMode(Parser *p, Mode mode)
{
	if (p->templateCount == p->templateCapacity) {
		p->templateCapacity = p->templateCapacity ? p->templateCapacity * 2 : STACK_FIRST_CAPACITY;
		p->templateModes = SX_Realloc(p->templateModes, sizeof(Mode) * (size_t)p->templateCapacity);
	}
	p->templateModes[p->templateCount++] = mode;
}

static void popTemplateMode(Parser *p)
{
	if (p->templateCount)
		p->templateCount--;
}

/* ------------------------------------------------------------------ */
/* The adoption agency algorithm                                      */
/* ------------------------------------------------------------------ */

/* "any other end tag" of the in body insertion mode */
static void anyOtherEndTag(Parser *p, const Token *t)
{
	for (int i = p->depth - 1; i >= 0; i--) {
		W_DomNode *node = p->stack[i];

		if (isHTML(node, t->name)) {
			generateImpliedEndTags(p, t->name);
			if (node != current(p))
				parseError(p);
			popUntilElement(p, node);
			return;
		}
		if (isSpecial(node)) {
			parseError(p);
			return;
		}
	}
}

static void adoptionAgency(Parser *p, const Token *t)
{
	W_DomNode *cur = current(p);

	if (isHTML(cur, t->name) && formattingIndex(p, cur) < 0) {
		pop(p);
		return;
	}
	for (int outer = 0; outer < OUTER_LOOP_LIMIT; outer++) {
		W_DomNode *formatting = NULL, *furthest = NULL, *commonAncestor, *node, *lastNode, *parent, *reference;
		W_DomNode *newElement;
		int fi = -1, si, furthestIndex = -1, nodeIndex, bookmark, inner = 0;
		SavedToken token;

		for (int i = p->formattingCount - 1; i >= 0 && p->formatting[i].element; i--) {
			if (strcmp(p->formatting[i].element->name, t->name) == 0) {
				fi = i;
				formatting = p->formatting[i].element;
				break;
			}
		}
		if (formatting == NULL) {
			anyOtherEndTag(p, t);
			return;
		}
		si = stackIndex(p, formatting);
		if (si < 0) {
			parseError(p);
			removeFormattingEntry(p, fi);
			return;
		}
		if (!elementInScope(p, formatting)) {
			parseError(p);
			return;
		}
		if (formatting != current(p))
			parseError(p);
		for (int i = si + 1; i < p->depth; i++) {
			if (isSpecial(p->stack[i])) {
				furthest = p->stack[i];
				furthestIndex = i;
				break;
			}
		}
		if (furthest == NULL) {
			popUntilElement(p, formatting);
			removeFormattingEntry(p, formattingIndex(p, formatting));
			return;
		}
		commonAncestor = p->stack[si - 1];
		bookmark = fi;
		node = lastNode = furthest;
		nodeIndex = furthestIndex;
		for (;;) {
			int nfi;

			inner++;
			node = p->stack[--nodeIndex];
			if (node == formatting)
				break;
			nfi = formattingIndex(p, node);
			if (inner > INNER_LOOP_LIMIT && nfi >= 0) {
				removeFormattingEntry(p, nfi);
				if (nfi < bookmark)
					bookmark--;
				nfi = -1;
			}
			if (nfi < 0) {
				removeFromStack(p, node);
				continue;
			}
			{
				Token saved = tokenOf(&p->formatting[nfi].token);

				node = createElement(&saved, W_DomNamespaceHTML);
			}
			p->formatting[nfi].element = node;
			p->stack[nodeIndex] = node;
			if (lastNode == furthest)
				bookmark = nfi + 1;
			W_DomAppend(node, lastNode);
			lastNode = node;
		}
		/* lastNode where commonAncestor's children go, foster parented if need be */
		appropriatePlace(p, commonAncestor, &parent, &reference);
		W_DomRemove(lastNode);
		insertElement(p, lastNode, parent, reference);
		/* a new formatting element takes in furthestBlock's children, and takes formattingElement's place */
		fi = formattingIndex(p, formatting);
		token = p->formatting[fi].token;
		{
			Token saved = tokenOf(&token);

			newElement = createElement(&saved, W_DomNamespaceHTML);
		}
		while (furthest->first)
			W_DomAppend(newElement, furthest->first);
		W_DomAppend(furthest, newElement);
		memset(&p->formatting[fi].token, 0, sizeof(SavedToken));	/* the new entry takes the token */
		removeFormattingEntry(p, fi);
		if (fi < bookmark)
			bookmark--;
		insertFormattingEntry(p, bookmark, newElement, &token);
		removeFromStack(p, formatting);
		insertInStack(p, stackIndex(p, furthest) + 1, newElement);
	}
}

/* close a p element */
static void closeP(Parser *p)
{
	generateImpliedEndTags(p, "p");
	if (!isHTML(current(p), "p"))
		parseError(p);
	popUntil(p, "p");
}

/* ------------------------------------------------------------------ */
/* The insertion modes                                                */
/* ------------------------------------------------------------------ */

/* the DOCTYPE's public identifiers whose prefix puts a document in quirks mode (13.2.6.4.1) */
static const char quirksPublicPrefixes[] =
	"+//Silmaril//dtd html Pro v0r11 19970101//\0" "-//AS//DTD HTML 3.0 asWedit + extensions//\0"
	"-//AdvaSoft Ltd//DTD HTML 3.0 asWedit + extensions//\0" "-//IETF//DTD HTML 2.0 Level 1//\0"
	"-//IETF//DTD HTML 2.0 Level 2//\0" "-//IETF//DTD HTML 2.0 Strict Level 1//\0"
	"-//IETF//DTD HTML 2.0 Strict Level 2//\0" "-//IETF//DTD HTML 2.0 Strict//\0" "-//IETF//DTD HTML 2.0//\0"
	"-//IETF//DTD HTML 2.1E//\0" "-//IETF//DTD HTML 3.0//\0" "-//IETF//DTD HTML 3.2 Final//\0"
	"-//IETF//DTD HTML 3.2//\0" "-//IETF//DTD HTML 3//\0" "-//IETF//DTD HTML Level 0//\0"
	"-//IETF//DTD HTML Level 1//\0" "-//IETF//DTD HTML Level 2//\0" "-//IETF//DTD HTML Level 3//\0"
	"-//IETF//DTD HTML Strict Level 0//\0" "-//IETF//DTD HTML Strict Level 1//\0"
	"-//IETF//DTD HTML Strict Level 2//\0" "-//IETF//DTD HTML Strict Level 3//\0" "-//IETF//DTD HTML Strict//\0"
	"-//IETF//DTD HTML//\0" "-//Metrius//DTD Metrius Presentational//\0"
	"-//Microsoft//DTD Internet Explorer 2.0 HTML Strict//\0" "-//Microsoft//DTD Internet Explorer 2.0 HTML//\0"
	"-//Microsoft//DTD Internet Explorer 2.0 Tables//\0" "-//Microsoft//DTD Internet Explorer 3.0 HTML Strict//\0"
	"-//Microsoft//DTD Internet Explorer 3.0 HTML//\0" "-//Microsoft//DTD Internet Explorer 3.0 Tables//\0"
	"-//Netscape Comm. Corp.//DTD HTML//\0" "-//Netscape Comm. Corp.//DTD Strict HTML//\0"
	"-//O'Reilly and Associates//DTD HTML 2.0//\0" "-//O'Reilly and Associates//DTD HTML Extended 1.0//\0"
	"-//O'Reilly and Associates//DTD HTML Extended Relaxed 1.0//\0"
	"-//SQ//DTD HTML 2.0 HoTMetaL + extensions//\0"
	"-//SoftQuad Software//DTD HoTMetaL PRO 6.0::19990601::extensions to HTML 4.0//\0"
	"-//SoftQuad//DTD HoTMetaL PRO 4.0::19971010::extensions to HTML 4.0//\0"
	"-//Spyglass//DTD HTML 2.0 Extended//\0" "-//Sun Microsystems Corp.//DTD HotJava HTML//\0"
	"-//Sun Microsystems Corp.//DTD HotJava Strict HTML//\0" "-//W3C//DTD HTML 3 1995-03-24//\0"
	"-//W3C//DTD HTML 3.2 Draft//\0" "-//W3C//DTD HTML 3.2 Final//\0" "-//W3C//DTD HTML 3.2//\0"
	"-//W3C//DTD HTML 3.2S Draft//\0" "-//W3C//DTD HTML 4.0 Frameset//\0" "-//W3C//DTD HTML 4.0 Transitional//\0"
	"-//W3C//DTD HTML Experimental 19960712//\0" "-//W3C//DTD HTML Experimental 970421//\0"
	"-//W3C//DTD W3 HTML//\0" "-//W3O//DTD W3 HTML 3.0//\0" "-//WebTechs//DTD Mozilla HTML 2.0//\0"
	"-//WebTechs//DTD Mozilla HTML//\0";

/* s starts with one of a list of names (inNames) */
static int startsWithOneOf(const char *s, const char *prefixes)
{
	for (; *prefixes; prefixes += strlen(prefixes) + 1)
		if (startsWithIgnoringCase(s, prefixes))
			return 1;
	return 0;
}

static W_DomQuirksMode quirksOf(const Token *t)
{
	const char *pub = t->publicId, *sys = t->systemId;
	int noSystem = sys == NULL;
	static const char html401[] =
		"-//W3C//DTD HTML 4.01 Frameset//\0" "-//W3C//DTD HTML 4.01 Transitional//\0";

	if (t->forceQuirks || t->name == NULL || strcmp(t->name, "html") != 0)
		return W_DomQuirks;
	if (pub && (lowerEquals(pub, "-//W3O//DTD W3 HTML Strict 3.0//EN//")
		    || lowerEquals(pub, "-/W3C/DTD HTML 4.0 Transitional/EN") || lowerEquals(pub, "HTML")
		    || startsWithOneOf(pub, quirksPublicPrefixes) || (noSystem && startsWithOneOf(pub, html401))))
		return W_DomQuirks;
	if (sys && lowerEquals(sys, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd"))
		return W_DomQuirks;
	if (pub && (startsWithIgnoringCase(pub, "-//W3C//DTD XHTML 1.0 Frameset//")
		    || startsWithIgnoringCase(pub, "-//W3C//DTD XHTML 1.0 Transitional//")
		    || (!noSystem && startsWithOneOf(pub, html401))))
		return W_DomLimitedQuirks;
	return W_DomNoQuirks;
}

static void initial(Parser *p, Token *t)
{
	if (isSpaceCharacter(t))
		return;
	if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, p->document);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, p->document);
	} else if (t->type == W_HTMLTokenDoctype) {
		if (!hasElementChild(p->document))
			W_DomAppend(p->document, W_NewDomDoctype(t->name, t->publicId, t->systemId));
		p->document->mode = quirksOf(t);
		p->mode = BeforeHTML;
	} else {
		parseError(p);
		p->document->mode = W_DomQuirks;
		p->mode = BeforeHTML;
		dispatch(p, t);
	}
}

static void beforeHTML(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenDoctype || isSpaceCharacter(t))
		return;
	if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, p->document);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, p->document);
	} else if (isStart(t, "html")) {
		W_DomNode *html = createElement(t, W_DomNamespaceHTML);

		insertElement(p, html, p->document, NULL);
		push(p, html);
		p->mode = BeforeHead;
	} else if (t->type == W_HTMLTokenEndTag && !ONE_OF(t->name, "head", "body", "html", "br")) {
		parseError(p);
	} else {
		W_DomNode *html = W_NewDomElement("html", W_DomNamespaceHTML);

		insertElement(p, html, p->document, NULL);
		push(p, html);
		p->mode = BeforeHead;
		dispatch(p, t);
	}
}

static void beforeHead(Parser *p, Token *t)
{
	if (isSpaceCharacter(t) || t->type == W_HTMLTokenDoctype)
		return;
	if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (isStart(t, "head")) {
		p->head = insertHTML(p, t);
		p->mode = InHead;
	} else if (t->type == W_HTMLTokenEndTag && !ONE_OF(t->name, "head", "body", "html", "br")) {
		parseError(p);
	} else {
		p->head = insertHTMLNamed(p, "head");
		p->mode = InHead;
		dispatch(p, t);
	}
}

static void inHead(Parser *p, Token *t)
{
	if (isSpaceCharacter(t)) {
		insertCharacter(p, t->character);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "base", "basefont", "bgsound", "link", "meta")) {
		insertHTML(p, t);
		pop(p);
	} else if (isStart(t, "title")) {
		parseText(p, t, W_HTMLStateRCDATA);
	} else if ((isStart(t, "noscript") && p->scripting) || isStart(t, "noframes") || isStart(t, "style")) {
		parseText(p, t, W_HTMLStateRAWTEXT);
	} else if (isStart(t, "noscript")) {
		insertHTML(p, t);
		p->mode = InHeadNoscript;
	} else if (isStart(t, "script")) {
		insertHTML(p, t);
		W_SetHTMLTokenizerState(p->tokenizer, W_HTMLStateScriptData);
		p->originalMode = p->mode;
		p->mode = Text;
	} else if (isEnd(t, "head")) {
		pop(p);
		p->mode = AfterHead;
	} else if (isStart(t, "template")) {
		insertMarker(p);
		p->framesetOk = 0;
		p->mode = InTemplate;
		pushTemplateMode(p, InTemplate);
		insertHTML(p, t);
	} else if (isEnd(t, "template")) {
		if (!hasHTMLInStack(p, "template")) {
			parseError(p);
			return;
		}
		generateAllImpliedEndTagsThoroughly(p);
		if (!isHTML(current(p), "template"))
			parseError(p);
		popUntil(p, "template");
		clearFormattingToLastMarker(p);
		popTemplateMode(p);
		resetInsertionMode(p);
	} else if (isStart(t, "head") || (t->type == W_HTMLTokenEndTag && !ONE_OF(t->name, "body", "html", "br"))) {
		parseError(p);
	} else {
		pop(p);
		p->mode = AfterHead;
		dispatch(p, t);
	}
}

static void inHeadNoscript(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (isEnd(t, "noscript")) {
		pop(p);
		p->mode = InHead;
	} else if (isSpaceCharacter(t) || t->type == W_HTMLTokenComment || t->type == W_HTMLTokenProcessingInstruction
		   || (t->type == W_HTMLTokenStartTag
		       && ONE_OF(t->name, "basefont", "bgsound", "link", "meta", "noframes", "style"))) {
		inHead(p, t);
	} else if ((t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "head", "noscript"))
		   || (t->type == W_HTMLTokenEndTag && strcmp(t->name, "br") != 0)) {
		parseError(p);
	} else {
		parseError(p);
		pop(p);
		p->mode = InHead;
		dispatch(p, t);
	}
}

static void afterHead(Parser *p, Token *t)
{
	if (isSpaceCharacter(t)) {
		insertCharacter(p, t->character);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (isStart(t, "body")) {
		insertHTML(p, t);
		p->framesetOk = 0;
		p->mode = InBody;
	} else if (isStart(t, "frameset")) {
		insertHTML(p, t);
		p->mode = InFrameset;
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "base", "basefont", "bgsound", "link", "meta",
							       "noframes", "script", "style", "template", "title")) {
		parseError(p);
		push(p, p->head);
		inHead(p, t);
		removeFromStack(p, p->head);
	} else if (isEnd(t, "template")) {
		inHead(p, t);
	} else if (isStart(t, "head") || (t->type == W_HTMLTokenEndTag && !ONE_OF(t->name, "body", "html", "br"))) {
		parseError(p);
	} else {
		insertHTMLNamed(p, "body");
		p->framesetOk = 1;
		p->mode = InBody;
		dispatch(p, t);
	}
}

/* the elements an end of body or html may leave open without an error */
static const char mayStayOpen[] =
	"dd\0" "dt\0" "li\0" "optgroup\0" "option\0" "p\0" "rb\0" "rp\0" "rt\0" "rtc\0" "tbody\0" "td\0" "tfoot\0" "th\0"
	"thead\0" "tr\0" "body\0" "html\0";

static void checkOpenAtEnd(Parser *p)
{
	for (int i = 0; i < p->depth; i++)
		if (!isHTMLInNames(p->stack[i], mayStayOpen))
			parseError(p);
}

/* the attributes of a token the element lacks, added (<html> and <body> seen again) */
static void addMissingAttributes(W_DomNode *element, const Token *t)
{
	for (int i = 0; i < t->attributeCount; i++) {
		int has = 0;

		for (int k = 0; k < element->attributeCount && !has; k++)
			has = strcmp(element->attributes[k].name, t->attributes[i].name) == 0;
		if (!has)
			W_DomAddAttribute(element, t->attributes[i].name, t->attributes[i].value, t->attributes[i].ns);
	}
}

/* the names of SVG's mixed case (in arrays, not pointers, which a shared library would relocate in every program) */
#define SVG_CASE_NAME_SIZE 20	/* the longest ("patterncontentunits") and its NUL */

static const char svgAttributeCase[][2][SVG_CASE_NAME_SIZE] = {
	{ "attributename", "attributeName" }, { "attributetype", "attributeType" },
	{ "basefrequency", "baseFrequency" }, { "baseprofile", "baseProfile" }, { "calcmode", "calcMode" },
	{ "clippathunits", "clipPathUnits" }, { "diffuseconstant", "diffuseConstant" }, { "edgemode", "edgeMode" },
	{ "filterunits", "filterUnits" }, { "glyphref", "glyphRef" }, { "gradienttransform", "gradientTransform" },
	{ "gradientunits", "gradientUnits" }, { "kernelmatrix", "kernelMatrix" },
	{ "kernelunitlength", "kernelUnitLength" }, { "keypoints", "keyPoints" }, { "keysplines", "keySplines" },
	{ "keytimes", "keyTimes" }, { "lengthadjust", "lengthAdjust" }, { "limitingconeangle", "limitingConeAngle" },
	{ "markerheight", "markerHeight" }, { "markerunits", "markerUnits" }, { "markerwidth", "markerWidth" },
	{ "maskcontentunits", "maskContentUnits" }, { "maskunits", "maskUnits" }, { "numoctaves", "numOctaves" },
	{ "pathlength", "pathLength" }, { "patterncontentunits", "patternContentUnits" },
	{ "patterntransform", "patternTransform" }, { "patternunits", "patternUnits" }, { "pointsatx", "pointsAtX" },
	{ "pointsaty", "pointsAtY" }, { "pointsatz", "pointsAtZ" }, { "preservealpha", "preserveAlpha" },
	{ "preserveaspectratio", "preserveAspectRatio" }, { "primitiveunits", "primitiveUnits" }, { "refx", "refX" },
	{ "refy", "refY" }, { "repeatcount", "repeatCount" }, { "repeatdur", "repeatDur" },
	{ "requiredextensions", "requiredExtensions" }, { "requiredfeatures", "requiredFeatures" },
	{ "specularconstant", "specularConstant" }, { "specularexponent", "specularExponent" },
	{ "spreadmethod", "spreadMethod" }, { "startoffset", "startOffset" }, { "stddeviation", "stdDeviation" },
	{ "stitchtiles", "stitchTiles" }, { "surfacescale", "surfaceScale" }, { "systemlanguage", "systemLanguage" },
	{ "tablevalues", "tableValues" }, { "targetx", "targetX" }, { "targety", "targetY" },
	{ "textlength", "textLength" }, { "viewbox", "viewBox" }, { "viewtarget", "viewTarget" },
	{ "xchannelselector", "xChannelSelector" }, { "ychannelselector", "yChannelSelector" },
	{ "zoomandpan", "zoomAndPan" },
};

static const char svgElementCase[][2][SVG_CASE_NAME_SIZE] = {
	{ "altglyph", "altGlyph" }, { "altglyphdef", "altGlyphDef" }, { "altglyphitem", "altGlyphItem" },
	{ "animatecolor", "animateColor" }, { "animatemotion", "animateMotion" },
	{ "animatetransform", "animateTransform" }, { "clippath", "clipPath" }, { "feblend", "feBlend" },
	{ "fecolormatrix", "feColorMatrix" }, { "fecomponenttransfer", "feComponentTransfer" },
	{ "fecomposite", "feComposite" }, { "feconvolvematrix", "feConvolveMatrix" },
	{ "fediffuselighting", "feDiffuseLighting" }, { "fedisplacementmap", "feDisplacementMap" },
	{ "fedistantlight", "feDistantLight" }, { "fedropshadow", "feDropShadow" }, { "feflood", "feFlood" },
	{ "fefunca", "feFuncA" }, { "fefuncb", "feFuncB" }, { "fefuncg", "feFuncG" }, { "fefuncr", "feFuncR" },
	{ "fegaussianblur", "feGaussianBlur" }, { "feimage", "feImage" }, { "femerge", "feMerge" },
	{ "femergenode", "feMergeNode" }, { "femorphology", "feMorphology" }, { "feoffset", "feOffset" },
	{ "fepointlight", "fePointLight" }, { "fespecularlighting", "feSpecularLighting" },
	{ "fespotlight", "feSpotLight" }, { "fetile", "feTile" }, { "feturbulence", "feTurbulence" },
	{ "foreignobject", "foreignObject" }, { "glyphref", "glyphRef" }, { "lineargradient", "linearGradient" },
	{ "radialgradient", "radialGradient" }, { "textpath", "textPath" },
};

#define TABLE_LENGTH(table) ((int)(sizeof(table) / sizeof(table[0])))

/* the name in the case the table gives it, or name itself */
static const char *caseOf(const char *name, const char (*table)[2][SVG_CASE_NAME_SIZE], int count)
{
	for (int i = 0; i < count; i++)
		if (strcmp(name, table[i][0]) == 0)
			return table[i][1];
	return name;
}

static void adjustSVGAttributes(Token *t)
{
	for (int i = 0; i < t->attributeCount; i++)
		t->attributes[i].name = caseOf(t->attributes[i].name, svgAttributeCase, TABLE_LENGTH(svgAttributeCase));
}

static void adjustMathMLAttributes(Token *t)
{
	for (int i = 0; i < t->attributeCount; i++)
		if (strcmp(t->attributes[i].name, "definitionurl") == 0)
			t->attributes[i].name = "definitionURL";
}

#define FOREIGN_NAME_SIZE 14	/* the longest ("xlink:actuate") and its NUL */

/* adjust foreign attributes: xlink:, xml: and xmlns attributes in their namespaces */
static void adjustForeignAttributes(Token *t)
{
	/* names in arrays, not pointers, which a shared library would relocate in every program */
	static const struct {
		char qualified[FOREIGN_NAME_SIZE], local[FOREIGN_NAME_SIZE];
		W_DomAttributeNamespace ns;
	} foreign[] = {
		{ "xlink:actuate", "actuate", W_DomAttributeXLink }, { "xlink:arcrole", "arcrole", W_DomAttributeXLink },
		{ "xlink:href", "href", W_DomAttributeXLink }, { "xlink:role", "role", W_DomAttributeXLink },
		{ "xlink:show", "show", W_DomAttributeXLink }, { "xlink:title", "title", W_DomAttributeXLink },
		{ "xlink:type", "type", W_DomAttributeXLink }, { "xml:lang", "lang", W_DomAttributeXML },
		{ "xml:space", "space", W_DomAttributeXML }, { "xmlns", "xmlns", W_DomAttributeXMLNS },
		{ "xmlns:xlink", "xlink", W_DomAttributeXMLNS },
	};

	for (int i = 0; i < t->attributeCount; i++) {
		for (int k = 0; k < (int)(sizeof(foreign) / sizeof(foreign[0])); k++) {
			if (strcmp(t->attributes[i].name, foreign[k].qualified) == 0) {
				t->attributes[i].name = foreign[k].local;
				t->attributes[i].ns = foreign[k].ns;
				break;
			}
		}
	}
}

static void inBodyEndOfFile(Parser *p, Token *t)
{
	if (p->templateCount) {
		inTemplate(p, t);
		return;
	}
	checkOpenAtEnd(p);
	p->stopped = 1;
}

static void inBody(Parser *p, Token *t)
{
	switch (t->type) {
	case W_HTMLTokenCharacters:
		if (t->character == 0) {
			parseError(p);
			return;
		}
		reconstructFormatting(p);
		insertCharacter(p, t->character);
		if (!isWhitespace(t->character))
			p->framesetOk = 0;
		return;
	case W_HTMLTokenComment:
		insertComment(p, t, NULL);
		return;
	case W_HTMLTokenProcessingInstruction:
		insertProcessingInstruction(p, t, NULL);
		return;
	case W_HTMLTokenDoctype:
		parseError(p);
		return;
	case W_HTMLTokenEndOfFile:
		inBodyEndOfFile(p, t);
		return;
	case W_HTMLTokenStartTag:
		break;
	case W_HTMLTokenEndTag:
		goto endTag;
	}

	/* start tags */
	if (isStart(t, "html")) {
		parseError(p);
		if (!hasHTMLInStack(p, "template"))
			addMissingAttributes(p->stack[0], t);
	} else if (ONE_OF(t->name, "base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style",
			  "template", "title")) {
		inHead(p, t);
	} else if (isStart(t, "body")) {
		parseError(p);
		if (p->depth > 1 && isHTML(p->stack[1], "body") && !hasHTMLInStack(p, "template")) {
			p->framesetOk = 0;
			addMissingAttributes(p->stack[1], t);
		}
	} else if (isStart(t, "frameset")) {
		parseError(p);
		if (p->depth > 1 && isHTML(p->stack[1], "body") && p->framesetOk) {
			W_DomRemove(p->stack[1]);
			keepDetached(p, p->stack[1]);
			while (p->depth > 1)
				pop(p);
			insertHTML(p, t);
			p->mode = InFrameset;
		}
	} else if (ONE_OF(t->name, "address", "article", "aside", "blockquote", "center", "details", "dialog", "dir",
			  "div", "dl", "fieldset", "figcaption", "figure", "footer", "header", "hgroup", "main", "menu",
			  "nav", "ol", "p", "search", "section", "summary", "ul")) {
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		insertHTML(p, t);
	} else if (ONE_OF(t->name, "h1", "h2", "h3", "h4", "h5", "h6")) {
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		if (IS_HTML_ONE_OF(current(p), "h1", "h2", "h3", "h4", "h5", "h6")) {
			parseError(p);
			pop(p);
		}
		insertHTML(p, t);
	} else if (ONE_OF(t->name, "pre", "listing")) {
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		insertHTML(p, t);
		p->ignoreNextLineFeed = 1;
		p->framesetOk = 0;
	} else if (isStart(t, "form")) {
		int inTemplateContents = parsingTemplateContents(p);

		if (p->form && !inTemplateContents) {
			parseError(p);
			return;
		}
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		{
			W_DomNode *form = insertHTML(p, t);

			if (!inTemplateContents)
				p->form = form;
		}
	} else if (isStart(t, "li") || isStart(t, "dd") || isStart(t, "dt")) {
		int li = strcmp(t->name, "li") == 0;

		p->framesetOk = 0;
		for (int i = p->depth - 1; i >= 0; i--) {
			W_DomNode *node = p->stack[i];
			const char *closes = li ? (isHTML(node, "li") ? "li" : NULL)
						: (isHTML(node, "dd") ? "dd" : isHTML(node, "dt") ? "dt" : NULL);

			if (closes) {
				generateImpliedEndTags(p, closes);
				if (!isHTML(current(p), closes))
					parseError(p);
				popUntil(p, closes);
				break;
			}
			if (isSpecial(node) && !IS_HTML_ONE_OF(node, "address", "div", "p"))
				break;
		}
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		insertHTML(p, t);
	} else if (isStart(t, "plaintext")) {
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		insertHTML(p, t);
		W_SetHTMLTokenizerState(p->tokenizer, W_HTMLStatePLAINTEXT);
	} else if (isStart(t, "button")) {
		if (inScope(p, "button", ScopeDefault)) {
			parseError(p);
			generateImpliedEndTags(p, NULL);
			popUntil(p, "button");
		}
		reconstructFormatting(p);
		insertHTML(p, t);
		p->framesetOk = 0;
	} else if (isStart(t, "a")) {
		for (int i = p->formattingCount - 1; i >= 0 && p->formatting[i].element; i--) {
			if (isHTML(p->formatting[i].element, "a")) {
				W_DomNode *existing = p->formatting[i].element;
				Token end = *t;

				parseError(p);
				end.type = W_HTMLTokenEndTag;
				adoptionAgency(p, &end);
				if (formattingIndex(p, existing) >= 0)
					removeFormattingEntry(p, formattingIndex(p, existing));
				removeFromStack(p, existing);
				break;
			}
		}
		reconstructFormatting(p);
		pushFormatting(p, insertHTML(p, t), t);
	} else if (ONE_OF(t->name, "b", "big", "code", "em", "font", "i", "s", "small", "strike", "strong", "tt", "u")) {
		reconstructFormatting(p);
		pushFormatting(p, insertHTML(p, t), t);
	} else if (isStart(t, "nobr")) {
		reconstructFormatting(p);
		if (inScope(p, "nobr", ScopeDefault)) {
			Token end = *t;

			parseError(p);
			end.type = W_HTMLTokenEndTag;
			adoptionAgency(p, &end);
			reconstructFormatting(p);
		}
		pushFormatting(p, insertHTML(p, t), t);
	} else if (ONE_OF(t->name, "applet", "marquee", "object")) {
		reconstructFormatting(p);
		insertHTML(p, t);
		insertMarker(p);
		p->framesetOk = 0;
	} else if (isStart(t, "table")) {
		if (p->document->mode != W_DomQuirks && inScope(p, "p", ScopeButton))
			closeP(p);
		insertHTML(p, t);
		p->framesetOk = 0;
		p->mode = InTable;
	} else if (ONE_OF(t->name, "area", "br", "embed", "img", "keygen", "wbr")) {
		reconstructFormatting(p);
		insertHTML(p, t);
		pop(p);
		p->framesetOk = 0;
	} else if (isStart(t, "input")) {
		const char *type = attributeOf(t, "type");

		if (p->context && isHTML(p->context, "select")) {
			parseError(p);
			return;
		}
		if (inScope(p, "select", ScopeDefault)) {
			parseError(p);
			popUntil(p, "select");
		}
		reconstructFormatting(p);
		insertHTML(p, t);
		pop(p);
		if (type == NULL || !lowerEquals(type, "hidden"))
			p->framesetOk = 0;
	} else if (ONE_OF(t->name, "param", "source", "track")) {
		insertHTML(p, t);
		pop(p);
	} else if (isStart(t, "hr")) {
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		if (inScope(p, "select", ScopeDefault)) {
			generateImpliedEndTags(p, NULL);
			if (inScope(p, "option", ScopeDefault) || inScope(p, "optgroup", ScopeDefault))
				parseError(p);
		}
		insertHTML(p, t);
		pop(p);
		p->framesetOk = 0;
	} else if (isStart(t, "image")) {
		parseError(p);
		t->name = "img";
		dispatch(p, t);
	} else if (isStart(t, "textarea")) {
		insertHTML(p, t);
		p->ignoreNextLineFeed = 1;
		W_SetHTMLTokenizerState(p->tokenizer, W_HTMLStateRCDATA);
		p->originalMode = p->mode;
		p->framesetOk = 0;
		p->mode = Text;
	} else if (isStart(t, "xmp")) {
		if (inScope(p, "p", ScopeButton))
			closeP(p);
		reconstructFormatting(p);
		p->framesetOk = 0;
		parseText(p, t, W_HTMLStateRAWTEXT);
	} else if (isStart(t, "iframe")) {
		p->framesetOk = 0;
		parseText(p, t, W_HTMLStateRAWTEXT);
	} else if (isStart(t, "noembed") || (isStart(t, "noscript") && p->scripting)) {
		parseText(p, t, W_HTMLStateRAWTEXT);
	} else if (isStart(t, "select")) {
		if (p->context && isHTML(p->context, "select")) {
			parseError(p);
		} else if (inScope(p, "select", ScopeDefault)) {
			parseError(p);
			popUntil(p, "select");
		} else {
			reconstructFormatting(p);
			insertHTML(p, t);
			p->framesetOk = 0;
		}
	} else if (isStart(t, "option")) {
		if (inScope(p, "select", ScopeDefault)) {
			generateImpliedEndTags(p, "optgroup");
			if (inScope(p, "option", ScopeDefault))
				parseError(p);
		} else if (isHTML(current(p), "option")) {
			pop(p);
		}
		reconstructFormatting(p);
		insertHTML(p, t);
	} else if (isStart(t, "optgroup")) {
		if (inScope(p, "select", ScopeDefault)) {
			generateImpliedEndTags(p, NULL);
			if (inScope(p, "option", ScopeDefault) || inScope(p, "optgroup", ScopeDefault))
				parseError(p);
		} else if (isHTML(current(p), "option")) {
			pop(p);
		}
		reconstructFormatting(p);
		insertHTML(p, t);
	} else if (ONE_OF(t->name, "rb", "rtc")) {
		if (inScope(p, "ruby", ScopeDefault)) {
			generateImpliedEndTags(p, NULL);
			if (!isHTML(current(p), "ruby"))
				parseError(p);
		}
		insertHTML(p, t);
	} else if (ONE_OF(t->name, "rp", "rt")) {
		if (inScope(p, "ruby", ScopeDefault)) {
			generateImpliedEndTags(p, "rtc");
			if (!IS_HTML_ONE_OF(current(p), "rtc", "ruby"))
				parseError(p);
		}
		insertHTML(p, t);
	} else if (isStart(t, "math") || isStart(t, "svg")) {
		int math = strcmp(t->name, "math") == 0;

		reconstructFormatting(p);
		if (math)
			adjustMathMLAttributes(t);
		else
			adjustSVGAttributes(t);
		adjustForeignAttributes(t);
		insertForeign(p, t, math ? W_DomNamespaceMathML : W_DomNamespaceSVG);
		if (t->selfClosing)
			pop(p);
	} else if (ONE_OF(t->name, "caption", "col", "colgroup", "frame", "head", "tbody", "td", "tfoot", "th", "thead",
			  "tr")) {
		parseError(p);
	} else {
		reconstructFormatting(p);
		insertHTML(p, t);
	}
	return;

endTag:
	if (isEnd(t, "template")) {
		inHead(p, t);
	} else if (isEnd(t, "body") || isEnd(t, "html")) {
		if (!inScope(p, "body", ScopeDefault)) {
			parseError(p);
			return;
		}
		checkOpenAtEnd(p);
		p->mode = AfterBody;
		if (isEnd(t, "html"))
			dispatch(p, t);
	} else if (ONE_OF(t->name, "address", "article", "aside", "blockquote", "button", "center", "details", "dialog",
			  "dir", "div", "dl", "fieldset", "figcaption", "figure", "footer", "header", "hgroup", "listing",
			  "main", "menu", "nav", "ol", "pre", "search", "section", "select", "summary", "ul")) {
		if (!inScope(p, t->name, ScopeDefault)) {
			parseError(p);
			return;
		}
		generateImpliedEndTags(p, NULL);
		if (!isHTML(current(p), t->name))
			parseError(p);
		popUntil(p, t->name);
	} else if (isEnd(t, "form")) {
		if (!parsingTemplateContents(p)) {
			W_DomNode *node = p->form;

			p->form = NULL;
			if (node == NULL || !elementInScope(p, node)) {
				parseError(p);
				return;
			}
			generateImpliedEndTags(p, NULL);
			if (current(p) != node)
				parseError(p);
			removeFromStack(p, node);
		} else {
			if (!inScope(p, "form", ScopeDefault)) {
				parseError(p);
				return;
			}
			generateImpliedEndTags(p, NULL);
			if (!isHTML(current(p), "form"))
				parseError(p);
			popUntil(p, "form");
		}
	} else if (isEnd(t, "p")) {
		if (!inScope(p, "p", ScopeButton)) {
			parseError(p);
			insertHTMLNamed(p, "p");
		}
		closeP(p);
	} else if (isEnd(t, "li")) {
		if (!inScope(p, "li", ScopeListItem)) {
			parseError(p);
			return;
		}
		generateImpliedEndTags(p, "li");
		if (!isHTML(current(p), "li"))
			parseError(p);
		popUntil(p, "li");
	} else if (ONE_OF(t->name, "dd", "dt")) {
		if (!inScope(p, t->name, ScopeDefault)) {
			parseError(p);
			return;
		}
		generateImpliedEndTags(p, t->name);
		if (!isHTML(current(p), t->name))
			parseError(p);
		popUntil(p, t->name);
	} else if (ONE_OF(t->name, "h1", "h2", "h3", "h4", "h5", "h6")) {
		const char *const headings[] = { "h1", "h2", "h3", "h4", "h5", "h6", NULL };

		if (!inScopeOneOf(p, headings, ScopeDefault)) {
			parseError(p);
			return;
		}
		generateImpliedEndTags(p, NULL);
		if (!isHTML(current(p), t->name))
			parseError(p);
		popUntilOneOf(p, headings);
	} else if (ONE_OF(t->name, "a", "b", "big", "code", "em", "font", "i", "nobr", "s", "small", "strike", "strong",
			  "tt", "u")) {
		adoptionAgency(p, t);
	} else if (ONE_OF(t->name, "applet", "marquee", "object")) {
		if (!inScope(p, t->name, ScopeDefault)) {
			parseError(p);
			return;
		}
		generateImpliedEndTags(p, NULL);
		if (!isHTML(current(p), t->name))
			parseError(p);
		popUntil(p, t->name);
		clearFormattingToLastMarker(p);
	} else if (isEnd(t, "br")) {
		parseError(p);
		t->type = W_HTMLTokenStartTag;
		t->attributeCount = 0;
		inBody(p, t);
	} else {
		anyOtherEndTag(p, t);
	}
}

static void text(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenCharacters) {
		insertCharacter(p, t->character);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		parseError(p);
		pop(p);
		p->mode = p->originalMode;
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag) {
		pop(p);
		p->mode = p->originalMode;
	}
}

/* clear the stack back to a table, table body or table row context */
static void clearStackBackTo(Parser *p, const char *const *names)
{
	while (!isHTMLOneOf(current(p), names) && !IS_HTML_ONE_OF(current(p), "template", "html"))
		pop(p);
}

#define CLEAR_STACK_BACK_TO(p, ...) clearStackBackTo(p, (const char *const[]){ __VA_ARGS__, NULL })

/* "anything else" of in table: in body, foster parenting enabled */
static void inTableAnythingElse(Parser *p, Token *t)
{
	parseError(p);
	p->fosterParenting = 1;
	inBody(p, t);
	p->fosterParenting = 0;
}

static void inTable(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenCharacters
	    && IS_HTML_ONE_OF(current(p), "table", "tbody", "template", "tfoot", "thead", "tr")) {
		p->tableCharacters.n = 0;
		p->tableNonSpace = 0;
		p->originalMode = p->mode;
		p->mode = InTableText;
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "caption")) {
		CLEAR_STACK_BACK_TO(p, "table");
		insertMarker(p);
		insertHTML(p, t);
		p->mode = InCaption;
	} else if (isStart(t, "colgroup")) {
		CLEAR_STACK_BACK_TO(p, "table");
		insertHTML(p, t);
		p->mode = InColumnGroup;
	} else if (isStart(t, "col")) {
		CLEAR_STACK_BACK_TO(p, "table");
		insertHTMLNamed(p, "colgroup");
		p->mode = InColumnGroup;
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "tbody", "tfoot", "thead")) {
		CLEAR_STACK_BACK_TO(p, "table");
		insertHTML(p, t);
		p->mode = InTableBody;
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "td", "th", "tr")) {
		CLEAR_STACK_BACK_TO(p, "table");
		insertHTMLNamed(p, "tbody");
		p->mode = InTableBody;
		dispatch(p, t);
	} else if (isStart(t, "table")) {
		parseError(p);
		if (!inScope(p, "table", ScopeTable))
			return;
		popUntil(p, "table");
		resetInsertionMode(p);
		dispatch(p, t);
	} else if (isEnd(t, "table")) {
		if (!inScope(p, "table", ScopeTable)) {
			parseError(p);
			return;
		}
		popUntil(p, "table");
		resetInsertionMode(p);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "body", "caption", "col", "colgroup", "html", "tbody",
							     "td", "tfoot", "th", "thead", "tr")) {
		parseError(p);
	} else if ((t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "style", "script", "template"))
		   || isEnd(t, "template")) {
		inHead(p, t);
	} else if (isStart(t, "input") && attributeOf(t, "type") && lowerEquals(attributeOf(t, "type"), "hidden")) {
		parseError(p);
		insertHTML(p, t);
		pop(p);
	} else if (isStart(t, "form")) {
		int inTemplateContents = parsingTemplateContents(p);

		parseError(p);
		if (p->form && !inTemplateContents)
			return;
		{
			W_DomNode *form = insertHTML(p, t);

			if (!inTemplateContents)
				p->form = form;
			pop(p);
		}
	} else if (t->type == W_HTMLTokenEndOfFile) {
		inBody(p, t);
	} else {
		inTableAnythingElse(p, t);
	}
}

static void inTableText(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenCharacters) {
		if (t->character == 0) {
			parseError(p);
			return;
		}
		putCodePoint(&p->tableCharacters, t->character);
		if (!isWhitespace(t->character))
			p->tableNonSpace = 1;
		return;
	}
	if (p->tableNonSpace) {
		/* the characters as "anything else" of in table: foster parented */
		size_t at = 0;

		parseError(p);
		while (at < p->tableCharacters.n) {
			Token c;

			memset(&c, 0, sizeof(c));
			c.type = W_HTMLTokenCharacters;
			c.character = nextCodePoint(p->tableCharacters.s, p->tableCharacters.n, &at);
			p->fosterParenting = 1;
			inBody(p, &c);
			p->fosterParenting = 0;
		}
	} else {
		size_t at = 0;

		while (at < p->tableCharacters.n)
			insertCharacter(p, nextCodePoint(p->tableCharacters.s, p->tableCharacters.n, &at));
	}
	flushPendingText(p);
	p->tableCharacters.n = 0;
	p->mode = p->originalMode;
	dispatch(p, t);
}

/* the end of a caption: everything closed to it */
static int closeCaption(Parser *p)
{
	if (!inScope(p, "caption", ScopeTable)) {
		parseError(p);
		return 0;
	}
	generateImpliedEndTags(p, NULL);
	if (!isHTML(current(p), "caption"))
		parseError(p);
	popUntil(p, "caption");
	clearFormattingToLastMarker(p);
	p->mode = InTable;
	return 1;
}

static void inCaption(Parser *p, Token *t)
{
	if (isEnd(t, "caption")) {
		closeCaption(p);
	} else if ((t->type == W_HTMLTokenStartTag
		    && ONE_OF(t->name, "caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr"))
		   || isEnd(t, "table")) {
		if (closeCaption(p))
			dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "body", "col", "colgroup", "html", "tbody", "td",
							     "tfoot", "th", "thead", "tr")) {
		parseError(p);
	} else {
		inBody(p, t);
	}
}

static void inColumnGroup(Parser *p, Token *t)
{
	if (isSpaceCharacter(t)) {
		insertCharacter(p, t->character);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (isStart(t, "col")) {
		insertHTML(p, t);
		pop(p);
	} else if (isEnd(t, "colgroup")) {
		if (!isHTML(current(p), "colgroup")) {
			parseError(p);
			return;
		}
		pop(p);
		p->mode = InTable;
	} else if (isEnd(t, "col")) {
		parseError(p);
	} else if (isStart(t, "template") || isEnd(t, "template")) {
		inHead(p, t);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		inBody(p, t);
	} else {
		if (!isHTML(current(p), "colgroup")) {
			parseError(p);
			return;
		}
		pop(p);
		p->mode = InTable;
		dispatch(p, t);
	}
}

static void inTableBody(Parser *p, Token *t)
{
	if (isStart(t, "tr")) {
		CLEAR_STACK_BACK_TO(p, "tbody", "tfoot", "thead");
		insertHTML(p, t);
		p->mode = InRow;
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "th", "td")) {
		parseError(p);
		CLEAR_STACK_BACK_TO(p, "tbody", "tfoot", "thead");
		insertHTMLNamed(p, "tr");
		p->mode = InRow;
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "tbody", "tfoot", "thead")) {
		if (!inScope(p, t->name, ScopeTable)) {
			parseError(p);
			return;
		}
		CLEAR_STACK_BACK_TO(p, "tbody", "tfoot", "thead");
		pop(p);
		p->mode = InTable;
	} else if ((t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "caption", "col", "colgroup", "tbody", "tfoot",
							      "thead"))
		   || isEnd(t, "table")) {
		const char *const sections[] = { "tbody", "thead", "tfoot", NULL };

		if (!inScopeOneOf(p, sections, ScopeTable)) {
			parseError(p);
			return;
		}
		CLEAR_STACK_BACK_TO(p, "tbody", "tfoot", "thead");
		pop(p);
		p->mode = InTable;
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "body", "caption", "col", "colgroup", "html", "td",
							     "th", "tr")) {
		parseError(p);
	} else {
		inTable(p, t);
	}
}

/* the end of a row: back to its table body */
static int closeRow(Parser *p)
{
	if (!inScope(p, "tr", ScopeTable)) {
		parseError(p);
		return 0;
	}
	CLEAR_STACK_BACK_TO(p, "tr");
	pop(p);
	p->mode = InTableBody;
	return 1;
}

static void inRow(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "th", "td")) {
		CLEAR_STACK_BACK_TO(p, "tr");
		insertHTML(p, t);
		p->mode = InCell;
		insertMarker(p);
	} else if (isEnd(t, "tr")) {
		closeRow(p);
	} else if ((t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "caption", "col", "colgroup", "tbody", "tfoot",
							      "thead", "tr"))
		   || isEnd(t, "table")) {
		if (closeRow(p))
			dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "tbody", "tfoot", "thead")) {
		if (!inScope(p, t->name, ScopeTable)) {
			parseError(p);
			return;
		}
		if (!inScope(p, "tr", ScopeTable))
			return;
		closeRow(p);
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "body", "caption", "col", "colgroup", "html", "td",
							     "th")) {
		parseError(p);
	} else {
		inTable(p, t);
	}
}

/* close the cell */
static void closeCell(Parser *p)
{
	const char *const cells[] = { "td", "th", NULL };

	generateImpliedEndTags(p, NULL);
	if (!IS_HTML_ONE_OF(current(p), "td", "th"))
		parseError(p);
	popUntilOneOf(p, cells);
	clearFormattingToLastMarker(p);
	p->mode = InRow;
}

static void inCell(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "td", "th")) {
		if (!inScope(p, t->name, ScopeTable)) {
			parseError(p);
			return;
		}
		generateImpliedEndTags(p, NULL);
		if (!isHTML(current(p), t->name))
			parseError(p);
		popUntil(p, t->name);
		clearFormattingToLastMarker(p);
		p->mode = InRow;
	} else if (t->type == W_HTMLTokenStartTag
		   && ONE_OF(t->name, "caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr")) {
		const char *const cells[] = { "td", "th", NULL };

		if (!inScopeOneOf(p, cells, ScopeTable)) {
			parseError(p);
			return;
		}
		closeCell(p);
		dispatch(p, t);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "body", "caption", "col", "colgroup", "html")) {
		parseError(p);
	} else if (t->type == W_HTMLTokenEndTag && ONE_OF(t->name, "table", "tbody", "tfoot", "thead", "tr")) {
		if (!inScope(p, t->name, ScopeTable)) {
			parseError(p);
			return;
		}
		closeCell(p);
		dispatch(p, t);
	} else {
		inBody(p, t);
	}
}

/* the template insertion mode switched: the current one replaced, the token reprocessed */
static void switchTemplateMode(Parser *p, Token *t, Mode mode)
{
	popTemplateMode(p);
	pushTemplateMode(p, mode);
	p->mode = mode;
	dispatch(p, t);
}

static void inTemplate(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenCharacters || t->type == W_HTMLTokenComment
	    || t->type == W_HTMLTokenProcessingInstruction || t->type == W_HTMLTokenDoctype) {
		inBody(p, t);
	} else if ((t->type == W_HTMLTokenStartTag
		    && ONE_OF(t->name, "base", "basefont", "bgsound", "link", "meta", "noframes", "script", "style",
			      "template", "title"))
		   || isEnd(t, "template")) {
		inHead(p, t);
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "caption", "colgroup", "tbody", "tfoot", "thead")) {
		switchTemplateMode(p, t, InTable);
	} else if (isStart(t, "col")) {
		switchTemplateMode(p, t, InColumnGroup);
	} else if (isStart(t, "tr")) {
		switchTemplateMode(p, t, InTableBody);
	} else if (t->type == W_HTMLTokenStartTag && ONE_OF(t->name, "td", "th")) {
		switchTemplateMode(p, t, InRow);
	} else if (t->type == W_HTMLTokenStartTag) {
		switchTemplateMode(p, t, InBody);
	} else if (t->type == W_HTMLTokenEndTag) {
		parseError(p);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		if (!hasHTMLInStack(p, "template")) {
			p->stopped = 1;
			return;
		}
		parseError(p);
		popUntil(p, "template");
		clearFormattingToLastMarker(p);
		popTemplateMode(p);
		resetInsertionMode(p);
		dispatch(p, t);
	}
}

static void afterBody(Parser *p, Token *t)
{
	if (isSpaceCharacter(t) || isStart(t, "html")) {
		inBody(p, t);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, p->stack[0]);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, p->stack[0]);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isEnd(t, "html")) {
		if (p->context) {
			parseError(p);
			return;
		}
		p->mode = AfterAfterBody;
	} else if (t->type == W_HTMLTokenEndOfFile) {
		p->stopped = 1;
	} else {
		parseError(p);
		p->mode = InBody;
		dispatch(p, t);
	}
}

static void inFrameset(Parser *p, Token *t)
{
	if (isSpaceCharacter(t)) {
		insertCharacter(p, t->character);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (isStart(t, "frameset")) {
		insertHTML(p, t);
	} else if (isEnd(t, "frameset")) {
		if (p->depth == 1) {
			parseError(p);
			return;
		}
		pop(p);
		if (p->context == NULL && !isHTML(current(p), "frameset"))
			p->mode = AfterFrameset;
	} else if (isStart(t, "frame")) {
		insertHTML(p, t);
		pop(p);
	} else if (isStart(t, "noframes")) {
		inHead(p, t);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		if (p->depth != 1)
			parseError(p);
		p->stopped = 1;
	} else {
		parseError(p);
	}
}

static void afterFrameset(Parser *p, Token *t)
{
	if (isSpaceCharacter(t)) {
		insertCharacter(p, t->character);
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if (isStart(t, "html")) {
		inBody(p, t);
	} else if (isEnd(t, "html")) {
		p->mode = AfterAfterFrameset;
	} else if (isStart(t, "noframes")) {
		inHead(p, t);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		p->stopped = 1;
	} else {
		parseError(p);
	}
}

static void afterAfterBody(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, p->document);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, p->document);
	} else if (t->type == W_HTMLTokenDoctype || isSpaceCharacter(t) || isStart(t, "html")) {
		inBody(p, t);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		p->stopped = 1;
	} else {
		parseError(p);
		p->mode = InBody;
		dispatch(p, t);
	}
}

static void afterAfterFrameset(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, p->document);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, p->document);
	} else if (t->type == W_HTMLTokenDoctype || isSpaceCharacter(t) || isStart(t, "html")) {
		inBody(p, t);
	} else if (t->type == W_HTMLTokenEndOfFile) {
		p->stopped = 1;
	} else if (isStart(t, "noframes")) {
		inHead(p, t);
	} else {
		parseError(p);
	}
}

/* ------------------------------------------------------------------ */
/* Foreign content (13.2.6.5)                                         */
/* ------------------------------------------------------------------ */

static void inForeignContent(Parser *p, Token *t)
{
	if (t->type == W_HTMLTokenCharacters) {
		if (t->character == 0) {
			parseError(p);
			insertCharacter(p, REPLACEMENT_CHARACTER);
			return;
		}
		insertCharacter(p, t->character);
		if (!isWhitespace(t->character))
			p->framesetOk = 0;
	} else if (t->type == W_HTMLTokenComment) {
		insertComment(p, t, NULL);
	} else if (t->type == W_HTMLTokenProcessingInstruction) {
		insertProcessingInstruction(p, t, NULL);
	} else if (t->type == W_HTMLTokenDoctype) {
		parseError(p);
	} else if ((t->type == W_HTMLTokenStartTag
		    && (ONE_OF(t->name, "b", "big", "blockquote", "body", "br", "center", "code", "dd", "div", "dl", "dt",
			       "em", "embed", "h1", "h2", "h3", "h4", "h5", "h6", "head", "hr", "i", "img", "li", "listing",
			       "menu", "meta", "nobr", "ol", "p", "pre", "ruby", "s", "small", "span", "strong", "strike",
			       "sub", "sup", "table", "tt", "u", "ul", "var")
			|| (strcmp(t->name, "font") == 0
			    && (attributeOf(t, "color") || attributeOf(t, "face") || attributeOf(t, "size")))))
		   || isEnd(t, "br") || isEnd(t, "p")) {
		parseError(p);
		while (!isMathMLTextIntegrationPoint(current(p)) && !isHTMLIntegrationPoint(current(p))
		       && current(p)->ns != W_DomNamespaceHTML)
			pop(p);
		/* by the current insertion mode's rules, not the dispatcher: the adjusted current node may still be
		 * foreign (a fragment's context) */
		modeRules[p->mode](p, t);
	} else if (t->type == W_HTMLTokenStartTag) {
		W_DomNode *adjusted = adjustedCurrent(p);

		if (adjusted->ns == W_DomNamespaceMathML)
			adjustMathMLAttributes(t);
		if (adjusted->ns == W_DomNamespaceSVG) {
			t->name = caseOf(t->name, svgElementCase, TABLE_LENGTH(svgElementCase));
			adjustSVGAttributes(t);
		}
		adjustForeignAttributes(t);
		insertForeign(p, t, adjusted->ns);
		if (t->selfClosing)
			pop(p);	/* an SVG script's end: no script runs here */
	} else if (t->type == W_HTMLTokenEndTag) {
		W_DomNode *cur = current(p);

		if (isElement(cur, W_DomNamespaceSVG, "script") && strcmp(t->name, "script") == 0) {
			pop(p);	/* no script runs here */
			return;
		}
		if (!lowerEquals(cur->name, t->name))
			parseError(p);
		for (int i = p->depth - 1;;) {
			if (i == 0)
				return;	/* the top of the stack: fragment case */
			if (lowerEquals(p->stack[i]->name, t->name)) {
				popUntilElement(p, p->stack[i]);
				return;
			}
			i--;
			if (p->stack[i]->ns == W_DomNamespaceHTML) {
				modeRules[p->mode](p, t);
				return;
			}
		}
	}
}

/* ------------------------------------------------------------------ */
/* The dispatcher                                                     */
/* ------------------------------------------------------------------ */

static void (*const modeRules[ModeCount])(Parser *, Token *) = {
	[Initial] = initial,
	[BeforeHTML] = beforeHTML,
	[BeforeHead] = beforeHead,
	[InHead] = inHead,
	[InHeadNoscript] = inHeadNoscript,
	[AfterHead] = afterHead,
	[InBody] = inBody,
	[Text] = text,
	[InTable] = inTable,
	[InTableText] = inTableText,
	[InCaption] = inCaption,
	[InColumnGroup] = inColumnGroup,
	[InTableBody] = inTableBody,
	[InRow] = inRow,
	[InCell] = inCell,
	[InTemplate] = inTemplate,
	[AfterBody] = afterBody,
	[InFrameset] = inFrameset,
	[AfterFrameset] = afterFrameset,
	[AfterAfterBody] = afterAfterBody,
	[AfterAfterFrameset] = afterAfterFrameset,
};

/* the tree construction dispatcher */
static void dispatch(Parser *p, Token *t)
{
	W_DomNode *adjusted = adjustedCurrent(p);

	if (p->stopped)
		return;
	if (adjusted == NULL || adjusted->ns == W_DomNamespaceHTML
	    || (isMathMLTextIntegrationPoint(adjusted)
		&& ((t->type == W_HTMLTokenStartTag && !ONE_OF(t->name, "mglyph", "malignmark"))
		    || t->type == W_HTMLTokenCharacters))
	    || (isElement(adjusted, W_DomNamespaceMathML, "annotation-xml") && isStart(t, "svg"))
	    || (isHTMLIntegrationPoint(adjusted)
		&& (t->type == W_HTMLTokenStartTag || t->type == W_HTMLTokenCharacters))
	    || t->type == W_HTMLTokenEndOfFile)
		modeRules[p->mode](p, t);
	else
		inForeignContent(p, t);
}

/* ------------------------------------------------------------------ */
/* Tokens in, a tree out                                              */
/* ------------------------------------------------------------------ */

#define ATTRIBUTES_ON_STACK 16

/* CDATA sections are allowed when the adjusted current node is not HTML (the tokenizer's markup declaration) */
static void tellForeign(Parser *p)
{
	W_DomNode *adjusted = adjustedCurrent(p);

	W_SetHTMLTokenizerForeignContent(p->tokenizer, adjusted && adjusted->ns != W_DomNamespaceHTML);
}

static void received(void *context, const W_HTMLToken *token)
{
	Parser *p = context;
	Attribute stack[ATTRIBUTES_ON_STACK], *attributes = stack;
	Token t;

	memset(&t, 0, sizeof(t));
	t.type = token->type;
	if (token->type == W_HTMLTokenCharacters) {
		/* one character token at a time; a line feed right after <pre>, <listing>, <textarea> dropped */
		size_t at = 0;

		while (at < token->length && !p->stopped) {
			t.character = nextCodePoint(token->data, token->length, &at);
			if (p->ignoreNextLineFeed) {
				p->ignoreNextLineFeed = 0;
				if (t.character == '\n')
					continue;
			}
			dispatch(p, &t);
			tellForeign(p);
		}
		return;
	}
	p->ignoreNextLineFeed = 0;
	flushPendingText(p);
	t.name = token->name;
	t.selfClosing = token->selfClosing;
	t.publicId = token->publicId;
	t.systemId = token->systemId;
	t.forceQuirks = token->forceQuirks;
	t.data = token->data;
	t.length = token->length;
	if (token->attributeCount > ATTRIBUTES_ON_STACK)
		attributes = SX_Alloc(sizeof(Attribute) * (size_t)token->attributeCount);
	for (int i = 0; i < token->attributeCount; i++) {
		attributes[i].name = token->attributes[i].name;
		attributes[i].value = token->attributes[i].value;
		attributes[i].ns = W_DomAttributeNoNamespace;
	}
	t.attributes = attributes;
	t.attributeCount = token->attributeCount;
	dispatch(p, &t);
	tellForeign(p);
	if (attributes != stack)
		SX_Free(attributes);
}

static void freeParser(Parser *p)
{
	int roots = 0;

	/* the detached elements still out of the tree, those inside another one freed with it */
	for (int i = 0; i < p->detachedCount; i++)
		if (p->detached[i]->parent == NULL)
			p->detached[roots++] = p->detached[i];
	for (int i = 0; i < roots; i++)
		W_FreeDomNode(p->detached[i]);
	SX_Free(p->detached);
	for (int i = 0; i < p->formattingCount; i++)
		freeSavedToken(&p->formatting[i].token);
	SX_Free(p->formatting);
	SX_Free(p->stack);
	SX_Free(p->templateModes);
	SX_Free(p->tableCharacters.s);
	SX_Free(p->pendingText.s);
	W_FreeHTMLTokenizer(p->tokenizer);
}

/* the tokens of text through the tree construction, to the end; 0 when the tokenizer ran out of memory */
static int run(Parser *p, const char *text, size_t length)
{
	W_HTMLTokenSink sink = { p, received, NULL };

	p->tokenizer = W_NewHTMLTokenizer(text, length, &sink);
	if (p->tokenizer == NULL)
		return 0;
	return 1;
}

/* the end of parsing: the text left given to the tree, the stack emptied */
static void finish(Parser *p)
{
	flushPendingText(p);
	while (p->depth)
		pop(p);
}

W_DomNode *W_ParseHTML(const char *text, size_t length, int scripting)
{
	Parser p;
	int ok;

	memset(&p, 0, sizeof(p));
	p.document = W_NewDomDocument();
	p.mode = Initial;
	p.framesetOk = 1;
	p.scripting = scripting;
	if (!run(&p, text, length)) {
		W_FreeDomNode(p.document);
		return NULL;
	}
	ok = W_RunHTMLTokenizer(p.tokenizer);
	finish(&p);
	freeParser(&p);
	if (!ok) {
		W_FreeDomNode(p.document);
		return NULL;
	}
	return p.document;
}

W_DomNode *W_ParseHTMLFragment(const char *text, size_t length, const char *contextName, W_DomNamespace contextNs,
			       W_DomQuirksMode mode, int scripting)
{
	Parser p;
	W_DomNode *root, *fragment;
	int ok;

	memset(&p, 0, sizeof(p));
	p.document = W_NewDomDocument();
	p.document->mode = mode;
	p.framesetOk = 1;
	p.scripting = scripting;
	p.context = W_NewDomElement(contextName, contextNs);
	if (!run(&p, text, length)) {
		W_FreeDomNode(p.context);
		W_FreeDomNode(p.document);
		return NULL;
	}
	/* the tokenizer's state for the context element */
	if (contextNs == W_DomNamespaceHTML) {
		if (ONE_OF(contextName, "title", "textarea"))
			W_SetHTMLTokenizerState(p.tokenizer, W_HTMLStateRCDATA);
		else if (ONE_OF(contextName, "style", "xmp", "iframe", "noembed", "noframes")
			 || (strcmp(contextName, "noscript") == 0 && scripting))
			W_SetHTMLTokenizerState(p.tokenizer, W_HTMLStateRAWTEXT);
		else if (strcmp(contextName, "script") == 0)
			W_SetHTMLTokenizerState(p.tokenizer, W_HTMLStateScriptData);
		else if (strcmp(contextName, "plaintext") == 0)
			W_SetHTMLTokenizerState(p.tokenizer, W_HTMLStatePLAINTEXT);
	}
	root = W_NewDomElement("html", W_DomNamespaceHTML);
	W_DomAppend(p.document, root);
	push(&p, root);
	if (isHTML(p.context, "template"))
		pushTemplateMode(&p, InTemplate);
	resetInsertionMode(&p);
	tellForeign(&p);
	ok = W_RunHTMLTokenizer(p.tokenizer);
	finish(&p);
	freeParser(&p);
	/* the root's children are the fragment */
	fragment = W_NewDomFragment();
	while (root->first)
		W_DomAppend(fragment, root->first);
	W_FreeDomNode(p.context);
	W_FreeDomNode(p.document);
	if (!ok) {
		W_FreeDomNode(fragment);
		return NULL;
	}
	return fragment;
}
