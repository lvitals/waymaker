/*
 * wbox.c -- WMBox: lays out its widgets in a row or a column
 *
 * What a widget takes in the box is kept by the widget (W_LayoutParams,
 * WMSetLayoutExpand...): the box reads them along itself (the width in a
 * row, the height in a column) and across. Along the box each widget has a
 * size before the room is shared, measured or given, a most it grows to
 * and the room after it; what is left goes to the ones that expand
 * (respecting their most); widgets added "at end" are packed from the far
 * side.
 *
 * A grid box hands its widgets to the grid manager (layoutgrid.c).
 *
 * A widget whose size along is not given (WMAddBoxWidget) is measured each
 * time the box lays out: the size it needs for what it shows
 * (WMGetWidgetPreferredSize), so a longer text, another language or a
 * larger font never cuts it. Across the box it takes that size unless it
 * fills: centered in a row, at the start of a column, unless its alignment
 * says otherwise. The box has a size it needs too: the sum of its widgets,
 * so boxes nest and a window knows its minimum (WMSetWindowLayout,
 * layout.c).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

static WMSize preferredSize(WMWidget *w);
static int heightForWidth(WMWidget *w, int width);
static const WMMeasureProcs measureProcs = { NULL, preferredSize, heightForWidth };

#define DEFAULT_SIZE 40	/* until it is laid out */

typedef struct W_Box {
	W_Class widgetClass;
	W_View *view;
	WMArray *subviews;	/* the views it lays out, in order (retained) */
	short borderWidth;
	short spacing;	/* between two subviews */
	unsigned int horizontal:1;
	unsigned int homogeneous:1;	/* WMSetBoxHomogeneous: every subview as large as the largest */
	int columns;	/* a grid box (WMCreateGridBox): its columns, laid out by layoutgrid.c; 0 a row or a column */
	WMArray *formLabels;	/* WMAddFormRow: the labels of its rows, as wide as the widest (retained views) */
} Box;

/* the axis along the box and the one across it, as indexes of W_LayoutParams */
#define ALONG(box) ((box)->horizontal ? 0 : 1)
#define ACROSS(box) ((box)->horizontal ? 1 : 0)

static void releaseView(void *view)
{
	W_ReleaseView(view);
}

static Bool sizedOn(W_View *v, int axis)
{
	return (v->layout.sized & (1u << axis)) != 0;
}

static Bool expandsAlong(Box *box, W_View *v)
{
	return (v->layout.expand & (1u << ALONG(box))) != 0;
}

static Bool fillsAcross(Box *box, W_View *v)
{
	return v->layout.align[ACROSS(box)] == WMLayoutAlignFill;
}

/* measured along the box each time, not given a size there */
static Bool measuredAlong(Box *box, W_View *v)
{
	return !sizedOn(v, ALONG(box));
}

static int maxAlong(Box *box, W_View *v)
{
	return v->layout.maxSize[ALONG(box)];
}

static unsigned axisOf(WMSize s, int axis)
{
	return axis == 0 ? s.width : s.height;
}

/* the views destroyed while in the box: gone from it */
static void forgetDead(Box *box)
{
	int i;

	for (i = WMGetArrayItemCount(box->subviews) - 1; i >= 0; i--) {
		W_View *v = WMGetFromArray(box->subviews, i);

		if (v->flags.dead)
			WMDeleteFromArray(box->subviews, i);
	}
}

static WMSize itemPreferred(W_View *v)
{
	return W_LayoutChildPreferred(v);
}

/*
 * A widget measured along the box (WMAddBoxWidget: shown with the box) and
 * hidden since takes no room; the gaps, and what was given a size along it
 * (WMAddBoxSubview), always do.
 */
static Bool itemShown(Box *box, W_View *v)
{
	return v->layout.spacer || !measuredAlong(box, v) || v->flags.mapped;
}

static int itemAlong(Box *box, W_View *v)
{
	if (!measuredAlong(box, v))
		return v->layout.size[ALONG(box)];
	return (int)axisOf(itemPreferred(v), ALONG(box));
}

/* a measured widget, it measures itself: how tall at this width; -1 when it does not wrap */
static int itemHeightAt(Box *box, W_View *v, int width)
{
	if (!measuredAlong(box, v) || v->self == NULL || !W_WidgetMeasures(v->self))
		return -1;
	return W_PreferredHeightForWidth(v->self, width);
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
		W_View *v = WMGetFromArray(box->subviews, i);
		int h;

		if (!itemShown(box, v)) {
			sizes[i] = 0;
			continue;
		}
		sizes[i] = itemAlong(box, v);
		if (!box->horizontal && across > 0 && fillsAcross(box, v) && (h = itemHeightAt(box, v, across)) >= 0)
			sizes[i] = h;
		largest = WMAX(largest, sizes[i]);
	}
	for (i = 0; i < count; i++) {
		W_View *v = WMGetFromArray(box->subviews, i);

		if (!itemShown(box, v))
			continue;
		if (box->homogeneous)
			sizes[i] = largest;
		*totalFixed += sizes[i] + v->layout.space;
		if (expandsAlong(box, v))
			(*expandCount)++;
		visible++;
	}
	if (visible > 1)
		*totalFixed += box->spacing * (visible - 1);
	return sizes;
}

/*
 * Its size across the box when it does not fill it: given, measured (in a
 * row, as tall as its text wraps at the width it gets), or for a size given
 * along it the size it has across.
 */
static unsigned wantAcross(Box *box, W_View *v, unsigned along)
{
	int c = ACROSS(box), hw;

	if (sizedOn(v, c))
		return (unsigned)WMAX(0, v->layout.size[c]);
	if (!measuredAlong(box, v))
		return axisOf(v->size, c);
	if (box->horizontal && (hw = itemHeightAt(box, v, (int)along)) > 0)
		return (unsigned)hw;
	return axisOf(itemPreferred(v), c);
}

static void placeItem(Box *box, W_View *v, int pos, int size, int w, int h)
{
	unsigned room = (unsigned)WMAX(1, box->horizontal ? h : w), cross = room;
	unsigned along = (unsigned)WMAX(1, size);
	int crossPos = box->borderWidth, align = v->layout.align[ACROSS(box)];

	if (align != WMLayoutAlignFill) {
		unsigned want = wantAcross(box, v, along);

		/* a measured one never past the box; one given its size there keeps it */
		if (want > 0 && (want < room || !measuredAlong(box, v) || sizedOn(v, ACROSS(box)))) {
			cross = want;
			if (align == WMLayoutAlignDefault)
				align = box->horizontal && measuredAlong(box, v) ? WMLayoutAlignCenter : WMLayoutAlignStart;
			if (cross < room && align == WMLayoutAlignCenter)
				crossPos += (int)(room - cross) / 2;
			else if (cross < room && align == WMLayoutAlignEnd)
				crossPos += (int)(room - cross);
		}
	}
	if (box->horizontal) {
		W_MoveView(v, pos, crossPos);
		W_ResizeView(v, along, cross);
	} else {
		W_MoveView(v, crossPos, pos);
		W_ResizeView(v, cross, along);
	}
}

/* a homogeneous box: the room, past the spaces between them, shared alike by what shows */
static int *shareAlike(Box *box, int *sizes, int count, int total, int totalFixed)
{
	int i, shown = 0, gaps = totalFixed, each, rest;

	for (i = 0; i < count; i++) {
		W_View *v = WMGetFromArray(box->subviews, i);

		if (itemShown(box, v)) {
			gaps -= sizes[i];
			shown++;
		}
	}
	if (shown == 0)
		return sizes;
	each = (total - gaps) / shown;
	rest = (total - gaps) % shown;
	for (i = 0; i < count; i++) {
		W_View *v = WMGetFromArray(box->subviews, i);

		if (itemShown(box, v))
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
			W_View *v = WMGetFromArray(box->subviews, i);
			int want, most = maxAlong(box, v);

			if (!expandsAlong(box, v) || !itemShown(box, v) || (most > 0 && sizes[i] >= most))
				continue;
			want = share + (rest-- > 0 ? 1 : 0);
			if (most > 0 && sizes[i] + want > most) {
				want = most - sizes[i];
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
			W_View *v = WMGetFromArray(box->subviews, i);
			int most = maxAlong(box, v);

			if (expandsAlong(box, v) && itemShown(box, v) && (most == 0 || sizes[i] < most))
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
			W_View *v = WMGetFromArray(box->subviews, i);

			if (expandsAlong(box, v) && itemShown(box, v))
				flexible += sizes[i];
		}
		if (flexible > 0) {
			int deficit = WMIN(-extra, flexible - 1), taken = 0, last = -1;

			for (i = 0; i < count; i++) {
				W_View *v = WMGetFromArray(box->subviews, i);
				int cut;

				if (!expandsAlong(box, v) || !itemShown(box, v) || sizes[i] <= 0)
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

/*
 * The labels of the form rows as wide as the widest of them: a size given to
 * each in its row (its layout parameters), what a label measures left as its
 * own, so a text made longer is seen (W_InvalidateLayout) and lines them up
 * again
 */
static void alignFormLabels(Box *box)
{
	W_View *v;
	WMArrayIterator iter;
	int widest = 0;

	if (box->formLabels == NULL)
		return;
	WM_ITERATE_ARRAY(box->formLabels, v, iter)
		if (!v->flags.dead)
			widest = WMAX(widest, (int)WMGetWidgetPreferredSize(v->self).width);
	WM_ITERATE_ARRAY(box->formLabels, v, iter) {
		v->layout.sized |= 1u;	/* along its row (horizontal: axis 0) */
		v->layout.size[0] = widest;
		v->layout.align[1] = WMLayoutAlignCenter;	/* in the middle of the row, as a label measured there is */
	}
}

/* what the grid manager is told of a grid box */
static W_GridSpec gridSpec(Box *box)
{
	W_GridSpec spec;

	spec.columns = box->columns;
	spec.border = box->borderWidth;
	spec.spacing = box->spacing;
	spec.homogeneous = box->homogeneous;
	return spec;
}

static void arrangeLinear(Box *box);

/* laid out: what its widgets change meanwhile (a text cut to fit) asks for no other layout */
static void rearrange(Box *box)
{
	forgetDead(box);
	W_BeginLayout(box->view->screen);
	if (box->columns > 0) {
		W_GridSpec spec = gridSpec(box);

		W_GridArrange(box->view, box->subviews, &spec);
	} else {
		arrangeLinear(box);
	}
	W_EndLayout(box->view->screen);
}

static void arrangeLinear(Box *box)
{
	int count, i;
	int total, pos, w, h;
	int *sizes;

	if ((count = WMGetArrayItemCount(box->subviews)) == 0)
		return;
	alignFormLabels(box);
	w = (int)box->view->size.width - 2 * box->borderWidth;
	h = (int)box->view->size.height - 2 * box->borderWidth;
	total = box->horizontal ? w : h;
	sizes = distribute(box, count, total, box->horizontal ? 0 : w);

	pos = box->borderWidth;
	for (i = 0; i < count; i++) {
		W_View *v = WMGetFromArray(box->subviews, i);

		if (v->layout.end || !itemShown(box, v))
			continue;
		placeItem(box, v, pos, sizes[i], w, h);
		pos += sizes[i] + v->layout.space + box->spacing;
	}
	/* items packed at the end, in the order they were added */
	pos = box->borderWidth + total;
	for (i = 0; i < count; i++) {
		W_View *v = WMGetFromArray(box->subviews, i);

		if (!v->layout.end || !itemShown(box, v))
			continue;
		pos -= sizes[i];
		placeItem(box, v, pos, sizes[i], w, h);
		pos -= v->layout.space + box->spacing;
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
	int count, i, along = 0, cross = 0, shown = 0, largest = 0, c = ACROSS(box);
	WMSize size;

	forgetDead(box);
	if (box->columns > 0) {
		W_GridSpec spec = gridSpec(box);

		return W_GridPreferredSize(box->subviews, &spec);
	}
	count = WMGetArrayItemCount(box->subviews);
	alignFormLabels(box);
	for (i = 0; i < count; i++) {
		W_View *v = WMGetFromArray(box->subviews, i);
		int across;

		if (!itemShown(box, v))
			continue;
		across = (int)axisOf(itemPreferred(v), c);
		shown++;
		along += itemAlong(box, v) + v->layout.space;
		largest = WMAX(largest, itemAlong(box, v));
		if (sizedOn(v, c))
			across = fillsAcross(box, v) ? 0 : v->layout.size[c];
		else if (!measuredAlong(box, v) && !v->layout.spacer)
			/* a size given: kept across when it does not fill, else it takes what there is */
			across = fillsAcross(box, v) ? 0 : (int)axisOf(v->size, c);
		cross = WMAX(cross, across);
	}
	if (box->homogeneous) {
		/* each as large as the largest: the spaces after them kept */
		for (along = 0, i = 0; i < count; i++) {
			W_View *v = WMGetFromArray(box->subviews, i);

			if (itemShown(box, v))
				along += largest + v->layout.space;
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
	int count, inner = width - 2 * box->borderWidth, i, h = 0, t, f;
	int *sizes;

	forgetDead(box);
	if (box->columns > 0) {
		W_GridSpec spec = gridSpec(box);

		return W_GridHeightForWidth(box->subviews, &spec, width);
	}
	if ((count = WMGetArrayItemCount(box->subviews)) == 0)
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
		W_View *v = WMGetFromArray(box->subviews, i);
		int ih, r;

		if (v->layout.spacer || !itemShown(box, v))
			continue;
		if (sizedOn(v, 1))
			ih = fillsAcross(box, v) ? 0 : v->layout.size[1];
		else if (!measuredAlong(box, v))
			ih = fillsAcross(box, v) ? 0 : (int)v->size.height;
		else if ((r = itemHeightAt(box, v, sizes[i])) >= 0)
			ih = r;
		else
			ih = (int)itemPreferred(v).height;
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
	box->subviews = WMCreateArrayWithDestructor(4, releaseView);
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

WMBox *WMCreateGridBox(WMWidget *parent, int columns)
{
	WMBox *box = WMCreateBox(parent);

	box->spacing = WMDefaultSpacing;
	box->columns = WMAX(1, columns);
	return box;
}

/* the view at the end of the box with the parameters it has, laid out */
static void addView(Box *box, W_View *view, Bool end)
{
	view->layout.end = end ? 1 : 0;
	view->layout.given = view->size;
	WMAddToArray(box->subviews, W_RetainView(view));
	rearrange(box);
}

/* the parameters of the old calls, along the box and across it */
static void setBoxParams(Box *box, W_View *view, Bool expand, Bool fill, int minSize, int maxSize, int space)
{
	W_LayoutParams *lp = &view->layout;
	int a = ALONG(box), c = ACROSS(box);

	if (box->columns > 0) {
		/* a grid: both ways; its size measured, a gap an empty cell */
		lp->expand = expand ? 3u : 0;
		lp->align[0] = lp->align[1] = fill ? WMLayoutAlignFill : WMLayoutAlignDefault;
		lp->sized = 0;
		lp->maxSize[0] = lp->maxSize[1] = 0;
		lp->space = 0;
		lp->spacer = 0;
		return;
	}
	lp->expand = expand ? 1u << a : 0;
	lp->align[a] = WMLayoutAlignDefault;
	lp->align[c] = fill ? WMLayoutAlignFill : WMLayoutAlignDefault;
	lp->sized = minSize != WMBoxNaturalSize ? 1u << a : 0;
	lp->size[a] = minSize != WMBoxNaturalSize ? minSize : 0;
	lp->size[c] = 0;
	lp->maxSize[a] = maxSize;
	lp->maxSize[c] = 0;
	lp->space = space;
	lp->spacer = 0;
}

void WMAddBoxSubview(WMBox *bPtr, WMView *view, Bool expand, Bool fill, int minSize,
		     int maxSize, int space)
{
	setBoxParams(bPtr, view, expand, fill, minSize, maxSize, space);
	addView(bPtr, view, False);
}

void WMAddBoxSubviewAtEnd(WMBox *bPtr, WMView *view, Bool expand, Bool fill, int minSize,
			  int maxSize, int space)
{
	setBoxParams(bPtr, view, expand, fill, minSize, maxSize, space);
	addView(bPtr, view, True);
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

void WMAddBoxChild(WMBox *bPtr, WMWidget *widget)
{
	adopt(bPtr, widget);
	addView(bPtr, W_VIEW(widget), False);
}

void WMAddBoxChildAtEnd(WMBox *bPtr, WMWidget *widget)
{
	adopt(bPtr, widget);
	addView(bPtr, W_VIEW(widget), True);
}

void WMAddBoxWidget(WMBox *bPtr, WMWidget *widget, Bool expand, Bool fill)
{
	setBoxParams(bPtr, W_VIEW(widget), expand, fill, WMBoxNaturalSize, 0, 0);
	WMAddBoxChild(bPtr, widget);
}

void WMAddBoxWidgetAtEnd(WMBox *bPtr, WMWidget *widget, Bool expand, Bool fill)
{
	setBoxParams(bPtr, W_VIEW(widget), expand, fill, WMBoxNaturalSize, 0, 0);
	WMAddBoxChildAtEnd(bPtr, widget);
}

void WMAddBoxSpace(WMBox *bPtr, int size, Bool expand)
{
	W_View *gap = W_CreateView(bPtr->view);

	gap->flags.transparent = 1;
	setBoxParams(bPtr, gap, expand, True, WMAX(0, size), 0, 0);
	gap->layout.spacer = 1;
	addView(bPtr, gap, False);
}

static int findView(Box *box, W_View *view)
{
	int i;

	for (i = 0; i < WMGetArrayItemCount(box->subviews); i++)
		if (WMGetFromArray(box->subviews, i) == view)
			return i;
	return WM_NOTFOUND;
}

/* moved to another parent (W_ReparentView): no longer one of the box's; the box, and the ones holding it, again */
void W_BoxForgetView(WMWidget *w, W_View *view)
{
	Box *box = (Box *)w;
	int i, found = 0;

	while ((i = findView(box, view)) != WM_NOTFOUND) {
		WMDeleteFromArray(box->subviews, i);
		found = 1;
	}
	if (!found)
		return;
	rearrange(box);
	W_BoxChildChanged(box->view);
}

void WMRemoveBoxSubview(WMBox *bPtr, WMView *view)
{
	int i;

	while ((i = findView(bPtr, view)) != WM_NOTFOUND)
		WMDeleteFromArray(bPtr->subviews, i);
	rearrange(bPtr);
}

/* a subview already in the box: whether it takes the room left, and its size along the box
 * (WMBoxNaturalSize: measured), laid out again; a divider dragged between two panes */
void WMSetBoxSubviewSize(WMBox *bPtr, WMView *view, Bool expand, int size)
{
	W_LayoutParams *lp = &view->layout;
	unsigned a = 1u << ALONG(bPtr);

	if (findView(bPtr, view) == WM_NOTFOUND)
		return;
	lp->expand = expand ? lp->expand | a : lp->expand & ~a;
	lp->sized = size != WMBoxNaturalSize ? lp->sized | a : lp->sized & ~a;
	lp->size[ALONG(bPtr)] = size != WMBoxNaturalSize ? size : 0;
	W_BoxChildChanged(view);	/* as the WMSetLayout setters: the boxes, then the window when it needs another size */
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

/* the box turned: what each widget takes along it and across it stays, so their axes trade places */
static void swapAxes(W_View *v)
{
	W_LayoutParams *lp = &v->layout;
	int t;
	unsigned char a;

	lp->expand = ((lp->expand & 1u) << 1) | ((lp->expand >> 1) & 1u);
	lp->sized = ((lp->sized & 1u) << 1) | ((lp->sized >> 1) & 1u);
	a = lp->align[0], lp->align[0] = lp->align[1], lp->align[1] = a;
	t = lp->size[0], lp->size[0] = lp->size[1], lp->size[1] = t;
	t = lp->maxSize[0], lp->maxSize[0] = lp->maxSize[1], lp->maxSize[1] = t;
}

void WMSetBoxHorizontal(WMBox *box, Bool flag)
{
	W_View *v;
	WMArrayIterator iter;

	if (box->columns > 0)
		return;	/* a grid has no direction */
	if ((flag ? 1 : 0) != box->horizontal) {
		WM_ITERATE_ARRAY(box->subviews, v, iter)
			swapAxes(v);
		box->horizontal = flag ? 1 : 0;
	}
	rearrange(box);
	W_BoxChildChanged(box->view);	/* its own size changed: the boxes holding it */
}

void WMSetBoxHomogeneous(WMBox *box, Bool flag)
{
	box->homogeneous = flag ? 1 : 0;
	rearrange(box);
}

/* --- the layout parameters of a widget, read by the box that holds it ----------------------------- */

void WMSetLayoutExpand(WMWidget *w, Bool horizontal, Bool vertical)
{
	W_VIEW(w)->layout.expand = (horizontal ? 1u : 0) | (vertical ? 2u : 0);
	W_BoxChildChanged(W_VIEW(w));
}

void WMSetLayoutAlign(WMWidget *w, WMLayoutAlign horizontal, WMLayoutAlign vertical)
{
	W_VIEW(w)->layout.align[0] = (unsigned char)horizontal;
	W_VIEW(w)->layout.align[1] = (unsigned char)vertical;
	W_BoxChildChanged(W_VIEW(w));
}

void WMSetLayoutSize(WMWidget *w, int width, int height)
{
	W_LayoutParams *lp = &W_VIEW(w)->layout;

	lp->sized = (width != WMLayoutNatural ? 1u : 0) | (height != WMLayoutNatural ? 2u : 0);
	lp->size[0] = width != WMLayoutNatural ? WMAX(0, width) : 0;
	lp->size[1] = height != WMLayoutNatural ? WMAX(0, height) : 0;
	W_BoxChildChanged(W_VIEW(w));
}

void WMSetLayoutMaxSize(WMWidget *w, int width, int height)
{
	W_VIEW(w)->layout.maxSize[0] = WMAX(0, width);
	W_VIEW(w)->layout.maxSize[1] = WMAX(0, height);
	W_BoxChildChanged(W_VIEW(w));
}

void WMSetLayoutSpaceAfter(WMWidget *w, int space)
{
	W_VIEW(w)->layout.space = WMAX(0, space);
	W_BoxChildChanged(W_VIEW(w));
}

void WMSetLayoutCell(WMWidget *w, int column, int row, int columnSpan, int rowSpan)
{
	W_LayoutParams *lp = &W_VIEW(w)->layout;

	lp->cellSet = column >= 0 && row >= 0;
	lp->cell[0] = (short)WMAX(0, column);
	lp->cell[1] = (short)WMAX(0, row);
	lp->span[0] = (short)WMAX(1, columnSpan);
	lp->span[1] = (short)WMAX(1, rowSpan);
	W_BoxChildChanged(W_VIEW(w));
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
	WMBox *grid = WMCreateGridBox(box, columns);
	int i;

	WMSetBoxSpacing(grid, WMSmallSpacing);
	WMSetBoxHomogeneous(grid, True);
	for (i = 0; i < count; i++)
		WMAddBoxWidget(grid, widgets[i], True, True);
	WMAddBoxWidget(box, grid, expand, True);
	return grid;
}
