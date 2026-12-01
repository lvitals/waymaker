/*
 * wiconpanel.c -- the Icon Chooser
 *
 * As Window Maker's (src/dialog.c, IconPanel): a list at the left to pick
 * where the icons come from -- here the categories of the icon theme (the
 * Context of its directories), all of them, or the unthemed pixmaps --, the
 * icons of it at the right, each drawn with its name, the chosen one in a
 * preview, its name in the File Name field below. Typing there narrows the
 * icons to the names with that text; Browse picks an image file instead.
 * OK (or Return, or a double click) gives the name, Cancel (or Escape) none.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CATEGORIES_W 150	/* the list of categories: at least this wide */
#define ICONS_W 200	/* the list of icons */
#define LISTS_H 160	/* both: at least this tall */
#define PREVIEW_SIZE 76	/* the icon chosen, shown larger */
#define PANEL_W 480
#define PANEL_H 290
#define ROW_H 40	/* a row of the icons: a 32 pixel icon and its name */
#define ROW_ICON 32
#define PREVIEW 64
#define CELL_INSET 4	/* a row's icon: clear of its left edge */
#define ICON_GAP 6	/* between the icon and its name */

typedef struct {
	WMWindow *win;
	WMList *categories, *icons;
	WMLabel *preview;
	WMLabel *catTitle, *iconTitle, *previewTitle, *fieldLabel;
	WMTextField *field;
	WMButton *ok, *cancel, *browse;
	WMArray *contexts;	/* char*: the categories after "All" (the last: the pixmaps) */
	WMArray *names;	/* char*: the icons of the category chosen */
	WMHashTable *pixmaps;	/* name -> WMPixmap* (ROW_ICON), drawn once */
	Bool filling;	/* the field set from the list: the icons not narrowed */
	int result;	/* 1: OK, 0: cancelled */
} IconPanel;

static WMPixmap *rowPixmap(IconPanel *panel, const char *name)
{
	WMPixmap *pix = WMHashGet(panel->pixmaps, name);

	if (pix == NULL) {
		char *key = wstrdup(name);

		pix = WMCreatePixmapFromIconName(WMWidgetScreen(panel->win), name, ROW_ICON);
		/* a name the theme cannot draw: kept as such, not looked up again */
		WMHashInsert(panel->pixmaps, key, pix ? (void *)pix : (void *)panel);
	}
	return pix == (void *)panel ? NULL : pix;
}

static void paintIcon(WMList *lPtr, int index, WMPainter *p, char *text, int state, WMRect *rect)
{
	IconPanel *panel = WMGetHangedData(lPtr);
	WMScreen *scr = WMWidgetScreen(lPtr);
	int x = rect->pos.x, y = rect->pos.y, w = (int)rect->size.width, h = (int)rect->size.height;
	int tx = x + CELL_INSET + ROW_ICON + ICON_GAP;
	WMPixmap *pix;

	(void)index;
	if (text && (pix = rowPixmap(panel, text)) != NULL) {
		WMSize s = WMGetPixmapSize(pix);

		WMPaintPixmap(p, pix, x + CELL_INSET + (ROW_ICON - (int)s.width) / 2, y + (h - (int)s.height) / 2);
	}
	if (text) {
		WMPainterPushClip(p, tx, y, (unsigned)WMAX(1, x + w - tx - 2), (unsigned)h);
		WMPaintString(p, scr->normalFont, W_ListItemTextColor(scr, state), tx,
			      y + (h - (int)WMFontHeight(scr->normalFont)) / 2, text, -1);
		WMPainterPopClip(p);
	}
	if (state & WLDSFocused)
		W_PaintFocusRect(p, x, y, (unsigned)w, (unsigned)h);
}

static void showPreview(IconPanel *panel, const char *name)
{
	WMPixmap *pix = name && *name ? WMCreatePixmapFromIconName(WMWidgetScreen(panel->win), name, PREVIEW) :
		NULL;

	WMSetLabelImage(panel->preview, pix);
	if (pix)
		WMReleasePixmap(pix);
}

static Bool containsNoCase(const char *s, const char *part)
{
	size_t n = strlen(part);

	for (; *s; s++)
		if (strncasecmp(s, part, n) == 0)
			return True;
	return n == 0;
}

/* the icons of the category chosen with the text typed in their names, the one named chosen */
static void fillIcons(IconPanel *panel, const char *filter, const char *chosen)
{
	int i, row = -1;

	WMClearList(panel->icons);
	for (i = 0; panel->names && i < WMGetArrayItemCount(panel->names); i++) {
		const char *name = WMGetFromArray(panel->names, i);

		if (filter && *filter && !containsNoCase(name, filter))
			continue;
		WMAddListItem(panel->icons, name);
		if (chosen && strcmp(name, chosen) == 0)
			row = WMGetListNumberOfRows(panel->icons) - 1;
	}
	if (row >= 0) {
		WMSelectListItem(panel->icons, row);
		WMSetListPosition(panel->icons, row > 2 ? row - 2 : 0);
	}
}

static void categoryChosen(WMWidget *w, void *data)
{
	IconPanel *panel = data;
	int row = WMGetListSelectedItemRow(panel->categories);
	char *text = WMGetTextFieldText(panel->field);

	(void)w;
	if (panel->names)
		WMFreeArray(panel->names);
	panel->names = WMListIconNames(row <= 0 ? NULL : WMGetFromArray(panel->contexts, row - 1));
	/* the name in the field chosen when it is there; else the field narrows the icons */
	fillIcons(panel, NULL, text);
	if (WMGetListSelectedItemRow(panel->icons) < 0 && text && *text && text[0] != '/')
		fillIcons(panel, text, NULL);
	free(text);
}

static void iconChosen(WMWidget *w, void *data)
{
	IconPanel *panel = data;
	WMListItem *item = WMGetListSelectedItem(panel->icons);

	(void)w;
	if (item == NULL)
		return;
	panel->filling = True;
	WMSetTextFieldText(panel->field, item->text);
	panel->filling = False;
	showPreview(panel, item->text);
}

static void finish(IconPanel *panel, int result)
{
	panel->result = result;
	WMBreakModalLoop(WMWidgetScreen(panel->win));
}

static void buttonClicked(WMWidget *w, void *data)
{
	IconPanel *panel = data;

	finish(panel, w == (WMWidget *)panel->ok);
}

static void iconDoubleClicked(WMWidget *w, void *data)
{
	iconChosen(w, data);
	finish(data, 1);
}

static void closeClicked(WMWidget *w, void *data)
{
	(void)w;
	finish(data, 0);
}

static void browseClicked(WMWidget *w, void *data)
{
	IconPanel *panel = data;
	WMOpenPanel *op = WMGetOpenPanel(WMWidgetScreen(panel->win));
	char *types[] = { "png", "svg", "xpm", "jpg", "jpeg", NULL };

	(void)w;
	if (op && WMRunModalFilePanelForDirectory(op, panel->win, "/usr/share/pixmaps", _("Icon"), types)) {
		char *f = WMGetFilePanelFileName(op);

		if (f) {
			panel->filling = True;
			WMSetTextFieldText(panel->field, f);
			panel->filling = False;
			showPreview(panel, f);
			WMUnselectAllListItems(panel->icons);
		}
		free(f);
	}
}

/* typed: the icons narrowed to it, the preview of the name typed */
static void fieldChanged(void *observer, WMNotification *n)
{
	IconPanel *panel = observer;
	char *text;

	(void)n;
	if (panel->filling)
		return;
	text = WMGetTextFieldText(panel->field);
	if (text && text[0] != '/')
		fillIcons(panel, text, text);
	showPreview(panel, text);
	free(text);
}

static void keyPressed(WMEvent *event, void *data)
{
	IconPanel *panel = data;

	if (event->keysym == WK_Return || event->keysym == WK_KP_Enter)
		WMPerformButtonClick(panel->ok);
	else if (event->keysym == WK_Escape)
		WMPerformButtonClick(panel->cancel);
}

static WMLabel *title(WMWindow *win, const char *text)
{
	WMLabel *l = WMCreateLabel(win);

	WMSetLabelText(l, text);
	return l;
}

static WMButton *button(IconPanel *panel, const char *text, int w, WMAction *action)
{
	WMButton *b = WMCreateCustomButton(panel->win, WBBSpringLoadedMask | WBBPushInMask | WBBPushLightMask |
					   WBBPushChangeMask);

	WMSetButtonText(b, text);
	/* at least as wide as it was made, wider when its text needs it */
	WMSetWidgetPreferredSize(b, (unsigned)WMAX(w, (int)WMGetWidgetPreferredSize(b).width), 0);
	WMSetButtonAction(b, action, panel);
	return b;
}

/* a column: its title over what it names */
static WMBox *titled(WMBox *row, WMLabel *t, WMWidget *w, Bool expand)
{
	WMBox *col = WMCreateColumnBox(row);

	WMSetBoxSpacing(col, WMSmallSpacing);
	WMAddBoxWidget(col, t, False, True);
	WMAddBoxWidget(col, w, expand, expand);
	WMAddBoxWidget(row, col, expand, True);
	return col;
}

/*
 * Rows of boxes: the categories, the icons and the preview taking the
 * height, the file name across, the buttons at the bottom right; measured
 * from their texts, so another language or a larger font never cuts them.
 */
static void layout(IconPanel *panel)
{
	WMBox *content = WMCreateWindowBox(panel->win), *row;

	WMSetBoxBorderWidth(content, WMPanelMargin);
	row = WMCreateRowBox(content);
	WMSetWidgetPreferredSize(panel->categories, CATEGORIES_W, LISTS_H);
	titled(row, panel->catTitle, (WMWidget *)panel->categories, True);
	WMSetWidgetPreferredSize(panel->icons, ICONS_W, LISTS_H);
	titled(row, panel->iconTitle, (WMWidget *)panel->icons, True);
	WMSetWidgetPreferredSize(panel->preview, PREVIEW_SIZE, PREVIEW_SIZE);
	titled(row, panel->previewTitle, (WMWidget *)panel->preview, False);
	WMAddBoxWidget(content, row, True, True);

	row = WMCreateRowBox(content);
	WMAddBoxWidget(row, panel->fieldLabel, False, False);
	WMAddBoxWidget(row, panel->field, True, True);
	WMAddBoxWidget(content, row, False, True);

	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);
	WMAddBoxWidget(row, panel->browse, False, False);
	WMAddBoxSpace(row, WMLargeSpacing, False);
	WMAddBoxWidget(row, panel->cancel, False, False);
	WMAddBoxWidget(row, panel->ok, False, False);
	WMAddBoxWidget(content, row, False, True);
}

char *WMRunIconChooserPanel(WMScreen *scr, WMWindow *owner, const char *wtitle, const char *icon)
{
	IconPanel panel;
	WMHashEnumerator en;
	void *pix, *key;
	char *chosen = NULL;
	int i;

	memset(&panel, 0, sizeof(panel));
	panel.win = owner ? WMCreatePanelWithStyleForWindow(owner, "iconChooser", WMTitledWindowMask |
							      WMClosableWindowMask | WMResizableWindowMask) :
		WMCreateWindowWithStyle(scr, "iconChooser", WMTitledWindowMask | WMClosableWindowMask |
					WMResizableWindowMask);
	WMSetWindowTitle(panel.win, wtitle ? wtitle : _("Icon Chooser"));
	WMSetWindowLevel(panel.win, WMModalPanelWindowLevel);
	WMSetWindowCloseAction(panel.win, closeClicked, &panel);
	WMResizeWidget(panel.win, PANEL_W, PANEL_H);	/* larger when its content needs it */
	panel.pixmaps = WMCreateHashTable(WMStringPointerHashCallbacks);

	panel.catTitle = title(panel.win, _("Categories"));
	panel.categories = WMCreateList(panel.win);
	WMSetListAction(panel.categories, categoryChosen, &panel);
	WMAddListItem(panel.categories, _("All"));
	panel.contexts = WMListIconContexts();
	WMAddToArray(panel.contexts, wstrdup(WM_ICON_CONTEXT_PIXMAPS));
	for (i = 0; i < WMGetArrayItemCount(panel.contexts); i++)
		WMAddListItem(panel.categories, WMGetFromArray(panel.contexts, i));

	panel.iconTitle = title(panel.win, _("Icons"));
	panel.icons = WMCreateList(panel.win);
	WMHangData(panel.icons, &panel);
	WMSetListUserDrawProc(panel.icons, paintIcon);
	WMSetListUserDrawItemHeight(panel.icons, ROW_H);
	WMSetListAction(panel.icons, iconChosen, &panel);
	WMSetListDoubleAction(panel.icons, iconDoubleClicked, &panel);

	panel.previewTitle = title(panel.win, _("Preview"));
	panel.preview = WMCreateLabel(panel.win);
	WMSetLabelImagePosition(panel.preview, WIPImageOnly);
	WMSetLabelRelief(panel.preview, WRSunken);

	panel.fieldLabel = title(panel.win, _("File Name:"));
	panel.field = WMCreateTextField(panel.win);
	WMSetTextFieldText(panel.field, icon ? icon : "");
	WMAddNotificationObserver(fieldChanged, &panel, WMTextDidChangeNotification, panel.field);

	panel.browse = button(&panel, _("Browse..."), 100, browseClicked);
	panel.cancel = button(&panel, _("Cancel"), 80, buttonClicked);
	panel.ok = button(&panel, _("OK"), 80, buttonClicked);
	WMSetButtonImage(panel.ok, W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW));
	WMSetButtonAltImage(panel.ok, W_SysPixmap(scr, W_SYSIMG_BUTTON_ARROW_PUSHED));
	WMSetButtonImagePosition(panel.ok, WIPRight);
	WMSetWidgetPreferredSize(panel.ok, 0, 0);	/* measured again with its arrow */
	WMSetWidgetPreferredSize(panel.ok, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetWidgetPreferredSize(panel.ok).width), 0);
	WMCreateEventHandler(WMWidgetView(panel.win), KeyPressMask, keyPressed, &panel);
	layout(&panel);

	WMRealizeWidget(panel.win);
	WMMapSubwidgets(panel.win);
	/* "All", the icon given chosen in it */
	WMSelectListItem(panel.categories, 0);
	categoryChosen(NULL, &panel);
	showPreview(&panel, icon);
	WMMapWidget(panel.win);
	WMSetFocusToWidget(panel.field);
	WMRunModalLoop(scr, WMWidgetView(panel.win));

	if (panel.result == 1) {
		char *text = WMGetTextFieldText(panel.field);

		chosen = wstrdup(text ? text : "");
		free(text);
	}
	WMRemoveNotificationObserver(&panel);
	WMUnmapWidget(panel.win);
	WMDestroyWidget(panel.win);
	en = WMEnumerateHashTable(panel.pixmaps);
	while (WMNextHashEnumeratorItemAndKey(&en, &pix, &key)) {
		if (pix != (void *)&panel)
			WMReleasePixmap(pix);
		wfree(key);
	}
	WMFreeHashTable(panel.pixmaps);
	WMFreeArray(panel.contexts);
	if (panel.names)
		WMFreeArray(panel.names);
	return chosen;
}
