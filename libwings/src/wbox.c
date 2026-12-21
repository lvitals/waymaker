/*
 * wbox.c -- WMBox: lays out subviews in a row or a column
 *
 * Each subview has a minimum and maximum size, a trailing space and the
 * expand flag. Space left after the minimum sizes goes to the expanding
 * subviews (respecting their maximum); subviews added "at end" are packed
 * from the far side.
 *
 * A subview added with WMBoxNaturalSize (WMAddBoxWidget) is measured each
 * time the box lays out: the size its widget needs for what it shows
 * (WMGetWidgetPreferredSize), so a longer text, another language or a
 * larger font never cuts it. Across the box such a subview takes that
 * size unless it fills: centered in a row, at the start of a column. The box has a size it needs too: the
 * sum of its subviews, so boxes nest and a window knows its minimum
 * (WMSetWindowLayout, layout.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static int heightForWidth(WMWidget *w, int width);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, heightForWidth };

#define DEFAULT_SIZE 40	/* until it is laid out */

typedef struct {
	WMView *view;
	int minSize;	/* WMBoxNaturalSize: measured */
	int maxSize;	/* 0: unlimited */
	int space;
	unsigned int expand:1;
	unsigned int fill:1;
	unsigned int end:1;
	unsigned int spacer:1;	/* WMAddBoxSpace: an empty gap */
	WMSize given;	/* a widget that does not measure itself: its size when added */
} SubviewItem;

typedef struct W_Box {
	W_Class widgetClass;
	W_View *view;
	WMArray *subviews;
	short borderWidth;
	short spacing;	/* between two subviews */
	unsigned int horizontal:1;
	unsigned int homogeneous:1;	/* WMSetBoxHomogeneous: every subview as large as the largest */
	WMArray *formLabels;	/* WMAddFormRow: the labels of its rows, as wide as the widest (retained views) */
} Box;

/*
 * What a subview needs: its widget measured; one that cannot measure
 * itself (a frame, a drawing area) keeps the size it had when added, never
 * the one the box gave it (else a window made larger could not shrink back).
 */
static WMSize itemPreferred(SubviewItem *s)
{
	WMSize none = { 0, 0 };

	if (s->spacer)
		return none;
	if (s->view->self && W_WidgetMeasures(s->view->self))
		return WMGetWidgetPreferredSize(s->view->self);
	return s->given;
}

/*
 * A widget added at its own size (WMAddBoxWidget: shown with the box) and
 * hidden since takes no room; the gaps, and what WMAddBoxSubview placed as
 * WINGs did, always do.
 */
static Bool itemShown(SubviewItem *s)
{
	return s->spacer || s->minSize != WMBoxNaturalSize || s->view->flags.mapped;
}

static int itemAlong(Box *box, SubviewItem *s)
{
	WMSize p;

	if (s->minSize != WMBoxNaturalSize)
		return s->minSize;
	p = itemPreferred(s);
	return (int)(box->horizontal ? p.width : p.height);
}

/*
 * The sizes along the box, the spacing counted in the trailing spaces. In
 * a column of width `across` (> 0), a text that wraps across it is as tall
 * as it needs at that width: wider, fewer lines.
 */
static int *measure(Box *box, int count, int across, int *totalFixed, int *expandCount)
{
	int *sizes = wmalloc(sizeof(int) * (size_t)count), i, visible = 0, largest = 0;

	*totalFixed = 0;
	*expandCount = 0;
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);
		int h;

		if (!itemShown(s)) {
			sizes[i] = 0;
			continue;
		}
		sizes[i] = itemAlong(box, s);
		if (!box->horizontal && across > 0 && s->fill && s->minSize == WMBoxNaturalSize && s->view->self &&
		    W_WidgetMeasures(s->view->self) && (h = W_PreferredHeightForWidth(s->view->self, across)) >= 0)
			sizes[i] = h;
		largest = WMAX(largest, sizes[i]);
	}
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);

		if (!itemShown(s))
			continue;
		if (box->homogeneous)
			sizes[i] = largest;
		*totalFixed += sizes[i] + s->space;
		if (s->expand)
			(*expandCount)++;
		visible++;
	}
	if (visible > 1)
		*totalFixed += box->spacing * (visible - 1);
	return sizes;
}

static void placeItem(Box *box, SubviewItem *s, int pos, int size, int w, int h)
{
	unsigned cross = (unsigned)WMAX(1, box->horizontal ? h : w);
	unsigned along = (unsigned)WMAX(1, size);
	int crossPos = box->borderWidth;

	if (!s->fill && s->minSize == WMBoxNaturalSize) {
		/* its own size across, centered: in a row, as tall as its text wraps at the width it gets */
		WMSize p = itemPreferred(s);
		unsigned want = box->horizontal ? p.height : p.width;
		int hw;

		if (box->horizontal && s->view->self && W_WidgetMeasures(s->view->self) &&
		    (hw = W_PreferredHeightForWidth(s->view->self, (int)along)) > 0)
			want = (unsigned)hw;

		if (want > 0 && want < cross) {
			if (box->horizontal)
				crossPos += (int)(cross - want) / 2;	/* a row: centered up and down */
			cross = want;	/* a column: at the start of the line (the left) */
		}
	} else if (!s->fill) {
		cross = box->horizontal ? s->view->size.height : s->view->size.width;
	}
	if (box->horizontal) {
		W_MoveView(s->view, pos, crossPos);
		W_ResizeView(s->view, along, cross);
	} else {
		W_MoveView(s->view, crossPos, pos);
		W_ResizeView(s->view, cross, along);
	}
}

/* a homogeneous box: the room, past the spaces between them, shared alike by what shows */
static int *shareAlike(Box *box, int *sizes, int count, int total, int totalFixed)
{
	int i, shown = 0, gaps = totalFixed, each, rest;

	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);

		if (itemShown(s)) {
			gaps -= sizes[i];
			shown++;
		}
	}
	if (shown == 0)
		return sizes;
	each = (total - gaps) / shown;
	rest = (total - gaps) % shown;
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);

		if (itemShown(s))
			sizes[i] = WMAX(1, each + (rest-- > 0 ? 1 : 0));
	}
	return sizes;
}

/* the sizes along the box for `total` (the room inside it): measured, the rest to the ones that expand */
static int *distribute(Box *box, int count, int total, int across)
{
	int i, expandCount, totalFixed, extra;
	int *sizes = measure(box, count, across, &totalFixed, &expandCount);

	if (box->homogeneous)
		return shareAlike(box, sizes, count, total, totalFixed);
	extra = total - totalFixed;
	/* hand out the extra space; capped items give back what they cannot use */
	while (extra > 0 && expandCount > 0) {
		int share = extra / expandCount, rest = extra % expandCount, gave = 0, capped = 0;

		for (i = 0; i < count; i++) {
			SubviewItem *s = WMGetFromArray(box->subviews, i);
			int want;

			if (!s->expand || !itemShown(s) || (s->maxSize > 0 && sizes[i] >= s->maxSize))
				continue;
			want = share + (rest-- > 0 ? 1 : 0);
			if (s->maxSize > 0 && sizes[i] + want > s->maxSize) {
				want = s->maxSize - sizes[i];
				capped = 1;
			}
			sizes[i] += want;
			gave += want;
		}
		extra -= gave;
		if (!capped || gave == 0)
			break;
		expandCount = 0;
		for (i = 0; i < count; i++) {
			SubviewItem *s = WMGetFromArray(box->subviews, i);

			if (s->expand && itemShown(s) && (s->maxSize == 0 || sizes[i] < s->maxSize))
				expandCount++;
		}
	}
	/*
	 * Less room than they would like: the ones that expand give it back,
	 * each in proportion to its size (a text that wraps at a comfortable
	 * measure wraps sooner), never past the box.
	 */
	if (extra < 0) {
		int flexible = 0;

		for (i = 0; i < count; i++) {
			SubviewItem *s = WMGetFromArray(box->subviews, i);

			if (s->expand && itemShown(s))
				flexible += sizes[i];
		}
		if (flexible > 0) {
			int deficit = WMIN(-extra, flexible - 1), taken = 0, last = -1;

			for (i = 0; i < count; i++) {
				SubviewItem *s = WMGetFromArray(box->subviews, i);
				int cut;

				if (!s->expand || !itemShown(s) || sizes[i] <= 0)
					continue;
				cut = (int)((long)deficit * sizes[i] / flexible);
				sizes[i] -= cut;
				taken += cut;
				last = i;
			}
			if (last >= 0)
				sizes[last] = WMAX(1, sizes[last] - (deficit - taken));
		}
	}
	return sizes;
}

/* the labels of the form rows as wide as the widest of them, measured again (their texts, their font) */
static void alignFormLabels(Box *box)
{
	W_View *v;
	WMArrayIterator iter;
	unsigned widest = 0;

	if (box->formLabels == NULL)
		return;
	WM_ITERATE_ARRAY(box->formLabels, v, iter) {
		if (v->flags.dead)
			continue;
		v->preferred.width = 0;
		widest = WMAX(widest, WMGetWidgetPreferredSize(v->self).width);
	}
	WM_ITERATE_ARRAY(box->formLabels, v, iter)
		v->preferred.width = widest;
}

static void rearrange(Box *box)
{
	int count = WMGetArrayItemCount(box->subviews), i;
	int total, pos, w, h;
	int *sizes;

	if (count == 0)
		return;
	alignFormLabels(box);
	w = (int)box->view->size.width - 2 * box->borderWidth;
	h = (int)box->view->size.height - 2 * box->borderWidth;
	total = box->horizontal ? w : h;
	sizes = distribute(box, count, total, box->horizontal ? 0 : w);

	pos = box->borderWidth;
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);

		if (s->end || !itemShown(s))
			continue;
		placeItem(box, s, pos, sizes[i], w, h);
		pos += sizes[i] + s->space + box->spacing;
	}
	/* items packed at the end, in the order they were added */
	pos = box->borderWidth + total;
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);

		if (!s->end || !itemShown(s))
			continue;
		pos -= sizes[i];
		placeItem(box, s, pos, sizes[i], w, h);
		pos -= s->space + box->spacing;
	}
	wfree(sizes);
}

/*
 * The boxes under a view, however deep (a frame holding a box). One hidden
 * is laid out when it shows (W_MapView): nothing of it is seen until then.
 */
void W_RelayoutBoxesIn(W_View *view)
{
	W_View *child;
	WMArrayIterator iter;

	WM_ITERATE_ARRAY(view->children, child, iter) {
		if (child->flags.topLevel)
			continue;
		if (!child->flags.mapped) {
			child->flags.layoutPending = 1;
			continue;
		}
		if (child->self && W_CLASS(child->self) == WC_Box) {
			W_RelayoutBox(child->self);
		} else {
			child->flags.layoutPending = 0;
			W_RelayoutBoxesIn(child);
		}
	}
}

/* the box and the boxes in it laid out again, even when their sizes stay */
void W_RelayoutBox(WMWidget *w)
{
	Box *box = (Box *)w;

	box->view->flags.layoutPending = 0;
	rearrange(box);
	W_RelayoutBoxesIn(box->view);
}

static WMSize preferredSize(WMWidget *w)
{
	Box *box = (Box *)w;
	int count = WMGetArrayItemCount(box->subviews), i, along = 0, cross = 0, shown = 0, largest = 0;
	WMSize size;

	alignFormLabels(box);
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);
		WMSize p;
		int c;

		if (!itemShown(s))
			continue;
		p = itemPreferred(s);
		c = (int)(box->horizontal ? p.height : p.width);
		shown++;
		along += itemAlong(box, s) + s->space;
		largest = WMAX(largest, itemAlong(box, s));
		if (s->minSize != WMBoxNaturalSize && !s->spacer)
			/* a size given: kept across when it does not fill, else it takes what there is */
			c = s->fill ? 0 : (int)(box->horizontal ? s->view->size.height : s->view->size.width);
		cross = WMAX(cross, c);
	}
	if (box->homogeneous) {
		/* each as large as the largest: the spaces after them kept */
		for (along = 0, i = 0; i < count; i++) {
			SubviewItem *s = WMGetFromArray(box->subviews, i);

			if (itemShown(s))
				along += largest + s->space;
		}
	}
	if (shown > 1)
		along += box->spacing * (shown - 1);
	along += 2 * box->borderWidth;
	cross += 2 * box->borderWidth;
	size.width = (unsigned)WMAX(1, box->horizontal ? along : cross);
	size.height = (unsigned)WMAX(1, box->horizontal ? cross : along);
	return size;
}

/*
 * How tall the box is at this width, its texts wrapped there: a column adds
 * up its rows at that width; a row gives each its width as it would lay
 * them out, and is as tall as the tallest of them at its width.
 */
static int heightForWidth(WMWidget *w, int width)
{
	Box *box = (Box *)w;
	int count = WMGetArrayItemCount(box->subviews), inner = width - 2 * box->borderWidth, i, h = 0, t, f;
	int *sizes;

	if (count == 0)
		return 2 * box->borderWidth;
	alignFormLabels(box);
	if (inner < 1)
		inner = 1;
	if (!box->horizontal) {
		sizes = measure(box, count, inner, &t, &f);
		wfree(sizes);
		return t + 2 * box->borderWidth;
	}
	sizes = distribute(box, count, inner, 0);
	for (i = 0; i < count; i++) {
		SubviewItem *s = WMGetFromArray(box->subviews, i);
		int ih, r;

		if (s->spacer || !itemShown(s))
			continue;
		if (s->minSize != WMBoxNaturalSize)
			ih = s->fill ? 0 : (int)s->view->size.height;
		else if (s->view->self && W_WidgetMeasures(s->view->self) &&
			 (r = W_PreferredHeightForWidth(s->view->self, sizes[i])) >= 0)
			ih = r;
		else
			ih = (int)itemPreferred(s).height;
		h = WMAX(h, ih);
	}
	wfree(sizes);
	return h + 2 * box->borderWidth;
}

static void didResize(W_ViewDelegate *self, WMView *view)
{
	(void)self;
	rearrange(view->self);
}

static W_ViewDelegate boxDelegate = { NULL, NULL, didResize, NULL, NULL };

static void handleEvents(WMEvent *event, void *data)
{
	Box *box = data;

	if (event->type == DestroyNotify) {
		WMFreeArray(box->subviews);
		WMFreeArray(box->formLabels);
		wfree(box);
	}
}

WMBox *WMCreateBox(WMWidget *parent)
{
	Box *box = wmalloc(sizeof(Box));

	box->widgetClass = WC_Box;
	box->view = W_CreateView(W_VIEW(parent));
	box->view->self = box;
	box->view->measure = &measureProcs;
	box->view->delegate = &boxDelegate;
	box->subviews = WMCreateArrayWithDestructor(4, wfree);
	WMCreateEventHandler(box->view, StructureNotifyMask, handleEvents, box);
	W_ResizeView(box->view, DEFAULT_SIZE, DEFAULT_SIZE);
	return box;
}

WMBox *WMCreateRowBox(WMWidget *parent)
{
	WMBox *box = WMCreateBox(parent);

	box->horizontal = 1;
	box->spacing = WMDefaultSpacing;
	return box;
}

WMBox *WMCreateColumnBox(WMWidget *parent)
{
	WMBox *box = WMCreateBox(parent);

	box->spacing = WMDefaultSpacing;
	return box;
}

static void addSubview(Box *box, WMView *view, Bool expand, Bool fill, int minSize,
		       int maxSize, int space, Bool end)
{
	SubviewItem *s = wmalloc(sizeof(SubviewItem));

	s->view = view;
	s->minSize = minSize;
	s->maxSize = maxSize;
	s->space = space;
	s->expand = expand ? 1 : 0;
	s->fill = fill ? 1 : 0;
	s->end = end ? 1 : 0;
	s->given = view->size;
	WMAddToArray(box->subviews, s);
	rearrange(box);
}

void WMAddBoxSubview(WMBox *bPtr, WMView *view, Bool expand, Bool fill, int minSize,
		     int maxSize, int space)
{
	addSubview(bPtr, view, expand, fill, minSize, maxSize, space, False);
}

void WMAddBoxSubviewAtEnd(WMBox *bPtr, WMView *view, Bool expand, Bool fill, int minSize,
			  int maxSize, int space)
{
	addSubview(bPtr, view, expand, fill, minSize, maxSize, space, True);
}

/*
 * The widget becomes the box's (made in another box or in the window, it
 * moves into this one, where its place is counted) and shows with it: a
 * window of boxes needs no WMMapSubwidgets for each of them.
 */
static void adopt(Box *box, WMWidget *widget)
{
	W_View *view = W_VIEW(widget);

	if (view->parent != box->view)
		W_ReparentView(view, box->view, 0, 0);
	W_MapView(view);
}

void WMAddBoxWidget(WMBox *bPtr, WMWidget *widget, Bool expand, Bool fill)
{
	adopt(bPtr, widget);
	addSubview(bPtr, W_VIEW(widget), expand, fill, WMBoxNaturalSize, 0, 0, False);
}

void WMAddBoxWidgetAtEnd(WMBox *bPtr, WMWidget *widget, Bool expand, Bool fill)
{
	adopt(bPtr, widget);
	addSubview(bPtr, W_VIEW(widget), expand, fill, WMBoxNaturalSize, 0, 0, True);
}

void WMAddBoxSpace(WMBox *bPtr, int size, Bool expand)
{
	W_View *gap = W_CreateView(bPtr->view);
	SubviewItem *s;

	gap->flags.transparent = 1;
	addSubview(bPtr, gap, expand, True, WMAX(0, size), 0, 0, False);
	s = WMGetFromArray(bPtr->subviews, WMGetArrayItemCount(bPtr->subviews) - 1);
	s->spacer = 1;
}

static int matchView(const void *item, const void *view)
{
	return ((const SubviewItem *)item)->view == view;
}

void WMRemoveBoxSubview(WMBox *bPtr, WMView *view)
{
	WMRemoveFromArrayMatching(bPtr->subviews, matchView, view);
	rearrange(bPtr);
}

/* a subview already in the box: whether it takes the room left, and its size along the box
 * (WMBoxNaturalSize: measured), laid out again; a divider dragged between two panes */
void WMSetBoxSubviewSize(WMBox *bPtr, WMView *view, Bool expand, int size)
{
	int i = WMFindInArray(bPtr->subviews, matchView, view);
	SubviewItem *s;

	if (i == WM_NOTFOUND)
		return;
	s = WMGetFromArray(bPtr->subviews, i);
	s->expand = expand ? 1 : 0;
	s->minSize = size;
	rearrange(bPtr);
}

void WMSetBoxBorderWidth(WMBox *box, unsigned width)
{
	box->borderWidth = (short)width;
	rearrange(box);
}

void WMSetBoxSpacing(WMBox *box, unsigned spacing)
{
	box->spacing = (short)spacing;
	rearrange(box);
}

void WMSetBoxHorizontal(WMBox *box, Bool flag)
{
	box->horizontal = flag ? 1 : 0;
	rearrange(box);
}

void WMSetBoxHomogeneous(WMBox *box, Bool flag)
{
	box->homogeneous = flag ? 1 : 0;
	rearrange(box);
}

/* --- the parts most windows are made of ---------------------------------- */

WMBox *WMAddBoxRow(WMBox *column, Bool expand)
{
	WMBox *row = WMCreateRowBox(column);

	WMAddBoxWidget(column, row, expand, True);
	return row;
}

WMBox *WMAddBoxColumn(WMBox *row, Bool expand)
{
	WMBox *column = WMCreateColumnBox(row);

	WMAddBoxWidget(row, column, expand, True);
	return column;
}

WMBox *WMAddBoxFrame(WMBox *box, const char *title, Bool expand)
{
	WMFrame *frame = WMCreateFrame(box);
	WMBox *column = WMCreateColumnBox(frame);
	/* the title cuts the top of the relief: the rows start under it */
	int top = title && *title ? (int)WMFontHeight(box->view->screen->normalFont) + WMSmallSpacing : WMPanelMargin;

	WMSetFrameTitle(frame, title);
	WMSetViewExpandsToParent(WMWidgetView(column), top, WMPanelMargin, WMPanelMargin, WMPanelMargin);
	WMMapWidget(column);
	WMAddBoxWidget(box, frame, expand, True);
	return column;
}

static void releaseView(void *view)
{
	W_ReleaseView(view);
}

WMBox *WMAddFormRow(WMBox *column, const char *label, WMWidget *widget, Bool expand)
{
	WMBox *row = WMCreateRowBox(column);
	WMLabel *l = WMCreateLabelWithText(row, label);

	WMSetLabelTextAlignment(l, WARight);
	WMAddBoxWidget(row, l, False, False);
	WMAddBoxWidget(row, widget, expand, expand);
	if (column->formLabels == NULL)
		column->formLabels = WMCreateArrayWithDestructor(4, releaseView);
	WMAddToArray(column->formLabels, W_RetainView(W_VIEW(l)));
	WMAddBoxWidget(column, row, False, True);
	return row;
}

WMBox *WMAddBoxGrid(WMBox *box, WMWidget **widgets, int count, int columns, Bool expand)
{
	WMBox *grid = WMCreateColumnBox(box);
	int i, j;

	WMSetBoxSpacing(grid, WMSmallSpacing);
	WMSetBoxHomogeneous(grid, True);
	for (i = 0; columns > 0 && i < count; i += columns) {
		WMBox *row = WMCreateRowBox(grid);

		WMSetBoxSpacing(row, WMSmallSpacing);
		WMSetBoxHomogeneous(row, True);
		for (j = 0; j < columns; j++) {
			if (i + j < count)
				WMAddBoxWidget(row, widgets[i + j], True, True);
			else
				WMAddBoxSpace(row, 0, True);	/* the last row: its cells under the others */
		}
		WMAddBoxWidget(grid, row, True, True);
	}
	WMAddBoxWidget(box, grid, expand, True);
	return grid;
}
