/*
 * WINGsP.h -- private declarations of libwings
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WINGSP_H_
#define _WINGSP_H_

#include <WINGs/WINGs.h>
#include <WINGs/WBackend.h>
#include <WINGs/WDesktop.h>

#include "wutilP.h"
#include "fontdata.h"
#include <WINGs/WSystemFonts.h>
#include "sysimages.h"

#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Widget classes                                                     */
/* ------------------------------------------------------------------ */

typedef int W_Class;

enum {
	WC_Window = 1,
	WC_Frame,
	WC_Label,
	WC_Button,
	WC_TextField,
	WC_Scroller,
	WC_ScrollView,
	WC_List,
	WC_Browser,
	WC_PopUpButton,
	WC_ColorWell,
	WC_Slider,
	WC_Matrix,
	WC_SplitView,
	WC_TabView,
	WC_ProgressIndicator,
	WC_MenuView,
	WC_Ruler,
	WC_Text,
	WC_Box,
	WC_Balloon,
	WC_MenuEditor,
	WC_MenuBar,
	WC_TabBar,
	WC_DocumentView,
	WC_WebView,
	WC_UserWidget = 128
};

/* every widget struct starts with these two members */
typedef struct W_WidgetType {
	W_Class widgetClass;
	struct W_View *view;
} W_WidgetType;

#define W_CLASS(widget) (((W_WidgetType *)(widget))->widgetClass)
#define W_VIEW(widget) (((W_WidgetType *)(widget))->view)

/* ------------------------------------------------------------------ */
/* Colors, fonts, pixmaps                                             */
/* ------------------------------------------------------------------ */

struct W_Color {
	WMScreen *screen;
	int refCount;
	unsigned short red, green, blue, alpha;
};

/* a glyph rasterized at the size of a font */
typedef struct W_Glyph {
	unsigned int codepoint;
	int xOffset;	/* left edge of the bitmap relative to the pen */
	int yOffset;	/* top edge of the bitmap relative to the baseline */
	int width, height;
	int advance;
	unsigned char *alpha;	/* width x height coverage */
	uint32_t *argb;	/* color glyphs (emoji): width x height premultiplied pixels, or NULL */
} W_Glyph;

struct W_Font {
	WMScreen *screen;
	int refCount;
	const W_FaceData *face;	/* built-in face (also the fallback of an installed font) */
	struct W_FontFile *file;	/* installed font, or NULL */
	char *family;	/* "Sans", "Mono" or the installed family */
	Bool mono;
	int pixelSize;
	int ascent, descent;
	char *name;
	WMFontStyle style;
	/* rasterized glyphs, open addressing by code point */
	W_Glyph **glyphs;
	unsigned glyphCap, glyphCount;
	struct W_FileGlyph *fileGlyphs;	/* the glyphs by their index in a font file (W_FontFileGlyph): shaped text */
	unsigned fileGlyphCap, fileGlyphCount;
	struct W_ShapeCache *shapeCache;	/* the lines shaped last (shape.c) */
	struct W_Font *scaled;	/* the same font for the last painter scale */
	double scaledFor;
};

struct W_Pixmap {
	WMScreen *screen;
	int refCount;
	RImage *image;	/* always RGBA */
	/* drawn as shapes at the device's scale where painted; the image for the rest */
	void (*draw)(WMPainter *p, int x, int y, void *data);
	void *drawData;
	void (*freeDraw)(void *data);	/* drawData released with the pixmap (NULL: kept) */
	/* made again from its source at the size it takes on the device (WMCreatePixmapWithRenderer) */
	WMPixmapRenderProc *render;
	void *renderData;
	void (*freeRender)(void *data);
	uint32_t *devPixels;	/* the last one made: premultiplied ARGB, devWidth x devHeight */
	unsigned devWidth, devHeight;
	/* an icon: outlined where it is painted over something light (WMSetPixmapOutlined) */
	Bool outlined;
	/* an icon of the theme drawn in the ink of the text alone (symbolic): never outlined */
	Bool inInk;
	unsigned char *outline;	/* the last line made, 0-255: outlineW x outlineH device pixels, outlineR around the icon */
	int outlineW, outlineH, outlineR;
	double outlineScale;
};

/* the pixmap alone, for what draws the outline its own way (the docks, WINGs' own lists of files) */
void W_PaintBarePixmap(WMPainter *p, WMPixmap *pixmap, int x, int y);
/* the outline of icons is on (IconOutline, YES unless NO) */
Bool W_IconOutlineEnabled(void);
const uint32_t *W_PixmapAtDeviceSize(WMPixmap *pix, unsigned width, unsigned height);

/* ------------------------------------------------------------------ */
/* Views                                                              */
/* ------------------------------------------------------------------ */

typedef struct W_ViewDelegate {
	void *data;
	void (*didMove)(struct W_ViewDelegate *self, WMView *view);
	void (*didResize)(struct W_ViewDelegate *self, WMView *view);
	void (*willMove)(struct W_ViewDelegate *self, WMView *view, int *x, int *y);
	void (*willResize)(struct W_ViewDelegate *self, WMView *view, unsigned *width,
			   unsigned *height);
} W_ViewDelegate;

typedef struct W_EventHandler {
	unsigned long eventMask;
	WMEventProc *proc;
	void *clientData;
} W_EventHandler;

/* where its container puts it (WMSetLayout..., the box reads them along and across itself) */
typedef struct W_LayoutParams {
	int size[2];	/* [0] the width, [1] the height: its size there when sized, instead of measured */
	int maxSize[2];	/* the most it grows to when it expands; 0: no limit */
	int space;	/* room after it, along its box */
	WMSize given;	/* one that does not measure itself: its size when added to its box */
	unsigned char align[2];	/* WMLayoutAlign */
	unsigned int expand:2;	/* bit 0: the room left in width, bit 1: in height */
	unsigned int sized:2;	/* bit 0, bit 1: size given there; else measured */
	unsigned int end:1;	/* packed from the far end of its box */
	unsigned int spacer:1;	/* WMAddBoxSpace: an empty gap */
	unsigned int cellSet:1;	/* WMSetLayoutCell: its cell in a grid given; else the next free one */
	short cell[2];	/* in a grid: its column and its row */
	short span[2];	/* the columns and the rows it covers (0: one) */
	struct W_SameWidth *same;	/* WMSetLayoutSameWidth: the ones as wide as the widest of them; NULL: none */
} W_LayoutParams;

typedef struct W_View {
	WMScreen *screen;
	WMWidget *self;	/* the widget that owns the view */
	struct W_View *parent;
	WMArray *children;	/* stacking order, bottom first */

	WMPoint pos;
	WMSize size;

	WMArray *eventHandlers;
	W_ViewDelegate *delegate;
	const WMMeasureProcs *measure;	/* how its widget measures itself (layout.c); NULL: it does not */
	W_LayoutParams layout;	/* where its container puts it */
	/*
	 * What the layout pass found (layout.c): phase 1, the size it needs
	 * (kept to the next pass: changed then, its window again); phase 2, its
	 * height at the width it gets. Read only in the pass that wrote them.
	 */
	WMSize natural;
	unsigned measuredPass;	/* the pass that measured it (0: none) */
	int atWidth, atHeight;	/* phase 2 of that pass: its height at that width (-1: as tall at any); atWidth -1: none */
	struct W_View *nextResponder;

	WMColor *backColor;
	WMPixmap *backImage;
	WMViewPaintProc *paintProc;
	void *paintData;
	WMViewPaintProc *overPaintProc;	/* after the views inside it (W_SetViewOverPaintProc), with the paint data */
	unsigned char roundKind;	/* the soft look: its corners rounded as this W_BezelKind + 1, what is behind showing there (0: none) */

	/* top level only */
	WMSurface *surface;
	WMSurfaceKind surfaceKind;
	Bool followsPointer;	/* a dockapp told where the pointer is anywhere */
	char *foreignParent;	/* WMSetWindowForeignParent() */
	Bool fullscreen;
	int fullscreenOutput;	/* 1, 2...: the monitor of a fullscreen window; 0 any */
	struct W_View *focusedView;
	struct W_View *ownerView;	/* panels and popups */
	int level;
	WMRect damage;
	Bool damaged;
	/*
	 * Zoom: the surface is the view size times this, and is painted at its
	 * output scale times this. Pointer coordinates from the backend are in
	 * surface units and divided by it; root coordinates stay in surface units.
	 */
	double zoom;
	/*
	 * The size the compositor gave the surface (surface units; 0 none) and the
	 * view size it was laid out at: while the view keeps that size the surface
	 * keeps exactly the given size, not the view size times the zoom rounded.
	 */
	WMSize pinnedSurface, pinnedView;

	char *balloonText;
	char *accessibleName;	/* WMSetWidgetAccessibleName */
	void *hangedData;
	WMCursorShape cursor;

	int expandTop, expandLeft, expandRight, expandBottom;	/* from its parent's sides (expandsToParent, alignsInParent) */
	unsigned char alignInParent[2];	/* WMLayoutAlign, across and down */
	WMSize preferred;	/* WMSetWidgetPreferredSize: 0 measured from the content */
	WMAction *resizeAction;	/* WMSetWidgetResizeAction */
	void *resizeData;
	unsigned char fade;	/* WMSetViewOpacity: 255 - its opacity (0: opaque, as made) */

	/*
	 * Scrolls what it shows by dx, dy pixels (view units, positive: the
	 * content moves up and left, as the wheel turned down): a finger drags
	 * it (touch.c). True if it moved, False at the end.
	 */
	Bool (*scrollBy)(struct W_View *view, int dx, int dy);
	void *scrollData;

	/* drag and drop */
	WMDragSourceProcs *dragSourceProcs;
	WMDragDestinationProcs *dragDestinationProcs;
	WMPixmap *dragImage;
	WMArray *droppableTypes;	/* char* */

	int refCount;

	struct {
		unsigned int realized:1;
		unsigned int mapped:1;
		unsigned int topLevel:1;
		unsigned int transparent:1;
		unsigned int acceptsFocus:1;
		unsigned int handlesTab:1;	/* Tab is delivered instead of cycling focus */
		unsigned int overlayScroller:1;	/* a WMScroller drawn over its parent (WMSetScrollerOverlay) */
		unsigned int handlesWheel:1;	/* scrolls: the wheel over what it holds comes to it */
		unsigned int wheelUpDown:1;	/* only up and down: turned sideways, it goes to what holds it */
		unsigned int wheelSideways:1;	/* only sideways */
		unsigned int notifySizeChanged:1;
		unsigned int expandsToParent:1;
		unsigned int alignsInParent:1;
		unsigned int destroying:1;
		unsigned int dead:1;
		unsigned int draggable:1;
		unsigned int ignoreMouse:1;	/* hit testing skips it */
		unsigned int zoomKeys:1;	/* top level: Ctrl + / Ctrl - / Ctrl 0 zoom it */
		unsigned int handlesZoomKeys:1;	/* Ctrl + - 0 reach it instead of zooming its window */
		unsigned int zoomResizes:1;	/* top level: zooming grows the window instead of the content reflowing */
		unsigned int refusesKeyboard:1;	/* top level: never the key window (WMSetWindowRefusesKeyboard) */
		unsigned int layoutPending:1;	/* hidden when its boxes were to be laid out: they are, when it shows */
		unsigned int layoutQueued:1;	/* in the screen's layout queue */
		unsigned int layoutForced:1;	/* laid out at the flush whatever it measures (its WMSetLayoutSameWidth group lost one) */
		unsigned int arrangeQueued:1;	/* a box in the screen's arrange queue (W_BoxChanged): laid out at the flush */
	} flags;
} W_View;

typedef W_View W_ViewType;

/* ------------------------------------------------------------------ */
/* Screen                                                             */
/* ------------------------------------------------------------------ */

typedef struct W_SelectionOwner {
	WMView *view;
	WMSelectionProcs procs;
	void *cdata;
	char *fixedText;	/* WMSetSelectionText */
} W_SelectionOwner;

typedef struct W_Balloon W_Balloon;
typedef struct W_DragState W_DragState;

/* the settings of the window frames (decoration.c) */
typedef struct {
	Bool loaded, modern;
	int modernSize;	/* TitleBarButtonSize: the round buttons' */
	int left[3], nLeft, right[3], nRight;	/* WMDecoButton* kinds, left to right */
	int titleHeight;
	WMFont *font;
	WMColor *titleColor[3];	/* UTitleColor, FTitleColor, PTitleColor */
	WMColor *border[3];	/* FrameBorderColor, FrameFocusedBorderColor, FrameSelectedBorderColor; NULL: none */
	int justify;	/* TitleJustify: -1 left, 0 center, 1 right */
} W_DecoConfig;

typedef struct W_Screen {
	WMBackend *backend;
	unsigned width, height;

	/*
	 * The palette (screen.c, W_LoadPalette). white, gray, darkGray and black
	 * are the four tones of the reliefs (light edge, face, dark edge,
	 * shadow): those of NeXT, or derived from WidgetBackColor. What is
	 * written or filled is apart: text, disabledText, base (text fields),
	 * selected and selectedText (chosen rows), accent (what is lit).
	 * Classic: text black, base and selected white, as WINGs always drew.
	 * Changed in place, so every view and widget that holds them follows.
	 */
	WMColor *white, *black, *gray, *darkGray;
	WMColor *text, *disabledText, *base, *selected, *selectedText, *accent;
	WMColor *control;	/* the face of bordered buttons: the face (classic), a shade apart (themes) */
	WMColor *knob;	/* the scrollers' knob: the face (classic), a gray that stands out on the trough (themes) */
	WMColor *sidebar;	/* a side column of a window (a list of places, of pages): a shade under the face */
	WMColor *separator;	/* thin lines between parts of a window and under underlined tabs */
	WMColor *secondaryText;	/* text that reads as a caption, between the text and the face */
	WMColor *mark;	/* what marks a choice (checks, the focus of rows): black (classic), a light gray on a dark theme, a dark gray on a light one */
	W_FilesWatch *lookWatch;	/* the files its look comes from (Wayland) */
	WMArray *lookFiles;	/* their paths, as watched */
	char *snapshotFile;	/* WMOpenApplicationScreen: -snapshot FILE, drawn off screen */
	unsigned snapshotWidth, snapshotHeight;	/* its WxH; 0: the window's own size */
	char *paletteKey;	/* what the palette was made from, to skip a repaint when unchanged */
	Bool themed;	/* the palette comes from a theme, not NeXT's */
	Bool highContrast;	/* WMSetHighContrast: black and white */
	Bool flashing;	/* WMFlashScreen: the colors turned around for a moment */
	Bool visualBell;	/* WMSetVisualBell */
	Bool screenReader;	/* WMSetScreenReader */
	WMTabViewType tabViewType;	/* what new tab views are: the program's choice (WMSetDefaultTabViewType) */
	/* NeXT's own tones, for what the application paints in colors of its own: light edge, dark edge, shadow and text */
	WMColor *nextWhite, *nextDarkGray, *nextBlack;
	WMFont *normalFont, *boldFont;
	Bool ownNormalFont, ownBoldFont;	/* the program set them (WMSetWidgetDefault...Font): not SystemFont's */
	char *fontKey;	/* what the fonts were made from (W_RefreshFonts) */
	WMFont *menuTitleFont, *menuFont;	/* new menus: NULL, the bold and the normal fonts */
	WMHashTable *fontCache;	/* name -> WMFont */
	int strongQuotes;	/* WMStrongQuotes: which fonts draw " and ' readable (wfont.c) */
	int scrollerStyle;	/* WMScrollerStyle of new scrollers */
	struct {
		Bool soft;	/* InterfaceStyle modern (look.c) */
		Bool own;	/* WMSetInterfaceStyle: the program's, the defaults not read */
		double scale;	/* InterfaceCornerScale */
	} look;
	Bool scrollersLeft, scrollersAlways;	/* ScrollerPosition left, ScrollerVisibility always (WMGLOBAL) */
	double defaultZoom;	/* zoom of new windows and of Ctrl 0 (WMGLOBAL UIZoom) */
	W_DecoConfig deco;

	WMPixmap *sysImages[W_SYSIMG_COUNT];
	WMPixmap *homeIcon, *altHomeIcon, *trashcanIcon, *altTrashcanIcon;
	WMPixmap *createDirIcon, *altCreateDirIcon, *disketteIcon, *altDisketteIcon;
	WMPixmap *unmountIcon, *altUnmountIcon;
	WMPixmap *magnifyIcon, *wheelIcon, *grayIcon, *rgbIcon, *cmykIcon, *hsbIcon;
	WMPixmap *customPaletteIcon, *colorListIcon;
	WMPixmap *defaultObjectIcon;
	WMHashTable *fileIcons;	/* the file panel's, from the icon theme: "size name" -> WMPixmap* */
	WMHashTable *fileIconNames;	/* the file panel's: a type -> the first of its icon names the theme has */
	WMFont *filePanelFont;	/* the larger text of the file panel */
	RImage *applicationIconImage;
	WMPixmap *applicationIconPixmap;

	WMArray *topLevels;	/* WMView*, creation order */
	WMArray *layoutQueue;	/* views whose size may have changed (W_InvalidateLayout), retained; checked once per flush */
	int layoutDepth;	/* a layout running: what it changes is its answer, not a reason for another */
	unsigned layoutPass;	/* the pass running (W_BeginLayout at depth 0 starts the next): what it measured is its own */
	WMArray *arrangeQueue;	/* boxes changed outside a pass (W_BoxChanged), retained: laid out once at the flush */

	WMView *pointerWindow;	/* top level under the pointer */
	WMView *pointerView;	/* deepest view under the pointer */
	WMView *grabView;	/* receives pointer events while buttons are held */
	Bool grabInside;	/* pointer is inside grabView */
	WMView *keyWindow;	/* top level with keyboard focus */
	unsigned buttonState;
	int lastX, lastY;	/* pointer, screen coordinates */

	unsigned long lastClickTime;
	WMView *lastClickView;
	unsigned lastClickButton;

	WMView *modalView;
	Bool modalLoop;
	int modalDepth;
	Bool mainLoop;

	W_Balloon *balloon;
	W_DragState *drag;
	W_SelectionOwner selection[2];

	WMFilePanel *sharedOpenPanel;
	WMFilePanel *sharedSavePanel;
	WMFontPanel *sharedFontPanel;
	WMColorPanel *sharedColorPanel;

	WMEvent *currentEvent;
	WMArray *cleanups;	/* W_Cleanup*, run by WMDestroyScreen in reverse order */
	Bool menusInside;	/* WMSetMenusTearOffInside: torn off menus kept over their window */
} W_Screen;

/* ------------------------------------------------------------------ */
/* Painter                                                            */
/* ------------------------------------------------------------------ */

#define W_MAX_CLIP_DEPTH 32

struct W_Painter {
	WMScreen *screen;
	uint32_t *pixels;
	unsigned width, height, stride;	/* width, height: logical; stride: device pixels */
	double scale;	/* device pixels per logical pixel */
	unsigned devWidth, devHeight;	/* size of the device buffer; 0: width and height scaled */
	unsigned opacity;	/* 0-255, applied to everything drawn (fades) */
	int ox, oy;	/* view origin in surface coordinates */
	WMRect clip;	/* surface coordinates */
	WMRect clipStack[W_MAX_CLIP_DEPTH];
	int clipDepth;
};

void W_InitPainterForSurface(WMPainter *p, WMScreen *scr, WMSurface *surface);
void W_InitPainterForImage(WMPainter *p, WMScreen *scr, uint32_t *pixels, unsigned width,
			   unsigned height);
/* a device buffer of round(width * scale) x round(height * scale), `stride` pixels a row */
void W_InitPainterForScaledImage(WMPainter *p, WMScreen *scr, uint32_t *pixels, unsigned width,
				 unsigned height, unsigned stride, double scale);
/* device pixel of a logical coordinate */
int W_PainterDevice(const WMPainter *p, int v);
/*
 * What is painted between the two, in the clip, at an opacity (0-255) as
 * one picture: painted whole over what is there, then mixed with it. Each
 * thing at that opacity by itself would show those under it through.
 */
typedef struct W_Group W_Group;
W_Group *W_BeginGroup(WMPainter *p);
void W_EndGroup(WMPainter *p, W_Group *group, unsigned opacity);
/* replaces (no blending) the pixels of a logical rectangle */
void W_PaintSetRect(WMPainter *p, int x, int y, unsigned width, unsigned height, uint32_t pixel);
/* blends a pixel (premultiplied ARGB) over a logical rectangle, with the painter opacity */
void W_PaintBlendRect(WMPainter *p, int x, int y, unsigned width, unsigned height, uint32_t pixel);
/* the font at the size of the painter (itself when not scaled) */
WMFont *W_ScaledFont(WMFont *font, double scale);
/* antialiased round capped segment (a disc when the ends meet), logical units */
void W_PaintCapsule(WMPainter *p, uint32_t color, double x0, double y0, double x1, double y1,
		    double radius);
/* the close button of the title bars (decoration.c), at size x size; hover: the pointer over it */
void W_PaintCloseButton(WMScreen *scr, WMPainter *p, int x, int y, int size, Bool hover, Bool pushed);
/* antialiased polygon, logical units, a vertical gradient from top (at y0) to bottom (at y1) */
void W_PaintSmoothPolygon(WMPainter *p, const double *xy, int n, uint32_t top, uint32_t bottom, double y0,
			  double y1);
/* sunken disc lit from the top left, logical units; tones: light, face, dark, shadow */
void W_PaintSunkenDisc(WMPainter *p, double cx, double cy, double r, const uint32_t tones[4]);
/* WINGs' 6x6 dimple of the scrollers' knob with its top left corner at (x, y) */
void W_PaintDimple(WMScreen *scr, WMPainter *p, int x, int y);
/* the color (premultiplied ARGB) at a logical point (u, v) of the area */
typedef uint32_t W_Shader(double u, double v, void *data);
/* an area colored point by point, 4 x 4 samples per device pixel */
void W_PaintShader(WMPainter *p, int x, int y, int width, int height, W_Shader *shade, void *data);
/* one sample per device pixel: for colors that change smoothly (gradients, shadows) */
void W_PaintSmoothShader(WMPainter *p, int x, int y, int width, int height, W_Shader *shade, void *data);
/* the device pixels of a W_PaintShader, kept for the next paint */
typedef struct {
	uint32_t *pixels;
	int width, height;
	double scale, ex, ey;	/* ex, ey: how the position rounded to device pixels */
	uint32_t key;
} W_ShaderCache;
/* W_PaintShader shaded again only when scale, rounding or key (the colors used) change */
void W_PaintCachedShader(WMPainter *p, int x, int y, int width, int height, W_Shader *shade,
			 void *data, W_ShaderCache *cache, uint32_t key);
/* the system pictures drawn as shapes (the color panel's, the return arrow) */
void W_InstallVectorIcons(WMScreen *scr);
/* the arrow of a row that opens a column (browsers), in a 9 x 9 box */
#define W_BRANCH_ARROW_SIZE 9
void W_PaintBranchArrow(WMPainter *p, WMColor *color, int x, int y);
/* an icon over back, outlined on a light one (IconOutline); strength 1: as the docks' and the menus' */
void W_PaintIconOverBack(WMScreen *scr, WMPainter *p, WMPixmap *icon, const char *name, WMColor *back, float strength,
			 int x, int y);

/* the file panel's work on files (wfileops.c): NULL when done, else why not */
const char *W_FileCopy(const char *from, const char *to);	/* folders whole, links as links */
const char *W_FileMove(const char *from, const char *to);	/* a rename, else copied and removed */
const char *W_FileDelete(const char *path);	/* for good, a folder with all in it */
const char *W_FileTrash(const char *path);	/* the freedesktop.org Trash */
const char *W_FileTrashTo(const char *path, char **where);	/* *where: its path in the Trash */

/* the thumbnails of files, the Thumbnail Managing Standard's (thumbnails.c) */
typedef void W_ThumbnailReadyProc(const char *path, void *data);
RImage *W_Thumbnail(const char *path, const char *type, int size, W_ThumbnailReadyProc *ready, void *data);
void W_ThumbnailsForget(void *data);
void W_ThumbnailsFinish(void);	/* every one asked made now (tests) */
char *W_MD5Hex(const char *text);
char **W_SplitExecLine(const char *exec);	/* desktop.c */

/* the drives and their file systems, from UDisks2, or read of udev without it (devices.c) */
typedef struct {
	char *object, *drive;	/* UDisks2's objects: the file system, its drive (NULL: none) */
	char *label, *icon;
	char *mountPoint;	/* NULL: not mounted */
	unsigned long long size;
	Bool removable, ejectable, canPowerOff;
} W_Device;
typedef void W_DevicesChanged(void *data);
typedef struct {
	const char *object;	/* the file system (the drive: eject, power off) asked about */
	const char *mountPoint;	/* mounted: where; NULL otherwise */
	const char *error;	/* NULL: done */
	Bool mountFailed;	/* the mount was tried and failed (not refused, cancelled, nor already mounted) */
	Bool readOnly;	/* the mount was asked read-only */
} W_DeviceAnswer;
typedef void W_DeviceDone(const W_DeviceAnswer *answer, void *data);
void W_DevicesWatch(W_DevicesChanged *proc, void *data);
WMArray *W_Devices(void);	/* W_Device*, NULL: none */
const char *W_DevicesMissing(void);	/* why UDisks2 does not answer (not installed): no disk can be mounted; NULL: it does */
Bool W_DevicesUnknown(void);	/* without UDisks2, nor udev to name the disks */
void W_DevicesSystemRoot(const char *root);	/* /run, /sys and /proc read under it (tests) */
void W_DevicesAskAgain(W_DeviceDone *done, void *data);
WMArray *W_DevicesFromObjects(WMPropList *objects);	/* GetManagedObjects' answer read (tests) */
void W_DeviceMount(W_Device *d, Bool readOnly, W_DeviceDone *done, void *data);
void W_DeviceUnmount(W_Device *d, W_DeviceDone *done, void *data);
void W_DeviceEject(W_Device *d, W_DeviceDone *done, void *data);
void W_DevicePowerOff(W_Device *d, W_DeviceDone *done, void *data);
void W_DevicesForget(void *data);

/* folders of other computers mounted by the FUSE tools (remote.c) */
typedef struct {
	char *scheme;	/* sftp, smb, dav, davs, ftp, ftps */
	char *user, *host, *path;
	int port;	/* 0: the scheme's */
	char *jump;	/* sftp: the computers it is reached through, as ssh -J takes them; NULL: straight */
	char **options;	/* sftp: options of ssh as -o takes them, "Name=value", ended by NULL; NULL: none */
	char *domain;	/* smb: the domain (workgroup) of the user; NULL: the server's */
} W_Remote;
void W_RemoteSetOption(W_Remote *r, const char *name, size_t nameLen, const char *value, size_t valueLen);
W_Remote *W_RemoteParse(const char *uri);	/* NULL: no address of those */
/* a command pasted (ssh -J gw user@host, smbclient //h/s -U u, lftp ftp://h, \\h\s, https://h/dav...): NULL when none */
W_Remote *W_RemoteParseCommand(const char *line, const char *program, char **password);
void W_RemoteFree(W_Remote *r);
char *W_RemoteMountPoint(W_Remote *r);
Bool W_RemoteMounted(const char *dir);
char **W_RemoteMountCommand(W_Remote *r, const char *dir, const char *password, char **env, char **input);
char **W_RemoteUnmountCommand(const char *dir, Bool gone);
char *W_RemoteURI(const char *scheme, const char *user, const char *host, int port, const char *path);
char *W_RemoteToURI(W_Remote *r);
char *W_RemoteToURIAt(W_Remote *r, const char *path);
/* the servers of the local network (multicast DNS): found one at a time */
typedef struct {
	char *name;	/* as the server calls itself: "My NAS" */
	char *scheme;	/* sftp, smb, dav, davs, ftp */
	char *uri;	/* its address, reached by its IP address */
} W_RemoteService;
typedef void W_RemoteFound(W_RemoteService *service, void *data);
typedef struct W_RemoteBrowser W_RemoteBrowser;
W_RemoteBrowser *W_RemoteBrowse(W_RemoteFound *found, void *data, Bool listen);
void W_RemoteBrowserRead(W_RemoteBrowser *b, const unsigned char *msg, int len);
void W_RemoteBrowserUpdate(W_RemoteBrowser *b, Bool send);
void W_RemoteBrowseStop(W_RemoteBrowser *b);
/* whether a server answers at its port: told once, later (reached, or why not) */
typedef void W_RemoteProbeDone(Bool reached, const char *why, void *data);
typedef struct W_RemoteProbe W_RemoteProbe;
W_RemoteProbe *W_RemoteProbeStart(W_Remote *r, W_RemoteProbeDone *done, void *data);
void W_RemoteProbeCancel(W_RemoteProbe *p);
int W_RemoteDefaultPort(const char *scheme);
char **W_RemoteCheckCommand(W_Remote *r, const char *password, const char *trust, char **env);	/* SFTP: whether ssh gets there */
enum { W_REMOTE_OTHER, W_REMOTE_DENIED, W_REMOTE_GATEWAY, W_REMOTE_NOHOST, W_REMOTE_HOSTKEY };
char *W_RemoteExplain(W_Remote *r, const char *text, int *kind, char **host, char **print);
typedef struct W_RemoteCheck W_RemoteCheck;
/* why: NULL when the server answers, else what is wrong (kind as of W_RemoteExplain) */
typedef void W_RemoteCheckDone(const char *why, int kind, void *data);
W_RemoteCheck *W_RemoteCheckStart(W_Remote *r, W_RemoteCheckDone *done, void *data);
void W_RemoteCheckCancel(W_RemoteCheck *c);
char **W_RemoteTerminalCommand(W_Remote *r);	/* a terminal's, on the server (SFTP); NULL: none */
void W_RemoteNoteMount(const char *dir, const char *uri);
WMArray *W_RemoteMounts(void);
char *W_RemoteMountOf(const char *path);	/* the mount path is in: new, NULL: none */
enum { W_REMOTE_ASK_COUNT, W_REMOTE_ASK_FREE, W_REMOTE_ASK_LIST, W_REMOTE_ASK_TRASH, W_REMOTE_ASK_TYPE };
typedef struct W_RemoteAsk W_RemoteAsk;
/* index: of the paths; over: the last one; False when it cancelled a */
typedef Bool W_RemoteTold(W_RemoteAsk *a, int index, long long value, const char *text, Bool over, void *data);
W_RemoteAsk *W_RemoteAskStart(int what, WMArray *paths, Bool hidden, W_RemoteTold *told, void *data);
void W_RemoteAskCancel(W_RemoteAsk *a);
char *W_RemoteListed(const char *text, unsigned long *mode, long long *size, long long *mtime, int *may);	/* ASK_LIST */
void W_RemoteWhenQuiet(void (*proc)(void *data), void *data);	/* no process of those cancelled uses a mount */
enum { W_REMOTE_WATCH_READY, W_REMOTE_WATCH_CHANGED, W_REMOTE_WATCH_ENDED, W_REMOTE_WATCH_NONE };
typedef struct W_RemoteWatch W_RemoteWatch;
typedef void W_RemoteChanged(W_RemoteWatch *w, int what, void *data);
W_RemoteWatch *W_RemoteWatchStart(W_Remote *r, W_RemoteChanged *changed, void *data);
void W_RemoteWatchStop(W_RemoteWatch *w);
void W_RemoteClean(const char *dir);	/* what a mount that died left */
Bool W_RemoteForget(const char *path);	/* what the mount keeps of path read from the server again */

/* passwords kept by the Secret Service of the session (secrets.c): told once, later */
typedef void W_SecretDone(const char *secret, const char *why, void *data);	/* lookup: secret NULL, why NULL: none kept */
void W_SecretLookup(const char *uri, W_SecretDone *done, void *data);
void W_SecretStore(const char *uri, const char *label, const char *secret, W_SecretDone *done, void *data);
void W_SecretForget(const char *uri, W_SecretDone *done, void *data);
void W_SecretsCancel(void *data);

/* text at most width wide, new: its middle given up for an ellipsis when it is wider (a file's name keeps its
 * start and its ending) */
char *W_ElidedMiddle(WMFont *font, const char *text, int width);
/* s in w at most, its end given up for an ellipsis when it is wider: the width it took */
int W_PaintFittingString(WMPainter *p, WMFont *font, WMColor *color, int x, int y, int w, const char *s);

/* copy, move, Trash, delete and commands in the background (wfilejobs.c) */
enum { W_JOB_COPY, W_JOB_MOVE, W_JOB_TRASH, W_JOB_DELETE, W_JOB_COMMAND };
enum { W_JOB_ACT_MOVE, W_JOB_ACT_TRASH, W_JOB_ACT_CREATE };	/* what a job did: a to b, a trashed (b its place there), a made */
enum { W_JOB_ASK, W_JOB_REPLACE, W_JOB_SKIP, W_JOB_KEEP_BOTH, W_JOB_MERGE };	/* an item over another one */
typedef struct W_FileJob W_FileJob;
typedef void W_FileJobDone(W_FileJob *job, void *data);
/* NULL when it was done at once (done already told); else running or queued */
W_FileJob *W_FileJobStart(WMScreen *scr, int kind, WMArray *paths, const char *dest, const char *title,
			  W_FileJobDone *done, void *data);
W_FileJob *W_FileJobCommand(WMScreen *scr, char *const *argv, const char *dir, const char *title,
			    W_FileJobDone *done, void *data);
W_FileJob *W_FileJobCommandWith(WMScreen *scr, char *const *argv, const char *dir, const char *env, const char *input,
				const char *title, W_FileJobDone *done, void *data);
int W_FileJobActionCount(W_FileJob *job);
void W_FileJobAction(W_FileJob *job, int i, int *kind, const char **a, const char **b);
const char *W_FileJobLastName(W_FileJob *job);	/* what was made or moved last, its name */
const char *W_FileJobDest(W_FileJob *job);
int W_FileJobErrors(W_FileJob *job);
const char *W_FileJobFirstError(W_FileJob *job);
Bool W_FileJobCancelled(W_FileJob *job);
int W_FileJobCount(void);
void W_FileJobsFinish(void);	/* every job to its end now (tests) */
Bool W_FileJobAnswer(int answer, Bool forAll);	/* the question of the job waiting answered (tests) */

/* the systems with inotify: Linux, FreeBSD since 15 */
#if defined(__linux__) || (defined(__FreeBSD__) && __FreeBSD__ >= 15)
#define W_HAVE_INOTIFY 1
#endif

/* the changes of a folder as they happen (wfilewatch.c: inotify where there is one) */
enum { W_FOLDER_ADDED = WMFolderAdded, W_FOLDER_REMOVED = WMFolderRemoved, W_FOLDER_CHANGED = WMFolderChanged,
       W_FOLDER_GONE = WMFolderGone };
typedef struct W_FolderWatch W_FolderWatch;
/* name: the entry added, removed or changed; NULL with W_FOLDER_GONE (the folder itself) */
typedef void W_FolderChangeProc(const char *dir, const char *name, int what, void *data);
void W_BookmarksMoved(WMArray *renames);	/* wfilepanel.c */
W_FolderWatch *W_WatchFolder(const char *dir, W_FolderChangeProc *proc, void *data);	/* NULL: not watched */
void W_UnwatchFolder(W_FolderWatch *watch);

/* defaultterminal.c: argv of the terminal (NULL ended), alone or with the option that brings a command */
char **W_TerminalArgv(Bool forCommand);
void W_ReadFolderChanges(void);	/* what came, given out now */
char *W_FileTrashOf(const char *path);	/* the Trash path is TRASH/files of, or in; NULL: none */
WMArray *W_FileTrashesHere(void);	/* without those of the servers mounted */
int W_FileTrashItems(const char *top);
WMArray *W_FileTrashes(void);	/* every Trash: the home's, those of the mounted file systems; NULL: none */
const char *W_FileEmptyTrash(const char *trash);	/* its items and their info deleted for good */
const char *W_FileDeleteFromTrash(const char *path);	/* an item of a Trash for good, its info too */
void W_FileTrashInfoGone(const char *path);	/* an item of a Trash deleted: its info too */
void W_FileTidyTrash(const char *trash);	/* the info of items gone deleted, and the sizes kept */
Bool W_FileTrashInfo(const char *path, char **origin, time_t *when);	/* where an item of a Trash was, when moved */
const char *W_FileRestore(const char *path);	/* an item of a Trash put back where it was */
Bool W_FileIsInside(const char *path, const char *folder);
unsigned W_DragDropState(WMScreen *scr);	/* the modifiers held at the last drop */
void W_DragForgetPress(WMScreen *scr);	/* the last press on a draggable view starts no drag */
char *W_FileFreeName(const char *dir, const char *name, Bool isDir);	/* "name (copy).ext"... */
void W_PainterSetOrigin(WMPainter *p, int ox, int oy);

/* --- zoom of top levels --- */
/* the zoom of the top level of a view (1 when none) */
double W_ViewZoom(W_View *view);
/* a view length in surface units: round(length * zoom), at least 1 */
unsigned W_ZoomLength(unsigned length, double zoom);
/* resizes the surface of a top level to its view size times its zoom */
void W_UpdateTopLevelSurfaceSize(W_View *top);
/* a popup (a menu, a balloon, a pop-up button's list) at the zoom of the window it opens
 * from, now: its surface made again at that zoom when it was shown at another; the zoom */
double W_FollowOwnerZoom(W_View *top);
/* a length of a view on the screen (surface units): round(length * the zoom of its top level) */
int W_ScreenLength(W_View *view, unsigned length);
/* Ctrl + / Ctrl - / Ctrl 0 on a window; True when the key was used */
Bool W_WindowZoomKey(W_View *top, WMEvent *event);
uint32_t W_ColorToPixel(WMColor *color);

typedef enum {
	W_BezelButton,	/* a push button, raised; sunken or pushed: held down */
	W_BezelPopUp,	/* a pop up button */
	W_BezelField,	/* a text field */
	W_BezelCard,	/* a list, a scroll view, a text, a browser's column */
	W_BezelGroup,	/* a frame around other widgets (groove, ridge) */
	W_BezelTab,	/* a tab of a tab view */
	W_BezelTrack,	/* the groove of a slider, of a progress indicator: a pill */
	W_BezelKnob,	/* what slides or is pressed in a small place (a slider's knob, a scroller's arrow) */
	W_BezelWell,	/* a color well */
	W_BezelPanel	/* a large raised area: a key board, a dragged icon, a menu's title */
} W_BezelKind;

/*
 * --- what W_PaintTextAndImage draws and what the widgets measure agree on ---
 * A relief takes W_RELIEF_LEAD at the top and the left, W_RELIEF_SIZE in
 * all across; the text keeps W_TEXT_INSET from each side of what is left;
 * an image beside the text keeps W_IMAGE_GAP from it, one at the right
 * W_IMAGE_RIGHT_GAP from the relief. A label's line has W_LINE_PAD above
 * and under it.
 */
#define W_RELIEF_LEAD 1
#define W_RELIEF_SIZE 3
#define W_TEXT_INSET 4
#define W_IMAGE_GAP 5
#define W_IMAGE_RIGHT_GAP 6
#define W_LINE_PAD 2

#define W_DIMPLE_SIZE 6	/* the dimple of a classic knob or divider */
#define W_RULER_HEIGHT 40	/* a WMRuler: its scale and its markers */
#define W_WHEEL_LINES 3	/* a wheel turn scrolls this many lines */


/* --- layout (layout.c): the size each widget needs, through the WMMeasureProcs of its view --- */
int W_PreferredHeightForWidth(WMWidget *w, int width);
Bool W_WidgetMeasures(WMWidget *w);	/* False: its size is the one it was given */
void W_RelayoutBox(WMWidget *box);	/* again, even at the same size (texts changed) */
void W_RelayoutBoxesIn(W_View *view);	/* the boxes under a view, however deep; the hidden ones when they show */
void W_BoxChildChanged(W_View *view);	/* shown, hidden or its layout parameters changed: its boxes again */
void W_RelayoutBoxRoot(W_View *root);	/* in a holder that does not measure from it: its boxes again (or when it shows) */
void W_BoxForgetView(WMWidget *box, W_View *view);	/* out of the box (moved to another parent), the box laid out again */
void W_BoxChanged(W_View *box);	/* what it holds or how changed: laid out at the flush, or when it shows */
void W_SettleLayout(W_View *view);	/* a size about to be read: what is pending for it laid out first */
void W_QueueArrange(W_View *root);	/* the outermost box of a change: laid out at the flush (layout.c) */

/*
 * Layout by invalidation (layout.c). A setter that may change what a widget
 * needs (a text, a font, an image) calls W_InvalidateLayout: the view is
 * only queued. Once per loop iteration, before anything is painted
 * (WMFlushScreen), W_RunLayout measures each queued view again and lays out
 * the windows of the ones whose size changed, once each. While a layout
 * runs (W_BeginLayout) invalidations are ignored: what a layout changes
 * (a text cut to fit) answers it and asks for no other, so nothing cycles.
 *
 * A layout is one pass in three phases, each widget visited once in each:
 * measure (the size each needs, from the leaves up: a box adds up what its
 * widgets measured), width to height (each given its width, how tall it is
 * there) and arrange (each placed from what the two found, nothing measured
 * again). W_BeginLayout at depth 0 starts a pass; what a widget changes
 * during it (W_ForgetMeasure) is measured again in the same pass.
 */
void W_InvalidateLayout(W_View *view);
void W_RunLayout(WMScreen *scr);
void W_BeginLayout(WMScreen *scr);
void W_EndLayout(WMScreen *scr);
void W_ForgetMeasure(W_View *view);	/* changed during a pass: it and what holds it measured again */

/* a grid (layoutgrid.c): the layout manager of a grid box, knowing only the views it places */
typedef struct W_GridSpec {
	int columns;
	int border;	/* around the cells */
	int spacing;	/* between two columns, two rows */
	Bool homogeneous;	/* every column as wide as the widest, every row as tall as the tallest */
} W_GridSpec;

WMSize W_GridPreferredSize(WMArray *children, const W_GridSpec *spec);
int W_GridHeightForWidth(WMArray *children, const W_GridSpec *spec, int width);
void W_GridArrange(W_View *container, WMArray *children, const W_GridSpec *spec);
/* what a child of a box or a grid needs: measured, or its size when added (one that does not measure itself) */
WMSize W_LayoutChildPreferred(W_View *view);
void W_LeaveSameWidth(W_View *view);	/* out of its WMSetLayoutSameWidth group (destroyed) */
uint32_t W_RGBAToPixel(unsigned r, unsigned g, unsigned b, unsigned a);
void W_PaintTextAndImage(WMPainter *p, WMView *view, int wrap, WMColor *textColor,
			 WMFont *font, WMReliefType relief, W_BezelKind kind, const char *text,
			 WMAlignment alignment, WMPixmap *image, WMImagePosition position,
			 WMColor *backColor, int ofs);
/*
 * A view in a color of the application's own (WMSetWidgetBackgroundColor,
 * or that of the nearest ancestor it shows through) rather than the face
 * of the palette. A theme leaves such views as the application made them:
 * their color, NeXT's edges around it and text that reads on it.
 */
/* a key of Window Maker's style: the defaults, then the session's domain (texture.c) */
WMPropList *W_GetStyleObject(const char *key);
/* ink as it reads on a part of ARGB32 pixels (stride in pixels) */
WMColor *W_CreateReadableColorOnPixels(WMScreen *scr, WMColor *ink, const uint32_t *pixels, size_t stride, int x,
				       int y, int w, int h);
Bool W_ViewHasOwnColor(W_View *view);
WMColor *W_ViewTextColor(W_View *view);	/* the palette's text, or black or white on an own color */
void W_PaintViewRelief(WMPainter *p, W_View *view, int x, int y, unsigned width, unsigned height,
		       WMReliefType relief);
void W_PaintReliefWithColors(WMPainter *p, int x, int y, unsigned width, unsigned height,
			     WMReliefType relief, WMColor *black, WMColor *dark, WMColor *light,
			     WMColor *white);
void W_PaintGlyphs(WMPainter *p, WMFont *font, uint32_t color, int x, int baseline,
		   const char *text, int length);
void W_PaintTriangle(WMPainter *p, WMColor *color, int x, int y, int size, int direction);
/* a drag the compositor carries out of the program (dragdrop.c) */
WMData *W_DragFetchExternal(WMScreen *scr, char *type);
void W_DragExternalEnded(WMScreen *scr, Bool deposited);
/* another program's drag over our windows (the backend tells): its types, where it is, its drop */
void W_DragExternalEnter(WMScreen *scr, W_View *top, WMArray *types);
WMDragOperationType W_DragExternalMotion(WMScreen *scr, W_View *top, int x, int y);
void W_DragExternalLeave(WMScreen *scr);
Bool W_DragExternalDrop(WMScreen *scr, W_View *top, int x, int y, unsigned mods,
			WMData *(*fetch)(void *ctx, const char *type), void *ctx);

/* memory the entries of a menu point to, freed with the menu (wmenu.c) */
void W_MenuAdopt(WMMenu *menu, void *memory);
/* the theme icon of a menu entry, drawn again in the colors of each state of the entry
 * (normal, highlighted, disabled), for the icon themes whose icons take the ink of the text */
enum { W_MENU_ICON_NORMAL, W_MENU_ICON_HIGHLIGHTED, W_MENU_ICON_DISABLED, W_MENU_ICON_INKS };
void W_SetMenuItemIconName(WMMenuItem *item, const char *name);
const char *W_GetMenuItemIconName(WMMenuItem *item);
/* the theme icon of an entry, its picture drawn only when it is shown or asked for */
void W_SetMenuItemLazyIcon(WMMenuItem *item, WMScreen *scr, const char *name, int size);
void W_CopyMenuItemIcon(WMMenuItem *to, WMMenuItem *from);
Bool W_MenuItemHasIcon(WMMenuItem *item);
WMPixmap *W_CreateMenuIconPixmap(WMScreen *scr, const char *name, int size);	/* in the menu's colors */
WMPixmap *W_GetMenuItemInkedIcon(WMMenuItem *item, int state, uint32_t text, uint32_t back);
void W_SetMenuItemInkedIcon(WMMenuItem *item, int state, uint32_t text, uint32_t back, WMPixmap *pix);
void W_PaintFillPolygon(WMPainter *p, WMColor *color, const WMPoint *pts, int n);
void W_PaintFocusRect(WMPainter *p, int x, int y, unsigned width, unsigned height);
void W_PaintFocusRing(WMPainter *p, int x, int y, unsigned width, unsigned height, double radius);
/* the rounded primitives of the soft look: premultiplied pixels, logical coordinates (painter.c) */
void W_PaintRoundRect(WMPainter *p, uint32_t top, uint32_t bottom, double x, double y, double w, double h,
		      double r);
void W_PaintRoundRectOutline(WMPainter *p, uint32_t color, double x, double y, double w, double h, double r,
			     double width);
void W_PaintRoundCorners(WMPainter *p, uint32_t color, double x, double y, double w, double h, double r);
void W_ClearRoundCorners(WMPainter *p, double x, double y, double w, double h, double r);	/* made transparent */
typedef struct W_RoundCorners W_RoundCorners;
W_RoundCorners *W_SaveRoundCorners(WMPainter *p, double w, double h, double r);
void W_RestoreRoundCorners(WMPainter *p, W_RoundCorners *c);	/* and frees them */
void W_SetViewRoundKind(W_View *view, int kind);	/* W_BezelKind, or -1: square */
void W_RoundViewCorners(WMPainter *p, W_View *view, double x, double y, double w, double h, double r);	/* look.c */
uint32_t W_MixPixels(uint32_t a, uint32_t b, double t);	/* a toward b by t */
uint32_t W_ScalePixel(uint32_t px, double alpha);	/* made translucent */
W_View *W_ViewPaintedBy(W_View *view);
void W_SetViewOverPaintProc(WMView *view, WMViewPaintProc *proc);	/* view.c */

/*
 * The borders of the widgets (look.c): WINGs' reliefs in the classic look
 * (W_PaintBezel as WMPaintRelief, W_PaintViewBezel as W_PaintViewRelief),
 * rounded by the kind of widget in the soft look. Drawn after what is
 * inside: the corners outside the rounding take the color behind.
 */
void W_PaintBezel(WMPainter *p, W_View *view, W_BezelKind kind, int x, int y, unsigned width, unsigned height,
		  WMReliefType relief);
void W_PaintViewBezel(WMPainter *p, W_View *view, W_BezelKind kind, int x, int y, unsigned width,
		      unsigned height, WMReliefType relief);
int W_BezelRadius(WMScreen *scr, W_BezelKind kind, unsigned width, unsigned height);	/* 0 in the classic look */
/* the text of a list's row in that state (not retained) */
WMColor *W_ListItemTextColor(WMScreen *scr, int state);

/* ------------------------------------------------------------------ */
/* View functions (view.c)                                            */
/* ------------------------------------------------------------------ */

W_View *W_CreateView(W_View *parent);
W_View *W_CreateTopView(WMScreen *screen, WMSurfaceKind kind);
W_View *W_RetainView(W_View *view);
void W_ReleaseView(W_View *view);
void W_RealizeView(W_View *view);
void W_MapView(W_View *view);
void W_UnmapView(W_View *view);
void W_MapSubviews(W_View *view);
void W_UnmapSubviews(W_View *view);
void W_DestroyView(W_View *view);
void W_MoveView(W_View *view, int x, int y);
void W_ResizeView(W_View *view, unsigned width, unsigned height);
void W_RedisplayView(W_View *view);
void W_RaiseView(W_View *view);
void W_LowerView(W_View *view);
void W_ReparentView(W_View *view, W_View *newParent, int x, int y);
void W_SetViewBackgroundColor(W_View *view, WMColor *color);
void W_SetViewBackgroundPixmap(W_View *view, WMPixmap *pix);
void W_SetViewCursor(W_View *view, WMCursorShape cursor);
W_View *W_TopLevelOfView(W_View *view);
/* a text field of the view takes the keys, or no more: the backend tells the compositor
 * (a virtual keyboard comes) */
void W_ViewTextInput(W_View *view, Bool active);
Bool W_IsViewVisible(W_View *view);	/* mapped up to a mapped top level */
Bool W_IsAncestorOf(W_View *ancestor, W_View *view);
WMPoint W_ViewPositionInTopLevel(W_View *view);
W_View *W_ViewAtPoint(W_View *top, int x, int y);

/* touch.c: the fingers of a touchscreen (TouchBegin... from the backend) */
void W_HandleTouch(WMScreen *scr, WMEvent *event);
void W_InvalidateView(W_View *view);
void W_FlushTopLevel(W_View *top);
void W_PaintViewTree(W_View *view, WMPainter *p);
void W_SetViewTitle(W_View *top, const char *title);
void W_UpdateTopLevelHints(W_View *top);
void W_MoveTopLevel(W_View *top, int x, int y);

/* ------------------------------------------------------------------ */
/* Events (event.c)                                                   */
/* ------------------------------------------------------------------ */

void W_CallEventHandlers(W_View *view, WMEvent *event);
Bool W_HasEventHandlerFor(W_View *view, int type);
void W_SetFocusOfTopLevel(W_View *toplevel, W_View *view);
void W_FocusNext(W_View *view, Bool backwards);
W_View *W_FocusedViewOfToplevel(W_View *view);
Bool W_FocusedViewIsKey(W_View *view);	/* view has keyboard focus right now */
void W_SetKeyWindow(WMScreen *scr, W_View *top);
void W_ViewDestroyed(W_View *view);	/* clears screen references */
void W_TopLevelMapped(W_View *top);
void W_TopLevelUnmapped(W_View *top);
void W_SendSyntheticEvent(W_View *view, int type);
unsigned long W_CurrentTime(void);
long W_EventMaskForType(int type);
Bool W_KeyEquivalentMatches(unsigned keysym, unsigned state, unsigned wantSym,
			    unsigned wantMods);

/* ------------------------------------------------------------------ */
/* Screen internals                                                   */
/* ------------------------------------------------------------------ */

WMScreen *W_DefaultScreen(void);

/* the colors of the palette (screen.c), each slot of the screen's by its name there */
typedef struct {
	RColor back, light, dark, shadow, text, dim, base, selected, selectedText, accent;
	RColor control, mark, knob, separator, sidebar, secondaryText;
} W_Palette;

/* the palette the defaults give, without a screen: True when it is a theme's */
Bool W_ReadPalette(Bool highContrast, Bool flashing, W_Palette *palette);
void W_InitSystemPixmaps(WMScreen *scr);
void W_RecolorSystemPixmaps(WMScreen *scr);	/* drawn again in the colors of the palette */
void W_RestyleScrollers(WMScreen *scr);	/* the open scrollers not styled by the program, in ScrollerStyle */
Bool W_LoadLookDefaults(WMScreen *scr);	/* InterfaceStyle, InterfaceCornerScale: True when they changed (look.c) */
/* ScrollerVisibility: overlay (thin, over the content, thin pixels) or in its own column; WMList, WMScrollView,
 * WMText place them so, at the side of ScrollerPosition, again on WMScrollerDefaultsDidChangeNotification */
void W_SetScrollerShown(WMScroller *sPtr, Bool overlay, int thin);
#define W_SCROLLERS_OVERLAY(scr) (!(scr)->scrollersAlways)
#define W_SCROLLERS_LEFT(scr) ((scr)->scrollersLeft)
void W_ApplyPalette(WMScreen *scr);	/* the palette made again (accessibility.c), the windows repainted */
Bool W_TextFieldIsSecure(WMTextField *tPtr);
WMButtonType W_ButtonType(WMButton *bPtr);
Bool W_ReloadGlobalDefaults(WMUserDefaults *db);	/* WMGLOBAL read again if changed on disk */
void W_ReleaseSystemPixmaps(WMScreen *scr);
void W_AddIconThemeSources(WMArray *paths);	/* the desktop's settings its name comes from, when WMGLOBAL has none */
WMArray *W_DesktopColorsSources(void);	/* the files WMGetDesktopColors read last; NULL before */
Bool W_ReloadIconThemeName(void);	/* the icon theme read again: True when it is another */
void W_ReleaseFileIcons(WMScreen *scr);	/* the file panel's icons made again at their next paint */
WMPixmap *W_SysPixmap(WMScreen *scr, int which);	/* not retained */
/* the icon of a name at size (WMFindIconFile: the exact name in every theme before a shorter one)
 * in the colors given, fitted inside size x size; NULL: none */
/*
 * *inInk (when not NULL): True when the icon found is drawn in the ink of
 * the text alone: a symbolic one (its file named "-symbolic", recolored as
 * text is) or one that paints all of it in colors->text (current-color-scheme)
 */
RImage *W_RenderIconNamed(const char *name, int size, const RIconColors *colors, Bool *inInk);
/* a pixmap drawn at paint time (WMCreateScalableIconPixmap...) dimmed for a control disabled;
 * NULL: not one of those (the image dimmed instead) */
WMPixmap *W_CreateDimmedPixmap(WMPixmap *pixmap);

/* fonts */
void W_InitFonts(WMScreen *scr);
void W_ReleaseFonts(WMScreen *scr);
Bool W_RefreshFonts(WMScreen *scr);	/* the fonts chosen or the language changed: True when made again */
void W_ReleaseDecorations(WMScreen *scr);
const W_Glyph *W_FontGlyph(WMFont *font, unsigned int codepoint);
/* the installed font that draws codepoint in this one (its own, or the one it falls back to), the glyph's
 * index in it; NULL when a built-in face or the replacement character does (W_FontGlyph) */
struct W_FontFile *W_FontSourceFor(WMFont *font, unsigned int codepoint, unsigned *glyph);
/* a glyph of a font file at this font's size; codepoint: the character it is cmap's glyph of, 0 none */
const W_Glyph *W_FontFileGlyph(WMFont *font, struct W_FontFile *file, unsigned glyph, unsigned int codepoint);
/* rasterizes a glyph outline of `face` at `pixelSize` (fontraster.c) */
/* W_RASTER_STRONG_MARK: a quote mark, its strokes made readable at text sizes (fontraster.c) */
#define W_RASTER_STRONG_MARK 1
W_Glyph *W_RasterizeGlyph(const W_FaceData *face, const W_OutlineGlyph *outline, int pixelSize, int flags);
/* rasterizes path commands of a font with unitsPerEm at pixelSize */
W_Glyph *W_RasterizePath(const unsigned char *path, int unitsPerEm, unsigned advance, int pixelSize, int flags);
/* installed fonts (fontdb.c; the lookups are in WFontFile.h) */
void W_ResetFallbackFonts(void);	/* another language: its families first again */
void W_ReleaseSystemFonts(void);
void W_FreeGlyph(W_Glyph *glyph);
int W_FontAscent(WMFont *font);

/* balloons */
void W_InitBalloons(WMScreen *scr);
void W_ReleaseBalloons(WMScreen *scr);
void W_BalloonHandleEnterView(W_View *view);
void W_BalloonHandleLeaveView(W_View *view);
void W_BalloonHide(WMScreen *scr);

/* drag and drop */
Bool W_DragHandleEvent(WMScreen *scr, WMEvent *event);	/* True if consumed */
void W_DragViewDestroyed(W_View *view);
void W_ReleaseDrag(WMScreen *scr);

/* selections */
void W_SelectionViewDestroyed(W_View *view);

/* menus: wmenu.c */

/* buttons: keyboard equivalents (wbutton.c) */
Bool W_HandleButtonKeyEquivalent(W_View *top, WMEvent *event);
void W_SetButtonDefault(WMButton *bPtr, Bool isDefault);	/* what Return does: drawn so in the soft look */

/* scroller helpers */
int W_ListLineRoom(WMList *lPtr);
Bool W_ShowOverlayLines(W_View *view);
void W_ScrollerSetPartHit(WMScroller *sPtr, WMScrollerPart part);

/* list helpers used by the browser */
void W_SetListFocusHighlight(WMList *lPtr, Bool flag);

/* text field focus helpers */
void W_TextFieldGotFocus(WMTextField *tPtr);

/* shared objects (panels) register their teardown with the screen */
typedef void W_CleanupProc(void *data);
void W_AddScreenCleanup(WMScreen *scr, W_CleanupProc *proc, void *data);
void W_RemoveScreenCleanup(WMScreen *scr, void *data);

/* misc */
int W_RegisterUserWidget(void);
#define W_CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

/* Default configuration (W_getconf_*) */
extern int W_DoubleClickDelay;

/* wmenu.c, for the menu editor (wmenueditor.c) */
void W_MenuAttachView(WMMenu *m, WMView *view);
void W_MenuDetachView(WMMenu *m);
void W_PaintMenu(WMView *view, WMPainter *p, WMMenu *m);
void W_MenuLayout(WMMenu *m);
int W_MenuItemAt(WMMenu *m, int x, int y);
int W_MenuItemTop(WMMenu *m, int index);
int W_MenuItemHeight(WMMenu *m, int index);
int W_MenuTitleHeight(WMMenu *m);
void W_MenuSetHighlight(WMMenu *m, int index);

/* desktop.c, for xdgmenu.c */
struct W_DesktopEntry;
Bool W_DesktopEntryUsable(struct W_DesktopEntry *e);
Bool W_DesktopEntryNoDisplay(struct W_DesktopEntry *e);
Bool W_IconExists(const char *name);
int W_CompareNames(const char *a, const char *b);
Bool W_DirectoryFallback(const char *file, const char **name, const char **icon);

#endif /* _WINGSP_H_ */
