/*
 * wmenu.c -- menus in the look of Window Maker, with icons
 *
 * A title bar (black, white bold text), then the entries: gray, each one
 * raised, the highlighted one white, a triangle on those that open a
 * submenu, an icon at the left when the entry has one (a theme icon name
 * or any image libwings reads). The behaviour is Window Maker's (menu.c):
 *
 *   - submenus open beside their entry as the pointer reaches it, to the
 *     right, or to the left when the screen ends (and then their own
 *     submenus too), kept on the screen vertically;
 *   - moving toward an open submenu across other entries does not switch
 *     it at once (the selection waits MENU_SELECT_DELAY);
 *   - a menu taller or wider than the screen scrolls, with its submenus,
 *     while the pointer pushes against the edge of the screen, and with
 *     the wheel or two fingers (TouchscreenNaturalScrolling) over it;
 *   - a click on an entry (or a press, a drag and a release on it) blinks
 *     it and runs its action, closing the menus that are not torn off;
 *   - dragging the title tears the menu off: a copy stays with a close
 *     button, keeps working after an entry runs; a double click on its
 *     title shades it to the title bar and back, with Alt or Super held
 *     lowers it under the windows and back (saved with it);
 *   - keys: arrows, Home, End, the first letter of an entry, Return,
 *     Escape (closes the menus), Left (back to the parent menu).
 *
 * A submenu shows in the fonts of the menu it opens from (WMSetMenuFonts on
 * the first menu sets them for all of its submenus, those made later too).
 *
 * Entries can show a state at their left (check marks), and a menu can
 * change while shown: WMMenuChanged() lays it out again and brings its
 * torn off copies up to date (a window list, as Window Maker's).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>
#include <WINGs/WDock.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <math.h>
#include <string.h>

#define PAD 6
#define ARROW_W 14
#define SEPARATOR_H 7	/* room around its line */
#define SEPARATOR_INSET 4	/* its line apart from the edges */
#define SOFT_INSET 4	/* the soft look: a separator's line this much further from the sides */
#define MIN_WIDTH 110
#define ROW_PAD 6	/* an entry, the title: a line of their font and this much */
#define ICON_PAD 4	/* an entry with an icon: at least the icon and this much */
#define TITLE_EXTRA 8	/* the title: a little wider than its text */
#define TRAILING 4	/* after an entry's last part */
#define INDICATOR_GAP 4	/* a check mark's picture: clear of the entry's text */
#define CLOSE_INSET 3	/* the close button of a torn off menu: inside the title by this */
#define CLOSE_EDGE 4	/* and this far from its right end */
#define SUBMENU_ARROW_LEAD 2	/* the arrow of a submenu, in its column */
#define SUBMENU_ARROW_W 5
#define SUBMENU_ARROW_H 8
#define SUBMENU_SLACK 8	/* the pointer on its way to a submenu: this much above and under it still counts */
#define DEFAULT_ICON 16	/* the icons of the entries */
#define MIN_ICON 4
#define DEFAULT_SCROLL_STEP 10	/* a menu taller than the screen: pixels each time */
#define DEFAULT_SCROLL_DELAY 5	/* ms between */
#define FASTEST_SPEED 4	/* MenuScrollSpeed: 0 ultraslow ... 4 ultrafast */
#define MENU_SELECT_DELAY 200	/* ms: crossing entries on the way to a submenu */
/*
 * How menus behave (WMSetMenuBehaviour, Window Maker's Menu Preferences):
 * submenus kept inside the screen (WrapMenus), menus past its edges
 * scrolled (ScrollableMenus) at a speed (MenuScrollSpeed: pixels each
 * time, ms between), submenus lined up with the top of their menu
 * (AlignSubmenus), h/j/k/l as the arrows (ViKeyMenus).
 */
static struct {
	Bool wrapInside, scrollable, align, viKeys;
	int scrollStep, scrollDelay;
} behaviour = { True, True, False, False, DEFAULT_SCROLL_STEP, DEFAULT_SCROLL_DELAY };

#define MENU_SCROLL_STEP (behaviour.scrollStep)	/* pixels a scrolling menu moves each time */
#define MENU_SCROLL_DELAY (behaviour.scrollDelay)
#define MENU_BLINK_DELAY 60	/* ms per half blink of a chosen entry */
#define MENU_BLINK_COUNT 2
#define DOUBLE_CLICK 400
#define INDICATOR_W 14	/* the column of the check marks */

struct W_Menu {
	WMScreen *screen;
	char *title;
	WMArray *items;	/* WMMenuItem* */
	W_View *view;	/* the popup, created when first shown */
	struct W_Menu *parent;	/* the menu that opened it */
	struct W_Menu *openSub;	/* the submenu shown now */
	struct W_Menu *owner;	/* the menu it was added to (and that destroys it) */
	W_View *ownerTop;	/* the window it belongs to */
	Bool torn;	/* torn off: kept on the screen, with a close button */
	Bool closeHover;	/* the pointer over that button: its symbol shows (the round ones) */
	Bool closePushed;	/* that button drawn pushed in: pressed, the pointer over it */
	Bool kept;	/* torn off, on the screen before WMRestoreTornOffMenus() */
	char *path;	/* torn off: the titles of the menus down to the one it copies, \n separated */
	Bool pressTitle, moving;	/* the title is being dragged */
	int grabX, grabY;	/* where in the menu the title was taken */
	int pressRootX, pressRootY;
	struct W_Menu *tearing;	/* the copy being dragged off this menu */
	Bool closeOnRelease;	/* torn off by a drag, kept (unseen) for the drag to go on: closed at the release */
	int highlighted;
	int iconSize;
	WMFont *titleFont, *font;
	Bool shown, armed, hasIcons, hasSubmenus;
	Bool openLeft;	/* submenus open to the left: the screen ended on the right */
	Bool shaded;	/* torn off, reduced to its title bar */
	unsigned long titleClickTime;
	int anchorX, anchorY;	/* the pointer last seen on the entry of the open submenu */
	WMHandlerID delayTimer;	/* a selection postponed on the way to a submenu */
	Bool indicators;	/* a column for the state of the entries (check marks) */
	struct W_Menu *source;	/* torn off: the menu it copies (kept up to date by WMMenuChanged) */
	char *rootTitle;	/* torn off: the title of the root menu it comes from */
	Bool lowered;	/* torn off, under the windows (Mod+double click on its title) */
	void (*fillAction)(WMMenu *menu, void *data);	/* its entries made just before it shows */
	void *fillData;
	unsigned modifiers;	/* Shift, Control, Alt held while it is open (WMGetMenuModifiers) */
	Bool refillOnModifiers;	/* made again by fillAction when they change */
	int minWidth;	/* then as wide as the widest it can be made (held steady as they change) */
	WMArray *adopted;	/* memory its entries use, freed with it */
	int titleH, itemH, width;
	W_ViewDelegate moveDelegate;	/* its open submenus go where it goes */
	void (*closeAction)(WMMenu *menu, void *data);
	void *closeData;
	void (*tearAction)(WMMenu *menu, Bool torn, void *data);	/* its copy torn off, or gone */
	void *tearData;
	void (*edgeAction)(WMMenu *menu, int direction, void *data);	/* Left, Right past its edges */
	void *edgeData;
	Bool editing;	/* drawn by a menu editor (W_MenuAttachView): disabled entries and separators can be chosen */
};

static void closeChain(WMMenu *menu);
static void ensureView(WMMenu *m);

/* Left on the menu opened first, Right on an entry with no submenu: told to
 * the first menu's edge action (a menu bar goes to the menu beside) */
static void edge(WMMenu *m, int direction)
{
	while (m->parent && m->parent->openSub == m)
		m = m->parent;
	if (m->edgeAction)
		m->edgeAction(m, direction, m->edgeData);
}

/* --- geometry ------------------------------------------------------------ */

/* a menu made when it shows (Window Maker's OPEN_MENU): its fill action first */
static void fillMenu(WMMenu *m)
{
	if (m->fillAction)
		m->fillAction(m, m->fillData);
}

/* Window Maker's "normal" menu style: each entry raised (not flat, nor one texture behind them all) */
static Bool raisedEntries(void)
{
	WMPropList *v = W_GetStyleObject("MenuStyle");
	const char *style = v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;

	return !(style && (strcasecmp(style, "singletexture") == 0 || strcasecmp(style, "flat") == 0));
}

/* a separator between raised entries: one line, no room around it (their edges are a groove already) */
static int itemHeight(WMMenu *m, WMMenuItem *item)
{
	if (!WMMenuItemIsSeparator(item))
		return m->itemH;
	return raisedEntries() && !m->editing ? 1 : SEPARATOR_H;
}

/* the size its entries ask for */
static void measureMenu(WMMenu *m, int *width, int *height)
{
	int i, w, h, tw;

	m->hasIcons = m->hasSubmenus = False;
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		WMMenuItem *it = WMGetFromArray(m->items, i);

		if (W_MenuItemHasIcon(it))
			m->hasIcons = True;
		if (WMGetMenuItemHasSubmenu(it))
			m->hasSubmenus = True;
	}
	m->titleH = m->title ? (int)WMFontHeight(m->titleFont) + ROW_PAD : 0;
	m->itemH = (int)WMFontHeight(m->font) + ROW_PAD;
	if (m->hasIcons && m->itemH < m->iconSize + ICON_PAD)
		m->itemH = m->iconSize + ICON_PAD;
	w = m->title ? WMWidthOfString(m->titleFont, m->title, -1) + 2 * PAD + TITLE_EXTRA : 0;
	/* the close button it has once torn off, at the right of the title, never over its text: room for
	 * it from the start, the menu keeps its size as it is torn off */
	if (m->title)
		w += m->titleH - 2 * CLOSE_INSET + CLOSE_EDGE;
	h = m->titleH;
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		WMMenuItem *it = WMGetFromArray(m->items, i);
		char *t = WMGetMenuItemTitle(it);

		h += itemHeight(m, it);
		tw = 2 * PAD + (t ? WMWidthOfString(m->font, t, -1) : 0) + (m->indicators ? INDICATOR_W : 0) +
			(m->hasIcons ? m->iconSize + PAD : 0) + (m->hasSubmenus ? ARROW_W : 0) + TRAILING;
		if (WMGetMenuItemShortcut(it))	/* the key at the right, as Window Maker shows it */
			tw += 3 * PAD + WMWidthOfString(m->font, WMGetMenuItemShortcut(it), -1);
		if (tw > w)
			w = tw;
	}
	if (w < MIN_WIDTH)
		w = MIN_WIDTH;
	*width = w;
	*height = h;
}

static void layoutMenu(WMMenu *m)
{
	int w, h;

	measureMenu(m, &w, &h);
	if (w < m->minWidth)
		w = m->minWidth;
	m->width = w;
	if (m->shaded && m->title)
		h = m->titleH;
	W_ResizeView(m->view, (unsigned)w, (unsigned)(h > 0 ? h : 1));
}

/*
 * A menu made again as Shift, Control or Alt change: as wide from the
 * start as the widest it can be made with one of them pressed or let go,
 * so that it keeps its width (an entry turned into a longer one does not
 * move the others). Its entries made last with the modifiers held now.
 */
static void steadyWidth(WMMenu *m)
{
	static const unsigned toggles[] = { ShiftMask, ControlMask, Mod1Mask };
	unsigned held = m->modifiers;
	int i, w, h, widest = 0;

	m->minWidth = 0;
	if (!m->refillOnModifiers || !m->fillAction)
		return;
	for (i = 0; i < (int)(sizeof(toggles) / sizeof(toggles[0])); i++) {
		m->modifiers = held ^ toggles[i];
		fillMenu(m);
		measureMenu(m, &w, &h);
		widest = WMAX(widest, w);
	}
	m->modifiers = held;
	fillMenu(m);
	m->minWidth = widest;
}

/* the menu's size on the screen: in the pixels of its surface, at the zoom of the window it opens from */
static int screenWidth(WMMenu *m)
{
	return W_ScreenLength(m->view, m->view->size.width);
}

static int screenHeight(WMMenu *m)
{
	return W_ScreenLength(m->view, m->view->size.height);
}

/* the window it opens from (NULL: none) and that window's zoom (large text), from now on */
static void adoptOwner(WMMenu *m, WMView *owner)
{
	m->view->ownerView = owner ? W_TopLevelOfView(owner) : NULL;
	m->ownerTop = m->view->ownerView;
	W_FollowOwnerZoom(m->view);
}

static int itemTop(WMMenu *m, int index)
{
	int i, y = m->titleH;

	for (i = 0; i < index; i++)
		y += itemHeight(m, WMGetFromArray(m->items, i));
	return y;
}

static int itemAt(WMMenu *m, int x, int y)
{
	int i, top = m->titleH;

	if (x < 0 || x >= (int)m->view->size.width || y < top)
		return -1;
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		int h = itemHeight(m, WMGetFromArray(m->items, i));

		if (y < top + h)
			return i;
		top += h;
	}
	return -1;
}

static Bool selectable(WMMenuItem *it)
{
	return it && !WMMenuItemIsSeparator(it) && WMGetMenuItemEnabled(it);
}

/* --- painting ------------------------------------------------------------ */

/*
 * The state of an entry, in the column at its left (Window Maker's
 * indicators): its state pixmap when it has one, otherwise a check mark
 * for on (1), a small square for mixed (2: a miniaturized window in the
 * window list, as Window Maker's MI_MINIWINDOW), nothing for off.
 */
static void paintIndicator(WMPainter *p, WMMenuItem *it, WMColor *ink, int x, int y, int h)
{
	int state = WMGetMenuItemState(it);
	WMPixmap *pix = state == 1 ? WMGetMenuItemOnStatePixmap(it) :
		state == 2 ? WMGetMenuItemMixedStatePixmap(it) : WMGetMenuItemOffStatePixmap(it);
	uint32_t color = W_ColorToPixel(ink);
	int cy = y + h / 2;

	if (pix) {
		WMSize s = WMGetPixmapSize(pix);

		WMPaintPixmap(p, pix, x + (INDICATOR_W - INDICATOR_GAP - (int)s.width) / 2, y + (h - (int)s.height) / 2);
	} else if (state == 1) {
		W_PaintCapsule(p, color, x + 1, cy, x + 4, cy + 3, 0.9);
		W_PaintCapsule(p, color, x + 4, cy + 3, x + 9, cy - 4, 0.9);
	} else if (state == 2) {
		WMPaintLine(p, ink, x + 1, cy - 3, x + 7, cy - 3);
		WMPaintLine(p, ink, x + 1, cy + 3, x + 7, cy + 3);
		WMPaintLine(p, ink, x + 1, cy - 3, x + 1, cy + 3);
		WMPaintLine(p, ink, x + 7, cy - 3, x + 7, cy + 3);
		WMPaintLine(p, ink, x + 1, cy - 2, x + 7, cy - 2);
	}
}

/*
 * The icon of an entry as drawn in a state: a theme icon in the colors of
 * that state (the ink of its text on its background), made once and kept
 * while they stay; a picture of the entry's own as it is.
 */
static WMPixmap *itemIcon(WMMenu *m, WMMenuItem *it, int state, WMColor *ink, WMColor *back)
{
	const char *name = W_GetMenuItemIconName(it);
	uint32_t text, bg;
	WMPixmap *pix;

	if (name == NULL)
		return WMGetMenuItemPixmap(it);
	text = W_ColorToPixel(ink);
	bg = W_ColorToPixel(back);
	if ((pix = W_GetMenuItemInkedIcon(it, state, text, bg)) != NULL)
		return pix;
	pix = WMCreatePixmapFromIconNameInColors(m->screen, name, m->iconSize, ink, back);
	if (pix == NULL)
		return WMGetMenuItemPixmap(it);
	W_SetMenuItemInkedIcon(it, state, text, bg, pix);
	WMReleasePixmap(pix);
	return W_GetMenuItemInkedIcon(it, state, text, bg);
}

/*
 * The icon of an entry at (x, y) on the background back, with the outline
 * of the docks' icons on a light one (W_PaintIconOverBack)
 */
static void paintItemIcon(WMScreen *scr, WMPainter *p, WMMenuItem *it, WMPixmap *icon, WMColor *back, int x, int y)
{
	W_PaintIconOverBack(scr, p, icon, W_GetMenuItemIconName(it), back, 1.0f, x, y);
}

static void paintMenu(WMView *view, WMPainter *p, void *data)
{
	WMMenu *m = data;
	WMScreen *scr = m->screen;
	int w = (int)view->size.width, i, y, textSpan = 0;
	/* the style of the defaults (a Window Maker theme), else the classic look */
	/* without a style: NeXT's menu (white title on black, black text, white highlight); under a
	 * theme of widget colors the same parts in the colors of the theme, so they read on it */
	/* the soft look changes only the shapes: the colors and textures are those of the style or theme */
	Bool th = scr->themed, soft = scr->look.soft;
	WMColor *titleColor = WMCreateDefaultsColor(scr, "MenuTitleColor", th ? scr->text : scr->white);
	WMColor *textColor = WMCreateDefaultsColor(scr, "MenuTextColor", th ? scr->text : scr->black);
	WMColor *disabledColor = WMCreateDefaultsColor(scr, "MenuDisabledColor", th ? scr->disabledText : scr->darkGray);
	WMColor *hiColor = WMCreateDefaultsColor(scr, "HighlightColor", th ? scr->selected : scr->white);
	WMColor *hiTextColor = WMCreateDefaultsColor(scr, "HighlightTextColor", th ? scr->selectedText : scr->black);
	WMColor *backColor = WMCreateDefaultsTextureColor(scr, "MenuTextBack", scr->gray);
	WMColor *hiInk = WMCreateReadableColorOn(scr, hiTextColor, hiColor);
	WMPropList *styleObj = W_GetStyleObject("MenuStyle");
	const char *style = styleObj && WMIsPLString(styleObj) ? WMGetFromPLString(styleObj) : NULL;
	Bool single = style && strcasecmp(style, "singletexture") == 0, flat = soft || (style && strcasecmp(style, "flat") == 0);
	RImage *texture, *singleBack = NULL;

	if (single && (int)view->size.height > m->titleH) {
		/* one texture behind every entry; kept for the colors of their texts */
		singleBack = WMRenderDefaultsTexture("MenuTextBack", (unsigned)w, view->size.height - (unsigned)m->titleH);
		if (singleBack)
			WMPaintRImage(p, singleBack, 0, m->titleH);
	}
	if (m->title) {
		WMColor *ink;

		texture = WMRenderDefaultsTexture("MenuTitleBack", (unsigned)w, (unsigned)m->titleH);
		if (texture) {
			WMPaintRImage(p, texture, 0, 0);
			ink = WMCreateReadableColor(scr, titleColor, texture, PAD, 0,
						    WMWidthOfString(m->titleFont, m->title, -1), m->titleH);
			RReleaseImage(texture);
		} else {
			WMPaintFillRect(p, scr->themed ? scr->control : scr->black, 0, 0, (unsigned)w,
					(unsigned)m->titleH);
			ink = WMRetainColor(titleColor);
		}
		if (soft)	/* the soft look: a thin line between the title and the entries */
			W_PaintBlendRect(p, 0, m->titleH - 1, (unsigned)w, 1,
					 W_MixPixels(W_ColorToPixel(scr->gray), W_ColorToPixel(scr->text), 0.25));
		else
			WMPaintRelief(p, 0, 0, (unsigned)w, (unsigned)m->titleH, WRRaised);
		WMPaintString(p, m->titleFont, ink, PAD, (m->titleH - (int)WMFontHeight(m->titleFont)) / 2,
			      m->title, -1);
		WMReleaseColor(ink);
		if (m->torn) {
			/* the close button of a torn off menu */
			int s = m->titleH - 2 * CLOSE_INSET, bx = w - s - CLOSE_EDGE, by = CLOSE_INSET;
			/* drawn as the close button of the title bars */
			W_PaintCloseButton(scr, p, bx, by, s, m->closeHover, m->closePushed);
		}
	}
	/* where the entries' texts are, from their icons to the end of the longest: their color read there,
	 * the same for each */
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		char *t = WMGetMenuItemTitle(WMGetFromArray(m->items, i));
		int tw = t ? WMWidthOfString(m->font, t, -1) : 0;

		textSpan = tw > textSpan ? tw : textSpan;
	}
	textSpan += (m->indicators ? INDICATOR_W : 0) + (m->hasIcons ? m->iconSize + PAD : 0);
	y = m->titleH;
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		WMMenuItem *it = WMGetFromArray(m->items, i);
		int h = itemHeight(m, it), x = PAD;
		Bool hi = i == m->highlighted && (selectable(it) || (m->editing && !WMMenuItemIsSeparator(it)));
		char *t = WMGetMenuItemTitle(it);
		WMPixmap *icon;
		WMColor *ink, *normal;

		texture = NULL;
		if (hi) {	/* the lit entry fills its whole row, side to side */
			WMPaintFillRect(p, hiColor, 0, y, (unsigned)w, (unsigned)h);
		} else if (!single) {
			texture = WMRenderDefaultsTexture("MenuTextBack", (unsigned)w, (unsigned)h);
			if (texture)
				WMPaintRImage(p, texture, 0, y);
			else
				WMPaintFillRect(p, scr->gray, 0, y, (unsigned)w, (unsigned)h);
		}
		if (WMMenuItemIsSeparator(it)) {
			/* between raised entries one line, black, between the dark edge of the one above and the
			 * white edge of the one below; else one thin line, soft (a dark band read as a thick rule) */
			if (soft)	/* a soft line clear of the sides, whatever its height */
				W_PaintBlendRect(p, SEPARATOR_INSET + SOFT_INSET, y + h / 2,
						 (unsigned)WMAX(w - 2 * (SEPARATOR_INSET + SOFT_INSET), 1), 1,
						 W_MixPixels(W_ColorToPixel(scr->gray), W_ColorToPixel(scr->text), 0.22));
			else if (h == 1)
				WMPaintFillRect(p, scr->black, 0, y, (unsigned)w, 1);
			else if (flat || single)
				WMPaintFillRect(p, scr->separator ? scr->separator : scr->darkGray, SEPARATOR_INSET,
						y + h / 2, (unsigned)WMAX(w - 2 * SEPARATOR_INSET, 1), 1);
			if (m->editing && i == m->highlighted)	/* chosen in an editor */
				WMPaintFillRect(p, hiColor, 0, y, (unsigned)w, (unsigned)h);
			if (texture)
				RReleaseImage(texture);
			y += h;
			continue;
		}
		/* the text's color where it reads on what is under it: the style's colors may not on its gradients */
		if (hi)
			normal = WMRetainColor(hiInk);
		else if (texture)
			normal = WMCreateReadableColor(scr, textColor, texture, PAD, 0, textSpan, h);
		else if (singleBack)
			normal = WMCreateReadableColor(scr, textColor, singleBack, PAD, y - m->titleH, textSpan, h);
		else
			normal = WMCreateReadableColorOn(scr, textColor, backColor);
		if (texture)
			RReleaseImage(texture);
		ink = !WMGetMenuItemEnabled(it) ? disabledColor : normal;
		/* each entry raised, as Window Maker's "normal" menu style (not flat nor one texture) */
		if (!flat && !single) {
			WMPaintLine(p, scr->white, 0, y, w - 1, y);
			WMPaintLine(p, scr->darkGray, 0, y + h - 1, w - 1, y + h - 1);
		}
		if (m->indicators) {
			paintIndicator(p, it, ink, x, y, h);
			x += INDICATOR_W;
		}
		if (m->hasIcons) {
			WMColor *under = hi ? hiColor : backColor;

			if (!WMGetMenuItemEnabled(it))
				icon = itemIcon(m, it, W_MENU_ICON_DISABLED, disabledColor, backColor);
			else if (hi)
				icon = itemIcon(m, it, W_MENU_ICON_HIGHLIGHTED, hiInk, hiColor);
			else
				icon = itemIcon(m, it, W_MENU_ICON_NORMAL, normal, backColor);
			if (icon) {
				WMSize s = WMGetPixmapSize(icon);

				paintItemIcon(scr, p, it, icon, under, x + (m->iconSize - (int)s.width) / 2,
					      y + (h - (int)s.height) / 2);
			}
			x += m->iconSize + PAD;
		}
		if (t) {
			int ty = y + (h - (int)WMFontHeight(m->font)) / 2, k = WMGetMenuItemMnemonic(it);

			WMPaintString(p, m->font, ink, x, ty, t, -1);
			if (k >= 0)	/* its letter underlined */
				WMPaintFillRect(p, ink, x + WMWidthOfString(m->font, t, k), ty + WMFontAscent(m->font) + 1,
						(unsigned)WMWidthOfString(m->font, t + k, 1), 1);
		}
		if (WMGetMenuItemShortcut(it)) {
			const char *key = WMGetMenuItemShortcut(it);

			WMPaintString(p, m->font, ink, w - PAD - (m->hasSubmenus ? ARROW_W : 0) - WMWidthOfString(m->font, key, -1),
				      y + (h - (int)WMFontHeight(m->font)) / 2, key, -1);
		}
		if (WMGetMenuItemHasSubmenu(it) && soft) {
			/* the soft look: a thin chevron */
			double cx = w - ARROW_W + SUBMENU_ARROW_LEAD + SUBMENU_ARROW_W / 2.0, cy = y + h / 2.0, a = SUBMENU_ARROW_H / 2.0;

			WMPaintCapsule(p, ink, cx - a / 2, cy - a, cx + a / 2, cy, 0.75);
			WMPaintCapsule(p, ink, cx + a / 2, cy, cx - a / 2, cy + a, 0.75);
		} else if (WMGetMenuItemHasSubmenu(it))
			W_PaintTriangle(p, ink, w - ARROW_W + SUBMENU_ARROW_LEAD, y + h / 2 - SUBMENU_ARROW_H / 2,
					SUBMENU_ARROW_W, 3);
		WMReleaseColor(normal);
		y += h;
	}
	if (singleBack)
		RReleaseImage(singleBack);
	WMReleaseColor(hiInk);
	if (soft) {
		/* the soft look: rounded, its corners clear (the color behind it, in a window), a thin line along them */
		double r = WMInterfaceCornerRadius(scr, WICMenu);

		W_RoundViewCorners(p, view, 0, 0, w, view->size.height, r);
		W_PaintRoundRectOutline(p, W_MixPixels(W_ColorToPixel(scr->gray), W_ColorToPixel(scr->text), 0.35), 0, 0, w,
					view->size.height, r, 1);
	} else {
		/* the frame: a line on both sides (the left one over the highlight, so it shows on a light
		 * background) and below */
		WMPaintLine(p, scr->black, 0, 0, 0, (int)view->size.height - 1);
		WMPaintLine(p, scr->black, w - 1, 0, w - 1, (int)view->size.height - 1);
		WMPaintLine(p, scr->black, 0, (int)view->size.height - 1, w - 1, (int)view->size.height - 1);
		if (m->title == NULL)	/* no title to close it at the top: the line there too */
			WMPaintLine(p, scr->black, 0, 0, w - 1, 0);
	}
	WMReleaseColor(titleColor);
	WMReleaseColor(textColor);
	WMReleaseColor(disabledColor);
	WMReleaseColor(hiColor);
	WMReleaseColor(hiTextColor);
	WMReleaseColor(backColor);
}

/* --- showing ------------------------------------------------------------- */

static void openSubmenu(WMMenu *m, int index)
{
	WMMenuItem *it = WMGetFromArray(m->items, index);
	WMMenu *sub = it ? WMGetMenuItemSubmenu(it) : NULL;

	if (m->openSub == sub)
		return;
	if (m->openSub)
		closeChain(m->openSub);
	m->openSub = NULL;
	if (sub == NULL || !WMGetMenuItemEnabled(it))
		return;
	sub->parent = m;
	/* a submenu in the fonts of its menu: those of the root menu are not those of the dock's */
	WMSetMenuFonts(sub, m->titleFont, m->font);
	fillMenu(sub);
	{
		/*
		 * Beside the entry: to the right, or to the left when the screen
		 * ends there (Window Maker's open_to_left, kept by the submenus
		 * that follow); the entry's top lined up with the submenu's first
		 * entry, moved up when the screen ends below.
		 */
		WMPoint pos = WMGetViewScreenPosition(m->view);
		/* the monitor of the menu it comes from: it does not open on the next one */
		WMRect area = WMGetScreenAreaAt(m->screen, pos.x + screenWidth(m) / 2,
						pos.y + W_ScreenLength(m->view, (unsigned)itemTop(m, index)));
		int ax = area.pos.x, ay = area.pos.y;
		int ar = ax + (int)area.size.width, ab = ay + (int)area.size.height;
		int mw = screenWidth(m), sw, sh, x, y;
		/* the sides overlap: one line of the frame between them */
		int edge = W_ScreenLength(m->view, 1);
		Bool left = m->openLeft;

		ensureView(sub);
		sub->shaded = False;
		layoutMenu(sub);
		/* measured on the screen: at the zoom of the menu it opens from */
		adoptOwner(sub, m->view);
		sw = screenWidth(sub);
		sh = screenHeight(sub);
		if (left) {
			x = pos.x - sw + edge;
			if (x < ax) {
				x = pos.x + mw - edge;
				left = False;
			}
		} else {
			/* beside it */
			x = pos.x + mw - edge;
			if (x + sw > ar && pos.x - sw >= ax) {
				x = pos.x - sw + edge;
				left = True;
			}
		}
		/* AlignSubmenus: its title level with the menu's; else its first entry level with the entry */
		y = behaviour.align ? pos.y : pos.y + W_ScreenLength(m->view, (unsigned)itemTop(m, index)) -
			W_ScreenLength(sub->view, (unsigned)sub->titleH);
		if (behaviour.wrapInside && y + sh > ab)
			y = ab - sh;
		if (behaviour.wrapInside && y < ay)
			y = ay;	/* taller than the screen: it scrolls */
		sub->openLeft = left;
		WMPopUpMenuFromView(sub, m->view, x, y);
	}
	m->openSub = sub;
}

static void highlight(WMMenu *m, int index)
{
	if (index == m->highlighted)
		return;
	m->highlighted = index;
	W_InvalidateView(m->view);
	if (index >= 0)
		openSubmenu(m, index);
}

/* closes this menu and the submenus it shows */
static void stopTimers(WMMenu *menu);

static void closeChain(WMMenu *menu)
{
	stopTimers(menu);
	if (menu->openSub)
		closeChain(menu->openSub);
	menu->openSub = NULL;
	if (menu->shown) {
		menu->shown = False;
		W_UnmapView(menu->view);
	}
	menu->highlighted = -1;
	menu->armed = False;
}

static WMMenu *rootOf(WMMenu *m)
{
	while (m->parent && m->parent->shown)
		m = m->parent;
	return m;
}

static void unselectTorn(WMMenu *m);

void WMCloseMenu(WMMenu *menu)
{
	WMMenu *root = rootOf(menu);

	if (root->torn) {
		/* a torn off menu goes only with its close button: its submenus close */
		if (root->openSub)
			closeChain(root->openSub);
		root->openSub = NULL;
		unselectTorn(root);
		return;
	}

	closeChain(root);
	if (root->closeAction)
		root->closeAction(root, root->closeData);
}

/* the chosen entry blinks (Window Maker's MENU_BLINK), then runs */
static struct {
	WMMenu *menu;
	int index, step;
	WMHandlerID timer;
} blink;

/*
 * A torn off menu, always on the screen, has no entry lit once neither the
 * pointer nor the keyboard is on it: but the one of a submenu open (or
 * the one just chosen, blinking).
 */
static void unselectTorn(WMMenu *m)
{
	if (!m->torn || m->openSub || m->highlighted < 0 || blink.menu == m)
		return;
	stopTimers(m);
	m->highlighted = -1;
	m->armed = False;
	W_InvalidateView(m->view);
}

static void run(WMMenu *m, int index);

static void blinkStep(void *data)
{
	WMMenu *m = blink.menu;

	(void)data;
	blink.timer = NULL;
	if (m == NULL)
		return;
	if (++blink.step < 2 * MENU_BLINK_COUNT) {
		m->highlighted = (blink.step % 2) ? -1 : blink.index;
		W_InvalidateView(m->view);
		blink.timer = WMAddTimerHandler(MENU_BLINK_DELAY, blinkStep, NULL);
		return;
	}
	blink.menu = NULL;
	m->highlighted = blink.index;
	run(m, blink.index);
}

static void activate(WMMenu *m, int index)
{
	WMMenuItem *it = WMGetFromArray(m->items, index);

	if (!selectable(it) || blink.menu)
		return;
	if (WMGetMenuItemHasSubmenu(it)) {
		openSubmenu(m, index);
		return;
	}
	if (m->openSub)
		closeChain(m->openSub);
	m->openSub = NULL;
	blink.menu = m;
	blink.index = index;
	blink.step = 0;
	m->highlighted = -1;
	W_InvalidateView(m->view);
	blink.timer = WMAddTimerHandler(MENU_BLINK_DELAY, blinkStep, NULL);
}

static void run(WMMenu *m, int index)
{
	WMMenuItem *it = WMGetFromArray(m->items, index);

	{
		WMMenu *root = rootOf(m);

		if (root->torn) {
			/* a torn off menu stays; only its submenus close */
			if (root->openSub)
				closeChain(root->openSub);
			root->openSub = NULL;
			root->highlighted = -1;
			W_InvalidateView(root->view);
		} else {
			WMCloseMenu(m);
		}
	}
	if (WMGetMenuItemAction(it))
		WMGetMenuItemAction(it)(it, WMGetMenuItemData(it));
}

/* the menu of the chain under a point of the screen */
static WMMenu *menuAtRoot(WMMenu *m, int rx, int ry, int *x, int *y)
{
	WMMenu *chain[64], *cur;
	int n = 0;

	/* the deepest first: a submenu opened over a menu of its chain (to the
	 * left, over the root menu) is the one on top there */
	for (cur = rootOf(m); cur && n < 64; cur = cur->openSub)
		chain[n++] = cur;
	while (n-- > 0) {
		WMPoint pos;
		int lx, ly;

		cur = chain[n];
		pos = WMGetViewScreenPosition(cur->view);
		/* the screen's coordinates are in pixels of the surfaces: a menu of a window zoomed
		 * (large text) is drawn at its zoom, its entries further apart than its own units */
		{
			double z = W_ViewZoom(cur->view);

			lx = (int)floor((rx - pos.x) / z);
			ly = (int)floor((ry - pos.y) / z);
		}
		if (cur->shown && lx >= 0 && ly >= 0 && lx < (int)cur->view->size.width &&
		    ly < (int)cur->view->size.height) {
			*x = lx;
			*y = ly;
			return cur;
		}
	}
	return NULL;
}

/*
 * A menu moved to rx, ry of the screen: a menu torn off and kept inside its
 * window (WMSetMenusTearOffInside) is a view of that window, placed from
 * its corner; the others are surfaces of their own.
 */
static void moveMenuView(W_View *view, int rx, int ry)
{
	if (!view->flags.topLevel && view->parent) {
		WMPoint origin = WMGetViewScreenPosition(view->parent);
		double z = W_ViewZoom(view);

		/* from the screen's units (pixels of the surface) to the window's own, at its zoom */
		rx = (int)floor((rx - origin.x) / z + 0.5);
		ry = (int)floor((ry - origin.y) / z + 0.5);
	}
	W_MoveView(view, rx, ry);
}

/* --- moving across menus: the delayed selection, scrolling at the edge ----- */

static int lastRootX, lastRootY;	/* the pointer, last seen over the menus */
static WMMenu *scrollMenu;
static WMHandlerID scrollTimer;

static void stopTimers(WMMenu *menu)
{
	if (menu->delayTimer) {
		WMDeleteTimerHandler(menu->delayTimer);
		menu->delayTimer = NULL;
	}
	if (scrollMenu == menu) {
		if (scrollTimer)
			WMDeleteTimerHandler(scrollTimer);
		scrollTimer = NULL;
		scrollMenu = NULL;
	}
	if (blink.menu == menu) {
		if (blink.timer)
			WMDeleteTimerHandler(blink.timer);
		blink.timer = NULL;
		blink.menu = NULL;
	}
}

/* the entry under the pointer becomes the selection (and opens its submenu) */
static void selectUnderPointer(WMMenu *m)
{
	int x, y;
	WMMenu *target = menuAtRoot(m, lastRootX, lastRootY, &x, &y);

	if (target == NULL)
		return;
	if (target->openSub && itemAt(target, x, y) >= 0 &&
	    WMGetMenuItemSubmenu(WMGetFromArray(target->items, itemAt(target, x, y))) != target->openSub) {
		closeChain(target->openSub);
		target->openSub = NULL;
	}
	highlight(target, itemAt(target, x, y));
}

static void delayedSelection(void *data)
{
	WMMenu *m = data;

	m->delayTimer = NULL;
	selectUnderPointer(m);
}

/* moving sideways toward the open submenu: the pointer is crossing over */
static double cross(double ax, double ay, double bx, double by, double px, double py)
{
	return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

/*
 * On the way to the open submenu: inside the triangle from where the
 * pointer left its entry to the near edge of the submenu (on either side:
 * a submenu opened to the left too), a little taller than the submenu.
 */
static Bool towardSubmenu(WMMenu *m, int rx, int ry)
{
	WMPoint mine, sub;
	double ax = m->anchorX, ay = m->anchorY, ex, top, bottom, d1, d2, d3;
	int sw, sh;

	if (m->openSub == NULL || !m->openSub->shown)
		return False;
	mine = WMGetViewScreenPosition(m->view);
	sub = WMGetViewScreenPosition(m->openSub->view);
	sw = screenWidth(m->openSub);
	sh = screenHeight(m->openSub);
	ex = sub.x > mine.x ? sub.x : sub.x + sw;
	top = sub.y - SUBMENU_SLACK;
	bottom = sub.y + sh + SUBMENU_SLACK;
	if ((ex > ax && rx <= ax) || (ex < ax && rx >= ax))
		return False;	/* not moving toward its side */
	d1 = cross(ax, ay, ex, top, rx, ry);
	d2 = cross(ex, top, ex, bottom, rx, ry);
	d3 = cross(ex, bottom, ax, ay, rx, ry);
	return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
}

/* the menus of the chain, from its root, as one box on the screen */
static void chainBox(WMMenu *root, int *x1, int *y1, int *x2, int *y2)
{
	WMMenu *cur;
	Bool first = True;

	for (cur = root; cur && cur->shown; cur = cur->openSub) {
		WMPoint p = WMGetViewScreenPosition(cur->view);
		int r = p.x + screenWidth(cur), b = p.y + screenHeight(cur);

		if (first || p.x < *x1)
			*x1 = p.x;
		if (first || p.y < *y1)
			*y1 = p.y;
		if (first || r > *x2)
			*x2 = r;
		if (first || b > *y2)
			*y2 = b;
		first = False;
	}
}

static void scrollStep(void *data)
{
	WMMenu *root = scrollMenu, *cur;
	WMScreen *scr;
	int x1 = 0, y1 = 0, x2 = 0, y2 = 0, dx = 0, dy = 0, w, h;

	(void)data;
	scrollTimer = NULL;
	if (root == NULL || !root->shown)
		return;
	scr = root->screen;
	w = (int)scr->width;
	h = (int)scr->height;
	chainBox(root, &x1, &y1, &x2, &y2);
	/* the pointer against an edge the menus go past: they come the other way */
	if (lastRootX <= 1 && x1 < 0)
		dx = WMIN(MENU_SCROLL_STEP, -x1);
	else if (lastRootX >= w - 2 && x2 > w)
		dx = -WMIN(MENU_SCROLL_STEP, x2 - w);
	if (lastRootY <= 1 && y1 < 0)
		dy = WMIN(MENU_SCROLL_STEP, -y1);
	else if (lastRootY >= h - 2 && y2 > h)
		dy = -WMIN(MENU_SCROLL_STEP, y2 - h);
	if (dx == 0 && dy == 0) {
		scrollMenu = NULL;
		return;
	}
	for (cur = root; cur && cur->shown; cur = cur->openSub) {
		WMPoint p = WMGetViewScreenPosition(cur->view);

		moveMenuView(cur->view, p.x + dx, p.y + dy);
	}
	selectUnderPointer(root);
	scrollTimer = WMAddTimerHandler(MENU_SCROLL_DELAY, scrollStep, NULL);
}

/*
 * The wheel or two fingers on a menu that goes past the screen (scrollBy,
 * touch.c, WMScrollViewAt): its chain moves the other way by as much, as far
 * as its far edge comes to the screen's. Positive dy: what is further down
 * comes up.
 */
static Bool scrollMenuBy(W_View *view, int dx, int dy)
{
	WMMenu *root = rootOf((WMMenu *)view->scrollData), *cur;
	WMScreen *scr = root->screen;
	int x1 = 0, y1 = 0, x2 = 0, y2 = 0, w = (int)scr->width, h = (int)scr->height, mx = 0, my = 0;

	if (!root->shown || blink.menu)
		return False;
	chainBox(root, &x1, &y1, &x2, &y2);
	if (dx > 0 && x2 > w)
		mx = -WMIN(dx, x2 - w);
	else if (dx < 0 && x1 < 0)
		mx = WMIN(-dx, -x1);
	if (dy > 0 && y2 > h)
		my = -WMIN(dy, y2 - h);
	else if (dy < 0 && y1 < 0)
		my = WMIN(-dy, -y1);
	if (mx == 0 && my == 0)
		return False;
	for (cur = root; cur && cur->shown; cur = cur->openSub) {
		WMPoint p = WMGetViewScreenPosition(cur->view);

		moveMenuView(cur->view, p.x + mx, p.y + my);
	}
	return True;
}

/* Window Maker's wMenuScroll: at the edge of the screen, menus that go past it scroll */
static void checkScroll(WMMenu *m)
{
	WMMenu *root = rootOf(m);
	WMScreen *scr = m->screen;

	if (!behaviour.scrollable)
		return;
	if (scrollTimer || !(lastRootX <= 1 || lastRootY <= 1 || lastRootX >= (int)scr->width - 2 ||
			     lastRootY >= (int)scr->height - 2))
		return;
	scrollMenu = root;
	scrollStep(NULL);
}

/* --- tearing off ------------------------------------------------------------ */

#define TEAR_DISTANCE 4	/* pixels the title is dragged before the menu comes off */

static void ensureView(WMMenu *m);

/* the close button of a torn off menu: right of the title, as Window Maker */
static void closeButton(WMMenu *m, int *x, int *y, int *size)
{
	*size = m->titleH - 6;
	*x = m->width - *size - 4;
	*y = 3;
}

static WMMenu *closeHeld;	/* the torn off menu whose close button is held down */
static WMMenu *closeOver;	/* the one with the pointer over its close button */

/* the torn off menu with the point rx, ry of the screen over its close button; NULL: none of m's chain */
static WMMenu *closeButtonAt(WMMenu *m, int rx, int ry)
{
	int x, y, bx, by, bs;
	WMMenu *t = menuAtRoot(m, rx, ry, &x, &y);

	if (t == NULL || !t->torn || !t->title)
		return NULL;
	closeButton(t, &bx, &by, &bs);
	return x >= bx && x < bx + bs && y >= by && y < by + bs ? t : NULL;
}

/* the pointer now over the close button of m (NULL: over none): its symbol shows, as in the title bars */
static void hoverCloseButton(WMMenu *m)
{
	WMMenu *was = closeOver;

	if (m == was)
		return;
	closeOver = m;
	if (was)
		was->closeHover = False;
	if (m)
		m->closeHover = True;
	if (was && was->view && WMDecorationRepaintsOnHover(was->screen))
		W_InvalidateView(was->view);
	if (m && WMDecorationRepaintsOnHover(m->screen))
		W_InvalidateView(m->view);
}

/* drawn pushed in or out, as the pointer goes over the held button or off it */
static void pushCloseButton(Bool pushed)
{
	if (closeHeld->closePushed == pushed)
		return;
	closeHeld->closePushed = pushed;
	W_InvalidateView(closeHeld->view);
}

/* the entries of m into c (a torn off copy), the submenus shared */
static void copyItems(WMMenu *c, WMMenu *m)
{
	int i;

	c->indicators = m->indicators;
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		WMMenuItem *it = WMGetFromArray(m->items, i), *n;

		if (WMMenuItemIsSeparator(it)) {
			WMAddMenuSeparator(c);
			continue;
		}
		n = WMAddMenuItem(c, WMGetMenuItemTitle(it), WMGetMenuItemAction(it), WMGetMenuItemData(it));
		W_CopyMenuItemIcon(n, it);
		WMSetMenuItemShortcut(n, WMGetMenuItemShortcut(it));
		WMSetMenuItemShortcutModifierMask(n, WMGetMenuItemShortcutModifierMask(it));
		WMSetMenuItemMnemonic(n, WMGetMenuItemMnemonic(it));
		WMSetMenuItemEnabled(n, WMGetMenuItemEnabled(it));
		WMSetMenuItemRepresentedObject(n, WMGetMenuItemRepresentedObject(it));
		WMSetMenuItemState(n, WMGetMenuItemState(it));
		WMSetMenuItemOnStatePixmap(n, WMGetMenuItemOnStatePixmap(it));
		WMSetMenuItemMixedStatePixmap(n, WMGetMenuItemMixedStatePixmap(it));
		WMSetMenuItemOffStatePixmap(n, WMGetMenuItemOffStatePixmap(it));
		/* the submenus stay the original ones: shared, not owned */
		WMSetMenuItemSubmenu(n, WMGetMenuItemSubmenu(it));
	}
}

static WMMenu *cloneMenu(WMMenu *m)
{
	WMMenu *c = WMCreateMenu(m->screen, m->title);

	WMSetMenuFonts(c, m->titleFont, m->font);
	c->iconSize = m->iconSize;
	c->minWidth = m->minWidth;	/* as wide as the one it was */
	copyItems(c, m);
	return c;
}

static void destroyLater(void *data)
{
	WMDestroyMenu(data);
}

/* moving a torn off menu: the compositor does it when it can */
static void beginMove(WMMenu *m)
{
	WMBackend *b = m->screen->backend;
	WMSurface *s = W_ViewSurface(m->view);

	/* kept over its window (WMSetMenusTearOffInside): moved here, the pointer followed */
	if (b->ops->beginMove && s && !m->screen->menusInside) {
		b->ops->beginMove(b, s);
		m->pressTitle = False;
	} else {
		m->moving = True;
	}
}

/*
 * Dragging the title detaches the menu, as in Window Maker: a copy stays
 * on the screen with a close button, moves with the pointer, and keeps
 * working after an entry is picked; the menu it came from closes.
 */
static WMArray *tornMenus;	/* every torn off menu, for saving them */

/* the titles from the root menu down to m, without the root's, \n separated */
static char *menuPath(WMMenu *m)
{
	char *path = NULL;

	for (; m && m->parent; m = m->parent) {
		char *p = path ? wstrprintf("%s\n%s", m->title ? m->title : "", path) : wstrdup(m->title ? m->title : "");

		wfree(path);
		path = p;
	}
	/* opened from a copy: after where that one is */
	if (path && m && m->torn && m->path && *m->path) {
		char *p = wstrprintf("%s\n%s", m->path, path);

		wfree(path);
		path = p;
	}
	return path ? path : wstrdup("");
}

/* the title of the root menu m comes from: up its parents (or the menus it was added to) */
static const char *originTitle(WMMenu *m)
{
	while (m) {
		WMMenu *up = m->parent ? m->parent : m->owner;

		if (m->torn)
			return m->rootTitle;
		if (up == NULL)
			return m->title;
		m = up;
	}
	return NULL;
}

/* a copy of m torn off and on the screen (the first of them), NULL: none */
static WMMenu *tornCopyOf(WMMenu *m)
{
	int i;

	for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++) {
		WMMenu *c = WMGetFromArray(tornMenus, i);

		if (c->source == m)
			return c;
	}
	return NULL;
}

static WMMenu *tearOffAt(WMMenu *m, int x, int y, Bool drag, const char *path)
{
	WMMenu *c = m->screen->menusInside ? tornCopyOf(m) : NULL, *root = rootOf(m);

	/* as many copies as wanted; kept inside a window (a login screen), one: the one there already stays */
	if (c) {
		m->pressTitle = False;
		if (m->shown)
			WMCloseMenu(m);
		return c;
	}
	c = cloneMenu(m);

	c->torn = True;
	c->path = path ? wstrdup(path) : menuPath(m);
	c->source = m;
	c->rootTitle = wstrdup(originTitle(m) ? originTitle(m) : "");
	if (tornMenus == NULL)
		tornMenus = WMCreateArray(4);
	WMAddToArray(tornMenus, c);
	c->ownerTop = root->ownerTop;
	ensureView(c);
	layoutMenu(c);
	if (c->view->flags.topLevel) {
		c->view->level = WMMainMenuWindowLevel;	/* over the windows, until lowered */
		if (c->ownerTop)
			c->view->ownerView = c->ownerTop;
	}
	moveMenuView(c->view, x, y);
	W_MapView(c->view);
	W_InvalidateView(c->view);
	c->shown = True;
	c->grabX = m->grabX;
	c->grabY = m->grabY;
	m->pressTitle = False;
	if (m->shown && drag && m->screen->menusInside) {
		/*
		 * Dragged off a menu kept over its window: the pointer's moves come
		 * to the menu it was pressed on until the release, that one stays
		 * there unseen, the copy following them; it closes at the release.
		 */
		WMSetViewOpacity(m->view, 0);
		m->closeOnRelease = True;
	} else if (m->shown) {
		WMCloseMenu(m);
	}
	if (drag) {
		c->pressTitle = True;
		beginMove(c);
	}
	if (m->tearAction)
		m->tearAction(m, True, m->tearData);
	return c;
}

/*
 * Lowered (Window Maker's Mod+double click on the title of a torn off
 * menu): at the level of the windows, which can cover it; again, back
 * above them.
 */
static void setLowered(WMMenu *c, Bool lowered)
{
	WMSurface *s = W_ViewSurface(c->view);
	WMBackend *b = c->screen->backend;

	if (!c->view->flags.topLevel)
		return;	/* inside its window: over what the window shows, always */
	c->lowered = lowered;
	c->view->level = lowered ? WMNormalWindowLevel : WMMainMenuWindowLevel;
	if (s) {
		s->level = c->view->level;
		if (b->ops->updateSurfaceInfo)
			b->ops->updateSurfaceInfo(b, s);
		if (!lowered && b->ops->raiseSurface)
			b->ops->raiseSurface(b, s);
	}
}

static WMMenu *tearOff(WMMenu *m, int x, int y)
{
	return tearOffAt(m, x, y, True, NULL);
}

void WMSetMenusTearOffInside(WMScreen *scr, Bool flag)
{
	scr->menusInside = flag ? True : False;
}

void WMSetMenuTearOffAction(WMMenu *m, void (*action)(WMMenu *menu, Bool torn, void *data), void *data)
{
	m->tearAction = action;
	m->tearData = data;
}

WMMenu *WMGetTornOffCopy(WMMenu *menu)
{
	return tornCopyOf(menu);
}

WMMenu *WMTearOffMenu(WMMenu *menu, int x, int y)
{
	menu->grabX = menu->grabY = 0;
	return tearOffAt(menu, x, y, False, NULL);
}

/*
 * The torn off menus as Window Maker keeps them in WMState ("Menus"): an
 * array of { Path = (titles down from the root menu); Position = "x,y";
 * Shaded = Yes|No; }. WMRestoreTornOffMenus() tears them off again from
 * the same root menu, after a restart.
 */
WMPropList *WMGetTornOffMenusState(void)
{
	WMPropList *all = WMCreatePLArray(NULL);
	int i;

	for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++) {
		WMMenu *c = WMGetFromArray(tornMenus, i);
		WMPropList *path = WMCreatePLArray(NULL), *d, *k, *v;
		WMPoint pos = WMGetViewScreenPosition(c->view);
		char *copy = wstrdup(c->path ? c->path : ""), *part, *next;
		char buf[64];

		for (part = copy; *part; part = next) {
			next = strchr(part, '\n');
			if (next)
				*next++ = 0;
			else
				next = part + strlen(part);
			v = WMCreatePLString(part);
			WMAddToPLArray(path, v);
			WMReleasePropList(v);
		}
		wfree(copy);
		snprintf(buf, sizeof(buf), "%d,%d", pos.x, pos.y);
		d = WMCreatePLDictionary(NULL, NULL);
		k = WMCreatePLString("Path");
		WMPutInPLDictionary(d, k, path);
		WMReleasePropList(k);
		WMReleasePropList(path);
		k = WMCreatePLString("Position");
		v = WMCreatePLString(buf);
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		k = WMCreatePLString("Menu");
		v = WMCreatePLString(c->rootTitle ? c->rootTitle : "");
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		k = WMCreatePLString("Shaded");
		v = WMCreatePLString(c->shaded ? "Yes" : "No");
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		k = WMCreatePLString("Lowered");
		v = WMCreatePLString(c->lowered ? "Yes" : "No");
		WMPutInPLDictionary(d, k, v);
		WMReleasePropList(k);
		WMReleasePropList(v);
		WMAddToPLArray(all, d);
		WMReleasePropList(d);
	}
	return all;
}

static WMPropList *plGet(WMPropList *d, const char *key)
{
	WMPropList *k = WMCreatePLString(key), *v = WMIsPLDictionary(d) ? WMGetFromPLDictionary(d, k) : NULL;

	WMReleasePropList(k);
	return v;
}

/* one of the copies on the screen before the restoring is that menu: found once each, two of them stand
 * for two saved ones */
static Bool alreadyTorn(const char *rootTitle, const char *path)
{
	int i;

	for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++) {
		WMMenu *c = WMGetFromArray(tornMenus, i);

		if (c->kept && strcmp(c->rootTitle ? c->rootTitle : "", rootTitle ? rootTitle : "") == 0 &&
		    strcmp(c->path ? c->path : "", path) == 0) {
			c->kept = False;
			return True;
		}
	}
	return False;
}

void WMRestoreTornOffMenus(WMMenu *root, WMPropList *state)
{
	int i, j, k;

	if (state == NULL || !WMIsPLArray(state))
		return;
	for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++)
		((WMMenu *)WMGetFromArray(tornMenus, i))->kept = True;
	for (i = 0; i < WMGetPropListItemCount(state); i++) {
		WMPropList *d = WMGetFromPLArray(state, i), *path = plGet(d, "Path"), *pos = plGet(d, "Position");
		WMPropList *shaded = plGet(d, "Shaded");
		WMPropList *menu = plGet(d, "Menu");
		WMPropList *lowered = plGet(d, "Lowered");
		WMMenu *m = root, *c;
		char *joined = NULL;
		int x = 0, y = 0;

		if (path == NULL || !WMIsPLArray(path) || pos == NULL || !WMIsPLString(pos) ||
		    sscanf(WMGetFromPLString(pos), "%d,%d", &x, &y) != 2)
			continue;
		/* torn off from another root menu (the window list, say) */
		if (menu && WMIsPLString(menu) && strcmp(WMGetFromPLString(menu), root->title ? root->title : "") != 0)
			continue;
		/* down the submenus by their titles */
		for (j = 0; m && j < WMGetPropListItemCount(path); j++) {
			WMPropList *t = WMGetFromPLArray(path, j);
			WMMenu *found = NULL;
			char *p;

			if (!WMIsPLString(t))
				break;
			for (k = 0; k < WMGetArrayItemCount(m->items); k++) {
				WMMenu *sub = WMGetMenuItemSubmenu(WMGetFromArray(m->items, k));

				if (sub && sub->title && strcmp(sub->title, WMGetFromPLString(t)) == 0) {
					found = sub;
					break;
				}
			}
			if (found) {
				fillMenu(found);	/* an OPEN_MENU: its entries now */
				if (tornCopyOf(found))
					WMMenuChanged(found);	/* the copies there share its submenus */
			}
			m = found;
			p = joined ? wstrprintf("%s\n%s", joined, WMGetFromPLString(t)) : wstrdup(WMGetFromPLString(t));
			wfree(joined);
			joined = p;
		}
		if (m == NULL) {
			wfree(joined);
			continue;	/* that menu is gone */
		}
		if (alreadyTorn(root->title, joined ? joined : "")) {
			wfree(joined);
			continue;	/* on the screen already (torn off from a menu that was kept) */
		}
		c = tearOffAt(m, x, y, False, joined ? joined : "");
		wfree(joined);
		wfree(c->rootTitle);
		c->rootTitle = wstrdup(root->title ? root->title : "");
		if (lowered && WMIsPLString(lowered) && strcasecmp(WMGetFromPLString(lowered), "Yes") == 0)
			setLowered(c, True);
		if (shaded && WMIsPLString(shaded) && strcasecmp(WMGetFromPLString(shaded), "Yes") == 0) {
			c->shaded = True;
			layoutMenu(c);
		}
	}
}

Bool WMIsMenuTornOff(WMMenu *menu)
{
	return menu->torn;
}

static int step(WMMenu *m, int from, int dir)
{
	int n = WMGetArrayItemCount(m->items), i, k;

	for (k = 1; k <= n; k++) {
		i = ((from < 0 ? (dir > 0 ? -1 : n) : from) + dir * k + n * 2) % n;
		if (selectable(WMGetFromArray(m->items, i)))
			return i;
	}
	return from;
}

/* the modifier a key is (Shift, Control, Alt), 0 for the others */
static unsigned modifierOfKey(unsigned keysym)
{
	switch (keysym) {
	case WK_Shift_L:
	case WK_Shift_R:
		return ShiftMask;
	case WK_Control_L:
	case WK_Control_R:
		return ControlMask;
	case WK_Alt_L:
	case WK_Alt_R:
		return Mod1Mask;
	default:
		return 0;
	}
}

/*
 * A modifier pressed or let go while the root menu is open: the menu made
 * again with what is held now (its open submenu closed: its entries go),
 * the entry highlighted kept where it was.
 */
static void modifierChanged(WMMenu *root, unsigned bit, Bool pressed)
{
	unsigned mods = pressed ? root->modifiers | bit : root->modifiers & ~bit;
	int highlighted = root->highlighted;

	if (mods == root->modifiers)
		return;
	root->modifiers = mods;
	if (!root->refillOnModifiers || !root->fillAction || !root->shown || root->torn)
		return;
	stopTimers(root);
	if (root->openSub)
		closeChain(root->openSub);
	root->openSub = NULL;
	fillMenu(root);
	root->highlighted = highlighted;
	WMMenuChanged(root);
}

static void handleMenuEvents(WMEvent *ev, void *data)
{
	WMMenu *m = data, *target;
	int x, y, idx;

	if ((ev->type == KeyPress || ev->type == KeyRelease) && modifierOfKey(ev->keysym)) {
		modifierChanged(rootOf(m), modifierOfKey(ev->keysym), ev->type == KeyPress);
		return;
	}
	switch (ev->type) {
	case LeaveNotify:
		hoverCloseButton(NULL);
		unselectTorn(m);
		break;
	case FocusOut:
		unselectTorn(m);
		break;
	case MotionNotify:
		hoverCloseButton(m->moving || m->tearing || m->pressTitle ? NULL : closeButtonAt(m, ev->x_root, ev->y_root));
		if (closeHeld) {
			pushCloseButton(closeOver == closeHeld);
			break;
		}
		if (m->tearing) {	/* the copy follows the pointer */
			if (m->tearing->moving)
				moveMenuView(m->tearing->view, ev->x_root - m->tearing->grabX,
					     ev->y_root - m->tearing->grabY);
			break;
		}
		if (m->moving) {
			moveMenuView(m->view, ev->x_root - m->grabX, ev->y_root - m->grabY);
			break;
		}
		if (m->pressTitle) {
			if (!m->torn && (abs(ev->x_root - m->pressRootX) > TEAR_DISTANCE ||
					  abs(ev->y_root - m->pressRootY) > TEAR_DISTANCE)) {
				WMMenu *c = tearOff(m, ev->x_root - m->grabX, ev->y_root - m->grabY);

				/* moved by the compositor: no release comes back here to forget it */
				m->tearing = c && c->moving ? c : NULL;
			}
			break;
		}
		lastRootX = ev->x_root;
		lastRootY = ev->y_root;
		if (blink.menu)
			break;
		checkScroll(m);
		target = menuAtRoot(m, ev->x_root, ev->y_root, &x, &y);
		if (target) {
			idx = itemAt(target, x, y);
			target->armed = True;
			/* on the way to the open submenu: the selection waits */
			if (idx != target->highlighted && towardSubmenu(target, ev->x_root, ev->y_root)) {
				if (target->delayTimer)
					WMDeleteTimerHandler(target->delayTimer);
				target->delayTimer = WMAddTimerHandler(MENU_SELECT_DELAY, delayedSelection, target);
				break;
			}
			target->anchorX = ev->x_root;
			target->anchorY = ev->y_root;
			if (target->delayTimer) {
				WMDeleteTimerHandler(target->delayTimer);
				target->delayTimer = NULL;
			}
			/* the pointer leaving a submenu for its parent keeps the chain up to it */
			if (target->openSub && idx >= 0 && WMGetMenuItemSubmenu(WMGetFromArray(target->items, idx)) !=
			    target->openSub) {
				closeChain(target->openSub);
				target->openSub = NULL;
			}
			highlight(target, idx);
		}
		break;
	case ButtonPress:
		target = menuAtRoot(m, ev->x_root, ev->y_root, &x, &y);
		if (blink.menu)
			break;
		/* the title of any menu of the chain (a submenu too, as in Window Maker) */
		if (target && ev->button == Button1 && target->title && y < target->titleH) {
			int bx, by, bs;
			WMMenu *t = target;

			closeButton(t, &bx, &by, &bs);
			if (t->torn && x >= bx && x < bx + bs) {
				/* as the buttons of title bars: pushed in while held, closes at the release over it */
				closeHeld = t;
				pushCloseButton(True);
				break;
			}
			if (t->torn && t->titleClickTime && ev->time - t->titleClickTime < DOUBLE_CLICK) {
				/* ... and with the modifier (Alt or Super) lowers it under the windows, or back */
				t->titleClickTime = 0;
				if (ev->state & (Mod1Mask | Mod4Mask)) {
					setLowered(t, !t->lowered);
					break;
				}
				t->shaded = !t->shaded;
				if (t->openSub && t->shaded) {
					closeChain(t->openSub);
					t->openSub = NULL;
				}
				layoutMenu(t);
				W_InvalidateView(t->view);
				break;
			}
			t->titleClickTime = ev->time;
			/* the title taken: dragged, it tears the menu off (or moves a torn one) */
			t->pressTitle = True;
			/* where in it the title was taken, in the screen's units (as it moves, a zoom kept) */
			{
				WMPoint tp = WMGetViewScreenPosition(t->view);

				t->grabX = ev->x_root - tp.x;
				t->grabY = ev->y_root - tp.y;
			}
			t->pressRootX = ev->x_root;
			t->pressRootY = ev->y_root;
			if (t != m)
				m->pressTitle = False;
			if (t->torn)
				beginMove(t);
			break;
		}
		if (target == NULL)
			WMCloseMenu(m);
		else
			target->armed = True;
		break;
	case ButtonRelease:
		if (closeHeld) {
			WMMenu *t = closeHeld;
			Bool over = closeButtonAt(m, ev->x_root, ev->y_root) == t;

			pushCloseButton(False);
			closeHeld = NULL;
			if (over)
				WMAddIdleHandler(destroyLater, t);	/* not inside its own handler */
			break;
		}
		{
			/*
			 * A click on the title of a menu not torn off (no drag): it is torn
			 * off where it is, as Window Maker does (and its parents close).
			 * Where a program cannot place its windows (Wayland), the copy
			 * comes up under the pointer and follows it until a click puts
			 * it down: the compositor would place it elsewhere otherwise.
			 */
			WMMenu *cur;

			for (cur = rootOf(m); cur; cur = cur->openSub)
				if (cur->pressTitle && !cur->torn && !cur->tearing && !cur->moving) {
					WMPoint pos = WMGetViewScreenPosition(cur->view);
					WMMenu *c;

					cur->pressTitle = False;
					m->pressTitle = False;
					cur->grabX = cur->grabY = 0;
					c = tearOffAt(cur, pos.x, pos.y, False, NULL);
					if (c && !c->screen->menusInside && c->screen->backend->ops->beginMove &&
					    c->screen->backend->ops->name &&
					    strcmp(c->screen->backend->ops->name, "wayland") == 0)
						beginMove(c);
					return;
				}
		}
		if (m->pressTitle || m->moving || m->tearing || m->closeOnRelease) {
			if (m->tearing)
				m->tearing->moving = m->tearing->pressTitle = False;
			m->pressTitle = m->moving = False;
			m->tearing = NULL;
			if (m->closeOnRelease) {
				m->closeOnRelease = False;
				WMSetViewOpacity(m->view, 1);
				WMCloseMenu(m);
			}
			break;
		}
		/* the compositor's popup_done (a click in another client) arrives as a release far away */
		if (ev->x < -1000) {
			WMCloseMenu(m);
			break;
		}
		target = menuAtRoot(m, ev->x_root, ev->y_root, &x, &y);
		if (target == NULL) {
			/* outside: closes it once the menu was used; the release of the
			 * click that opened it keeps it open (click to open, click to pick) */
			if (rootOf(m)->armed)
				WMCloseMenu(m);
			break;
		}
		idx = itemAt(target, x, y);
		if (idx >= 0 && target->armed)
			activate(target, idx);
		break;
	case KeyPress:
		/* Alt and a letter: the window's (its menu bar opens another menu
		   in place of this one, as from the bar) */
		if ((ev->state & (Mod1Mask | ControlMask)) == Mod1Mask && rootOf(m)->ownerTop &&
		    !rootOf(m)->ownerTop->flags.dead && ev->keysym < 0x80) {
			WMEvent copy = *ev;

			copy.window = rootOf(m)->ownerTop;
			copy.view = NULL;
			WMHandleEvent(&copy);
			break;
		}
		/* the keys go down the chain from its root, whichever menu got them */
		target = rootOf(m);
		while (target->openSub && target->openSub->highlighted >= 0)
			target = target->openSub;
		if (blink.menu)
			break;
		{
			unsigned key = ev->keysym;

			/* ViKeyMenus: h, j, k, l as the arrows */
			if (behaviour.viKeys && ev->text[1] == 0)
				key = ev->text[0] == 'h' ? WK_Left : ev->text[0] == 'j' ? WK_Down : ev->text[0] == 'k' ? WK_Up :
					ev->text[0] == 'l' ? WK_Right : key;
		switch (key) {
		case WK_Up:
		case WK_KP_Up:
			highlight(target, step(target, target->highlighted, -1));
			break;
		case WK_Down:
		case WK_KP_Down:
			highlight(target, step(target, target->highlighted, 1));
			break;
		case WK_Home:
		case WK_KP_Home:
			highlight(target, step(target, -1, 1));
			break;
		case WK_End:
		case WK_KP_End:
			highlight(target, step(target, -1, -1));
			break;
		case WK_Right:
		case WK_KP_Right:
			if (target->openSub) {
				target->openSub->highlighted = -1;
				highlight(target->openSub, step(target->openSub, -1, 1));
			} else {
				edge(target, 1);
			}
			break;
		case WK_Left:
		case WK_KP_Left:
			if (target->parent && target->parent->openSub == target) {
				WMMenu *parent = target->parent;

				closeChain(target);
				parent->openSub = NULL;
			} else {
				edge(target, -1);
			}
			break;
		case WK_Return:
		case WK_KP_Enter:
		case ' ':
			if (target->highlighted >= 0) {
				target->armed = True;
				activate(target, target->highlighted);
			}
			break;
		case WK_Escape:
			WMCloseMenu(m);
			break;
		default:
			/* the letter of an entry (its mnemonic): chosen; another letter: the next
			 * entry that starts with it (Window Maker's check_key) */
			if (ev->text[0] && !(ev->text[0] & 0x80) && ev->text[0] != ' ' &&
			    !(ev->state & (ControlMask | Mod1Mask))) {
				int n = WMGetArrayItemCount(target->items), k;

				for (k = 0; k < n; k++) {
					WMMenuItem *it = WMGetFromArray(target->items, k);
					char *t = WMGetMenuItemTitle(it);
					int at = WMGetMenuItemMnemonic(it);

					if (at >= 0 && selectable(it) &&
					    tolower((unsigned char)t[at]) == tolower((unsigned char)ev->text[0])) {
						target->armed = True;
						activate(target, k);
						break;
					}
				}
				if (k < n)
					break;

				for (k = 1; k <= n; k++) {
					int i = ((target->highlighted < 0 ? -1 : target->highlighted) + k + n) % n;
					WMMenuItem *it = WMGetFromArray(target->items, i);
					char *t = WMGetMenuItemTitle(it);

					if (selectable(it) && t && tolower((unsigned char)t[0]) == tolower((unsigned char)ev->text[0])) {
						highlight(target, i);
						break;
					}
				}
			}
			break;
		}
		}
		break;
	default:
		break;
	}
}

/* --- public -------------------------------------------------------------- */

static void destroyItem(void *it)
{
	WMDestroyMenuItem(it);
}

/*
 * The fonts of menus nobody chose: those of the session's style
 * (MenuTitleFont, MenuTextFont), else 15 pixels, as Waymaker's own menus
 * (the toolkit's 12 read too small on today's screens).
 */
static WMFont *styleFont(WMScreen *scr, const char *key, const char *fallback)
{
	WMPropList *v = W_GetStyleObject(key);
	const char *name = v && WMIsPLString(v) ? WMGetFromPLString(v) : NULL;
	WMFont *f = name && *name ? WMCreateFont(scr, name) : NULL;

	return f ? f : WMCreateFont(scr, fallback);
}

WMMenu *WMCreateMenu(WMScreen *scr, const char *title)
{
	WMMenu *m = wmalloc(sizeof(WMMenu));

	m->screen = scr;
	m->title = title ? wstrdup(title) : NULL;
	m->items = WMCreateArrayWithDestructor(8, destroyItem);
	m->highlighted = -1;
	m->iconSize = DEFAULT_ICON;
	m->titleFont = scr->menuTitleFont ? WMRetainFont(scr->menuTitleFont)
					  : styleFont(scr, "MenuTitleFont", "Sans:bold:pixelsize=15");
	m->font = scr->menuFont ? WMRetainFont(scr->menuFont) : styleFont(scr, "MenuTextFont", "Sans:pixelsize=15");
	if (m->titleFont == NULL)
		m->titleFont = WMRetainFont(scr->boldFont);
	if (m->font == NULL)
		m->font = WMRetainFont(scr->normalFont);
	return m;
}

/* the fonts every menu made from now on takes (NULL: those of the style, else Sans 15 pixels) */
void WMSetMenuDefaultFonts(WMScreen *scr, WMFont *titleFont, WMFont *font)
{
	if (scr->menuTitleFont)
		WMReleaseFont(scr->menuTitleFont);
	if (scr->menuFont)
		WMReleaseFont(scr->menuFont);
	scr->menuTitleFont = titleFont ? WMRetainFont(titleFont) : NULL;
	scr->menuFont = font ? WMRetainFont(font) : NULL;
}

void WMDestroyMenu(WMMenu *m)
{
	int i;

	if (m == NULL)
		return;
	closeChain(m);
	/* submenus added with WMAddMenuSubmenu belong to the menu */
	for (i = 0; i < WMGetArrayItemCount(m->items); i++) {
		WMMenu *sub = WMGetMenuItemSubmenu(WMGetFromArray(m->items, i));

		if (sub && sub->parent == m)
			sub->parent = NULL;
		if (sub && sub->owner == m) {
			sub->owner = NULL;
			WMDestroyMenu(sub);
		}
	}
	if (m->view) {
		W_View *v = m->view;

		m->view = NULL;
		W_DestroyView(v);
		W_ReleaseView(v);
	}
	if (m->parent && m->parent->openSub == m)
		m->parent->openSub = NULL;
	if (closeHeld == m)
		closeHeld = NULL;
	if (closeOver == m)
		closeOver = NULL;
	/* the menu it was torn from may still point at it as the copy being dragged */
	if (m->source && m->source->tearing == m)
		m->source->tearing = NULL;
	if (tornMenus)
		WMRemoveFromArray(tornMenus, m);
	/* that one told its last copy is gone (its button may open it again) */
	if (m->source && m->source->tearAction && tornCopyOf(m->source) == NULL)
		m->source->tearAction(m->source, False, m->source->tearData);
	/* the torn off copies of it go with it; the others forget it as a submenu */
	for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++) {
		WMMenu *c = WMGetFromArray(tornMenus, i);
		int j;

		if (c->source == m) {
			c->source = NULL;
			WMDestroyMenu(c);
			i = -1;	/* the array changed: from the start */
			continue;
		}
		if (c->openSub == m)
			c->openSub = NULL;
		for (j = 0; j < WMGetArrayItemCount(c->items); j++)
			if (WMGetMenuItemSubmenu(WMGetFromArray(c->items, j)) == m)
				WMSetMenuItemSubmenu(WMGetFromArray(c->items, j), NULL);
	}
	if (m->adopted)
		WMFreeArray(m->adopted);
	wfree(m->rootTitle);
	wfree(m->path);
	stopTimers(m);
	WMFreeArray(m->items);
	WMReleaseFont(m->titleFont);
	WMReleaseFont(m->font);
	wfree(m->title);
	wfree(m);
}

void WMSetMenuTitle(WMMenu *m, const char *title)
{
	wfree(m->title);
	m->title = title ? wstrdup(title) : NULL;
}

const char *WMGetMenuTitle(WMMenu *m)
{
	return m->title;
}

WMScreen *WMGetMenuScreen(WMMenu *m)
{
	return m->screen;
}

void WMSetMenuFonts(WMMenu *m, WMFont *titleFont, WMFont *font)
{
	/* retained before the old ones go: they may be the same */
	if (titleFont) {
		WMRetainFont(titleFont);
		WMReleaseFont(m->titleFont);
		m->titleFont = titleFont;
	}
	if (font) {
		WMRetainFont(font);
		WMReleaseFont(m->font);
		m->font = font;
	}
}

void WMSetMenuIconSize(WMMenu *m, int size)
{
	m->iconSize = size > MIN_ICON ? size : MIN_ICON;
}

WMMenuItem *WMAddMenuItem(WMMenu *m, const char *title, WMAction *action, void *data)
{
	WMMenuItem *it = WMCreateMenuItem();

	WMSetMenuItemTitle(it, title);
	WMSetMenuItemAction(it, action, data);
	WMAddToArray(m->items, it);
	return it;
}

WMMenuItem *WMAddMenuSubmenu(WMMenu *m, const char *title, WMMenu *submenu)
{
	WMMenuItem *it = WMAddMenuItem(m, title, NULL, NULL);

	WMSetMenuItemSubmenu(it, submenu);
	if (submenu)
		submenu->owner = m;
	return it;
}

void WMAddMenuSeparator(WMMenu *m)
{
	WMAddToArray(m->items, WMCreateMenuItemSeparator());
}

int WMGetMenuItemCount(WMMenu *m)
{
	return WMGetArrayItemCount(m->items);
}

WMMenuItem *WMGetMenuItemAt(WMMenu *m, int index)
{
	return WMGetFromArray(m->items, index);
}

/* an entry out, with its submenu when the menu owns it */
static void removeItem(WMMenu *m, int index)
{
	WMMenuItem *it = WMGetFromArray(m->items, index);
	WMMenu *sub = it ? WMGetMenuItemSubmenu(it) : NULL;

	if (it == NULL)
		return;
	if (sub && m->openSub == sub) {
		closeChain(sub);
		m->openSub = NULL;
	}
	if (sub && sub->parent == m)
		sub->parent = NULL;
	WMDeleteFromArray(m->items, index);
	if (sub && sub->owner == m) {
		int i, j;

		/* the torn off copies share it: they lose it too */
		for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++) {
			WMMenu *c = WMGetFromArray(tornMenus, i);

			if (c->openSub == sub) {
				closeChain(sub);
				c->openSub = NULL;
			}
			for (j = 0; j < WMGetArrayItemCount(c->items); j++)
				if (WMGetMenuItemSubmenu(WMGetFromArray(c->items, j)) == sub)
					WMSetMenuItemSubmenu(WMGetFromArray(c->items, j), NULL);
		}
		sub->owner = NULL;
		WMDestroyMenu(sub);
	}
}

void WMRemoveMenuItemAt(WMMenu *m, int index)
{
	stopTimers(m);
	removeItem(m, index);
	m->highlighted = -1;
}

void WMRemoveAllMenuItems(WMMenu *m)
{
	stopTimers(m);
	while (WMGetArrayItemCount(m->items) > 0)
		removeItem(m, WMGetArrayItemCount(m->items) - 1);
	m->highlighted = -1;
}

/* a column at the left of the entries for their state (WMSetMenuItemState) */
void WMSetMenuShowsIndicators(WMMenu *m, Bool flag)
{
	m->indicators = flag ? True : False;
}

static void refresh(WMMenu *m)
{
	if (m->highlighted >= WMGetArrayItemCount(m->items))
		m->highlighted = -1;
	if (m->view && m->shown) {
		layoutMenu(m);
		W_InvalidateView(m->view);
	}
}

/*
 * After its entries changed (added, removed, retitled, a new state): the
 * menu is laid out again if shown, and its torn off copies take the new
 * entries, as Window Maker's window list follows the windows.
 */
void WMMenuChanged(WMMenu *m)
{
	int i;

	refresh(m);
	for (i = 0; tornMenus && i < WMGetArrayItemCount(tornMenus); i++) {
		WMMenu *c = WMGetFromArray(tornMenus, i);

		if (c->source != m)
			continue;
		stopTimers(c);
		if (c->openSub)
			closeChain(c->openSub);
		c->openSub = NULL;
		WMEmptyArray(c->items);
		copyItems(c, m);
		c->highlighted = -1;
		refresh(c);
	}
}

/*
 * An icon from the theme by name, or from a file, at the menu's icon size,
 * in the colors of the menu's text; the name is kept so that it is drawn
 * again in the colors of the entry when highlighted or disabled (itemIcon).
 */
/* a theme icon in the colors of the menus' entries */
WMPixmap *W_CreateMenuIconPixmap(WMScreen *scr, const char *name, int size)
{
	WMColor *ink = WMCreateDefaultsColor(scr, "MenuTextColor", scr->themed ? scr->text : scr->black);
	WMColor *back = WMCreateDefaultsTextureColor(scr, "MenuTextBack", scr->gray);
	WMPixmap *pix = name ? WMCreatePixmapFromIconNameInColors(scr, name, size, ink, back) : NULL;

	WMReleaseColor(ink);
	WMReleaseColor(back);
	return pix;
}

/*
 * The theme's icon of that name, when it has one (else False and none):
 * drawn when the entry is shown, not now
 */
Bool WMSetMenuItemIconName(WMMenu *m, WMMenuItem *item, const char *name)
{
	char *file = name && *name ? WMFindIconFile(name, m->iconSize, 1) : NULL;

	if (file == NULL) {
		WMSetMenuItemPixmap(item, NULL);
		return False;
	}
	wfree(file);
	W_SetMenuItemLazyIcon(item, m->screen, name, m->iconSize);
	return True;
}

/* run before the menu shows, to make its entries then (OPEN_MENU, a list that changes) */
void WMSetMenuFillAction(WMMenu *m, void (*action)(WMMenu *, void *), void *data)
{
	m->fillAction = action;
	m->fillData = data;
}

void WMSetMenuModifiers(WMMenu *m, unsigned modifiers)
{
	m->modifiers = modifiers & (ShiftMask | ControlMask | Mod1Mask);
}

unsigned WMGetMenuModifiers(WMMenu *m)
{
	return m->modifiers;
}

void WMSetMenuRefillsOnModifiers(WMMenu *m, Bool flag)
{
	m->refillOnModifiers = flag ? True : False;
}

/* memory the entries point to (wmalloc'ed), freed with the menu */
void W_MenuAdopt(WMMenu *m, void *memory)
{
	if (m->adopted == NULL)
		m->adopted = WMCreateArrayWithDestructor(4, wfree);
	WMAddToArray(m->adopted, memory);
}

void WMSetMenuEdgeAction(WMMenu *m, void (*action)(WMMenu *, int, void *), void *data)
{
	m->edgeAction = action;
	m->edgeData = data;
}

void WMSetMenuCloseAction(WMMenu *m, void (*action)(WMMenu *, void *), void *data)
{
	m->closeAction = action;
	m->closeData = data;
}

Bool WMIsMenuVisible(WMMenu *m)
{
	return m->shown;
}

/*
 * A menu moved (a torn off one dragged by its title, by the toolkit or by
 * the compositor that has its surface): the submenu it shows goes with it,
 * by as much, and that one's own submenu with it, as in Window Maker.
 */
static void menuWillMove(W_ViewDelegate *self, WMView *view, int *x, int *y)
{
	WMMenu *m = self->data, *sub = m->openSub;
	int dx, dy;

	/* torn off and kept over its window (WMSetMenusTearOffInside): never past that window's edges */
	if (m->torn && m->screen->menusInside && m->ownerTop && !m->ownerTop->flags.dead) {
		/* a view of that window: from its corner; else a surface, in the screen's coordinates */
		int left = view->flags.topLevel ? m->ownerTop->pos.x : 0, top = view->flags.topLevel ? m->ownerTop->pos.y : 0;
		int right, bottom;

		if (view->flags.topLevel) {
			/* surfaces: their sizes on the screen, each at its zoom */
			right = left + W_ScreenLength(m->ownerTop, m->ownerTop->size.width) - screenWidth(m);
			bottom = top + W_ScreenLength(m->ownerTop, m->ownerTop->size.height) - screenHeight(m);
		} else {
			right = left + (int)m->ownerTop->size.width - (int)view->size.width;
			bottom = top + (int)m->ownerTop->size.height - (int)view->size.height;
		}

		*x = *x > right ? right : *x;
		*y = *y > bottom ? bottom : *y;
		*x = *x < left ? left : *x;
		*y = *y < top ? top : *y;
	}
	dx = *x - view->pos.x;
	dy = *y - view->pos.y;

	if ((dx != 0 || dy != 0) && sub && sub->shown && sub->view)
		W_MoveView(sub->view, sub->view->pos.x + dx, sub->view->pos.y + dy);
}

static void ensureView(WMMenu *m)
{
	if (m->view)
		return;
	/*
	 * Torn off and kept inside its window (WMSetMenusTearOffInside): a view
	 * of that window, on top of what it shows, moved with the pointer at
	 * once and never past its edges; else a surface of its own.
	 */
	if (m->torn && m->screen->menusInside && m->ownerTop && !m->ownerTop->flags.dead)
		m->view = W_CreateView(m->ownerTop);
	else
		m->view = W_CreateTopView(m->screen, !m->torn ? WMSurfacePopup :
					  m->screen->menusInside ? WMSurfaceAttachedMenu : WMSurfaceMenu);
	W_RetainView(m->view);
	WMSetViewPaintProc(m->view, paintMenu, m);
	WMCreateEventHandler(m->view, PointerMotionMask | ButtonMotionMask | ButtonPressMask |
			     ButtonReleaseMask | LeaveWindowMask | FocusChangeMask | KeyPressMask | KeyReleaseMask, handleMenuEvents, m);
	WMSetViewAcceptsFocus(m->view, True);
	m->view->scrollBy = scrollMenuBy;
	m->view->scrollData = m;
	m->moveDelegate.data = m;
	m->moveDelegate.willMove = menuWillMove;
	m->view->delegate = &m->moveDelegate;
}

/*
 * The monitors are known here (else the compositor places the popup,
 * xdg_positioner: a window does not know where it is on the screen, nor
 * the monitor it is on, and what WMGetScreenAreaAt answers is not it).
 */
static Bool knowsMonitors(WMScreen *scr)
{
	WMBackend *b = WMScreenBackend(scr);

	return b && b->ops->outputArea;
}

static void popUp(WMMenu *m, WMView *owner, int x, int y, Bool filled)
{
	WMScreen *scr = m->screen;
	WMRect area;
	int ar, ab, w, h;

	if (!filled && (m->parent == NULL || !m->parent->shown)) {
		fillMenu(m);	/* a submenu was filled by openSubmenu() */
		steadyWidth(m);
	}
	ensureView(m);
	layoutMenu(m);
	/* at the zoom of its window: its size on the screen in the pixels of that zoom */
	adoptOwner(m, owner);
	w = screenWidth(m);
	h = screenHeight(m);
	/*
	 * Kept on the monitor it opens on (the one of the point asked). A menu
	 * opened low (a click at the foot of a window) opens over the point,
	 * its foot at the pointer, as the compositor flips it: moved up only
	 * until it fits, its top would be far from the pointer. Where the
	 * compositor places it, the point is given as it is: it does that.
	 */
	if (knowsMonitors(scr)) {
		area = WMGetScreenAreaAt(scr, x, y);
		ar = area.pos.x + (int)area.size.width;
		ab = area.pos.y + (int)area.size.height;
		if (m->parent == NULL && y + h > ab && y - h >= area.pos.y)
			y -= h;
		if (x + w > ar)
			x = ar - w;
		if (y + h > ab)
			y = ab - h;
		if (x < area.pos.x)
			x = area.pos.x;
		if (y < area.pos.y)
			y = area.pos.y;
	}
	W_MoveView(m->view, x, y);
	m->highlighted = -1;
	m->armed = False;
	m->openSub = NULL;
	/* a drag of the title that ended elsewhere (the compositor moved the copy) */
	m->tearing = NULL;
	m->pressTitle = m->moving = False;
	W_MapView(m->view);
	W_InvalidateView(m->view);
	m->shown = True;
	if (m->parent == NULL || !m->parent->shown)
		WMSetFocusToView(m->view);
}

void WMPopUpMenuFromView(WMMenu *m, WMView *owner, int x, int y)
{
	popUp(m, owner, x, y, False);
}

/*
 * Opened by a click (the menu of an icon of the dock): centered under the
 * pointer, as Window Maker's appicon menus, and moved in so that it stays
 * whole on the monitor of the click, not on the one beside it.
 */
void WMPopUpMenuAtPoint(WMMenu *m, WMView *owner, int x, int y)
{
	WMRect area = WMGetScreenAreaAt(m->screen, x, y);
	int ar = area.pos.x + (int)area.size.width, ab = area.pos.y + (int)area.size.height;
	int w, h, mx, my;

	m->parent = NULL;
	fillMenu(m);
	ensureView(m);
	layoutMenu(m);
	adoptOwner(m, owner);
	w = screenWidth(m);
	h = screenHeight(m);
	mx = x - w / 2;
	my = y;
	if (!knowsMonitors(m->screen)) {
		/* the compositor keeps it on the monitor (xdg_positioner) */
		popUp(m, owner, mx, my, True);
		return;
	}
	if (mx + w > ar)
		mx = ar - w;
	if (mx < area.pos.x)
		mx = area.pos.x;
	if (my + h > ab)
		my = ab - h;
	if (my < area.pos.y)
		my = area.pos.y;
	popUp(m, owner, mx, my, True);
}

/*
 * Opened over a point, its foot there (a menu of a status bar, at the foot
 * of a window): its height as it is on the screen, at the zoom of the
 * window it opens from; moved in to stay whole on the monitor.
 */
void WMPopUpMenuAbove(WMMenu *m, WMView *owner, int x, int y)
{
	m->parent = NULL;
	fillMenu(m);
	steadyWidth(m);
	ensureView(m);
	layoutMenu(m);
	adoptOwner(m, owner);
	popUp(m, owner, x, y - screenHeight(m), True);
}

void WMPopUpMenu(WMMenu *m, WMWidget *owner, int x, int y)
{
	m->parent = NULL;
	WMPopUpMenuFromView(m, owner ? WMWidgetView(owner) : NULL, x, y);
}

/* --- icons ---------------------------------------------------------------- */

/* an icon from the theme by name in the colors of the palette: on the face of a window */
WMPixmap *WMCreatePixmapFromIconName(WMScreen *scr, const char *name, int size)
{
	return WMCreatePixmapFromIconNameInColors(scr, name, size, scr->text, scr->gray);
}

/*
 * An icon from the theme by name drawn on a background of the color back
 * beside text in the color ink: the icons of the themes made for KDE take
 * them (RIconColors), the highlight and the accent of the palette.
 */
/*
 * The icon of that name at size x size (fitted inside, its proportions kept):
 * that very name in any theme (the Waymaker icons last) before a shorter one
 * ("list-remove-user" is a person, not "list-remove"'s bare minus); drawn in
 * the colors given. NULL: none.
 */
RImage *W_RenderIconNamed(const char *name, int size, const RIconColors *colors, Bool *inInk)
{
	char *file, *dot;
	const char *base;
	RImage *img, *scaled;
	int ink = 0;

	if (inInk)
		*inInk = False;
	if (name == NULL || *name == 0 || size <= 0)
		return NULL;
	file = WMFindIconFile(name, size, 1);
	if (file == NULL)
		return NULL;
	img = RLoadIconInColors(file, size, size, colors, &ink);
	if (inInk) {
		/* the file found, not the name asked: "x-symbolic" may have come to the colored "x" */
		base = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
		dot = strrchr(base, '.');
		*inInk = ink || (dot && dot - base >= 9 && strncmp(dot - 9, "-symbolic", 9) == 0);
	}
	wfree(file);
	if (img == NULL)
		return NULL;
	if (img->width != size || img->height != size) {
		/* fit inside size x size, keeping the aspect ratio */
		int w = size, h = size;

		if (img->width > img->height)
			h = (int)((double)size * img->height / img->width + 0.5);
		else
			w = (int)((double)size * img->width / img->height + 0.5);
		scaled = RSmoothScaleImage(img, (unsigned)(w > 0 ? w : 1), (unsigned)(h > 0 ? h : 1));
		RReleaseImage(img);
		img = scaled;
	}
	return img;
}

/* an icon of the theme made again at the size it takes on the device: its name and its colors */
typedef struct {
	char *name;
	RIconColors colors;
} NamedIcon;

static RImage *renderNamedIcon(void *data, unsigned width, unsigned height)
{
	NamedIcon *n = data;

	return W_RenderIconNamed(n->name, (int)WMAX(width, height), &n->colors, NULL);
}

static void freeNamedIcon(void *data)
{
	NamedIcon *n = data;

	wfree(n->name);
	wfree(n);
}

WMPixmap *WMCreatePixmapFromIconNameInColors(WMScreen *scr, const char *name, int size, WMColor *ink, WMColor *back)
{
	RImage *img;
	WMPixmap *pix;
	RIconColors colors;
	Bool inInk;

	colors.text = WMGetRColorFromColor(ink);
	colors.background = WMGetRColorFromColor(back);
	colors.highlight = WMGetRColorFromColor(scr->selected);
	colors.highlightedText = WMGetRColorFromColor(scr->selectedText);
	colors.accent = WMGetRColorFromColor(scr->accent);
	img = W_RenderIconNamed(name, size, &colors, &inInk);
	if (img == NULL)
		return NULL;
	{
		/* sharp at any zoom: drawn again at its size there */
		NamedIcon *n = wmalloc(sizeof(NamedIcon));

		n->name = wstrdup(name);
		n->colors = colors;
		pix = WMCreatePixmapWithRenderer(scr, img, renderNamedIcon, n, freeNamedIcon);
	}
	/* one in the ink of the text shows as the text does: no outline */
	WMSetPixmapOutlined(pix, !inInk);
	if (pix)
		pix->inInk = inInk;
	RReleaseImage(img);
	return pix;
}

/* --- the applications menu ------------------------------------------------ */

/* the entry read again from its file when picked: the menu keeps only the path */
static void launchEntry(void *item, void *data)
{
	WMDesktopEntry *e = WMReadDesktopEntry(data, NULL);

	(void)item;
	if (e) {
		WMLaunchDesktopEntry(e, NULL, 0);
		WMFreeDesktopEntry(e);
	}
}

/* a submenu's icon: when a sibling submenu shows the same one (two .directory
 * files may name one icon), the theme's icon named after the menu
 * (applications-<name>), if it has one, keeps them apart */
static const char *submenuIcon(WMAppMenuNode *n, WMAppMenuNode *c)
{
	static char own[96];
	int i, k;

	if (!c->icon || !c->id)
		return c->icon;
	for (i = 0; i < n->count; i++) {
		WMAppMenuNode *o = n->items[i];

		if (o != c && o->kind == WMAppMenuMenu && o->icon && strcmp(o->icon, c->icon) == 0)
			break;
	}
	if (i == n->count)
		return c->icon;
	k = snprintf(own, sizeof(own), "applications-%s", c->id);
	if (k <= 0 || k >= (int)sizeof(own))
		return c->icon;
	for (i = 0; own[i]; i++)
		own[i] = tolower((unsigned char)own[i]);
	return W_IconExists(own) ? own : c->icon;
}

/* the items of a menu of the tree (xdgmenu.c): submenus, separators, entries */
static void fillApplications(WMScreen *scr, WMMenu *menu, WMAppMenuNode *n)
{
	int i;

	for (i = 0; i < n->count; i++) {
		WMAppMenuNode *c = n->items[i];
		const char *name = c->name ? c->name : c->id ? c->id : "?";
		WMMenuItem *it;

		if (c->kind == WMAppMenuSeparator) {
			WMAddMenuSeparator(menu);
		} else if (c->kind == WMAppMenuMenu) {
			WMMenu *sub = WMCreateMenu(scr, name);
			const char *icon;

			fillApplications(scr, sub, c);
			it = WMAddMenuSubmenu(menu, name, sub);
			icon = submenuIcon(n, c);
			/* the .directory's icon may be missing from the theme (gnome-settings in Adwaita) */
			if (!icon || !WMSetMenuItemIconName(menu, it, icon))
				WMSetMenuItemIconName(menu, it, "applications-other");
		} else if (c->path) {
			char *path = wstrdup(c->path);

			W_MenuAdopt(menu, path);
			it = WMAddMenuItem(menu, name, launchEntry, path);
			/* an icon the theme lacks: a generic program, not a gap */
			if (!c->icon || !WMSetMenuItemIconName(menu, it, c->icon))
				WMSetMenuItemIconName(menu, it, "application-x-executable");
		}
	}
}

/* the applications menu of the Desktop Menu Specification (WMReadApplicationsMenu) */
WMMenu *WMCreateApplicationsMenu(WMScreen *scr, const char *title)
{
	WMMenu *menu = WMCreateMenu(scr, title);
	WMAppMenuNode *tree = WMReadApplicationsMenu(False);

	fillApplications(scr, menu, tree);
	WMFreeApplicationsMenu(tree);
	return menu;
}

WMView *WMGetMenuView(WMMenu *menu)
{
	return menu->view;	/* NULL until first shown */
}

/* opened from the keyboard (Window Maker's RootMenuKey): its first entry selected */
void WMPopUpMenuForKeyboard(WMMenu *menu, WMView *owner, int x, int y)
{
	menu->parent = NULL;
	WMPopUpMenuFromView(menu, owner, x, y);
	highlight(menu, step(menu, -1, 1));
}

/* the size the menu takes on the screen (to place it before showing it) */
WMSize WMGetMenuSize(WMMenu *menu)
{
	ensureView(menu);
	layoutMenu(menu);
	return menu->view->size;
}

/*
 * Window Maker's Menu Preferences for every menu: WrapMenus (submenus
 * inside the screen), ScrollableMenus, MenuScrollSpeed (0 ultraslow ...
 * 4 ultrafast), AlignSubmenus, ViKeyMenus.
 */
void WMSetMenuBehaviour(Bool wrapInside, Bool scrollable, int scrollSpeed, Bool alignSubmenus, Bool viKeys)
{
	static const int steps[] = { 1, 4, 6, 10, 14 }, delays[] = { 8, 6, 5, 5, 1 };

	if (scrollSpeed < 0)
		scrollSpeed = 0;
	if (scrollSpeed > FASTEST_SPEED)
		scrollSpeed = FASTEST_SPEED;
	behaviour.wrapInside = wrapInside;
	behaviour.scrollable = scrollable;
	behaviour.align = alignSubmenus;
	behaviour.viKeys = viKeys;
	behaviour.scrollStep = steps[scrollSpeed];
	behaviour.scrollDelay = delays[scrollSpeed];
}

/* --- drawn by an editor of menus (wmenueditor.c) ------------------------------ */

/*
 * The menu drawn in view (a child view of the editor) by the code that draws
 * it on the screen: the same look, the theme's. The editor handles the events.
 */
void W_MenuAttachView(WMMenu *m, WMView *view)
{
	if (m->view == NULL) {
		m->view = W_RetainView(view);
		m->editing = True;
	}
	WMSetViewPaintProc(view, paintMenu, m);
	layoutMenu(m);
}

/* the editor's view gone before the menu: the menu forgets it */
void W_MenuDetachView(WMMenu *m)
{
	if (m->view && m->editing) {
		W_ReleaseView(m->view);
		m->view = NULL;
	}
}

void W_PaintMenu(WMView *view, WMPainter *p, WMMenu *m)
{
	paintMenu(view, p, m);
}

void W_MenuLayout(WMMenu *m)
{
	if (m->view)
		layoutMenu(m);
}

int W_MenuItemAt(WMMenu *m, int x, int y)
{
	return m->view ? itemAt(m, x, y) : -1;
}

int W_MenuItemTop(WMMenu *m, int index)
{
	return itemTop(m, index);
}

int W_MenuItemHeight(WMMenu *m, int index)
{
	WMMenuItem *it = index >= 0 && index < WMGetArrayItemCount(m->items) ? WMGetFromArray(m->items, index) : NULL;

	return it ? itemHeight(m, it) : m->itemH;
}

int W_MenuTitleHeight(WMMenu *m)
{
	return m->titleH;
}

void W_MenuSetHighlight(WMMenu *m, int index)
{
	m->highlighted = index;
	if (m->view)
		W_InvalidateView(m->view);
}
