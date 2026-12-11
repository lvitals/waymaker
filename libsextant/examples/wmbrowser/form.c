/*
 * form.c -- a page's forms: the controls typed into, and the URL a
 * form leads to when submitted (form.h)
 *
 * HTML Standard, 4.10.21: the entry list (4.10.21.4) of the form's
 * controls in tree order, each name and value encoded in the form's
 * encoding (its accept-charset, else the document's: SXEncodeText), and
 * serialized as application/x-www-form-urlencoded (URL Standard, 5.2),
 * the query of the form's action for a GET form (4.10.21.3, "mutate
 * action URL").
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "form.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the input types whose control shows a line of text (4.10.5); a missing or unknown type is text */
static const char *const notText[] = { "hidden", "checkbox", "radio", "file", "submit", "image", "reset",
				       "button", "range", "color" };
/* the fields that block implicit submission (4.10.21.2) */
static const char *const blocking[] = { "text", "search", "url", "tel", "email", "password", "date", "month",
					"week", "time", "datetime-local", "number" };

static int oneOf(const char *value, const char *const *list, size_t count)
{
	for (size_t i = 0; value && i < count; i++)
		if (strcasecmp(value, list[i]) == 0)
			return 1;
	return 0;
}

/* an input's type, its state's keyword: "text" when it is missing or not one the standard knows */
static const char *inputType(const SXNode *input)
{
	static const char *const known[] = { "hidden", "text", "search", "tel", "url", "email", "password", "date",
					     "month", "week", "time", "datetime-local", "number", "range", "color",
					     "checkbox", "radio", "file", "submit", "image", "reset", "button" };
	const char *type = SXElementAttribute(input, "type");

	for (size_t i = 0; type && i < sizeof(known) / sizeof(known[0]); i++)
		if (strcasecmp(type, known[i]) == 0)
			return known[i];
	return "text";
}

/* disabled: its own disabled attribute, or a disabled fieldset's, not inside that fieldset's first legend (4.10.18.5) */
static int disabled(const SXNode *element)
{
	if (SXElementAttribute(element, "disabled"))
		return 1;
	for (const SXNode *n = element, *up = SXNodeParent(element); up; n = up, up = SXNodeParent(up))
		if (SXElementIsHTML(up, "fieldset") && SXElementAttribute(up, "disabled")) {
			const SXNode *legend = SXNodeFirstChild(up);

			while (legend && !SXElementIsHTML(legend, "legend"))
				legend = SXNodeNextSibling(legend);
			if (n != legend)
				return 1;
		}
	return 0;
}

int IsTextControl(const SXNode *element)
{
	if (element == NULL || disabled(element) || SXElementAttribute(element, "readonly"))
		return 0;
	if (SXElementIsHTML(element, "textarea"))
		return 1;
	return SXElementIsHTML(element, "input")
	    && !oneOf(inputType(element), notText, sizeof(notText) / sizeof(notText[0]));
}

/* a submit button by its type, disabled or not: a button in the Submit Button state (a missing or unknown type is
 * that state, 4.10.6), an input submit or image button */
static int submitType(const SXNode *element)
{
	const char *type;

	if (SXElementIsHTML(element, "button")) {
		type = SXElementAttribute(element, "type");
		return type == NULL || (strcasecmp(type, "reset") != 0 && strcasecmp(type, "button") != 0);
	}
	if (!SXElementIsHTML(element, "input"))
		return 0;
	type = inputType(element);
	return strcmp(type, "submit") == 0 || strcmp(type, "image") == 0;
}

int IsSubmitButton(const SXNode *element)
{
	return element && submitType(element) && !disabled(element);
}

SXNode *FormOwner(const SXNode *element)
{
	const char *id = SXElementAttribute(element, "form");
	SXNode *n;

	if (id) {
		/* the form attribute: the form with that id, else none (4.10.17.3) */
		n = SXGetElementById(SXNodeOwnerDocument(element), id);
		return n && SXElementIsHTML(n, "form") ? n : NULL;
	}
	for (n = SXNodeParent(element); n; n = SXNodeParent(n))
		if (SXElementIsHTML(n, "form"))
			return n;
	return NULL;
}

/* the controls of form in tree order: those whose form owner it is */
static const SXNode *nextControl(const SXNode *form, const SXNode *after)
{
	const SXNode *document = SXNodeOwnerDocument(form);
	const SXNode *n = after ? SXNodeFollowing(after, document) : SXNodeFirstChild(document);

	for (; n; n = SXNodeFollowing(n, document))
		if (SXGetNodeType(n) == SXNodeElement
		    && (SXElementIsHTML(n, "input") || SXElementIsHTML(n, "button") || SXElementIsHTML(n, "select")
			|| SXElementIsHTML(n, "textarea"))
		    && FormOwner(n) == form)
			return n;
	return NULL;
}

const SXNode *FormDefaultButton(const SXNode *form, int *submits)
{
	int fields = 0;

	for (const SXNode *c = nextControl(form, NULL); c; c = nextControl(form, c)) {
		/* the first submit button in tree order; a disabled one submits nothing */
		if (submitType(c)) {
			*submits = !disabled(c);
			return *submits ? c : NULL;
		}
		if (SXElementIsHTML(c, "input") && oneOf(inputType(c), blocking, sizeof(blocking) / sizeof(blocking[0])))
			fields++;
	}
	*submits = fields <= 1;
	return NULL;
}

/* ---- the entry list, serialized ---- */

typedef struct {
	char *text;
	size_t length, capacity;
	const char *encoding;
} Query;

static void put(Query *q, const char *bytes, size_t n)
{
	if (q->length + n + 1 > q->capacity) {
		size_t capacity = (q->length + n + 1) * 2;
		char *grown = realloc(q->text, capacity);

		if (grown == NULL)
			return;
		q->text = grown;
		q->capacity = capacity;
	}
	memcpy(q->text + q->length, bytes, n);
	q->length += n;
	q->text[q->length] = 0;
}

/* text with its line breaks made CR LF (4.10.21.4, "convert to a list of name-value pairs"), then encoded */
static void putEncoded(Query *q, const char *text)
{
	size_t n = strlen(text), size = 0, k = 0;
	char *normal = malloc(n * 2 + 1);
	unsigned char *bytes;

	if (normal == NULL)
		return;
	for (size_t i = 0; i < n; i++) {
		if (text[i] == '\r' || text[i] == '\n') {
			normal[k++] = '\r';
			normal[k++] = '\n';
			if (text[i] == '\r' && text[i + 1] == '\n')
				i++;
		} else {
			normal[k++] = text[i];
		}
	}
	bytes = SXEncodeText(q->encoding, normal, k, &size);
	free(normal);
	if (bytes == NULL)
		return;
	/* the application/x-www-form-urlencoded byte serializer (URL Standard, 5.2) */
	for (size_t i = 0; i < size; i++) {
		unsigned char b = bytes[i];
		char escaped[4];

		if (b == ' ')
			put(q, "+", 1);
		else if (isalnum(b) || b == '*' || b == '-' || b == '.' || b == '_')
			put(q, (const char *)&b, 1);
		else {
			snprintf(escaped, sizeof(escaped), "%%%02X", b);
			put(q, escaped, 3);
		}
	}
	free(bytes);
}

static void entry(Query *q, const char *name, const char *value)
{
	if (q->length > 0)
		put(q, "&", 1);
	putEncoded(q, name);
	put(q, "=", 1);
	putEncoded(q, value);
}

/* an option's value: its value attribute, else its text, ASCII whitespace stripped and collapsed */
static char *optionValue(const SXNode *option)
{
	const char *value = SXElementAttribute(option, "value");
	char *text, *out;
	size_t k = 0;

	if (value)
		return strdup(value);
	text = SXNodeTextContent(option);
	if (text == NULL || (out = malloc(strlen(text) + 1)) == NULL) {
		free(text);
		return NULL;
	}
	for (const char *p = text; *p; p++) {
		if (strchr(" \t\n\f\r", *p)) {
			if (k > 0 && out[k - 1] != ' ')
				out[k++] = ' ';
		} else {
			out[k++] = *p;
		}
	}
	if (k > 0 && out[k - 1] == ' ')
		k--;
	out[k] = 0;
	free(text);
	return out;
}

/* a select's entries: its selected options, or the first one when a drop-down box has none selected (4.10.7) */
static void selectEntries(Query *q, const SXNode *select, const char *name)
{
	const SXNode *first = NULL;
	int any = 0, multiple = SXElementAttribute(select, "multiple") != NULL;
	const char *size = SXElementAttribute(select, "size");

	for (const SXNode *n = SXNodeFollowing(select, select); n; n = SXNodeFollowing(n, select)) {
		char *value;

		if (!SXElementIsHTML(n, "option"))
			continue;
		if (first == NULL && !disabled(n))
			first = n;
		if (SXElementAttribute(n, "selected") == NULL || disabled(n))
			continue;
		if ((value = optionValue(n)) != NULL)
			entry(q, name, value);
		free(value);
		any = 1;
		if (!multiple)
			break;
	}
	if (!any && first && !multiple && (size == NULL || atoi(size) <= 1)) {
		char *value = optionValue(first);

		if (value)
			entry(q, name, value);
		free(value);
	}
}

/* the entry list of form (4.10.21.4), submitter the button that submits it */
static void entries(Query *q, const SXNode *form, const SXNode *submitter)
{
	for (const SXNode *c = nextControl(form, NULL); c; c = nextControl(form, c)) {
		const char *name = SXElementAttribute(c, "name"), *type = SXElementIsHTML(c, "input") ? inputType(c) : NULL;
		char *text;

		if (disabled(c))
			continue;
		/* buttons only the one that submits; an image button its coordinates, the point not known: 0, 0 */
		if (SXElementIsHTML(c, "button") || (type && (!strcmp(type, "submit") || !strcmp(type, "reset")
							     || !strcmp(type, "button") || !strcmp(type, "image")))) {
			if (c != submitter)
				continue;
			if (type && !strcmp(type, "image")) {
				const char *prefix = name && name[0] ? name : NULL;
				char *x = malloc((prefix ? strlen(prefix) : 0) + 3), *y = malloc((prefix ? strlen(prefix) : 0) + 3);

				if (x && y) {
					sprintf(x, "%s%sx", prefix ? prefix : "", prefix ? "." : "");
					sprintf(y, "%s%sy", prefix ? prefix : "", prefix ? "." : "");
					entry(q, x, "0");
					entry(q, y, "0");
				}
				free(x);
				free(y);
				continue;
			}
		}
		if (name == NULL || name[0] == 0)
			continue;
		if (type && (!strcmp(type, "checkbox") || !strcmp(type, "radio"))) {
			const char *value = SXElementAttribute(c, "value");

			if (SXElementAttribute(c, "checked"))
				entry(q, name, value ? value : "on");
		} else if (type && !strcmp(type, "file")) {
			continue;	/* no file chosen: nothing sent by GET but its name (a file's own bytes need POST) */
		} else if (SXElementIsHTML(c, "select")) {
			selectEntries(q, c, name);
		} else if (SXElementIsHTML(c, "textarea")) {
			text = TextControlValue(c);
			entry(q, name, text ? text : "");
			free(text);
		} else {
			const char *value = SXElementAttribute(c, "value");

			entry(q, name, value ? value : "");
		}
	}
}

/* the form's encoding: the first label of its accept-charset, else the document's (4.10.21.7) */
static char *formEncoding(const SXNode *form)
{
	const char *labels = SXElementAttribute(form, "accept-charset");
	size_t start, n;

	if (labels) {
		start = strspn(labels, " \t\n\f\r");
		n = strcspn(labels + start, " \t\n\f\r");
		if (n > 0) {
			char *label = malloc(n + 1);

			if (label) {
				memcpy(label, labels + start, n);
				label[n] = 0;
			}
			return label;
		}
	}
	return strdup(SXDocumentEncoding(SXNodeOwnerDocument(form)));
}

char *FormSubmissionURL(const SXNode *form, const SXNode *submitter, const char *base, const char *documentURL)
{
	const char *action = submitter ? SXElementAttribute(submitter, "formaction") : NULL;
	const char *method = submitter ? SXElementAttribute(submitter, "formmethod") : NULL;
	Query q = { NULL, 0, 0, NULL };
	char *url, *out;
	size_t keep;
	const char *fragment;

	if (method == NULL)
		method = SXElementAttribute(form, "method");
	/* GET is the missing and the invalid value default (4.10.18.6) */
	if (method && (strcasecmp(method, "post") == 0 || strcasecmp(method, "dialog") == 0))
		return NULL;
	if (action == NULL)
		action = SXElementAttribute(form, "action");
	url = action && action[0] ? SXResolveURL(base, action) : (documentURL ? strdup(documentURL) : NULL);
	if (url == NULL)
		return NULL;
	if (strncasecmp(url, "http:", 5) != 0 && strncasecmp(url, "https:", 6) != 0 && strncasecmp(url, "file:", 5) != 0) {
		free(url);
		return NULL;
	}
	q.encoding = formEncoding(form);
	entries(&q, form, submitter);
	free((char *)q.encoding);
	/* the action's query replaced by the entries, its fragment kept */
	fragment = strchr(url, '#');
	keep = strcspn(url, "?#");
	out = malloc(keep + 1 + q.length + (fragment ? strlen(fragment) : 0) + 1);
	if (out) {
		memcpy(out, url, keep);
		out[keep] = '?';
		memcpy(out + keep + 1, q.text ? q.text : "", q.length);
		strcpy(out + keep + 1 + q.length, fragment ? fragment : "");
	}
	free(q.text);
	free(url);
	return out;
}

char *TextControlValue(const SXNode *element)
{
	const char *value;

	if (SXElementIsHTML(element, "textarea"))
		return SXNodeTextContent(element);
	value = SXElementAttribute(element, "value");
	return strdup(value ? value : "");
}

void SetTextControlValue(SXNode *element, const char *value)
{
	SXNode *child;

	if (!SXElementIsHTML(element, "textarea")) {
		SXSetAttribute(element, "value", value);
		return;
	}
	/* a textarea's text: its children replaced by one text node */
	while ((child = SXNodeFirstChild(element)) != NULL) {
		SXRemoveNode(child);
		SXFreeNode(child);
	}
	if (value[0])
		SXAppendChild(element, SXNewText(value, strlen(value)));
}
