/*
 * jsast.c -- the syntax tree of ECMAScript: its memory, its names, and
 * the tree written as text (what the tests compare)
 *
 * The nodes of a source live in one arena, given out in order and freed
 * at once; every name is there once, so that the compiler compares names
 * by their address.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "jsP.h"
#include "webbaseP.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARENA_BLOCK 65536
#define ALIGNMENT 8
#define FIRST_NAME_SLOTS 256

struct W_JSArenaBlock {
	W_JSArenaBlock *next;
};

struct W_JSName {
	size_t length;
	unsigned hash;
	char text[];
};

void W_JSInitArena(W_JSArena *arena)
{
	memset(arena, 0, sizeof(*arena));
}

void W_JSFreeArena(W_JSArena *arena)
{
	while (arena->blocks) {
		W_JSArenaBlock *next = arena->blocks->next;

		SX_Free(arena->blocks);
		arena->blocks = next;
	}
	SX_Free(arena->names);
	memset(arena, 0, sizeof(*arena));
}

void *W_JSArenaAlloc(W_JSArena *arena, size_t size)
{
	void *p;

	size = (size + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1);
	if (size > arena->left) {
		/* a block of its own for what is bigger than a block */
		size_t room = size > ARENA_BLOCK / 4 ? size : ARENA_BLOCK;
		size_t header = (sizeof(W_JSArenaBlock) + ALIGNMENT - 1) & ~(size_t)(ALIGNMENT - 1);
		W_JSArenaBlock *block = SX_Alloc(header + room);

		block->next = arena->blocks;
		arena->blocks = block;
		if (room != ARENA_BLOCK)
			return memset((char *)block + header, 0, size);
		arena->free = (char *)block + header;
		arena->left = room;
	}
	p = arena->free;
	arena->free += size;
	arena->left -= size;
	return memset(p, 0, size);
}

/* FNV-1a */
static unsigned hashName(const char *s, size_t n)
{
	unsigned h = 2166136261u;

	for (size_t i = 0; i < n; i++)
		h = (h ^ (unsigned char)s[i]) * 16777619u;
	return h;
}

static void growNames(W_JSArena *arena)
{
	size_t slots = arena->nameSlots ? arena->nameSlots * 2 : FIRST_NAME_SLOTS;
	struct W_JSName **names = SX_Alloc(slots * sizeof(*names));

	memset(names, 0, slots * sizeof(*names));
	for (size_t i = 0; i < arena->nameSlots; i++) {
		struct W_JSName *n = arena->names[i];

		if (n) {
			size_t h = n->hash & (slots - 1);

			while (names[h])
				h = (h + 1) & (slots - 1);
			names[h] = n;
		}
	}
	SX_Free(arena->names);
	arena->names = names;
	arena->nameSlots = slots;
}

const char *W_JSIntern(W_JSArena *arena, const char *name, size_t length)
{
	unsigned hash = hashName(name, length);
	struct W_JSName *n;
	size_t h;

	if ((arena->nameCount + 1) * 2 > arena->nameSlots)
		growNames(arena);
	for (h = hash & (arena->nameSlots - 1); arena->names[h]; h = (h + 1) & (arena->nameSlots - 1)) {
		n = arena->names[h];
		if (n->hash == hash && n->length == length && memcmp(n->text, name, length) == 0)
			return n->text;
	}
	n = W_JSArenaAlloc(arena, sizeof(struct W_JSName) + length + 1);
	n->length = length;
	n->hash = hash;
	memcpy(n->text, name, length);
	n->text[length] = 0;
	arena->names[h] = n;
	arena->nameCount++;
	return n->text;
}

/* ---- the kinds ---- */

#define W_JS_NODE_NAME(name) #name,
static const char *const kindNames[] = { W_JS_NODE_KINDS(W_JS_NODE_NAME) };
#undef W_JS_NODE_NAME

const char *W_JSNodeKindName(W_JSNodeKind kind)
{
	return kind < W_JSNodeKindCount ? kindNames[kind] : "?";
}

/* ---- the tree as text ---- */

typedef struct {
	char *text;
	size_t length, capacity;
} Out;

static void put(Out *o, const char *s, size_t n)
{
	if (o->length + n + 1 > o->capacity) {
		while (o->length + n + 1 > o->capacity)
			o->capacity = o->capacity ? o->capacity * 2 : 256;
		o->text = SX_Realloc(o->text, o->capacity);
	}
	memcpy(o->text + o->length, s, n);
	o->length += n;
	o->text[o->length] = 0;
}

static void puts_(Out *o, const char *s)
{
	put(o, s, strlen(s));
}

/* UTF-16 as a quoted string: ASCII as it is, the rest as \uXXXX */
static void putUnits(Out *o, const uint16_t *u, size_t n)
{
	put(o, "\"", 1);
	for (size_t i = 0; i < n; i++) {
		char buf[8];

		if (u[i] >= 0x20 && u[i] < 0x7F && u[i] != '"' && u[i] != '\\') {
			buf[0] = (char)u[i];
			put(o, buf, 1);
		} else {
			snprintf(buf, sizeof(buf), "\\u%04X", u[i]);
			puts_(o, buf);
		}
	}
	put(o, "\"", 1);
}

/* the shortest of %.15g to %.17g that reads back as the same double */
static void putNumber(Out *o, double v)
{
	char buf[40];

	for (int precision = 15; precision <= 17; precision++) {
		snprintf(buf, sizeof(buf), "%.*g", precision, v);
		if (strtod(buf, NULL) == v)
			break;
	}
	puts_(o, buf);
}

/* what each of a, b, c, d is: n a node, l a list, - nothing */
static const char *shapeOf(const W_JSNode *n)
{
	switch (n->kind) {
	case W_JSNodeProgram: case W_JSNodeArrayExpression: case W_JSNodeObjectExpression:
	case W_JSNodeSequenceExpression: case W_JSNodeArrayPattern: case W_JSNodeObjectPattern:
	case W_JSNodeVariableDeclaration: case W_JSNodeBlockStatement: case W_JSNodeStaticBlock:
		return "l---";
	case W_JSNodeTemplateLiteral:
		return "ll--";
	case W_JSNodeFunctionExpression: case W_JSNodeFunctionDeclaration:
		return "nll-";
	case W_JSNodeArrowFunction:
		return n->flags & W_JS_EXPRESSION_BODY ? "-ln-" : "-ll-";
	case W_JSNodeClassExpression: case W_JSNodeClassDeclaration:
		return "nnl-";
	case W_JSNodeCallExpression: case W_JSNodeNewExpression:
		return "nl--";
	case W_JSNodeImportExpression:
		return "nn--";
	case W_JSNodeSwitchStatement:
		return "nl--";
	case W_JSNodeSwitchCase:
		return "nl--";
	case W_JSNodeImportDeclaration:
		return "lnl-";
	case W_JSNodeExportNamedDeclaration:
		return "nlnl";
	case W_JSNodeExportAllDeclaration:
		return "n-nl";
	default:
		return "nnnn";
	}
}

static void putNode(Out *o, const W_JSNode *n);

static void putList(Out *o, const W_JSNode *n)
{
	put(o, "[", 1);
	for (int first = 1; n; n = n->next, first = 0) {
		if (!first)
			put(o, " ", 1);
		putNode(o, n);
	}
	put(o, "]", 1);
}

static const char *opText(const W_JSNode *n)
{
	static const char *const words[] = { "in", "instanceof", "typeof", "void", "delete" };

	switch (n->kind) {
	case W_JSNodeProperty:
		return n->op == W_JSPropGet ? "get" : n->op == W_JSPropSet ? "set" : NULL;
	case W_JSNodeMethodDefinition:
		return n->op == W_JSMethodGet ? "get" : n->op == W_JSMethodSet ? "set"
		    : n->op == W_JSMethodConstructor ? "constructor" : NULL;
	case W_JSNodeVariableDeclaration:
		return n->op == W_JSLet ? "let" : n->op == W_JSConst ? "const" : "var";
	case W_JSNodeUnaryExpression: case W_JSNodeUpdateExpression: case W_JSNodeBinaryExpression:
	case W_JSNodeLogicalExpression: case W_JSNodeAssignmentExpression:
		return n->op >= W_JSOpIn ? words[n->op - W_JSOpIn] : W_JSPunctuatorText((W_JSPunctuator)n->op);
	default:
		return NULL;
	}
}

static void putNode(Out *o, const W_JSNode *n)
{
	static const struct {
		unsigned flag;
		const char *name;
	} flagNames[] = {
		{ W_JS_STRICT, "strict" }, { W_JS_MODULE, "module" }, { W_JS_ASYNC, "async" },
		{ W_JS_GENERATOR, "generator" }, { W_JS_COMPUTED, "computed" }, { W_JS_SHORTHAND, "shorthand" },
		{ W_JS_METHOD, "method" }, { W_JS_STATIC, "static" }, { W_JS_PREFIX, "prefix" },
		{ W_JS_OPTIONAL, "optional" }, { W_JS_DELEGATE, "delegate" }, { W_JS_AWAIT, "await" },
		{ W_JS_TEMPLATE_INVALID, "invalid" },
	};
	const char *shape, *op;
	const W_JSNode *fields[4];

	if (n == NULL) {
		puts_(o, "-");
		return;
	}
	switch (n->kind) {
	case W_JSNodeIdentifier:
		puts_(o, n->name);
		return;
	case W_JSNodePrivateIdentifier:
		puts_(o, "#");
		puts_(o, n->name);
		return;
	case W_JSNodeNumberLiteral:
		putNumber(o, n->number);
		return;
	case W_JSNodeStringLiteral:
		putUnits(o, n->units, n->length);
		return;
	case W_JSNodeBigIntLiteral:
		puts_(o, n->name);
		puts_(o, "n");
		return;
	case W_JSNodeNullLiteral:
		puts_(o, "null");
		return;
	case W_JSNodeTrueLiteral:
		puts_(o, "true");
		return;
	case W_JSNodeFalseLiteral:
		puts_(o, "false");
		return;
	case W_JSNodeThisExpression:
		puts_(o, "this");
		return;
	case W_JSNodeSuper:
		puts_(o, "super");
		return;
	case W_JSNodeElision:
		puts_(o, "_");
		return;
	default:
		break;
	}
	put(o, "(", 1);
	puts_(o, kindNames[n->kind]);
	if ((op = opText(n)) != NULL) {
		put(o, " ", 1);
		puts_(o, op);
	}
	for (size_t i = 0; i < sizeof(flagNames) / sizeof(flagNames[0]); i++)
		if (n->flags & flagNames[i].flag) {
			put(o, " ", 1);
			puts_(o, flagNames[i].name);
		}
	if (n->name && n->name[0]) {
		put(o, " ", 1);
		puts_(o, n->name);
	}
	if (n->kind == W_JSNodeRegExpLiteral || n->kind == W_JSNodeTemplateElement) {
		put(o, " ", 1);
		putUnits(o, n->units, n->length);
		if (n->kind == W_JSNodeTemplateElement) {
			put(o, " ", 1);
			putUnits(o, n->raw, n->rawLength);
		}
	}
	shape = shapeOf(n);
	fields[0] = n->a;
	fields[1] = n->b;
	fields[2] = n->c;
	fields[3] = n->d;
	/* the fields up to the last one there */
	{
		int last = -1;

		for (int i = 0; i < 4; i++)
			if (shape[i] != '-' && (fields[i] || shape[i] == 'l'))
				last = i;
		for (int i = 0; i <= last; i++) {
			if (shape[i] == '-')
				continue;
			put(o, " ", 1);
			if (shape[i] == 'l')
				putList(o, fields[i]);
			else
				putNode(o, fields[i]);
		}
	}
	put(o, ")", 1);
}

char *W_JSNodeText(const W_JSNode *node)
{
	Out o = { 0 };

	putNode(&o, node);
	return o.text;
}
