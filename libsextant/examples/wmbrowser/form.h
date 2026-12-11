/*
 * form.h -- what wmbrowser does with a page's forms (form.c): the
 * controls typed into, and where a form leads when submitted
 *
 * HTML Standard, 4.10.21 (form submission): the entry list of a form's
 * controls, encoded as application/x-www-form-urlencoded in the form's
 * encoding, the query of the URL a GET form leads to. A form whose
 * method is post or dialog is not submitted yet (that needs a request
 * body); nor one whose action is not an http:, https: or file: URL.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMBROWSER_FORM_H
#define WMBROWSER_FORM_H

#include <Sextant/SXDOM.h>

/* whether an element takes typed text: an input showing a line of text (4.10.5), or a textarea */
int IsTextControl(const SXNode *element);

/* whether an element submits its form when activated: a submit button (4.10.6, 4.10.18.6) not disabled */
int IsSubmitButton(const SXNode *element);

/* the form an element belongs to (4.10.17.3, its form owner): its form attribute's, else its nearest form; NULL */
SXNode *FormOwner(const SXNode *element);

/*
 * The button Enter in a field of form activates (4.10.21.2, implicit
 * submission): its default button, NULL when it has none. *submits
 * whether the form is submitted at all: without a default button, only
 * when it holds a single field that blocks implicit submission.
 */
const SXNode *FormDefaultButton(const SXNode *form, int *submits);

/*
 * The URL form leads to, submitted by submitter (a submit button; NULL:
 * by the form itself), base the URL its action resolves against (the
 * document's base URL), documentURL the page's: a new string (free).
 * NULL when the form is not submitted by GET to an http:, https: or
 * file: URL.
 */
char *FormSubmissionURL(const SXNode *form, const SXNode *submitter, const char *base, const char *documentURL);

/* the value a text control shows: its value attribute, or a textarea's text; a new string (free) */
char *TextControlValue(const SXNode *element);

/* a text control's value set to value: an input's value attribute, a textarea's text */
void SetTextControlValue(SXNode *element, const char *value);

#endif
