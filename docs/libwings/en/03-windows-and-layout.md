# 3. Windows and layout

## Creating windows

```c
WMWindow *WMCreateWindow(WMScreen *screen, const char *name);
WMWindow *WMCreateWindowWithStyle(WMScreen *screen, const char *name, int style);
WMWindow *WMCreatePanelForWindow(WMWindow *owner, const char *name);
WMWindow *WMCreatePanelWithStyleForWindow(WMWindow *owner, const char *name, int style);
```

- `name` identifies the window kind inside the program (it is not shown).
- A **panel** is a window that belongs to another (a dialog): the compositor
  keeps it over its owner and places it there. `WMChangePanelOwner` moves it
  to another owner.
- `style` combines `WMTitledWindowMask` (a title bar), `WMClosableWindowMask`
  (a close button), `WMMiniaturizableWindowMask`, `WMResizableWindowMask`;
  `WMBorderlessWindowMask` is none. `WMCreateWindow` uses all four.

### Window functions

| Function | Purpose |
|---|---|
| `WMSetWindowTitle`, `WMGetWindowTitle` | the title |
| `WMSetWindowCloseAction(win, action, data)` | called when the person closes it (the close button, the compositor's window menu or keys); without it the window is only hidden |
| `WMCloseWindow(win)` | as the person closing it: runs the close action, or unmaps |
| `WMSetWindowLevel(win, level)` | `WMNormalWindowLevel`, `WMFloatingWindowLevel`, `WMModalPanelWindowLevel`... |
| `WMSetWindowMinSize`, `WMSetWindowMaxSize` | limits, in logical pixels |
| `WMSetWindowFixedSize(win, True)` | one size: that of its content (see below) |
| `WMSetWindowAspectRatio`, `WMSetWindowBaseSize`, `WMSetWindowResizeIncrements` | size hints |
| `WMSetWindowInitialPosition`, `WMSetWindowUserPosition` | a wish; the compositor places windows |
| `WMSetWindowFullscreen(win, True)` | the whole screen, no frame (before realizing) |
| `WMSetWindowFullscreenOutput(win, n)` | fullscreen on monitor `n` (1 .. `WMScreenOutputCount`) |
| `WMSetWindowDocumentEdited(win, True)` | unsaved changes (a mark in the title bar) |
| `WMSetWindowMiniwindowTitle`, `WMSetWindowMiniwindowImage`, `WMSetWindowMiniwindowPixmap` | title and picture when miniaturized |
| `WMSetWindowRefusesKeyboard(win, True)` | never takes the keyboard (a picture shown on another monitor) |
| `WMSetWindowInhibitsShortcuts(win, True)` | the compositor's own key bindings reach the window (capturing a key) |
| `WMSetWindowForeignParent(win, handle)` | the dialog of a window of another program (xdg-foreign handle) |
| `WMSetNextWindowActivationToken(scr, token)` | the next window shown is raised with a token another program gave |
| `WMIsWindowSizeImposed(win)` | maximized, fullscreen or tiled: do not save that size |
| `WMGetWindowBounds(win, &w, &h)` | the most room the compositor has (screen less docks and panels) |
| `WMGetWindowStyle` | the style it was made with |

### Saving and restoring a window's size

```c
/* at close */
if (!WMIsWindowSizeImposed(win)) {
	WMSetUDIntegerForKey(ud, WMWidgetWidth(win), "WindowWidth");
	WMSetUDIntegerForKey(ud, WMWidgetHeight(win), "WindowHeight");
}
/* at start, after realizing: never below what the content needs */
WMResizeWidget(win, WMGetUDIntegerForKey(ud, "WindowWidth"), WMGetUDIntegerForKey(ud, "WindowHeight"));
```

## Layout: rows and columns

A window is built from **boxes**. A box lays out its children along one
direction, each at the size it needs, and the window never gets smaller than
its content. Never compute coordinates for widgets of a window.

```c
WMBox *WMCreateWindowBox(WMWindow *win);   /* a column filling the window, margins, spacing */
WMBox *WMCreateRowBox(WMWidget *parent);   /* horizontal, WMDefaultSpacing */
WMBox *WMCreateColumnBox(WMWidget *parent);/* vertical, WMDefaultSpacing */

void WMAddBoxWidget(WMBox *box, WMWidget *widget, Bool expand, Bool fill);
void WMAddBoxWidgetAtEnd(WMBox *box, WMWidget *widget, Bool expand, Bool fill);
void WMAddBoxSpace(WMBox *box, int size, Bool expand);
```

- **`expand`**: the widget takes the room left along the box (a text field in
  a row, a list in a column). Several expanding children share it.
- **`fill`**: the widget takes the whole thickness of the box across (a row
  added to a column with `fill` spans the window's width).
- **`WMAddBoxSpace(box, 0, True)`** is a spring: what follows goes to the far
  end. `WMAddBoxSpace(box, n, False)` is a fixed gap.
- **`WMAddBoxWidgetAtEnd`** packs from the far end (the right of a row, the
  bottom of a column).

The usual shapes:

```c
/* a label and its field */
row = WMCreateRowBox(content);
WMAddBoxWidget(row, label, False, False);
WMAddBoxWidget(row, field, True, True);
WMAddBoxWidget(content, row, False, True);

/* a list that takes the room of the window */
WMAddBoxWidget(content, list, True, True);

/* the buttons at the bottom right */
WMAddBoxSpace(content, 0, True);
row = WMCreateRowBox(content);
WMAddBoxSpace(row, 0, True);
WMAddBoxWidget(row, cancel, False, False);
WMAddBoxWidget(row, ok, False, False);
WMAddBoxWidget(content, row, False, True);
```

### Forms and the parts of a window

The parts most windows are made of are one call each, and make ordinary
boxes, frames, labels and buttons:

```c
WMBox *WMAddBoxRow(WMBox *column, Bool expand);        /* a row added to a column */
WMBox *WMAddBoxColumn(WMBox *row, Bool expand);        /* a column added to a row */
WMBox *WMAddBoxFrame(WMBox *box, const char *title, Bool expand);   /* a titled frame, the column in it */
WMBox *WMAddFormRow(WMBox *column, const char *label, WMWidget *widget, Bool expand);
WMBox *WMAddBoxGrid(WMBox *box, WMWidget **widgets, int count, int columns, Bool expand);
WMBox *WMAddDialogButtons(WMBox *column, const char *cancel, WMAction *cancelAction,
			  const char *ok, WMAction *okAction, void *clientData);
```

`WMAddFormRow` puts a label before its widget; the labels of a column's
form rows are as wide as the widest, and line up again when one of them
gets a longer text (another language). `WMAddDialogButtons` makes Cancel
(Escape) and OK (Return) at the bottom right, as wide as each other.

```c
content = WMCreateWindowBox(win);
WMAddFormRow(content, _("Name"), (WMWidget *)name, True);
WMAddFormRow(content, _("Folder"), (WMWidget *)folder, True);
WMAddBoxSpace(content, 0, True);
WMAddDialogButtons(content, _("Cancel"), cancel, _("Create"), create, app);
```

### Lining up widgets that are not in one form

Widgets in different rows, even in different frames, are made as wide as
the widest of them by joining them:

```c
void WMSetLayoutSameWidth(WMWidget *w, WMWidget *as);   /* NULL: on its own again */

WMSetLayoutSameWidth(colorName, textureName);   /* a column of names across two frames */
WMSetLayoutSameWidth(fontName, textureName);
```

Each one of a group keeps measuring its own text; the group follows when
one of them changes, and a widget destroyed leaves it. There is nothing to
free: the group lasts while one of its widgets does.

### What a widget takes in its box

What a widget takes in a box belongs to the widget, for its width and its
height; `WMAddBoxWidget(box, w, expand, fill)` sets the usual ones, and
these say the rest:

```c
void WMSetLayoutExpand(WMWidget *w, Bool horizontal, Bool vertical);   /* the room left */
void WMSetLayoutAlign(WMWidget *w, WMLayoutAlign horizontal, WMLayoutAlign vertical);
void WMSetLayoutSize(WMWidget *w, int width, int height);      /* WMLayoutNatural: measured */
void WMSetLayoutMaxSize(WMWidget *w, int width, int height);   /* 0: no limit */
void WMSetLayoutSpaceAfter(WMWidget *w, int space);
void WMAddBoxChild(WMBox *box, WMWidget *widget);              /* added with the ones it has */
```

- **Natural size**: what the widget measures from what it shows
  (`WMGetWidgetPreferredSize`). `WMSetLayoutSize` gives a size on one side
  instead (the other `WMLayoutNatural`).
- **Expand**: it takes a share of the room left along its box, never more
  than its maximum (what it cannot use goes to the others). With less room
  than they need, the ones that expand give it back first.
- **Align**: `WMLayoutAlignFill` (the whole room), `Start`, `Center`, `End`;
  `WMLayoutAlignDefault` is centered across a row, at the start across a
  column.

A box turned with `WMSetBoxHorizontal` keeps what each widget takes along
it and across it. A widget moved to another box leaves the one it was in.

### Grids

```c
WMBox *WMCreateGridBox(WMWidget *parent, int columns);
void WMSetLayoutCell(WMWidget *w, int column, int row, int columnSpan, int rowSpan);
```

A grid box puts its widgets in the next free cell, row by row, or in the
one given with `WMSetLayoutCell` (spanning columns and rows). A column is
as wide as its widest widget, a row as tall as its tallest; the room left
goes to the columns and rows of the widgets that expand that way. It is an
ordinary `WMBox`: the same calls add to it, and `WMSetBoxHomogeneous`
makes every cell alike (a keypad, which `WMAddBoxGrid` makes in one call).

### Rows that wrap

```c
WMBox *WMCreateWrapBox(WMWidget *parent);
```

A row whose widgets go on in the next line when they do not fit, as the
words of a text, again at each width: buttons whose texts are translated,
the pictures of a gallery. Each line is a row: as tall as its tallest
widget, the ones that expand sharing what is left of it. Added to a column
with fill, it gets the height it needs at the column's width.

```c
WMBox *gallery = WMCreateWrapBox(column);

WMSetBoxHomogeneous(gallery, True);              /* all alike, in columns: as many as fit */
WMAddBoxWidget(gallery, picture, True, False);   /* expanding: from edge to edge */
WMAddBoxWidget(column, gallery, False, True);
```

A line with room left is in the middle when its first widget asks:
`WMSetLayoutAlign(w, WMLayoutAlignCenter, WMLayoutAlignDefault)`.

### Sizes

| Function | Purpose |
|---|---|
| `WMGetWidgetPreferredSize(w)` | what the widget needs for what it shows |
| `WMSetWidgetPreferredSize(w, width, height)` | a size of one's own; 0 for a side keeps it measured |
| `WMGetWidgetHeightForWidth(w, width)` | how tall it needs to be at a width (wrapped texts) |
| `WMLettersWidth(font, n)` | the width of `n` letters: a measure for fields, lists, wrapped labels |
| `WMSetBoxSpacing(box, n)`, `WMSetBoxBorderWidth(box, n)` | gaps between children and around them |
| `WMSetBoxHorizontal(box, flag)` | the direction of a box made with `WMCreateBox` |
| `WMSetBoxSubviewSize(box, view, expand, size)` | change a child already in the box (`WMBoxNaturalSize`: measured) |
| `WMRemoveBoxSubview(box, view)` | take a child out |
| `WMAddBoxSubview(box, view, expand, fill, minSize, maxSize, space)` | add a view (not a widget) with limits |
| `WMCreateDrawingArea(parent)` | a view to paint in that boxes lay out ([chapter 6](06-drawing.md)) |

Use sizes in letters, not pixels, for things that hold text:

```c
WMSetWidgetPreferredSize(field, (unsigned)WMLettersWidth(font, WMFieldLetters), 0);
WMSetWidgetPreferredSize(message, (unsigned)WMLettersWidth(font, WMWrapMeasureLetters), 0);
WMSetLabelWraps(message, True);
```

### The named metrics

Windows use these instead of numbers of their own, so every program of the
session looks alike:

| Name | Value | Use |
|---|---|---|
| `WMTightSpacing` | 2 | a title over what it names |
| `WMSmallSpacing` | 4 | toolbar buttons, rows of a list of fields |
| `WMCompactSpacing` | 6 | crowded panels |
| `WMDefaultSpacing` | 8 | between widgets of a row or column |
| `WMLargeSpacing` | 12 | between groups |
| `WMDefaultMargin` | 14 | around the content of a window |
| `WMPanelMargin` | 10 | inside a frame |
| `WMControlPadding` | 10 | a button's line of text and this much |
| `WMFieldPadding` | 8 | a text field's line of text and this much |
| `WMButtonTextMargin` | 12 | a push button's text clear of each side |
| `WMMinButtonWidth` | 80 | the buttons of a panel, all alike |
| `WMWrapMeasureLetters` | 50 | letters per line of a wrapped text |
| `WMFieldLetters` | 20 | letters of a text field |
| `WMListLetters` | 20 | letters of a list |
| `WMListVisibleRows` | 5 | rows a list asks for |
| `WMSliderLength`, `WMSliderThickness` | 140, 18 | a slider |
| `WMPanelIconSize` | 64 | the icon of an alert |
| `WMPanelTitlePixels` | 24 | the bold title of a panel |
| `WMConnectionListHeight` | 210 | the lists of the connection panels |

The buttons of a dialog are made alike:

```c
WMSetWidgetPreferredSize(ok, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(ok)), 0);
```

### When the content changes

Nothing needs to be called. Changing a text, a font, an image or the items
of a widget (a list's rows too), showing or hiding a widget, or changing
what it takes in its box, lays the window out again by itself: once,
before the next paint, and only when what is needed changed. A window
grows when its content needs more room; one larger than it needs is left
as it is. In a page, a tab or a frame of a size of its own, only the boxes
in it are laid out again.

Adding widgets to a box, removing or destroying them, or changing how a box
lays them out costs nothing at each call: the box is laid out once, at the
next flush, however many changes came before; in what is not shown yet (a
window being made, a page not chosen) once, when it shows. Reading a size
(`WMGetViewSize`, `WMGetViewPosition`, `WMWidgetWidth`, `WMWidgetHeight`)
lays out first what is pending for it, so code that places something from
a box's size reads the right one. The window's own size follows at the
flush.

Each layout is one pass: every widget is measured once in it, its size and
then its height at the width it gets, however deeply its boxes nest.

```c
void WMRelayoutWindow(WMWindow *win);   /* at once: the window's size and minimum too */
void WMRelayoutBox(WMBox *box);         /* at once: one box and the boxes in it */
void WMFitWindow(WMWindow *win);        /* the window at its content's size, smaller too */
```

Call `WMRelayoutWindow` only when the code needs the window's new size or
minimum right after (a window that grows for a part added, and then
places something from it). `WMFitWindow` makes the window exactly as large
as the content, smaller too — before showing a reused dialog with a
shorter text.

Hidden widgets (`WMUnmapWidget`) take no room: showing or hiding a part of a
dialog (an error line, an advanced section) is mapping and unmapping it.

### A widget that measures itself

A widget of one's own (a drawing area showing something whose size
depends on what it shows) tells the boxes its size with measure procs:

```c
typedef struct WMMeasureProcs {
	Bool (*measures)(WMWidget *w);              /* NULL: always; False now: the size it was given */
	WMSize (*preferredSize)(WMWidget *w);       /* the size it needs for what it shows */
	int (*heightForWidth)(WMWidget *w, int width);   /* NULL, or -1: as tall at any width */
} WMMeasureProcs;

void WMSetWidgetMeasureProcs(WMWidget *w, const WMMeasureProcs *procs);   /* procs: a static table */
```

When what it shows changes, `WMSetWidgetPreferredSize(w, 0, 0)` (both
sides measured) tells the layout, which measures it again before the next
paint; every widget of libwings is made this way. The procs are asked once
in each layout pass (`preferredSize` for its size, `heightForWidth` at the
width it gets); a widget that holds others reads them with
`WMGetWidgetPreferredSize` and `WMGetWidgetHeightForWidth`, which during a
pass answer what the pass measured. A widget without measure
procs keeps the size it was added with, or the one given with
`WMSetWidgetPreferredSize`.

### Laying out by hand

A parent that is not a box (a frame, a tab page, a plain view) places its
children by coordinates: `WMMoveWidget`, `WMResizeWidget`, and
`WMSetViewExpandsToParent(view, top, left, right, bottom)` to follow the
parent's size with margins. Prefer a box inside it:

```c
WMBox *box = WMCreateColumnBox(frame);
WMSetViewExpandsToParent(WMWidgetView(box), 0, 0, 0, 0);
```

## Windows of one size

```c
void WMSetWindowFixedSize(WMWindow *win, Bool flag);
```

A window of one size is exactly as large as its content: it is fitted again
when the content changes (shrinking too, so no empty room is left), the
compositor is told its smallest and largest sizes are the same, and it
offers neither resizing nor maximizing (no maximize button, a thin border
instead of the resize bar). It grows and shrinks with its zoom.

**Use it only for popups looked at briefly**, however much they show: an
alert, a password asked, the progress of a job, a text to read that scrolls.
Never for a window people work in for a long time, resize or keep moving:
there more room and maximizing are theirs to choose.

```c
dialog = WMCreatePanelForWindow(owner, "askName");
content = WMCreateWindowBox(dialog);
/* ... */
WMSetWindowMinSize(dialog, (unsigned)WMLettersWidth(font, 40), 0);  /* a width of its own, optional */
WMSetWindowFixedSize(dialog, True);   /* WMCreateWindowBox already set the layout */
WMRealizeWidget(dialog);
```

In a fixed size dialog, give a wrapped message a preferred width of 1
(`WMSetWidgetPreferredSize(label, 1, 0)`) so that it wraps at the window's
width and makes the window taller instead of wider.

## Zoom

Every window zooms with **Ctrl +**, **Ctrl −** and **Ctrl 0**, from 50% to
400%, sharp at every step. By default the window keeps its size and the
content is laid out again in the room it has (the file manager shows fewer,
wider columns). Windows of one size grow and shrink instead, never past the
room of the screen.

| Function | Purpose |
|---|---|
| `WMSetWindowZoom(win, z)`, `WMGetWindowZoom(win)` | the zoom (0.5 to 4) |
| `WMSetWindowZoomEnabled(win, False)` | the keys do nothing |
| `WMSetWindowZoomResizesWindow(win, True)` | the window grows instead of laying out again |
| `WMSetViewHandlesZoomKeys(view, True)` | a focused view takes the keys for itself (a terminal's font size) |
| `WMNextZoomStep(z, direction)`, `WMZoomKeyDirection(event)` | the steps, for a zoom of one's own |

`UIZoom` in `WMGLOBAL` is the zoom new windows start with (and Ctrl 0 goes
back to). `WMWindowZoomDidChangeNotification` tells the change.

## Scale (HiDPI)

Coordinates are logical pixels everywhere. Each surface has a scale (from the
output: 1, 1.25, 1.5, 2...) and the painter renders text, icons and SVG at
device resolution. Nothing is needed from the program, except for pictures it
makes itself: use `WMCreatePixmapWithRenderer`, `WMCreateScalableIconPixmap`
or `WMPaintDeviceARGB` with `WMPainterDeviceScale` so they stay sharp
([chapter 6](06-drawing.md)).

## Checklist for a window

- Built with `WMCreateWindowBox` and rows/columns; no coordinates.
- Texts in `_()`; sizes in letters (`WMLettersWidth`) where text decides.
- Buttons of a dialog alike (`WMMinButtonWidth`), the default one with
  `WMSetButtonImageDefault` (Return), the cancel one with
  `WMSetButtonKeyEquivalent(cancel, WK_Escape, 0)`.
- A close action (`WMSetWindowCloseAction`).
- Labels of a form with `WMAddFormRow`, columns across frames with
  `WMSetLayoutSameWidth`; no widths computed by hand.
- No `WMRelayoutWindow` after texts change: the layout follows by itself.
  A window that lives long observes `WMLanguageDidChangeNotification` and
  `WMSystemFontsDidChangeNotification` to set its texts and fonts again.
- Tested at zoom 200% and with a long translation: nothing cut.
