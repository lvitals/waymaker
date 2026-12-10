/*
 * linkdevice.c -- the links of a page: the link device (Sextant/SXText.h)
 *
 * The link device keeps the links a page gives through addLink, their
 * strings copied; nothing is drawn.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/SXText.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct SXLinks {
	SXLink *links;
	int count, capacity;
	int failed;
};

typedef struct {
	SXDevice device;
	SXLinks *links;
} LinkDevice;

static void linkAddLink(SXDevice *device, const SXLink *link)
{
	SXLinks *l = ((LinkDevice *)device)->links;
	SXLink copy = *link;

	if (l->failed)
		return;
	if (link->uri && (copy.uri = strdup(link->uri)) == NULL) {
		l->failed = 1;
		return;
	}
	if (l->count == l->capacity) {
		int capacity = l->capacity ? l->capacity * 2 : 16;
		SXLink *grown = realloc(l->links, sizeof(SXLink) * (size_t)capacity);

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

static const SXDeviceOps linkOps = {
	.addLink = linkAddLink,
};

SXDevice *SXNewLinkDevice(void)
{
	LinkDevice *ld = calloc(1, sizeof(LinkDevice));

	if (ld == NULL)
		return NULL;
	ld->links = calloc(1, sizeof(SXLinks));
	if (ld->links == NULL) {
		free(ld);
		return NULL;
	}
	ld->device.ops = &linkOps;
	ld->device.pageToDevice = SXIdentityMatrix;
	return &ld->device;
}

SXLinks *SXFinishLinkDevice(SXDevice *device)
{
	LinkDevice *ld = (LinkDevice *)device;
	SXLinks *links = ld->links;

	free(ld);
	if (links->failed) {
		SXFreeLinks(links);
		links = NULL;
	}
	return links;
}

void SXFreeLinks(SXLinks *links)
{
	if (links == NULL)
		return;
	for (int i = 0; i < links->count; i++)
		free((char *)links->links[i].uri);
	free(links->links);
	free(links);
}

int SXLinkCount(const SXLinks *links)
{
	return links->count;
}

const SXLink *SXLinkAt(const SXLinks *links, int index)
{
	return index >= 0 && index < links->count ? &links->links[index] : NULL;
}

const SXLink *SXLinkAtPoint(const SXLinks *links, double x, double y)
{
	for (int i = links->count - 1; i >= 0; i--) {
		const SXLink *a = &links->links[i];

		if (x >= fmin(a->x0, a->x1) && x <= fmax(a->x0, a->x1) && y >= fmin(a->y0, a->y1) &&
		    y <= fmax(a->y0, a->y1))
			return a;
	}
	return NULL;
}
