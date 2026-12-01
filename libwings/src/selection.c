/*
 * selection.c -- primary selection and clipboard
 *
 * A view owns a selection with WMCreateSelectionHandler(). Requests from
 * the same application are answered directly; other clients go through
 * the backend (wl_data_device and primary selection in Wayland).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

typedef struct {
	WMView *view;
	WMSelectionType selection;
	char *mimeType;
	WMSelectionCallback *callback;
	void *cdata;
} SelectionRequest;

static const char *textTypes[] = {
	"text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "STRING", "TEXT", NULL
};

static WMArray *offeredTypes(void)
{
	WMArray *types = WMCreateArray(6);
	int i;

	for (i = 0; textTypes[i]; i++)
		WMAddToArray(types, (void *)textTypes[i]);
	return types;
}

static Bool isTextType(const char *mime)
{
	int i;

	for (i = 0; textTypes[i]; i++)
		if (strcmp(mime, textTypes[i]) == 0)
			return True;
	return strncmp(mime, "text/plain", 10) == 0;
}

static Bool ownSelection(WMView *view, WMSelectionType selection, WMSelectionProcs *procs, void *cdata,
			 const char *const *mimeTypes);

Bool WMCreateSelectionHandler(WMView *view, WMSelectionType selection,
			      WMSelectionProcs *procs, void *cdata)
{
	return ownSelection(view, selection, procs, cdata, NULL);
}

/* the same with the MIME types offered given (an image: "image/png"), NULL ended */
Bool WMCreateSelectionHandlerWithTypes(WMView *view, WMSelectionType selection, WMSelectionProcs *procs,
				       void *cdata, const char *const *mimeTypes)
{
	return ownSelection(view, selection, procs, cdata, mimeTypes);
}

static Bool ownSelection(WMView *view, WMSelectionType selection, WMSelectionProcs *procs, void *cdata,
			 const char *const *mimeTypes)
{
	WMScreen *scr = view->screen;
	W_SelectionOwner *owner = &scr->selection[selection];
	W_SelectionOwner old = *owner;

	owner->view = view;
	owner->procs = *procs;
	owner->cdata = cdata;
	owner->fixedText = NULL;

	if (old.view && (old.view != view || old.cdata != cdata) && old.procs.selectionLost)
		old.procs.selectionLost(old.view, selection, old.cdata);
	wfree(old.fixedText);

	if (scr->backend->ops->setSelection) {
		WMArray *types;
		int i;

		if (mimeTypes) {
			types = WMCreateArray(4);
			for (i = 0; mimeTypes[i]; i++)
				WMAddToArray(types, (void *)mimeTypes[i]);
		} else {
			types = offeredTypes();
		}

		scr->backend->ops->setSelection(scr->backend, selection, types);
		WMFreeArray(types);
	}
	return True;
}

void WMDeleteSelectionHandler(WMView *view, WMSelectionType selection)
{
	WMScreen *scr = view->screen;
	W_SelectionOwner *owner = &scr->selection[selection];

	if (owner->view != view)
		return;
	wfree(owner->fixedText);
	memset(owner, 0, sizeof(*owner));
	if (scr->backend->ops->clearSelection)
		scr->backend->ops->clearSelection(scr->backend, selection);
}

static WMData *convertFixedText(WMView *view, WMSelectionType selection, const char *mime,
				void *cdata)
{
	W_SelectionOwner *owner = &view->screen->selection[selection];

	(void)cdata;
	if (!isTextType(mime) || owner->fixedText == NULL)
		return NULL;
	return WMCreateDataWithBytes(owner->fixedText, (unsigned)strlen(owner->fixedText));
}

void WMSetSelectionText(WMView *view, WMSelectionType selection, const char *text)
{
	WMSelectionProcs procs;
	W_SelectionOwner *owner;

	memset(&procs, 0, sizeof(procs));
	procs.convertSelection = convertFixedText;
	WMCreateSelectionHandler(view, selection, &procs, NULL);
	owner = &view->screen->selection[selection];
	owner->fixedText = wstrdup(text ? text : "");
}

WMData *W_ConvertSelection(WMScreen *scr, WMSelectionType selection, const char *mimeType)
{
	W_SelectionOwner *owner = &scr->selection[selection];
	WMData *data;

	if (owner->view == NULL || owner->procs.convertSelection == NULL)
		return NULL;
	data = owner->procs.convertSelection(owner->view, selection, mimeType, owner->cdata);
	if (owner->procs.selectionDone)
		owner->procs.selectionDone(owner->view, selection, mimeType, owner->cdata);
	return data;
}

void W_LoseSelection(WMScreen *scr, WMSelectionType selection)
{
	W_SelectionOwner *owner = &scr->selection[selection];
	W_SelectionOwner old = *owner;

	if (old.view == NULL)
		return;
	memset(owner, 0, sizeof(*owner));
	if (old.procs.selectionLost)
		old.procs.selectionLost(old.view, selection, old.cdata);
	wfree(old.fixedText);
}

void W_DeliverSelectionData(void *request, WMData *data)
{
	SelectionRequest *req = request;

	if (req->view && !req->view->flags.dead)
		req->callback(req->view, req->selection, req->mimeType, data, req->cdata);
	W_ReleaseView(req->view);
	wfree(req->mimeType);
	wfree(req);
}

Bool WMRequestSelection(WMView *view, WMSelectionType selection, const char *mimeType,
			WMSelectionCallback *callback, void *cdata)
{
	WMScreen *scr = view->screen;
	W_SelectionOwner *owner = &scr->selection[selection];
	SelectionRequest *req;

	if (owner->view) {
		/* our own selection: no round trip */
		WMData *data = W_ConvertSelection(scr, selection, mimeType);

		callback(view, selection, mimeType, data, cdata);
		if (data)
			WMReleaseData(data);
		return True;
	}
	if (scr->backend->ops->requestSelection == NULL) {
		callback(view, selection, mimeType, NULL, cdata);
		return False;
	}
	req = wmalloc(sizeof(SelectionRequest));
	req->view = W_RetainView(view);
	req->selection = selection;
	req->mimeType = wstrdup(mimeType);
	req->callback = callback;
	req->cdata = cdata;
	return scr->backend->ops->requestSelection(scr->backend, selection, mimeType, req);
}

/* the view of the program that owns the selection, NULL when another program (or none) does */
WMView *WMGetSelectionOwnerView(WMScreen *scr, WMSelectionType selection)
{
	return scr->selection[selection].view;
}

void W_SelectionViewDestroyed(W_View *view)
{
	int i;

	for (i = 0; i < 2; i++)
		if (view->screen->selection[i].view == view)
			WMDeleteSelectionHandler(view, (WMSelectionType)i);
}
