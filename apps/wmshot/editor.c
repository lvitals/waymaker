/*
 * editor.c -- the window where a screenshot is drawn on, saved, copied (swappy's)
 *
 * A toolbar over the image, in divisions: the tools (brush, text, rectangle,
 * ellipse, arrow, line, blur, crop, highlighter, numbered steps, pixelate,
 * select); the colors (red, green, blue and one of the user's), the size of
 * the line or the text, filled shapes, translucent paints, the font and the
 * outline of texts; undo, redo, clear, copy, save, save as. The image is
 * fitted to the window, never larger than its own logical size, until it is
 * zoomed (Ctrl and the wheel); then the wheel scrolls it.
 *
 * The keys are swappy's:
 *   b brush, e t text, r s rectangle, o ellipse, a arrow, l line,
 *   d blur, c crop; R G B the colors, C the user's; - + = the size;
 *   f filled shapes; T translucent; x k clear (undone as one action);
 *   Ctrl+z undo, Ctrl+Shift+z Ctrl+y redo, Ctrl+s save, Ctrl+Shift+s save as,
 *   Ctrl+c copy, Ctrl+b the buttons hidden or shown; Escape q Ctrl+w quit.
 *   While drawing: Shift a square or a circle, Ctrl from the middle.
 *   While typing a text: Return a new line, the arrows, Home and End move
 *   the caret (a click in the text puts it there), Backspace and Delete
 *   erase; Escape (or a click elsewhere) ends it. The caret blinks or
 *   not, its shape a bar, a line under or a block (CaretBlink...).
 * And Waymaker's own:
 *   h highlighter, n numbered step, p pixelate, v select (Delete removes
 *   it, the arrows move it, a double click on a text types it again);
 *   O outlined texts, F the font; Ctrl and the wheel, Ctrl+= Ctrl+- zoom,
 *   Ctrl+0 fits the window, Ctrl+1 the logical size; the wheel and the
 *   middle button scroll; Ctrl+T the text in the picture copied (tesseract),
 *   Ctrl+P the picture pinned over the windows, Ctrl+U shared (ShareCommand);
 *   Return the crop marked applied: the image shown cut to it, undone
 *   like any change, back to the screenshot as it was taken.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "editor.h"

#include <WINGs/WBackend.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GAP 4
#define MARGIN 8
#define SWATCH 12
#define ICON_SIZE 18	/* a drawing of 16 and its margin */
#define COLUMNS 12	/* of the toolbar */
#define ROWS 2	/* its cells in two rows, all of one size */
#define CELL_GAP 2
#define PART_CELL 26	/* the least an icon takes: two in a cell */
#define SWATCH_CELL 18	/* the least a color takes: three in a cell, */
#define WELL_CELL 30	/* and the user's, with the border of its well */
#define IMAGE_MIN_W 240
#define IMAGE_MIN_H 160
#define MAX_ZOOM 32.0
#define DOUBLE_CLICK_MS 400
#define HANDLE_SIZE 8	/* the squares at the corners and the edges of a crop, pixels of the view */
enum { GRAB_LEFT = 1, GRAB_RIGHT = 2, GRAB_TOP = 4, GRAB_BOTTOM = 8, GRAB_MOVE = 16, GRAB_NEW = 32 };	/* what of a crop is dragged */

typedef struct ImageView {
	/* these two fields must come first, in this order */
	int widgetClass;
	WMView *view;
} ImageView;

static const char *const toolNames[TOOL_COUNT] = { N_("Brush"),     N_("Text"), N_("Rectangle"), N_("Ellipse"),
						    N_("Arrow"),     N_("Line"), N_("Blur"),	  N_("Crop"),
						    N_("Highlight"), N_("Step"), N_("Pixelate"),  N_("Select") };
static const char *const toolKeys[TOOL_COUNT] = { "b", "t", "r", "o", "a", "l", "d", "c", "h", "n", "p", "v" };

enum { COLOR_RED, COLOR_GREEN, COLOR_BLUE, COLOR_CUSTOM, COLOR_COUNT };

static struct {
	WMScreen *scr;
	WMWindow *win;
	WMBox *content, *toolbar;
	WMBox *columns[COLUMNS];
	int ncells;
	struct {
		WMWidget *widget;
		Bool button;	/* with an icon and a text; else parts share it */
	} cells[COLUMNS * ROWS];
	unsigned toolbarWidth;	/* the toolbar with the texts of its buttons */
	Bool compact;	/* only their icons: it has less than that */
	ImageView image;
	WMLabel *status;
	WMButton *tools[TOOL_COUNT];
	WMButton *colors[COLOR_COUNT - 1];
	WMColorWell *custom;
	WMButton *minus, *plus, *fill, *translucent, *outline, *fontB;
	WMLabel *sizeLabel;	/* the size; clicked, typed over in place */
	Bool editingSize;	/* the keys go to the number, not to the tools */
	Bool sizeFresh;	/* the next digit replaces the number, as when it was all chosen */
	char sizeTyped[8];	/* what was typed of it */
	Bool caretOn, pointerOnSize;	/* the caret's blink; the pointer over the number */
	WMHandlerID caretTimer;
	WMColor *sizeBack;	/* the number's own back, put back after */
	WMButton *undo, *redo, *clear, *copy, *save, *saveAs, *copyText, *pinB, *shareB;
	WMColor *back, *dim, *cropEdge, *shadow;
	WMFont *font;

	ShotConfig cfg;
	ShotEditorOptions opt;
	PaintDoc *doc;
	PaintTool tool;
	PaintTool toolBeforeCrop;	/* back to it when the crop is done (Return) */
	int color;	/* COLOR_* */
	uint32_t colors_[COLOR_COUNT];	/* straight ARGB, opaque */
	int lineSize, textSize;	/* logical pixels */
	int fillShape, transparent, outlined;
	char *fontName;	/* of the texts and steps; NULL: the bold system font */
	Bool panelShown;

	Paint *drawing;	/* the paint following the pointer */
	Paint *typing;	/* the text being typed */
	size_t typedAt;	/* where in it the next letter goes: a byte offset */
	Bool textCaretOn;	/* the caret of the text, shown or blinked off */
	WMHandlerID textCaretTimer;
	int retyped;	/* the index of the text typed again; -1: a new one */
	double startX, startY;	/* where the drag started, pixels of the image */

	int selected;	/* the paint chosen by the select tool; -1: none */
	Paint *moving;	/* a copy of it, following the pointer */
	double lastX, lastY;	/* where the pointer was, pixels of the image */
	unsigned long lastClick;
	int lastClicked;

	/* the image as it shows */
	double zoom;	/* logical units of the view per pixel of the image */
	double userZoom;	/* 0: fitted to the view; else the zoom chosen */
	double panX, panY;	/* where the image starts in the view when zoomed */
	int frameX, frameY, frameW, frameH;	/* the part of the image shown: the applied crop, or all */
	Paint *cropEdit;	/* the crop marked, its edges or itself being dragged (a copy) */
	int cropIndex, cropGrab;	/* its index in the document; the GRAB_ flags held */
	double grabX, grabY;	/* where the pointer was, pixels of the image */
	int offX, offY;	/* where the image starts in the view */
	Bool panning;
	int panFromX, panFromY;
	int pointerX, pointerY;	/* in the view, for the ring of the brush */
	Bool pointerIn;

	/* the part of the rendered image in the view, at its device pixels */
	Canvas *shown;
	int shownX0, shownY0, shownX1, shownY1;	/* the part, pixels of the image */
	double shownScale, shownZoom;
	unsigned generation, shownGeneration;

	char *savedPath;
	Bool dirty;	/* changed since saved */
	WMEventHook *nextHook;
} ed;

/* --- colors and sizes ----------------------------------------------------------------- */

static uint32_t currentColor(void)
{
	uint32_t c = ed.colors_[ed.color] & 0xffffff;
	unsigned alpha = ed.transparent ? (unsigned)((100 - ed.cfg.transparency) * 255 / 100) : 255;

	return (uint32_t)alpha << 24 | c;
}

/* the paint whose size, color... the buttons change: the one selected, if any */
static const Paint *selectedPaint(void)
{
	if (ed.tool == TOOL_SELECT && ed.selected >= 0 && ed.selected < ed.doc->count)
		return ed.doc->paints[ed.selected];
	return NULL;
}

/* the texts and steps are measured by the size of the text, the others by the line */
static Bool textSized(PaintTool tool)
{
	return tool == TOOL_TEXT || tool == TOOL_STEP;
}

static PaintTool sizedTool(void)
{
	const Paint *sel = selectedPaint();

	return sel ? sel->tool : ed.tool;
}

/* the size of the paint in pixels of the image */
static double paintSize(PaintTool tool)
{
	double s;

	switch (tool) {
	case TOOL_TEXT:
		s = ed.textSize;
		break;
	case TOOL_STEP:
		s = ed.textSize * 1.6;	/* the disc around the number */
		break;
	case TOOL_BLUR:
		s = fmax(4, ed.lineSize * 2);
		break;
	case TOOL_PIXELATE:
		s = fmax(6, ed.lineSize * 2);
		break;
	case TOOL_HIGHLIGHT:
		s = fmax(12, ed.lineSize * 4);	/* as tall as a line of text */
		break;
	default:
		s = ed.lineSize;
		break;
	}
	return s * (ed.opt.scale > 0 ? ed.opt.scale : 1);
}

static void showStatus(const char *message)
{
	char text[512], zoom[32] = "";
	int w = ed.frameW, h = ed.frameH, cx, cy, cw, ch;

	if (paint_doc_crop(ed.doc, &cx, &cy, &cw, &ch)) {
		w = cw;
		h = ch;
	}
	if (ed.userZoom > 0)
		snprintf(zoom, sizeof(zoom), "    %.0f%%", ed.zoom * ed.opt.scale * 100);
	snprintf(text, sizeof(text), "%s    %d \xc3\x97 %d%s    %s%s", _(toolNames[ed.tool]), w, h, zoom,
		 message ? message : (ed.savedPath ? ed.savedPath : _("not saved")),
		 ed.dirty && ed.savedPath && !message ? _(" (changed)") : "");
	WMSetLabelText(ed.status, text);
}

static void showSize(void)
{
	char n[16];

	snprintf(n, sizeof(n), "%d", textSized(sizedTool()) ? ed.textSize : ed.lineSize);
	if (!ed.editingSize)
		WMSetLabelText(ed.sizeLabel, n);
}

/* --- the image in the view ---------------------------------------------------------------- */

/*
 * The crop the crop tool adjusts: the one marked, or the one applied
 * (the picture shown whole around it meanwhile); -1: none.
 */
static int editableCrop(void)
{
	int i = ed.tool == TOOL_CROP ? paint_doc_last_crop(ed.doc) : -1;

	return i;
}

/*
 * The part of the picture shown: cut to the crop applied, or, while the
 * crop tool adjusts that crop, the part it was made in. Fitted to the
 * window again when it changes.
 */
static void refreshFrame(void)
{
	int x, y, w, h, i = editableCrop();

	if (i >= 0 && ed.doc->paints[i]->applied)
		paint_doc_frame_before(ed.doc, i, &x, &y, &w, &h);
	else
		paint_doc_frame(ed.doc, &x, &y, &w, &h);
	if (x != ed.frameX || y != ed.frameY || w != ed.frameW || h != ed.frameH) {
		ed.frameX = x;
		ed.frameY = y;
		ed.frameW = w;
		ed.frameH = h;
		ed.userZoom = 0;
		ed.generation++;
	}
}

static void changed(void)
{
	refreshFrame();
	ed.generation++;
	ed.dirty = True;
	WMRedisplayView(ed.image.view);
	showStatus(NULL);
}

/* the selected paint replaced by a copy changed by `change` (its color, its size...) */
static void changeSelected(void (*change)(Paint *))
{
	const Paint *sel = selectedPaint();
	Paint *copy;

	if (sel == NULL)
		return;
	copy = paint_copy(sel);
	change(copy);
	paint_doc_replace(ed.doc, ed.selected, copy);
	changed();
}

static void recolor(Paint *p)
{
	if (p->tool != TOOL_BLUR && p->tool != TOOL_PIXELATE && p->tool != TOOL_CROP)
		p->color = p->tool == TOOL_STEP ? currentColor() | 0xff000000u : currentColor();
}

static void resize(Paint *p)
{
	p->size = paintSize(p->tool);
}

static void refill(Paint *p)
{
	p->fill = ed.fillShape;
}

static void refont(Paint *p)
{
	paint_set_font(p, ed.fontName);
	p->outline = ed.outlined;
}

/* the size of the line or the text: delta more, or reset, or (to > 0) that one */
static void setSize(int delta, Bool reset, int to)
{
	Bool text = textSized(sizedTool());
	int *size = text ? &ed.textSize : &ed.lineSize;
	int lo = text ? 10 : 1, hi = 50;

	if (to > 0)
		*size = to;
	else if (reset)
		*size = text ? ed.cfg.textSize : ed.cfg.lineSize;
	else
		*size += delta;
	if (*size < lo)
		*size = lo;
	if (*size > hi)
		*size = hi;
	if (ed.typing) {
		ed.typing->size = paintSize(TOOL_TEXT);
		WMRedisplayView(ed.image.view);
	}
	changeSelected(resize);
	showSize();
}

static void endSizeEdit(Bool take);

static void changeSize(int delta, Bool reset)
{
	endSizeEdit(True);
	setSize(delta, reset, 0);
}

/*
 * The size typed over its number, in place: a click on it makes it a
 * small field as large as its place, sunken, in the color of the fields,
 * with a blinking caret. The digits (the first replaces it), Backspace;
 * Return takes it, as a click elsewhere does; Escape leaves it as it was.
 */
/* each half of a blink: CaretBlinkTime */
#define CARET_BLINK_MS ((unsigned)ed.cfg.caretBlinkTime)

static void showSizeTyped(void)
{
	char text[sizeof(ed.sizeTyped) + 2];

	/* the caret after the digits, gone when it blinks off: left aligned, the digits keep still */
	snprintf(text, sizeof(text), "%s%s", ed.sizeTyped, ed.caretOn ? "|" : "");
	WMSetLabelText(ed.sizeLabel, text);
}

static void blinkCaret(void *data)
{
	(void)data;
	ed.caretOn = !ed.caretOn;
	showSizeTyped();
	ed.caretTimer = WMAddTimerHandler(CARET_BLINK_MS, blinkCaret, NULL);
}

static void startSizeEdit(void)
{
	if (ed.editingSize)
		return;
	ed.editingSize = True;
	ed.sizeFresh = True;
	ed.caretOn = True;
	snprintf(ed.sizeTyped, sizeof(ed.sizeTyped), "%d", textSized(sizedTool()) ? ed.textSize : ed.lineSize);
	WMReleaseColor(ed.sizeBack);
	ed.sizeBack = WMRetainColor(WMGetWidgetBackgroundColor(ed.sizeLabel));
	WMSetWidgetBackgroundColor(ed.sizeLabel, WMBaseColor(ed.scr));
	WMSetLabelRelief(ed.sizeLabel, WRSunken);
	WMSetLabelTextAlignment(ed.sizeLabel, WALeft);	/* as in a field: the caret moves, the digits stay */
	WMSetLabelTextColor(ed.sizeLabel, WMTextColor(ed.scr));
	showSizeTyped();
	ed.caretTimer = ed.cfg.caretBlink ? WMAddTimerHandler(CARET_BLINK_MS, blinkCaret, NULL) : NULL;
}

static void endSizeEdit(Bool take)
{
	int v = atoi(ed.sizeTyped);

	if (!ed.editingSize)
		return;
	ed.editingSize = False;
	if (ed.caretTimer)
		WMDeleteTimerHandler(ed.caretTimer);
	ed.caretTimer = NULL;
	if (ed.sizeBack)
		WMSetWidgetBackgroundColor(ed.sizeLabel, ed.sizeBack);
	WMSetLabelRelief(ed.sizeLabel, WRFlat);
	WMSetLabelTextAlignment(ed.sizeLabel, WACenter);
	WMSetLabelTextColor(ed.sizeLabel, NULL);
	if (take && v > 0)
		setSize(0, False, WMIN(v, 1000));
	showSize();
}

/* a key while the size is typed: all of them its own */
static void sizeKey(unsigned keysym, const char *text)
{
	size_t n = strlen(ed.sizeTyped);

	if (keysym == WK_Return || keysym == WK_KP_Enter) {
		endSizeEdit(True);
		return;
	}
	if (keysym == WK_Escape) {
		endSizeEdit(False);
		return;
	}
	if (keysym == WK_BackSpace) {
		if (ed.sizeFresh)
			ed.sizeTyped[0] = '\0';
		else if (n > 0)
			ed.sizeTyped[n - 1] = '\0';
	} else if (text && text[0] >= '0' && text[0] <= '9' && !text[1]) {
		if (ed.sizeFresh)
			ed.sizeTyped[n = 0] = '\0';
		if (n < 3) {
			ed.sizeTyped[n] = text[0];
			ed.sizeTyped[n + 1] = '\0';
		}
	} else {
		return;
	}
	ed.sizeFresh = False;
	ed.caretOn = True;	/* seen at once after a key, as in a field */
	if (ed.caretTimer)
		WMDeleteTimerHandler(ed.caretTimer);
	ed.caretTimer = ed.cfg.caretBlink ? WMAddTimerHandler(CARET_BLINK_MS, blinkCaret, NULL) : NULL;
	showSizeTyped();
}

static void sizeClicked(WMEvent *ev, void *data)
{
	(void)data;
	if (ev->type == EnterNotify)
		ed.pointerOnSize = True;
	else if (ev->type == LeaveNotify)
		ed.pointerOnSize = False;
	else if (ev->type == ButtonPress && ev->button == Button1)
		startSizeEdit();
}

static void setCursor(WMCursorShape shape)
{
	WMSetWidgetCursor((WMWidget *)&ed.image, shape);
}

static void toolCursor(void)
{
	setCursor(ed.tool == TOOL_TEXT ? WCText : ed.tool == TOOL_SELECT ? WCDefault : WCCrosshair);
}

static void unselect(void)
{
	if (ed.selected >= 0) {
		ed.selected = -1;
		WMRedisplayView(ed.image.view);
	}
}

static void setTool(PaintTool tool)
{
	if (tool == TOOL_CROP && ed.tool != TOOL_CROP)
		ed.toolBeforeCrop = ed.tool;
	ed.tool = tool;
	refreshFrame();	/* the crop applied, shown whole around it to adjust, or cut again */
	if (tool != TOOL_SELECT)
		unselect();
	WMSetButtonSelected(ed.tools[tool], True);
	toolCursor();
	showSize();
	showStatus(NULL);
	WMRedisplayView(ed.image.view);	/* the ring of the brush */
}

static void setColor(int color)
{
	ed.color = color;
	if (color < COLOR_CUSTOM)
		WMSetButtonSelected(ed.colors[color], True);
	else
		for (color = 0; color < COLOR_CUSTOM; color++)
			WMSetButtonSelected(ed.colors[color], False);
	if (ed.typing) {
		ed.typing->color = currentColor();
		WMRedisplayView(ed.image.view);
	}
	changeSelected(recolor);
}

/* --- zoom and scroll ------------------------------------------------------------------------ */

/* the zoom that fits the image in the view, never larger than its logical size */
static double fitZoom(void)
{
	WMSize size = WMGetViewSize(ed.image.view);
	int iw = ed.frameW, ih = ed.frameH;
	double z = 1.0 / (ed.opt.scale > 0 ? ed.opt.scale : 1);

	if (iw <= 0 || ih <= 0)
		return 1;
	z = fmin(z, fmin((double)size.width / iw, (double)size.height / ih));
	return z > 0 ? z : 1e-3;
}

/* the zoom and the place of the image in the view: centered when smaller, else scrolled */
static void fit(void)
{
	WMSize size = WMGetViewSize(ed.image.view);
	double iw = ed.frameW, ih = ed.frameH, fx, fy;

	/* the image keeps its coordinates: the part shown (a crop applied) is what is placed */
	if (ed.userZoom <= 0) {
		ed.zoom = fitZoom();
		ed.offX = ((int)size.width - (int)(iw * ed.zoom + 0.5)) / 2 - (int)floor(ed.frameX * ed.zoom + 0.5);
		ed.offY = ((int)size.height - (int)(ih * ed.zoom + 0.5)) / 2 - (int)floor(ed.frameY * ed.zoom + 0.5);
		return;
	}
	ed.zoom = ed.userZoom;
	fx = ed.frameX * ed.zoom;
	fy = ed.frameY * ed.zoom;
	if (iw * ed.zoom <= size.width)
		ed.panX = (size.width - iw * ed.zoom) / 2 - fx;
	else
		ed.panX = fmin(-fx, fmax(size.width - iw * ed.zoom - fx, ed.panX));
	if (ih * ed.zoom <= size.height)
		ed.panY = (size.height - ih * ed.zoom) / 2 - fy;
	else
		ed.panY = fmin(-fy, fmax(size.height - ih * ed.zoom - fy, ed.panY));
	ed.offX = (int)floor(ed.panX + 0.5);
	ed.offY = (int)floor(ed.panY + 0.5);
}

/* zoomed by factor around (vx, vy) of the view, the point under it staying there;
 * a negative factor: that zoom itself */
static void zoomAt(double factor, int vx, int vy)
{
	double z, ix, iy, least = fitZoom();

	fit();
	ix = (vx - ed.offX) / ed.zoom;
	iy = (vy - ed.offY) / ed.zoom;
	z = factor > 0 ? ed.zoom * factor : -factor;
	if (z > MAX_ZOOM)
		z = MAX_ZOOM;
	if (factor > 0 && factor < 1 && z <= least * 1.0001) {
		ed.userZoom = 0;	/* back to the window */
	} else {
		ed.userZoom = fmax(z, fmin(least, 0.05));
		ed.panX = vx - ix * ed.userZoom;
		ed.panY = vy - iy * ed.userZoom;
	}
	fit();
	WMRedisplayView(ed.image.view);
	showStatus(NULL);
}

static void zoomAtCenter(double factor)
{
	WMSize size = WMGetViewSize(ed.image.view);

	zoomAt(factor, (int)size.width / 2, (int)size.height / 2);
}

static void fitWindow(void)
{
	ed.userZoom = 0;
	fit();
	WMRedisplayView(ed.image.view);
	showStatus(NULL);
}

static void scrollBy(double dx, double dy)
{
	if (ed.userZoom <= 0)
		return;
	ed.panX += dx;
	ed.panY += dy;
	fit();
	WMRedisplayView(ed.image.view);
}

/* --- the image drawn -------------------------------------------------------------------------- */

/* a part of the canvas, straight RGBA */
static RImage *imagePart(const Canvas *cv, int x0, int y0, int x1, int y1)
{
	RImage *img = RCreateImage((unsigned)(x1 - x0), (unsigned)(y1 - y0), 1);
	unsigned char *d;
	int x, y;

	if (img == NULL)
		return NULL;
	d = img->data;
	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++, d += 4) {
			uint32_t v = cv->pixels[(size_t)y * cv->width + (size_t)x];
			unsigned a = v >> 24;

			d[3] = (unsigned char)a;
			if (a == 0) {
				d[0] = d[1] = d[2] = 0;
				continue;
			}
			d[0] = (unsigned char)((((v >> 16) & 0xff) * 255 + a / 2) / a);
			d[1] = (unsigned char)((((v >> 8) & 0xff) * 255 + a / 2) / a);
			d[2] = (unsigned char)(((v & 0xff) * 255 + a / 2) / a);
		}
	return img;
}

/*
 * The part of the rendered image the view shows, at the device pixels of
 * the view: kept until something changes. Larger than its pixels, each
 * pixel a square (the details of a large screen); smaller, smoothed.
 */
static Canvas *shownImage(double ds)
{
	WMSize size = WMGetViewSize(ed.image.view);
	int fx0 = ed.frameX, fy0 = ed.frameY, fx1 = ed.frameX + ed.frameW, fy1 = ed.frameY + ed.frameH;
	int x0, y0, x1, y1;
	double z = ed.zoom;
	unsigned dw, dh;
	Canvas *full;
	RImage *part, *scaled;

	x0 = (int)fmax(fx0, floor((0 - ed.offX) / z));
	y0 = (int)fmax(fy0, floor((0 - ed.offY) / z));
	x1 = (int)fmin(fx1, ceil(((int)size.width - ed.offX) / z));
	y1 = (int)fmin(fy1, ceil(((int)size.height - ed.offY) / z));
	if (x1 <= x0 || y1 <= y0)
		return NULL;
	dw = (unsigned)fmax(1, (x1 - x0) * z * ds + 0.5);
	dh = (unsigned)fmax(1, (y1 - y0) * z * ds + 0.5);
	if (ed.shown && ed.shownGeneration == ed.generation && ed.shown->width == dw && ed.shown->height == dh &&
	    ed.shownScale == ds && ed.shownZoom == z && ed.shownX0 == x0 && ed.shownY0 == y0 && ed.shownX1 == x1 &&
	    ed.shownY1 == y1)
		return ed.shown;
	if (ed.shown)
		canvas_destroy(ed.shown);
	ed.shown = NULL;
	full = paint_doc_render(ed.doc, ed.scr);
	if (full == NULL)
		return NULL;
	part = imagePart(full, x0, y0, x1, y1);
	if (part == NULL)
		return NULL;
	if ((int)dw == part->width && (int)dh == part->height)
		scaled = RRetainImage(part);
	else if (z * ds >= 1)
		scaled = RScaleImage(part, dw, dh);
	else
		scaled = RSmoothScaleImage(part, dw, dh);
	RReleaseImage(part);
	if (scaled == NULL)
		return NULL;
	ed.shown = paint_canvas_from_image(scaled);
	RReleaseImage(scaled);
	ed.shownGeneration = ed.generation;
	ed.shownScale = ds;
	ed.shownZoom = z;
	ed.shownX0 = x0;
	ed.shownY0 = y0;
	ed.shownX1 = x1;
	ed.shownY1 = y1;
	return ed.shown;
}

static int viewX(double ix)
{
	return ed.offX + (int)floor(ix * ed.zoom + 0.5);
}

static int viewY(double iy)
{
	return ed.offY + (int)floor(iy * ed.zoom + 0.5);
}

/* the crop shown: what is outside it darkened */
static void paintCrop(WMPainter *p, const Paint *crop)
{
	int ix0 = viewX(ed.frameX), iy0 = viewY(ed.frameY);
	int ix1 = viewX(ed.frameX + ed.frameW), iy1 = viewY(ed.frameY + ed.frameH);
	int x0, y0, x1, y1;

	if (crop->applied && ed.tool != TOOL_CROP)
		return;	/* the image is cut to it already */
	x0 = (int)fmax(ix0, viewX(fmin(crop->x0, crop->x1)));
	y0 = (int)fmax(iy0, viewY(fmin(crop->y0, crop->y1)));
	x1 = (int)fmin(ix1, viewX(fmax(crop->x0, crop->x1)));
	y1 = (int)fmin(iy1, viewY(fmax(crop->y0, crop->y1)));
	if (x1 <= x0 || y1 <= y0)
		return;
	WMPaintFillRect(p, ed.dim, ix0, iy0, (unsigned)(ix1 - ix0), (unsigned)(y0 - iy0));
	WMPaintFillRect(p, ed.dim, ix0, y1, (unsigned)(ix1 - ix0), (unsigned)(iy1 - y1));
	WMPaintFillRect(p, ed.dim, ix0, y0, (unsigned)(x0 - ix0), (unsigned)(y1 - y0));
	WMPaintFillRect(p, ed.dim, x1, y0, (unsigned)(ix1 - x1), (unsigned)(y1 - y0));
	/* white, dark just outside: seen on any picture */
	WMPaintRect(p, ed.shadow, x0 - 1, y0 - 1, (unsigned)(x1 - x0 + 2), (unsigned)(y1 - y0 + 2));
	WMPaintRect(p, ed.cropEdge, x0, y0, (unsigned)(x1 - x0), (unsigned)(y1 - y0));
	if (ed.tool == TOOL_CROP && ed.drawing == NULL) {
		/* the handles: the corners and the middles of the edges, to drag */
		int xs[3] = { x0, (x0 + x1) / 2, x1 }, ys[3] = { y0, (y0 + y1) / 2, y1 }, i, j, r = HANDLE_SIZE / 2;

		for (j = 0; j < 3; j++)
			for (i = 0; i < 3; i++) {
				if (i == 1 && j == 1)
					continue;
				WMPaintFillRect(p, ed.shadow, xs[i] - r - 1, ys[j] - r - 1, HANDLE_SIZE + 2, HANDLE_SIZE + 2);
				WMPaintFillRect(p, ed.cropEdge, xs[i] - r, ys[j] - r, HANDLE_SIZE, HANDLE_SIZE);
			}
	}
}

/*
 * Where the next letter goes: in the text's color, edged in the contrasting
 * one as the letters are, seen on any picture; as thick as the letters'
 * strokes. A bar before the letter, a line under it or a block over it
 * (CaretShape); at the end of a line, a space's width.
 */
static void paintCaret(WMPainter *p, const Paint *t)
{
	WMFont *font = paint_font(ed.scr, t->font, (int)(t->size * ed.zoom + 0.5));
	const char *text = t->text ? t->text : "", *line = text, *c, *next;
	size_t at = WMIN(ed.typedAt, strlen(text));
	int lines = 0, x, y, h, w, cw, nlen;
	uint32_t ink = t->color | 0xff000000u;
	WMColor *fill, *edge;

	if (font == NULL || !ed.textCaretOn)
		return;
	for (c = text; c < text + at; c++)
		if (*c == '\n') {
			lines++;
			line = c + 1;
		}
	h = (int)WMFontHeight(font);
	x = viewX(t->x0) + WMWidthOfString(font, line, (int)(text + at - line));
	y = viewY(t->y0) + lines * h;
	w = WMAX(2, (int)(t->size * ed.zoom / 10 + 0.5));
	next = text + at;
	nlen = *next && *next != '\n' ? (int)(paint_text_next(t, at) - at) : 0;
	cw = nlen ? WMWidthOfString(font, next, nlen) : WMWidthOfString(font, " ", 1);
	cw = WMAX(cw, w * 2);
	fill = paint_color(ed.scr, ink);
	edge = paint_color(ed.scr, paint_contrast(ink));
	switch (ed.cfg.caretShape) {
	case SHOT_CARET_UNDERLINE:
		WMPaintFillRect(p, edge, x - 1, y + h - w - 1, (unsigned)cw + 2, (unsigned)w + 2);
		WMPaintFillRect(p, fill, x, y + h - w, (unsigned)cw, (unsigned)w);
		break;
	case SHOT_CARET_BLOCK: {
		/* see-through: the letter under it still read */
		WMColor *glass = paint_color(ed.scr, (ink & 0xffffff) | 0x70000000u);

		WMPaintRect(p, edge, x - 1, y - 1, (unsigned)cw + 1, (unsigned)h + 1);
		WMPaintFillRect(p, glass, x, y, (unsigned)cw, (unsigned)h);
		WMReleaseColor(glass);
		break;
	}
	default:
		WMPaintFillRect(p, edge, x - w / 2 - 1, y - 1, (unsigned)w + 2, (unsigned)h + 2);
		WMPaintFillRect(p, fill, x - w / 2, y, (unsigned)w, (unsigned)h);
		break;
	}
	WMReleaseColor(fill);
	WMReleaseColor(edge);
}

/* the box of the selected paint: a light line on a dark one, seen on any picture */
static void paintSelection(WMPainter *p, const Paint *sel)
{
	double x0, y0, x1, y1;
	int vx0, vy0, vx1, vy1;

	paint_bounds(sel, ed.scr, &x0, &y0, &x1, &y1);
	vx0 = viewX(x0) - 3;
	vy0 = viewY(y0) - 3;
	vx1 = viewX(x1) + 3;
	vy1 = viewY(y1) + 3;
	WMPaintRect(p, ed.shadow, vx0 - 1, vy0 - 1, (unsigned)(vx1 - vx0 + 2), (unsigned)(vy1 - vy0 + 2));
	WMPaintRect(p, ed.cropEdge, vx0, vy0, (unsigned)(vx1 - vx0), (unsigned)(vy1 - vy0));
}

/* the size of the brush around the pointer */
static void paintRing(WMPainter *p)
{
	double r = paintSize(ed.tool) * ed.zoom / 2;
	int i, n = 32, px = 0, py = 0;

	if (r < 2)
		return;
	for (i = 0; i <= n; i++) {
		double t = 2 * M_PI * i / n;
		int x = ed.pointerX + (int)floor(r * cos(t) + 0.5), y = ed.pointerY + (int)floor(r * sin(t) + 0.5);

		if (i > 0) {
			WMPaintLine(p, ed.shadow, px + 1, py + 1, x + 1, y + 1);
			WMPaintLine(p, ed.cropEdge, px, py, x, y);
		}
		px = x;
		py = y;
	}
}

static Bool ringShown(void)
{
	return ed.pointerIn && !ed.drawing && !ed.panning &&
	       (ed.tool == TOOL_BRUSH || ed.tool == TOOL_HIGHLIGHT || ed.tool == TOOL_LINE || ed.tool == TOOL_ARROW);
}

static void paintImage(WMView *view, WMPainter *p, void *data)
{
	WMSize size = WMGetViewSize(view);
	double ds = WMPainterDeviceScale(p), z;
	const Paint *live = ed.drawing ? ed.drawing : ed.typing ? ed.typing : ed.moving;
	const Paint *crop = NULL, *sel;
	Canvas *shown;
	int i, x, y;

	(void)data;
	WMPaintFillRect(p, ed.back, 0, 0, size.width, size.height);
	fit();
	shown = shownImage(ds);
	if (shown == NULL)
		return;
	z = ed.zoom * ds;
	x = viewX(ed.shownX0);
	y = viewY(ed.shownY0);
	if (live && live->tool != TOOL_CROP) {
		/* the paint being made, over a copy */
		Canvas *tmp = canvas_create(shown->width, shown->height);

		if (tmp) {
			memcpy(tmp->pixels, shown->pixels, (size_t)shown->width * shown->height * sizeof(uint32_t));
			paint_draw(tmp, live, z, -ed.shownX0 * z, -ed.shownY0 * z, ed.scr);
			WMPaintDeviceARGB(p, tmp->pixels, tmp->width, tmp->height, tmp->width, x, y);
			canvas_destroy(tmp);
		}
	} else {
		WMPaintDeviceARGB(p, shown->pixels, shown->width, shown->height, shown->width, x, y);
	}
	if (live && live->tool == TOOL_CROP)
		crop = live;
	if (ed.cropEdit)
		crop = ed.cropEdit;
	for (i = ed.doc->count - 1; crop == NULL && i >= 0; i--)
		if (ed.doc->paints[i]->tool == TOOL_CROP)
			crop = ed.doc->paints[i];
	if (crop)
		paintCrop(p, crop);
	if (ed.typing)
		paintCaret(p, ed.typing);
	sel = ed.moving ? ed.moving : selectedPaint();
	if (sel && !ed.typing)
		paintSelection(p, sel);
	if (ringShown())
		paintRing(p);
}

static void imageX(int vx, int vy, double *ix, double *iy)
{
	*ix = (vx - ed.offX) / ed.zoom;
	*iy = (vy - ed.offY) / ed.zoom;
}

/* --- drawing ------------------------------------------------------------------------------- */

/* --- the caret of a text being typed ------------------------------------------------------ */

static void blinkTextCaret(void *data)
{
	(void)data;
	ed.textCaretOn = !ed.textCaretOn;
	ed.textCaretTimer = WMAddTimerHandler(CARET_BLINK_MS, blinkTextCaret, NULL);
	WMRedisplayView(ed.image.view);
}

/* seen at once, after a key or a click, as in a field; then it blinks (CaretBlink) */
static void showTextCaret(void)
{
	ed.textCaretOn = True;
	if (ed.textCaretTimer)
		WMDeleteTimerHandler(ed.textCaretTimer);
	ed.textCaretTimer = ed.cfg.caretBlink ? WMAddTimerHandler(CARET_BLINK_MS, blinkTextCaret, NULL) : NULL;
}

static void stopTextCaret(void)
{
	if (ed.textCaretTimer)
		WMDeleteTimerHandler(ed.textCaretTimer);
	ed.textCaretTimer = NULL;
	ed.textCaretOn = False;
}

/* the text typed from here, the caret after its last letter */
static void startTyping(Paint *t)
{
	ed.typing = t;
	ed.typedAt = t->text ? strlen(t->text) : 0;
	showTextCaret();
}

/* the font of the typed text at the image's own size: where its letters are, in pixels of the image */
static WMFont *typedFont(void)
{
	return paint_font(ed.scr, ed.typing->font, (int)(ed.typing->size + 0.5));
}

/* in the line starting at line (len bytes), the letter's start nearest to x pixels from its left */
static size_t offsetAtX(WMFont *font, const char *line, size_t len, double x)
{
	size_t at = 0, best = 0;
	double bestD = fabs(x);

	while (at < len) {
		do
			at++;
		while (at < len && ((unsigned char)line[at] & 0xc0) == 0x80);
		if (fabs(WMWidthOfString(font, line, (int)at) - x) < bestD) {
			bestD = fabs(WMWidthOfString(font, line, (int)at) - x);
			best = at;
		}
	}
	return best;
}

/* the start of the line number n of the text, and its length; False: it has fewer */
static Bool textLine(const char *text, int n, const char **start, size_t *len)
{
	const char *nl;

	for (; n > 0 && text; n--)
		text = (nl = strchr(text, '\n')) ? nl + 1 : NULL;
	if (text == NULL)
		return False;
	*start = text;
	*len = (nl = strchr(text, '\n')) ? (size_t)(nl - text) : strlen(text);
	return True;
}

/* the caret to the line above (-1) or under (1), as far from the left as it was */
static void caretToLine(int delta)
{
	const char *text = ed.typing->text ? ed.typing->text : "", *c, *start;
	WMFont *font = typedFont();
	size_t len;
	int line = 0;
	const char *lineStart = text;

	if (font == NULL)
		return;
	for (c = text; c < text + ed.typedAt; c++)
		if (*c == '\n') {
			line++;
			lineStart = c + 1;
		}
	if (line + delta < 0) {
		ed.typedAt = 0;
		return;
	}
	if (!textLine(text, line + delta, &start, &len)) {
		ed.typedAt = strlen(text);
		return;
	}
	ed.typedAt = (size_t)(start - text) +
		     offsetAtX(font, start, len, WMWidthOfString(font, lineStart, (int)(text + ed.typedAt - lineStart)));
}

/* a click at (ix, iy), pixels of the image, on the text typed: the caret there; False: outside it */
static Bool caretAtPoint(double ix, double iy)
{
	double x0, y0, x1, y1, slack = 4 / ed.zoom;
	const char *start;
	size_t len;
	WMFont *font;
	int line;

	paint_bounds(ed.typing, ed.scr, &x0, &y0, &x1, &y1);
	if (ix < x0 - slack || ix > x1 + slack || iy < y0 - slack || iy > y1 + slack || (font = typedFont()) == NULL)
		return False;
	line = (int)floor((iy - ed.typing->y0) / WMFontHeight(font));
	if (!textLine(ed.typing->text ? ed.typing->text : "", WMAX(line, 0), &start, &len))
		return False;
	ed.typedAt = (size_t)(start - ed.typing->text) + offsetAtX(font, start, len, ix - ed.typing->x0);
	showTextCaret();
	WMRedisplayView(ed.image.view);
	return True;
}

static void endTyping(void)
{
	Paint *t = ed.typing;
	int index = ed.retyped;

	if (t == NULL)
		return;
	stopTextCaret();
	ed.typing = NULL;
	ed.retyped = -1;
	paint_doc_hide(ed.doc, -1);
	if (index >= 0) {
		/* a text typed again: replaced, or removed when it was emptied */
		if (paint_is_empty(t)) {
			paint_free(t);
			paint_doc_remove(ed.doc, index);
			ed.selected = -1;
		} else {
			paint_doc_replace(ed.doc, index, t);
		}
		changed();
	} else if (paint_is_empty(t)) {
		paint_free(t);
		WMRedisplayView(ed.image.view);
	} else {
		paint_doc_commit(ed.doc, t);
		changed();
	}
}

/* the end of the drag where the pointer is: Shift squares it, Ctrl centers it on the start */
static void dragTo(double ix, double iy, unsigned state)
{
	Paint *d = ed.drawing;
	double dx = ix - ed.startX, dy = iy - ed.startY;

	if (d->tool == TOOL_BRUSH || d->tool == TOOL_HIGHLIGHT) {
		paint_add_point(d, ix, iy);
		return;
	}
	if (d->tool == TOOL_STEP) {
		d->x0 = d->x1 = ix;	/* the disc follows the pointer until it is let go */
		d->y0 = d->y1 = iy;
		return;
	}
	if ((state & ShiftMask) && d->tool != TOOL_ARROW && d->tool != TOOL_LINE) {
		double m = fmax(fabs(dx), fabs(dy));

		dx = dx < 0 ? -m : m;
		dy = dy < 0 ? -m : m;
	}
	if ((state & ControlMask) && d->tool != TOOL_ARROW && d->tool != TOOL_LINE) {
		d->x0 = ed.startX - dx;
		d->y0 = ed.startY - dy;
	} else {
		d->x0 = ed.startX;
		d->y0 = ed.startY;
	}
	d->x1 = ed.startX + dx;
	d->y1 = ed.startY + dy;
}

/* a text typed again, where it is, as it was */
static void retype(int index)
{
	startTyping(paint_copy(ed.doc->paints[index]));
	ed.retyped = index;
	paint_doc_hide(ed.doc, index);
	ed.generation++;
	WMRedisplayView(ed.image.view);
}

static void selectAt(double ix, double iy, unsigned long when)
{
	int hit = paint_doc_hit(ed.doc, ed.scr, ix, iy, 4 / ed.zoom);
	const Paint *sel;

	if (hit >= 0 && hit == ed.lastClicked && when - ed.lastClick < DOUBLE_CLICK_MS &&
	    ed.doc->paints[hit]->tool == TOOL_TEXT) {
		ed.selected = hit;
		retype(hit);
		return;
	}
	ed.lastClick = when;
	ed.lastClicked = hit;
	ed.selected = hit;
	if (hit < 0) {
		WMRedisplayView(ed.image.view);
		return;
	}
	/* moved by a copy; the paint itself left out of the picture meanwhile */
	sel = ed.doc->paints[hit];
	ed.moving = paint_copy(sel);
	ed.lastX = ix;
	ed.lastY = iy;
	paint_doc_hide(ed.doc, hit);
	ed.generation++;
	/* the buttons show what it is */
	ed.fillShape = sel->fill;
	WMSetButtonSelected(ed.fill, sel->fill);
	if (sel->tool == TOOL_TEXT) {
		ed.outlined = sel->outline;
		WMSetButtonSelected(ed.outline, sel->outline);
	}
	showSize();
	WMRedisplayView(ed.image.view);
}

static void finishMove(void)
{
	Paint *m = ed.moving;
	const Paint *was;

	ed.moving = NULL;
	if (m == NULL)
		return;
	paint_doc_hide(ed.doc, -1);
	ed.generation++;
	was = ed.doc->paints[ed.selected];
	if (fabs(m->x0 - was->x0) > 0.01 || fabs(m->y0 - was->y0) > 0.01) {
		paint_doc_replace(ed.doc, ed.selected, m);
		changed();
	} else {
		paint_free(m);
		WMRedisplayView(ed.image.view);
	}
}

/*
 * The crop, with the crop tool (marked or applied): its handles and edges
 * (GRAB_ edges) or inside it (GRAB_MOVE) under (ix, iy); 0: none.
 */
static int cropGrabAt(double ix, double iy, int *index)
{
	int i = editableCrop(), g = 0;
	double slack = (HANDLE_SIZE / 2 + 3) / ed.zoom, x0, y0, x1, y1;
	const Paint *c;

	if (i < 0)
		return 0;
	c = ed.doc->paints[i];
	x0 = fmax(ed.frameX, fmin(c->x0, c->x1));
	y0 = fmax(ed.frameY, fmin(c->y0, c->y1));
	x1 = fmin(ed.frameX + ed.frameW, fmax(c->x0, c->x1));
	y1 = fmin(ed.frameY + ed.frameH, fmax(c->y0, c->y1));
	if (ix < x0 - slack || ix > x1 + slack || iy < y0 - slack || iy > y1 + slack)
		return 0;
	if (fabs(ix - x0) <= slack)
		g |= GRAB_LEFT;
	else if (fabs(ix - x1) <= slack)
		g |= GRAB_RIGHT;
	if (fabs(iy - y0) <= slack)
		g |= GRAB_TOP;
	else if (fabs(iy - y1) <= slack)
		g |= GRAB_BOTTOM;
	if (g == 0)
		g = GRAB_MOVE;
	*index = i;
	return g;
}

static WMCursorShape cropCursor(int g)
{
	if (g == GRAB_LEFT || g == GRAB_RIGHT)
		return WCResizeH;
	if (g == GRAB_TOP || g == GRAB_BOTTOM)
		return WCResizeV;
	return g ? WCMove : WCCrosshair;
}

/* a copy of the crop marked, its corners in order, within the part shown, to drag */
static Bool startCropEdit(double ix, double iy)
{
	int index, g = cropGrabAt(ix, iy, &index);
	const Paint *c;
	Paint *e;

	if (g == 0) {
		/* outside it: drawn again from here, in its place (one crop at a time) */
		if ((index = editableCrop()) < 0)
			return False;
		g = GRAB_NEW;
	}
	c = ed.doc->paints[index];
	e = paint_copy(c);
	if (g == GRAB_NEW) {
		e->x0 = e->x1 = fmin(ed.frameX + ed.frameW, fmax(ed.frameX, ix));
		e->y0 = e->y1 = fmin(ed.frameY + ed.frameH, fmax(ed.frameY, iy));
	} else {
		e->x0 = fmax(ed.frameX, fmin(c->x0, c->x1));
		e->y0 = fmax(ed.frameY, fmin(c->y0, c->y1));
		e->x1 = fmin(ed.frameX + ed.frameW, fmax(c->x0, c->x1));
		e->y1 = fmin(ed.frameY + ed.frameH, fmax(c->y0, c->y1));
	}
	ed.cropEdit = e;
	ed.cropIndex = index;
	ed.cropGrab = g;
	ed.grabX = ix;
	ed.grabY = iy;
	setCursor(cropCursor(g));
	return True;
}

static void dragCrop(double ix, double iy)
{
	Paint *e = ed.cropEdit;
	double fx0 = ed.frameX, fy0 = ed.frameY, fx1 = ed.frameX + ed.frameW, fy1 = ed.frameY + ed.frameH;

	ix = fmin(fx1, fmax(fx0, ix));
	iy = fmin(fy1, fmax(fy0, iy));
	if (ed.cropGrab == GRAB_NEW) {
		e->x1 = ix;
		e->y1 = iy;
		return;
	}
	if (ed.cropGrab == GRAB_MOVE) {
		/* the whole of it, kept inside the picture */
		double dx = ix - ed.grabX, dy = iy - ed.grabY;

		dx = fmin(fx1 - e->x1, fmax(fx0 - e->x0, dx));
		dy = fmin(fy1 - e->y1, fmax(fy0 - e->y0, dy));
		e->x0 += dx;
		e->x1 += dx;
		e->y0 += dy;
		e->y1 += dy;
		ed.grabX += dx;
		ed.grabY += dy;
		return;
	}
	/* an edge or a corner: never past the other edge */
	if (ed.cropGrab & GRAB_LEFT)
		e->x0 = fmin(ix, e->x1 - 1);
	if (ed.cropGrab & GRAB_RIGHT)
		e->x1 = fmax(ix, e->x0 + 1);
	if (ed.cropGrab & GRAB_TOP)
		e->y0 = fmin(iy, e->y1 - 1);
	if (ed.cropGrab & GRAB_BOTTOM)
		e->y1 = fmax(iy, e->y0 + 1);
}

/* the crop adjusted: a change undone like any, or nothing when it did not move */
static void finishCropEdit(void)
{
	Paint *e = ed.cropEdit;
	const Paint *c = ed.doc->paints[ed.cropIndex];
	double x0 = fmin(e->x0, e->x1), y0 = fmin(e->y0, e->y1), x1 = fmax(e->x0, e->x1), y1 = fmax(e->y0, e->y1);

	ed.cropEdit = NULL;
	if (x1 - x0 < 1 || y1 - y0 < 1) {
		paint_free(e);	/* a click outside it: left as it was */
		WMRedisplayView(ed.image.view);
		return;
	}
	if (e->applied) {
		/* in whole pixels, as a crop is applied */
		x0 = floor(x0);
		y0 = floor(y0);
		x1 = ceil(x1);
		y1 = ceil(y1);
	}
	e->x0 = x0;
	e->y0 = y0;
	e->x1 = x1;
	e->y1 = y1;
	if (fabs(e->x0 - fmin(c->x0, c->x1)) < 0.01 && fabs(e->y0 - fmin(c->y0, c->y1)) < 0.01 &&
	    fabs(e->x1 - fmax(c->x0, c->x1)) < 0.01 && fabs(e->y1 - fmax(c->y0, c->y1)) < 0.01) {
		paint_free(e);
		WMRedisplayView(ed.image.view);
		return;
	}
	paint_doc_replace(ed.doc, ed.cropIndex, e);
	changed();
}

static void startPaint(double ix, double iy, unsigned long when)
{
	/* a click in the text being typed: the caret there */
	if (ed.typing && caretAtPoint(ix, iy))
		return;
	endTyping();
	ed.startX = ix;
	ed.startY = iy;
	if (ed.tool == TOOL_CROP && startCropEdit(ix, iy))
		return;
	if (ed.tool == TOOL_SELECT) {
		selectAt(ix, iy, when);
		return;
	}
	if (ed.tool == TOOL_TEXT) {
		startTyping(paint_new(TOOL_TEXT, currentColor(), paintSize(TOOL_TEXT), 0, ix, iy));
		refont(ed.typing);
		WMRedisplayView(ed.image.view);
		return;
	}
	ed.drawing = paint_new(ed.tool, ed.tool == TOOL_CROP ? 0 : currentColor(), paintSize(ed.tool), ed.fillShape, ix,
			       iy);
	if (ed.tool == TOOL_STEP) {
		refont(ed.drawing);
		ed.drawing->number = paint_doc_next_step(ed.doc);
		ed.drawing->color |= 0xff000000u;	/* a step is never see-through */
	}
}

static void moveTo(double ix, double iy, unsigned state)
{
	if (ed.cropEdit) {
		dragCrop(ix, iy);
	} else if (ed.moving) {
		paint_move(ed.moving, ix - ed.lastX, iy - ed.lastY);
		ed.lastX = ix;
		ed.lastY = iy;
	} else if (ed.drawing) {
		dragTo(ix, iy, state);
	}
}

static void finishPaint(void)
{
	Paint *d = ed.drawing;

	if (ed.cropEdit) {
		finishCropEdit();
		return;
	}
	if (ed.moving) {
		finishMove();
		return;
	}
	ed.drawing = NULL;
	if (d == NULL)
		return;
	if (paint_is_empty(d)) {
		paint_free(d);
		WMRedisplayView(ed.image.view);
		return;
	}
	paint_doc_commit(ed.doc, d);
	changed();
}

static void wheel(unsigned button, int vx, int vy, unsigned state)
{
	double step = 48;

	if (state & ControlMask) {
		if (button == Button4)
			zoomAt(1.25, vx, vy);
		else if (button == Button5)
			zoomAt(1 / 1.25, vx, vy);
		return;
	}
	if (button == Button6 || (button == Button4 && (state & ShiftMask)))
		scrollBy(step, 0);
	else if (button == Button7 || (button == Button5 && (state & ShiftMask)))
		scrollBy(-step, 0);
	else if (button == Button4)
		scrollBy(0, step);
	else if (button == Button5)
		scrollBy(0, -step);
}

static void imageEvents(WMEvent *ev, void *data)
{
	double ix, iy;

	(void)data;
	switch (ev->type) {
	case ButtonPress:
		endSizeEdit(True);	/* the size typed, taken */
		if (ev->button == Button1) {
			imageX(ev->x, ev->y, &ix, &iy);
			startPaint(ix, iy, ev->time);
			WMSetFocusToView(ed.image.view);
		} else if (ev->button == Button2) {
			ed.panning = True;
			ed.panFromX = ev->x;
			ed.panFromY = ev->y;
			setCursor(WCMove);
		} else if (ev->button >= Button4 && ev->button <= Button7) {
			wheel(ev->button, ev->x, ev->y, ev->state);
		}
		break;
	case MotionNotify:
		ed.pointerX = ev->x;
		ed.pointerY = ev->y;
		ed.pointerIn = True;
		if (ed.panning && (ev->state & Button2Mask)) {
			scrollBy(ev->x - ed.panFromX, ev->y - ed.panFromY);
			ed.panFromX = ev->x;
			ed.panFromY = ev->y;
		} else if ((ev->state & Button1Mask) && (ed.drawing || ed.moving || ed.cropEdit)) {
			imageX(ev->x, ev->y, &ix, &iy);
			moveTo(ix, iy, ev->state);
			WMRedisplayView(ed.image.view);
		} else if (ed.tool == TOOL_SELECT) {
			imageX(ev->x, ev->y, &ix, &iy);
			setCursor(paint_doc_hit(ed.doc, ed.scr, ix, iy, 4 / ed.zoom) >= 0 ? WCMove : WCDefault);
		} else if (ed.tool == TOOL_CROP && !(ev->state & Button1Mask)) {
			int index;

			imageX(ev->x, ev->y, &ix, &iy);
			setCursor(cropCursor(cropGrabAt(ix, iy, &index)));
		} else if (ringShown()) {
			WMRedisplayView(ed.image.view);
		}
		break;
	case ButtonRelease:
		if (ev->button == Button1 && (ed.drawing || ed.moving || ed.cropEdit)) {
			imageX(ev->x, ev->y, &ix, &iy);
			moveTo(ix, iy, ev->state);
			finishPaint();
		} else if (ev->button == Button2 && ed.panning) {
			ed.panning = False;
			toolCursor();
		}
		break;
	case LeaveNotify:
		ed.pointerIn = False;
		WMRedisplayView(ed.image.view);
		break;
	}
}

void shot_editor_drag(PaintTool tool, double x0, double y0, double x1, double y1)
{
	PaintTool before = ed.tool;
	int i;

	fit();	/* the zoom the slack of the select tool is measured by */
	ed.tool = tool;
	startPaint(x0, y0, 0);
	if (ed.drawing || ed.moving || ed.cropEdit) {
		for (i = 1; i <= 8; i++)
			moveTo(x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8, 0);
		finishPaint();
	}
	if (tool != TOOL_SELECT)
		ed.tool = before;	/* the selection stays chosen, for the keys that follow */
}

void shot_editor_type_size(const char *text, int open)
{
	startSizeEdit();
	for (; *text; text++) {
		char c[2] = { *text, 0 };

		sizeKey((unsigned char)*text, c);
	}
	if (!open)
		sizeKey(WK_Return, "\r");
}

int shot_editor_size(void)
{
	return textSized(sizedTool()) ? ed.textSize : ed.lineSize;
}

void shot_editor_wheel(int up, double x, double y, unsigned state)
{
	fit();
	wheel(up ? Button4 : Button5, viewX(x), viewY(y), state);
}

/* --- the actions --------------------------------------------------------------------------- */

static RImage *finalImage(void)
{
	endTyping();
	return paint_doc_image(ed.doc, ed.scr);
}

static void quit(void)
{
	if (ed.cfg.autoSave && (ed.dirty || ed.savedPath == NULL)) {
		RImage *img = finalImage();
		char *path = ed.opt.outputFile ? wstrdup(ed.opt.outputFile) : shot_config_new_path(&ed.cfg);
		const char *error = NULL;

		if (img && path && shot_save_image(img, path, &ed.cfg, &error) && ed.cfg.notify && strcmp(path, "-") != 0)
			shot_notify_saved(path, img);
		if (img)
			RReleaseImage(img);
		wfree(path);
	}
	exit(0);
}

/* byName: the format of the file's extension (Save As), not the one of -t */
static void saveTo(const char *path, Bool byName)
{
	RImage *img = finalImage();
	const char *error = NULL;
	ShotConfig cfg = ed.cfg;
	char *msg;

	if (byName)
		cfg.format = NULL;
	if (img == NULL || !shot_save_image(img, path, &cfg, &error)) {
		msg = wstrprintf(_("not saved: %s"), error ? _(error) : _("no image"));
		showStatus(msg);
		wfree(msg);
		if (img)
			RReleaseImage(img);
		return;
	}
	wfree(ed.savedPath);
	ed.savedPath = wstrdup(path);
	ed.dirty = False;
	if (ed.opt.printPath && strcmp(path, "-") != 0) {
		printf("%s\n", path);
		fflush(stdout);
	}
	if (ed.cfg.notify && strcmp(path, "-") != 0)
		shot_notify_saved(path, img);
	RReleaseImage(img);
	msg = wstrprintf(_("saved: %s"), path);
	showStatus(msg);
	wfree(msg);
	if (ed.cfg.earlyExit)
		exit(0);
}

static void save(void)
{
	char *path;

	if (ed.opt.outputFile) {
		saveTo(ed.opt.outputFile, False);
		return;
	}
	path = shot_config_new_path(&ed.cfg);
	if (path)
		saveTo(path, False);
	wfree(path);
}

static void saveAs(void)
{
	WMSavePanel *panel = WMGetSavePanel(ed.scr);
	char *path = shot_config_new_path(&ed.cfg), *dir = path ? wstrdup(path) : NULL, *slash, *name;

	slash = dir ? strrchr(dir, '/') : NULL;
	if (slash)
		*slash = 0;
	if (WMRunModalFilePanelForDirectory(panel, ed.win, dir ? dir : ".", _("Save Screenshot As"), NULL)) {
		name = WMGetFilePanelFileName(panel);
		if (name && *name) {
			/* a name without .png, .jpg, .jpeg or .ppm: the format of the settings */
			const char *dot = strrchr(name, '.'), *format = shot_format_of(&ed.cfg, NULL);
			char *full = dot && strchr(dot, '/') == NULL && shot_format_named(dot + 1) ?
					     wstrdup(name) :
					     wstrconcat(name, strcmp(format, "jpeg") == 0 ? ".jpg" :
							      strcmp(format, "ppm") == 0 ? ".ppm" : ".png");

			saveTo(full, True);
			wfree(full);
		}
		wfree(name);
	}
	wfree(dir);
	wfree(path);
}

static void copy(void)
{
	RImage *img = finalImage();
	const char *error = NULL;
	int r;

	if (img == NULL)
		return;
	r = shot_copy_png(img, ed.image.view, &error);
	RReleaseImage(img);
	if (r == 0) {
		char *msg = wstrprintf(_("not copied: %s"), error ? _(error) : "?");

		showStatus(msg);
		wfree(msg);
		return;
	}
	showStatus(r == 2 ? _("copied (paste it before closing wmshot)") : _("copied to the clipboard"));
	if (ed.cfg.earlyExit && r == 1)
		exit(0);
}

/* the text in the picture (tesseract) on the clipboard */
static void copyText(void)
{
	RImage *img = finalImage();
	const char *error = NULL;
	char *text = img ? shot_read_text(img, &ed.cfg, &error) : NULL, *msg;
	int r;

	if (img)
		RReleaseImage(img);
	if (text == NULL) {
		msg = wstrprintf(_("no text: %s"), error ? _(error) : "?");
		showStatus(msg);
		wfree(msg);
		return;
	}
	r = shot_copy_data((const unsigned char *)text, strlen(text), "text/plain;charset=utf-8", ed.image.view, &error);
	msg = r ? wstrprintf(_("text copied: %zu characters"), strlen(text)) : wstrprintf(_("not copied: %s"), _(error));
	showStatus(msg);
	wfree(msg);
	wfree(text);
}

/* the picture in a window of its own, kept over the others */
static void pinPicture(void)
{
	RImage *img = finalImage();
	const char *error = NULL;

	if (img == NULL)
		return;
	showStatus(shot_pin_apart(img, &error) ? _("pinned over the windows") : _("not pinned"));
	RReleaseImage(img);
}

/* saved (when it is not yet, or changed since), then given to ShareCommand */
static void share(void)
{
	const char *error = NULL;
	char *msg;
	int early = ed.cfg.earlyExit;

	if (ed.savedPath == NULL || ed.dirty) {
		ed.cfg.earlyExit = 0;	/* shared first */
		save();
		ed.cfg.earlyExit = early;
		if (ed.savedPath == NULL || ed.dirty)
			return;
	}
	if (!shot_share(&ed.cfg, ed.savedPath, &error)) {
		msg = wstrprintf(_("not shared: %s"), error ? _(error) : "?");
		showStatus(msg);
		wfree(msg);
		return;
	}
	showStatus(_("given to the share command"));
	if (early)
		exit(0);
}

static void cancelTyping(void)
{
	if (ed.typing == NULL)
		return;
	stopTextCaret();
	paint_free(ed.typing);
	ed.typing = NULL;
	ed.retyped = -1;
	paint_doc_hide(ed.doc, -1);
	ed.generation++;
	WMRedisplayView(ed.image.view);
}

static void undo(void)
{
	if (ed.typing) {
		cancelTyping();
		return;
	}
	ed.selected = -1;
	if (paint_doc_undo(ed.doc))
		changed();
}

static void redo(void)
{
	ed.selected = -1;
	if (paint_doc_redo(ed.doc))
		changed();
}

static void clearAll(void)
{
	cancelTyping();
	ed.selected = -1;
	if (paint_doc_erase(ed.doc))
		changed();
}

/* Return: the crop marked applied, the image shown cut to it */
static Bool applyCrop(void)
{
	int i = paint_doc_last_crop(ed.doc);

	if (ed.drawing || ed.moving || ed.cropEdit || i < 0)
		return False;
	if (!ed.doc->paints[i]->applied) {
		if (!paint_doc_apply_crop(ed.doc))
			return False;
		ed.selected = -1;
		changed();
	} else if (ed.tool != TOOL_CROP) {
		return False;
	}
	/* done with it: the tool before, the picture cut */
	if (ed.tool == TOOL_CROP)
		setTool(ed.toolBeforeCrop);
	return True;
}

static void deleteSelected(void)
{
	if (selectedPaint() == NULL)
		return;
	paint_doc_remove(ed.doc, ed.selected);
	ed.selected = -1;
	changed();
}

static void nudgeSelected(double dx, double dy)
{
	const Paint *sel = selectedPaint();
	Paint *copy;

	if (sel == NULL)
		return;
	copy = paint_copy(sel);
	paint_move(copy, dx * ed.opt.scale, dy * ed.opt.scale);
	paint_doc_replace(ed.doc, ed.selected, copy);
	changed();
}

static void showPanel(Bool shown)
{
	ed.panelShown = shown;
	if (shown)
		WMMapWidget(ed.toolbar);
	else
		WMUnmapWidget(ed.toolbar);
	WMRelayoutWindow(ed.win);
	WMRedisplayView(ed.image.view);
}

static void toggleOutline(void)
{
	ed.outlined = !ed.outlined;
	WMSetButtonSelected(ed.outline, ed.outlined);
	if (ed.typing) {
		ed.typing->outline = ed.outlined;
		WMRedisplayView(ed.image.view);
	}
	changeSelected(refont);
}

static void fontChosen(void *self, void *data)
{
	char *name = WMGetFontPanelFontName((WMFontPanel *)self);

	(void)data;
	wfree(ed.fontName);
	ed.fontName = name;
	if (ed.typing) {
		paint_set_font(ed.typing, ed.fontName);
		WMRedisplayView(ed.image.view);
	}
	changeSelected(refont);
}

static void chooseFont(void)
{
	WMFontPanel *panel = WMGetFontPanel(ed.scr);

	if (ed.fontName)
		WMSetFontPanelFont(panel, ed.fontName);
	WMSetFontPanelAction(panel, fontChosen, NULL);
	WMShowFontPanel(panel);
}

static void customColorChanged(WMWidget *w, void *data)
{
	RColor c = WMGetRColorFromColor(WMGetColorWellColor((WMColorWell *)w));

	(void)data;
	ed.colors_[COLOR_CUSTOM] = 0xff000000u | (uint32_t)c.red << 16 | (uint32_t)c.green << 8 | c.blue;
	setColor(COLOR_CUSTOM);
}

static void buttonPushed(WMWidget *w, void *data)
{
	int i;

	(void)data;
	for (i = 0; i < TOOL_COUNT; i++)
		if (w == (WMWidget *)ed.tools[i]) {
			endTyping();
			setTool((PaintTool)i);
			return;
		}
	for (i = 0; i < COLOR_CUSTOM; i++)
		if (w == (WMWidget *)ed.colors[i]) {
			setColor(i);
			return;
		}
	if (w == (WMWidget *)ed.minus)
		changeSize(-1, False);
	else if (w == (WMWidget *)ed.plus)
		changeSize(1, False);
	else if (w == (WMWidget *)ed.fill) {
		ed.fillShape = WMGetButtonSelected(ed.fill);
		changeSelected(refill);
	} else if (w == (WMWidget *)ed.translucent) {
		ed.transparent = WMGetButtonSelected(ed.translucent);
		setColor(ed.color);
	} else if (w == (WMWidget *)ed.outline) {
		ed.outlined = !WMGetButtonSelected(ed.outline);	/* toggled back by toggleOutline */
		toggleOutline();
	} else if (w == (WMWidget *)ed.fontB)
		chooseFont();
	else if (w == (WMWidget *)ed.undo)
		undo();
	else if (w == (WMWidget *)ed.redo)
		redo();
	else if (w == (WMWidget *)ed.clear)
		clearAll();
	else if (w == (WMWidget *)ed.copy)
		copy();
	else if (w == (WMWidget *)ed.save)
		save();
	else if (w == (WMWidget *)ed.saveAs)
		saveAs();
	else if (w == (WMWidget *)ed.copyText)
		copyText();
	else if (w == (WMWidget *)ed.pinB)
		pinPicture();
	else if (w == (WMWidget *)ed.shareB)
		share();
}

/* --- the keys ----------------------------------------------------------------------------- */

static Bool typingKey(unsigned keysym, const char *text, unsigned state)
{
	Paint *t = ed.typing;
	const char *s;

	if (t == NULL || (state & (ControlMask | Mod1Mask | Mod4Mask)))
		return False;
	s = t->text ? t->text : "";
	if (ed.typedAt > strlen(s))
		ed.typedAt = strlen(s);
	switch (keysym) {
	case WK_Escape:
		endTyping();
		return True;
	case WK_Return:
	case WK_KP_Enter:
		ed.typedAt = paint_insert_text(t, ed.typedAt, "\n");
		break;
	case WK_BackSpace:
		ed.typedAt = paint_delete_back(t, ed.typedAt);
		break;
	case WK_Delete:
		paint_delete_forward(t, ed.typedAt);
		break;
	case WK_Left:
	case WK_KP_Left:
		ed.typedAt = paint_text_prev(t, ed.typedAt);
		break;
	case WK_Right:
	case WK_KP_Right:
		ed.typedAt = paint_text_next(t, ed.typedAt);
		break;
	case WK_Up:
	case WK_KP_Up:
		caretToLine(-1);
		break;
	case WK_Down:
	case WK_KP_Down:
		caretToLine(1);
		break;
	case WK_Home:
	case WK_KP_Home:
		while (ed.typedAt > 0 && s[ed.typedAt - 1] != '\n')
			ed.typedAt--;
		break;
	case WK_End:
	case WK_KP_End:
		while (s[ed.typedAt] && s[ed.typedAt] != '\n')
			ed.typedAt++;
		break;
	default:
		if (text == NULL || (unsigned char)text[0] < 0x20 || text[0] == 0x7f)
			return False;
		ed.typedAt = paint_insert_text(t, ed.typedAt, text);
		break;
	}
	showTextCaret();
	WMRedisplayView(ed.image.view);
	return True;
}

static Bool controlKey(unsigned keysym, Bool shift)
{
	/* the letter of the key, whatever Ctrl made of its text */
	char k = keysym < 0x80 ? (char)keysym : 0;

	if (k >= 'A' && k <= 'Z')
		k = (char)(k - 'A' + 'a');
	switch (k) {
	case 'z':
		if (shift)
			redo();
		else
			undo();
		return True;
	case 'y':
		redo();
		return True;
	case 's':
		if (shift)
			saveAs();
		else
			save();
		return True;
	case 'c':
		copy();
		return True;
	case 'b':
		showPanel(!ed.panelShown);
		return True;
	case 't':
		copyText();
		return True;
	case 'p':
		pinPicture();
		return True;
	case 'u':
		share();
		return True;
	case 'w':
		quit();
		return True;
	case '=':
	case '+':
		zoomAtCenter(1.25);
		return True;
	case '-':
		zoomAtCenter(1 / 1.25);
		return True;
	case '0':
		fitWindow();
		return True;
	case '1':
		zoomAtCenter(-1.0 / ed.opt.scale);	/* the logical size: as it was on the screen */
		return True;
	}
	return False;
}

static Bool selectionKey(unsigned keysym, double step)
{
	switch (keysym) {
	case WK_Escape:
		unselect();
		return True;
	case WK_Delete:
	case WK_BackSpace:
		deleteSelected();
		return True;
	case WK_Left:
		nudgeSelected(-step, 0);
		return True;
	case WK_Right:
		nudgeSelected(step, 0);
		return True;
	case WK_Up:
		nudgeSelected(0, -step);
		return True;
	case WK_Down:
		nudgeSelected(0, step);
		return True;
	}
	return False;
}

static Bool editorKey(unsigned keysym, const char *text, unsigned state)
{
	Bool shift = (state & ShiftMask) != 0;
	char c = text && text[0] && !text[1] ? text[0] : 0;
	int i;

	if (typingKey(keysym, text, state))
		return True;
	if (state & ControlMask)
		return controlKey(keysym, shift);
	if (state & (Mod1Mask | Mod4Mask))
		return False;
	if (selectedPaint() && selectionKey(keysym, shift ? 10 : 1))
		return True;
	if ((keysym == WK_Return || keysym == WK_KP_Enter) && applyCrop())
		return True;
	if (keysym == WK_Escape || c == 'q') {
		quit();
		return True;
	}
	for (i = 0; i < TOOL_COUNT; i++)
		if (c == toolKeys[i][0]) {
			setTool((PaintTool)i);
			return True;
		}
	switch (c) {
	case 'e':
		setTool(TOOL_TEXT);
		return True;
	case 's':
		setTool(TOOL_RECTANGLE);
		return True;
	case 'R':
		setColor(COLOR_RED);
		return True;
	case 'G':
		setColor(COLOR_GREEN);
		return True;
	case 'B':
		setColor(COLOR_BLUE);
		return True;
	case 'C':
		setColor(COLOR_CUSTOM);
		return True;
	case '-':
	case '_':
		changeSize(-1, False);
		return True;
	case '+':
		changeSize(1, False);
		return True;
	case '=':
		changeSize(0, True);
		return True;
	case 'f':
		ed.fillShape = !ed.fillShape;
		WMSetButtonSelected(ed.fill, ed.fillShape);
		changeSelected(refill);
		return True;
	case 'T':
		ed.transparent = !ed.transparent;
		WMSetButtonSelected(ed.translucent, ed.transparent);
		setColor(ed.color);
		return True;
	case 'O':
		toggleOutline();
		return True;
	case 'F':
		chooseFont();
		return True;
	case 'x':
	case 'k':
		clearAll();
		return True;
	}
	return False;
}

void shot_editor_key(unsigned keysym, const char *text, unsigned state)
{
	editorKey(keysym, text, state);
}

/* the keys of the editor before the widgets see them */
static int hook(WMEvent *ev)
{
	if (ed.win && ev->window == WMWidgetView(ed.win) && ev->type == KeyPress && ed.editingSize) {
		sizeKey(ev->keysym, ev->text);
		return 1;
	}
	/* a click anywhere but on the number, or the window left: the size typed is taken */
	if (ed.editingSize && ((ev->type == ButtonPress && !ed.pointerOnSize) ||
			       (ev->type == FocusOut && ed.win && ev->window == WMWidgetView(ed.win))))
		endSizeEdit(True);
	if (ed.win && ev->window == WMWidgetView(ed.win) && ev->type == KeyPress &&
	    editorKey(ev->keysym, ev->text, ev->state))
		return 1;
	return ed.nextHook ? ed.nextHook(ev) : 0;
}

/* --- the window ---------------------------------------------------------------------------- */

/* the columns of the toolbar a line follows: the divisions of both rows */
static const Bool lineAfter[COLUMNS] = { [1] = True, [3] = True, [6] = True, [9] = True };

/* the column of the toolbar the next cell goes in: a row filled from left to right, then the next */
static WMBox *nextColumn(void)
{
	return ed.columns[ed.ncells % COLUMNS];
}

static void addCell(WMWidget *w, Bool button)
{
	WMAddBoxWidget(nextColumn(), w, True, True);
	ed.cells[ed.ncells].widget = w;
	ed.cells[ed.ncells++].button = button;
}

static WMButton *makeButton(WMBox *box, WMButtonType type, const char *label, const char *tip)
{
	WMButton *b = WMCreateButton(box, type);

	WMSetButtonFont(b, ed.font);
	WMSetButtonText(b, label);
	WMSetButtonAction(b, buttonPushed, NULL);
	WMSetBalloonTextForView(tip, WMWidgetView(b));
	return b;
}

static void setIcon(WMButton *b, const char *icon)
{
	WMPixmap *pix = WMCreateSymbolicIconPixmap(ed.scr, icon, ICON_SIZE);

	if (pix) {
		WMSetButtonImage(b, pix);
		WMReleasePixmap(pix);
	}
}

/* a cell of the toolbar: an icon and its text */
static WMButton *cellButton(WMButtonType type, const char *icon, const char *label, const char *tip)
{
	WMButton *b = makeButton(nextColumn(), type, label, tip);

	WMSetButtonTextAlignment(b, WALeft);
	setIcon(b, icon);
	addCell(b, True);
	return b;
}

/* a cell shared by several small widgets, what it has over their widths shared equally */
static WMBox *cellBox(void)
{
	WMBox *box = WMCreateRowBox(nextColumn());

	WMSetBoxSpacing(box, CELL_GAP);
	addCell(box, False);
	return box;
}

static void addPart(WMBox *box, WMWidget *w, unsigned width)
{
	WMSetWidgetPreferredSize(w, width, 1);
	WMAddBoxWidget(box, w, True, True);
}

/* a part of a cell: an icon alone, its name in the balloon */
static WMButton *partButton(WMBox *box, WMButtonType type, const char *icon, const char *tip)
{
	WMButton *b = makeButton(box, type, NULL, tip);

	setIcon(b, icon);
	WMSetButtonImagePosition(b, WIPImageOnly);
	addPart(box, b, PART_CELL);
	return b;
}

static WMButton *swatchButton(WMBox *box, uint32_t argb, const char *tip)
{
	WMButton *b = makeButton(box, WBTOnOff, NULL, tip);
	RImage *img = RCreateImage(SWATCH, SWATCH, 0);
	RColor c = { (unsigned char)(argb >> 16), (unsigned char)(argb >> 8), (unsigned char)argb, 255 };
	WMPixmap *pix;

	RClearImage(img, &c);
	pix = WMCreatePixmapFromRImage(ed.scr, img, 0);
	RReleaseImage(img);
	WMSetButtonImage(b, pix);
	WMSetButtonImagePosition(b, WIPImageOnly);
	WMReleasePixmap(pix);
	addPart(box, b, SWATCH_CELL);
	return b;
}

/* a line between two divisions of the toolbar, as tall as it */
static void addSeparator(WMBox *toolbar)
{
	WMFrame *line = WMCreateFrame(toolbar);

	WMSetFrameRelief(line, WRGroove);
	WMSetWidgetPreferredSize(line, 2, 1);
	WMAddBoxWidget(toolbar, line, False, True);
}

/*
 * The cells with their icons and texts, or their icons alone: those of a
 * division of the size its largest needs, all of one height, so that the
 * rows line up and no button is larger than its division asks for.
 */
static void setCompact(Bool compact)
{
	unsigned width[COLUMNS] = { 0 }, height = 0;
	WMSize size;
	int i, c, first, last;

	ed.compact = compact;
	for (i = 0; i < ed.ncells; i++) {
		WMWidget *w = ed.cells[i].widget;

		if (ed.cells[i].button)
			WMSetButtonImagePosition(w, compact ? WIPImageOnly : WIPLeft);
		WMSetWidgetPreferredSize(w, 0, 0);
		size = WMGetWidgetPreferredSize(w);
		if (ed.cells[i].button) {
			/* the icon has its margin: the button needs less of its own */
			size.width -= WMButtonTextMargin + GAP;
			height = WMAX(height, size.height);
		}
		c = i % COLUMNS;
		width[c] = WMAX(width[c], size.width);
	}
	for (first = 0; first < COLUMNS; first = last + 1) {
		for (last = first; last < COLUMNS - 1 && !lineAfter[last]; last++)
			width[first] = WMAX(width[first], width[last + 1]);
		for (c = first + 1; c <= last; c++)
			width[c] = width[first];
	}
	for (i = 0; i < ed.ncells; i++)
		WMSetWidgetPreferredSize(ed.cells[i].widget, width[i % COLUMNS], height);
}

/* the texts shown while they fit: called as the toolbar is resized, the window laid out */
static void fitToolbar(Bool always)
{
	Bool compact = WMGetViewSize(WMWidgetView(ed.toolbar)).width < ed.toolbarWidth;

	if (compact == ed.compact && !always)
		return;
	setCompact(compact);
	WMRelayoutBox(ed.toolbar);
}

static void toolbarResized(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	fitToolbar(False);
}

/* the toolbar measured: with the texts, and the icons alone, the least the window asks for */
static void measureToolbar(void)
{
	WMSetWidgetPreferredSize(ed.toolbar, 0, 0);
	setCompact(False);
	ed.toolbarWidth = WMGetWidgetPreferredSize(ed.toolbar).width;
	setCompact(True);
	WMSetWidgetPreferredSize(ed.toolbar, WMGetWidgetPreferredSize(ed.toolbar).width, 0);
	WMRelayoutWindow(ed.win);	/* its minimum */
	fitToolbar(True);
}

static void textsChanged(void *self, WMNotification *notif)
{
	(void)self;
	(void)notif;
	measureToolbar();
}

static void closeWindow(WMWidget *w, void *data)
{
	(void)w;
	(void)data;
	quit();
}

/*
 * Rows and columns of libwings' boxes: the buttons measured from their
 * texts, the image taking what is left; the window never smaller than its
 * buttons need, whatever the font or the language.
 */
static void build(void)
{
	static const char *const tips[TOOL_COUNT] = {
		N_("Brush (b)"),
		N_("Text (t, e)"),
		N_("Rectangle (r, s)"),
		N_("Ellipse (o)"),
		N_("Arrow (a)"),
		N_("Line (l)"),
		N_("Blur (d)"),
		N_("Crop (c)"),
		N_("Highlighter: marks a text, never covers it (h)"),
		N_("Numbered steps: 1, 2, 3... (n)"),
		N_("Pixelate (p)"),
		N_("Select a paint to move, change or delete it; a double click types a text again (v)")
	};
	static const char *const icons[TOOL_COUNT] = {
		"wmshot-brush-symbolic", "wmshot-text-symbolic", "wmshot-rectangle-symbolic", "wmshot-ellipse-symbolic",
		"wmshot-arrow-symbolic", "wmshot-line-symbolic", "wmshot-blur-symbolic", "wmshot-crop-symbolic",
		"wmshot-highlight-symbolic", "wmshot-step-symbolic", "wmshot-pixelate-symbolic", "wmshot-select-symbolic"
	};
	/* the divisions of the first row: the picture and its paints, notes, freehand, shapes, what hides a part */
	static const PaintTool order[COLUMNS] = {
		TOOL_SELECT, TOOL_CROP,
		TOOL_TEXT, TOOL_STEP,
		TOOL_BRUSH, TOOL_HIGHLIGHT, TOOL_LINE,
		TOOL_ARROW, TOOL_RECTANGLE, TOOL_ELLIPSE,
		TOOL_BLUR, TOOL_PIXELATE
	};
	WMBox *content, *box;
	size_t i;

	ed.font = WMDefaultSystemFont(ed.scr);
	content = ed.content = WMCreateWindowBox(ed.win);
	WMSetBoxBorderWidth(content, MARGIN);
	WMSetBoxSpacing(content, GAP + 2);

	ed.toolbar = WMCreateRowBox(content);
	WMSetBoxSpacing(ed.toolbar, GAP);
	for (i = 0; i < COLUMNS; i++) {
		ed.columns[i] = WMCreateColumnBox(ed.toolbar);
		WMSetBoxSpacing(ed.columns[i], CELL_GAP);
		WMAddBoxWidget(ed.toolbar, ed.columns[i], True, True);
		if (lineAfter[i])
			addSeparator(ed.toolbar);
	}
	WMAddBoxWidget(content, ed.toolbar, False, True);

	for (i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
		PaintTool t = order[i];

		ed.tools[t] = cellButton(WBTOnOff, icons[t], _(toolNames[t]), _(tips[t]));
		if (i > 0)
			WMGroupButtons(ed.tools[order[0]], ed.tools[t]);
	}

	/* the second row: the color and the size */
	box = cellBox();
	ed.colors[COLOR_RED] = swatchButton(box, ed.colors_[COLOR_RED], _("Red (R)"));
	ed.colors[COLOR_GREEN] = swatchButton(box, ed.colors_[COLOR_GREEN], _("Green (G)"));
	ed.colors[COLOR_BLUE] = swatchButton(box, ed.colors_[COLOR_BLUE], _("Blue (B)"));
	WMGroupButtons(ed.colors[0], ed.colors[1]);
	WMGroupButtons(ed.colors[0], ed.colors[2]);
	ed.custom = WMCreateColorWell(box);
	{
		RColor c = { (unsigned char)(ed.colors_[COLOR_CUSTOM] >> 16), (unsigned char)(ed.colors_[COLOR_CUSTOM] >> 8),
			     (unsigned char)ed.colors_[COLOR_CUSTOM], 255 };
		WMColor *wc = WMCreateColorWithRColor(ed.scr, &c);

		WMSetColorWellColor(ed.custom, wc);
		WMReleaseColor(wc);
	}
	WMSetColorWellAction(ed.custom, customColorChanged, NULL);
	WMSetBalloonTextForView(_("Your color (C): click to choose it"), WMWidgetView(ed.custom));
	addPart(box, ed.custom, WELL_CELL);

	box = cellBox();
	ed.minus = makeButton(box, WBTMomentaryPush, "\xe2\x88\x92", _("Thinner, smaller text (-)"));
	addPart(box, ed.minus, SWATCH_CELL);
	/* the number itself typed over: a click on it, the digits, Return (Escape leaves it as it was) */
	ed.sizeLabel = WMCreateLabel(box);
	WMSetLabelFont(ed.sizeLabel, ed.font);
	WMSetLabelTextAlignment(ed.sizeLabel, WACenter);
	WMSetBalloonTextForView(_("The size: click the number to type another"), WMWidgetView(ed.sizeLabel));
	WMCreateEventHandler(WMWidgetView(ed.sizeLabel), ButtonPressMask | EnterWindowMask | LeaveWindowMask, sizeClicked,
			     NULL);
	addPart(box, ed.sizeLabel, SWATCH_CELL);
	ed.plus = makeButton(box, WBTMomentaryPush, "+", _("Thicker, larger text (+; = resets)"));
	addPart(box, ed.plus, SWATCH_CELL);

	/* the shapes and the texts */
	box = cellBox();
	ed.fill = partButton(box, WBTOnOff, "wmshot-fill-symbolic", _("Filled rectangles and ellipses (f)"));
	ed.translucent = partButton(box, WBTOnOff, "wmshot-translucent-symbolic", _("See-through paints (T)"));
	box = cellBox();
	ed.outline = partButton(box, WBTOnOff, "wmshot-outline-symbolic",
				_("Texts edged in a contrasting color, readable on any picture (O)"));
	ed.fontB = partButton(box, WBTMomentaryPush, "wmshot-font-symbolic", _("The font of the texts and steps (F)"));

	/* the changes */
	ed.undo = cellButton(WBTMomentaryPush, "wmshot-undo-symbolic", _("Undo"), _("Undo (Ctrl+Z)"));
	ed.redo = cellButton(WBTMomentaryPush, "wmshot-redo-symbolic", _("Redo"), _("Redo (Ctrl+Shift+Z, Ctrl+Y)"));
	ed.clear = cellButton(WBTMomentaryPush, "wmshot-clear-symbolic", _("Clear"), _("Every paint gone (x, k)"));

	/* where the picture goes; what is not set up keeps its place, disabled */
	ed.pinB = cellButton(WBTMomentaryPush, "wmshot-pin-symbolic", _("Pin"),
			     _("The picture in a window kept over the others (Ctrl+P)"));
	box = cellBox();
	ed.copyText = partButton(box, WBTMomentaryPush, "wmshot-read-text-symbolic",
				 _("The text in the picture on the clipboard, read by tesseract (Ctrl+T)"));
	WMSetButtonEnabled(ed.copyText, shot_can_read_text());
	ed.shareB = partButton(box, WBTMomentaryPush, "wmshot-share-symbolic",
			       _("Saved, then given to ShareCommand (Ctrl+U)"));
	WMSetButtonEnabled(ed.shareB, ed.cfg.shareCommand != NULL);
	ed.copy = cellButton(WBTMomentaryPush, "wmshot-copy-symbolic", _("Copy"), _("Copy to the clipboard (Ctrl+C)"));
	ed.save = cellButton(WBTMomentaryPush, "wmshot-save-symbolic", _("Save"), _("Save (Ctrl+S)"));
	ed.saveAs = cellButton(WBTMomentaryPush, "wmshot-save-as-symbolic", _("Save As\xe2\x80\xa6"),
			       _("Save as (Ctrl+Shift+S)"));

	ed.image.widgetClass = W_RegisterUserWidget();
	ed.image.view = WMCreateView(WMWidgetView(content), &ed.image);
	WMSetViewPaintProc(ed.image.view, paintImage, NULL);
	WMCreateEventHandler(ed.image.view,
			     ButtonPressMask | ButtonReleaseMask | ButtonMotionMask | PointerMotionMask | LeaveWindowMask,
			     imageEvents, NULL);
	WMSetWidgetPreferredSize(&ed.image, IMAGE_MIN_W, IMAGE_MIN_H);	/* the least it shrinks to */
	WMAddBoxWidget(content, &ed.image, True, True);

	ed.status = WMCreateLabel(content);
	WMSetLabelFont(ed.status, ed.font);
	WMSetLabelRelief(ed.status, WRSunken);
	WMSetLabelText(ed.status, " ");
	WMAddBoxWidget(content, ed.status, False, True);

	WMSetButtonSelected(ed.fill, ed.fillShape);
	WMSetButtonSelected(ed.translucent, ed.transparent);
	WMSetButtonSelected(ed.outline, ed.outlined);
	measureToolbar();
	WMSetViewNotifySizeChanges(WMWidgetView(ed.toolbar), True);
	WMAddNotificationObserver(toolbarResized, NULL, WMViewSizeDidChangeNotification, WMWidgetView(ed.toolbar));
	WMAddNotificationObserver(textsChanged, NULL, WMSystemFontsDidChangeNotification, NULL);
	WMAddNotificationObserver(textsChanged, NULL, WMLanguageDidChangeNotification, NULL);
}

void shot_editor_open(WMScreen *scr, RImage *img, const ShotConfig *cfg, const ShotEditorOptions *opt)
{
	unsigned sw = WMScreenWidth(scr), sh = WMScreenHeight(scr), ww, wh;
	WMSize chrome;
	double s;

	memset(&ed, 0, sizeof(ed));
	ed.scr = scr;
	ed.cfg = *cfg;
	ed.opt = *opt;
	if (ed.opt.scale <= 0)
		ed.opt.scale = 1;
	ed.doc = paint_doc_new(img);
	paint_doc_frame(ed.doc, &ed.frameX, &ed.frameY, &ed.frameW, &ed.frameH);
	ed.selected = -1;
	ed.retyped = -1;
	ed.lastClicked = -1;
	ed.colors_[COLOR_RED] = 0xffe01b24;
	ed.colors_[COLOR_GREEN] = 0xff2ec27e;
	ed.colors_[COLOR_BLUE] = 0xff1c71d8;
	ed.colors_[COLOR_CUSTOM] = 0xff000000u | (cfg->customColor & 0xffffff);
	ed.lineSize = cfg->lineSize;
	ed.textSize = cfg->textSize;
	ed.fillShape = cfg->fillShape;
	ed.transparent = cfg->transparent;
	ed.outlined = cfg->textOutline;
	ed.fontName = cfg->textFont ? wstrdup(cfg->textFont) : NULL;
	ed.back = WMCreateRGBColor(scr, 0x3000, 0x3000, 0x3600, True);
	ed.dim = WMCreateRGBAColor(scr, 0, 0, 0, 0x9000, True);
	ed.cropEdge = WMCreateRGBColor(scr, 0xffff, 0xffff, 0xffff, True);
	ed.shadow = WMCreateRGBAColor(scr, 0, 0, 0, 0xa000, True);

	ed.win = WMCreateWindow(scr, "wmshot");
	WMSetWindowTitle(ed.win, opt->title ? opt->title : _("Screenshot"));
	WMSetWindowCloseAction(ed.win, closeWindow, NULL);
	build();

	/*
	 * The image at its logical size, within 85% of the screen and smaller in
	 * proportion (no empty bands); wide enough for the texts of the buttons
	 * where the screen has the room.
	 */
	s = 1.0 / ed.opt.scale;
	chrome = WMGetWidgetPreferredSize(ed.content);
	chrome.height -= IMAGE_MIN_H;
	if (sw)
		s = fmin(s, fmax(1, sw * 0.85 - 2 * MARGIN) / img->width);
	if (sh)
		s = fmin(s, fmax(1, sh * 0.85 - (double)chrome.height) / img->height);
	ww = (unsigned)(img->width * s + 0.5) + 2 * MARGIN;
	wh = (unsigned)(img->height * s + 0.5) + chrome.height;
	if (ww < ed.toolbarWidth + 2 * MARGIN && (sw == 0 || ed.toolbarWidth + 2 * MARGIN <= sw * 85 / 100))
		ww = ed.toolbarWidth + 2 * MARGIN;
	WMResizeWidget(ed.win, ww, wh);	/* the window holds it to its minimum */

	setTool(cfg->paintMode);
	setColor(COLOR_RED);
	showSize();
	showStatus(NULL);
	ed.nextHook = WMHookEventHandler(hook);
	WMRealizeWidget(ed.win);
	WMMapSubwidgets(ed.win);
	WMMapWidget(ed.win);
	ed.panelShown = True;
	if (!cfg->showPanel)
		showPanel(False);
	WMSetFocusToView(ed.image.view);
	ed.dirty = False;
}

RImage *shot_editor_snapshot(void)
{
	WMFlushScreen(ed.scr);
	return WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(ed.win)));
}
