/*
 * doclinks.c -- the links of a page: the box device
 *
 * The box device keeps the links a page gives through addLink, their
 * strings copied; nothing is drawn.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "documentP.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct WMDocumentLinks {
	WMDocumentLink *links;
	int count, capacity;
	int failed;
};

typedef struct {
	W_DocDevice device;
	WMDocumentLinks *links;
} BoxDevice;

static void boxAddLink(W_DocDevice *device, const W_DocLink *link)
{
	WMDocumentLinks *l = ((BoxDevice *)device)->links;
	WMDocumentLink copy;

	if (l->failed)
		return;
	copy.area.x0 = link->x0;
	copy.area.y0 = link->y0;
	copy.area.x1 = link->x1;
	copy.area.y1 = link->y1;
	copy.kind = link->uri ? WMDocumentLinkURI : WMDocumentLinkPage;
	copy.uri = NULL;
	copy.page = link->page;
	copy.x = link->x;
	copy.y = link->y;
	if (link->uri && (copy.uri = strdup(link->uri)) == NULL) {
		l->failed = 1;
		return;
	}
	if (l->count == l->capacity) {
		int capacity = l->capacity ? l->capacity * 2 : 16;
		WMDocumentLink *grown = realloc(l->links, sizeof(WMDocumentLink) * (size_t)capacity);

		if (grown == NULL) {
			free((char *)copy.uri);
			l->failed = 1;
			return;
		}
		l->links = grown;
		l->capacity = capacity;
	}
	l->links[l->count++] = copy;
}

static const W_DocDeviceOps boxOps = {
	.addLink = boxAddLink,
};

W_DocDevice *W_NewBoxDevice(void)
{
	BoxDevice *bd = calloc(1, sizeof(BoxDevice));

	if (bd == NULL)
		return NULL;
	bd->links = calloc(1, sizeof(WMDocumentLinks));
	if (bd->links == NULL) {
		free(bd);
		return NULL;
	}
	bd->device.ops = &boxOps;
	bd->device.pageToDevice = SX_IdentityMatrix;
	return &bd->device;
}

WMDocumentLinks *W_FinishBoxDevice(W_DocDevice *device, WMDocumentStatus *status)
{
	BoxDevice *bd = (BoxDevice *)device;
	WMDocumentLinks *links = bd->links;

	free(bd);
	if (links->failed) {
		WMFreeDocumentLinks(links);
		links = NULL;
	}
	if (status)
		*status = links ? WMDocumentOK : WMDocumentErrorNoMemory;
	return links;
}

WMDocumentLinks *WMGetDocumentPageLinks(WMDocument *doc, int page, WMDocumentStatus *status)
{
	W_DocDevice *device = W_NewBoxDevice();
	WMDocumentStatus result;
	WMDocumentLinks *links;

	if (device == NULL) {
		if (status)
			*status = WMDocumentErrorNoMemory;
		return NULL;
	}
	result = W_DocRenderPageTo(doc, page, device);
	links = W_FinishBoxDevice(device, status);
	if (result != WMDocumentOK) {
		WMFreeDocumentLinks(links);
		links = NULL;
		if (status)
			*status = result;
	}
	return links;
}

void WMFreeDocumentLinks(WMDocumentLinks *links)
{
	if (links == NULL)
		return;
	for (int i = 0; i < links->count; i++)
		free((char *)links->links[i].uri);
	free(links->links);
	free(links);
}

int WMDocumentLinkCount(WMDocumentLinks *links)
{
	return links->count;
}

const WMDocumentLink *WMDocumentLinkAt(WMDocumentLinks *links, int index)
{
	return index >= 0 && index < links->count ? &links->links[index] : NULL;
}

const WMDocumentLink *WMDocumentLinkAtPoint(WMDocumentLinks *links, double x, double y)
{
	for (int i = links->count - 1; i >= 0; i--) {
		const WMDocumentRect *a = &links->links[i].area;

		if (x >= fmin(a->x0, a->x1) && x <= fmax(a->x0, a->x1) && y >= fmin(a->y0, a->y1) && y <= fmax(a->y0, a->y1))
			return &links->links[i];
	}
	return NULL;
}
