# 03 — libwings: the widget toolkit

**libwings** is Waymaker's own widget toolkit, written from scratch in C99
for Wayland. Its API borrows the naming of WINGs, Window Maker's toolkit
(the `WM*` prefix, `WINGs/` headers), and its look the bevels of that
desktop, but none of its code. The compositor, WPrefs and every program of
Waymaker are built on it. Status and usage:
[libwings/README.md](../libwings/README.md).

## 1. Principles

1. **One API for everything.** `WINGs.h` and `WUtil.h` hold the widgets
   and the utilities every program uses; nothing of X11 is in them (no
   `Display`, `Window`, `Atom`, `XEvent`, `Drawable` or `GC`).
2. **A look of its own.** Reliefs, default colors, system images, metrics
   and spacing are defined by libwings, in the classic look of beveled
   gray widgets or the modern one ([06-modern-look.md](06-modern-look.md)).
3. **C99 and POSIX only**, built with `make`, compiled with
   `-std=c99 -Wall -Wextra -Wpedantic` without warnings.
4. **No dependencies.** No X11, Cairo, Pango, Fontconfig, FreeType, zlib,
   libpng or wayland libraries. Text, images and compression are done in
   the library.
5. **No wlroots.** The toolkit does not know whether it runs inside the
   compositor or in a client; a backend decides.

## 2. Layers

```
panels   (wpanel.c, wfilepanel.c, wfontpanel.c, wcolorpanel.c)
widgets  (wbutton.c, wlist.c, wbrowser.c, wtext.c, …)
   │  use only:
   ▼
core     WMScreen · WMView · events · focus · timers · WMPainter · WMFont · WMColor · WMPixmap
   │                                     │
   ▼                                     ▼
WMBackend (table of functions)         WUtil (arrays, proplists, notifications, poll loop)
   ├── headless   in memory (tests, tools)            wraster (RImage, gradients, codecs)
   ├── embedded   wlr_buffer given to the compositor (src/embed.c)
   └── client     Wayland wire protocol, wl_shm, xdg-shell
```

### 2.1 Views without windows

A `WMView` is a
rectangle in a tree; only top level views (window, panel, menu, balloon,
drag icon) own a backend surface (`WMSurface`, premultiplied ARGB32).

- Invalidation accumulates a damage rectangle per top level; the tree is
  painted once per loop iteration (`WMFlushScreen`).
- Pointer events are routed by hit testing; an event goes to the deepest
  view that selected its type, as in X.
- `WMMapWidget`/`WMUnmapWidget` are visibility flags of the view.

### 2.2 Painting

Widgets draw with `WMPainter` in view coordinates, clipped to the view:

| Function | Draws |
|---|---|
| `WMPaintFillRect`, `WMPaintLine`, `WMPaintRect` | rectangles and lines |
| `WMPaintRelief(p, x, y, w, h, WRRaised/WRSunken/WRGroove/WRRidge/WRPushed/WRSimple)` | the bevels |
| `WMPaintPixmap` | a pixmap, alpha blended |
| `WMPaintString` | text in a `WMFont`, UTF-8 |
| `WMPaintStipple` | the 0xaa/0x55 stipple |
| `WMPainterPushClip` / `WMPainterPopClip` | clipping |

Every view draws into its top level buffer: no graphics contexts, no
double buffering pixmaps.

Custom widgets register a paint procedure with `WMSetViewPaintProc`.

### 2.3 Fonts

`tools/genfont.c` reads OpenType/CFF fonts (cmap, hmtx, Type 2 charstrings)
and writes each glyph as a compact outline (move, line and cubic commands in
font units, zigzag varint deltas) into `src/fontdata.c`: GNU FreeSans and
FreeMono in four styles, about 16 000 glyphs in 2 MB. `src/fontraster.c`
decodes an outline, scales it, flattens the curves and fills it with exact
area coverage; each `WMFont` caches its glyphs. Any pixel size works, which
is what zooming and HiDPI scaling need. `WMCreateFont` parses fontconfig
style names; a missing code point comes from the other family, then U+FFFD.

### 2.3b Scaling

A `WMSurface` has a `scale` and `pixelWidth` x `pixelHeight` device pixels;
views and events stay in logical pixels. The painter converts at the lowest
level: a logical rectangle covers `[round(x*s), round((x+w)*s))`, so
neighbours tile at any fractional scale; text uses the font at
`round(size*s)`; images are sampled per device pixel. A backend reports a
new scale with `W_SetSurfaceScale()`, which reallocates and repaints.

### 2.4 Events

`WMEvent` has the fields widgets use: type, view, window,
time, position (view and screen), state, button, keysym and UTF-8 text,
size, detail. Type, mask and modifier constants use the familiar names
(`KeyPress`, `ButtonPressMask`, `ControlMask`); keysyms are `WK_*`, with the
values of the XKB keysyms the compositor's keymap gives (`WK_Return`).

The dispatcher keeps an implicit grab while a button is held, generates
Enter/Leave pairs along the view chains (and for the grab view), tracks the
keyboard window, delivers FocusIn/FocusOut, cycles focus with Tab unless the
focused widget wants Tab, and sends unhandled keys up the responder chain to
the window, where button key equivalents (Return for default buttons) live.

### 2.4b Touch

Fingers come as `TouchBegin`, `TouchUpdate`, `TouchEnd` and `TouchCancel`
(`WMEvent.touchId` tells them apart), the model of Qt's touch events
(`src/touch.c`):

- A view that selects `TouchMask` (it or a parent of the view under the
  finger) gets each finger as it is, from its begin to its end, as Qt's
  `WA_AcceptTouchEvents`; nothing else happens with it.
- Otherwise the toolkit does what fingers do, as GTK does by default (and Qt
  with `QScroller`):
  - On what scrolls (a view with the `scrollBy` hook: `WMList`, `WMText`,
    `WMScrollView`, the menu editor), one finger drags the content by
    pixels. Flung, it goes on and slows down. A tap is a click. Held still
    for 500 ms it is the left button, to select or to drag.
  - On the rest (buttons, fields, sliders, scrollers, and what follows a
    drag itself, `ButtonMotionMask`, even inside something that scrolls),
    the finger is the left button. Held still, it is the right button
    instead (a context menu).
  - A second finger before the first pressed or dragged anything makes the
    two scroll what is under them. What has no `scrollBy` gets the wheel's
    buttons. `TouchscreenNaturalScrolling` (WMGLOBAL, WPrefs' Touchscreen
    page, default YES) says which way: the content follows the fingers, or
    goes as a wheel turned the same way.
- `TouchCancel` (the compositor took the fingers) lets go of the emulated
  button without clicking.

The client backend asks for `wl_touch` when the seat has a touchscreen. On
our own title bar and borders a finger is the left button (move, resize,
the buttons); on the content it goes to the toolkit as above.

### 2.5 Backends

| | `headless` | `embedded` (`src/embed.c`) | `client` |
|---|---|---|---|
| Used by | tests, tools, gallery | compositor (dialogs, inspector, menus, balloons, switchpanel) | WPrefs, util, applications |
| Surface | memory buffer | `wlr_buffer` in a `wlr_scene_buffer` | `wl_surface` + `wl_shm` |
| Windows | stacking list | the compositor frames them | `xdg_toplevel`; popups `xdg_popup` |
| Input | queued `WMEvent`s | injected by the compositor | `wl_seat` (pointer, keyboard, repeat, touch) |
| Selections / DnD between apps | simulated other client | `wlr_seat` | `wl_data_device`, primary selection |
| Screen color picker | its own surfaces | scene readback | screencopy |

The interface is in `WINGs/WBackend.h`: create/resize/move/map/raise/lower
surfaces, present damage, cursor, bell, dispatch, pending events, selection
hooks and `grabScreenColor`.

### 2.6 Layout: responsive by default

Widgets placed at coordinates with sizes in pixels suit one font in one
language: a longer translation or a larger font cuts the text (a button's
label wrapped and clipped), and a window resized leaves its content in the
corner. libwings still accepts coordinates (`WMMoveWidget`,
`WMResizeWidget`), but windows are laid out instead:

- every widget answers the size it needs for what it shows
  (`WMGetWidgetPreferredSize`, `src/layout.c`): labels and buttons from
  their text in their font and their image, pop-up buttons from their
  longest item, text fields from their font, boxes from what they hold;
  `WMSetWidgetPreferredSize` gives a size of one's own (one side or both);
- `WMBox` measures the widgets added with `WMAddBoxWidget` each time it lays
  out, adds the spacing between them, hands the room left to the ones that
  expand, centers across a row and starts a column at the left;
  `WMAddBoxSpace` is a gap or a spring; a widget added to a box moves into
  it and shows with it;
- a window with a layout (`WMSetWindowLayout`, `WMCreateWindowBox`) has its
  box follow its size, and its minimum is what the box needs: the
  compositor gets it as a hint and the program cannot resize below it; the
  fonts or the language changing lay it out again.

- a text that wraps (a label with `WMSetLabelWraps`, a switch whose text
  is long) is as tall as it needs at the width it is given: in a column,
  at the column's width; in a row, at the width the row hands it; a frame
  filled by one box (`WMSetViewExpandsToParent`) measures as that box and
  its edges, its title included (`WMGetWidgetHeightForWidth`);
- a widget that cannot measure itself (a frame, a drawing area) keeps the
  size it had when added unless given one (`WMSetWidgetPreferredSize`):
  never the size the box gave it, so a window made larger shrinks back.

- a widget added with `WMAddBoxWidget` and hidden since (unmapped) takes no
  room: the box closes up, and makes room again when it shows (a program's
  row in Sound, the frame of what is chosen in the menu editor);
- a drawing of one's own (`WMCreateDrawingArea`: a view with a paint
  procedure and its events) is a widget a box lays out like any other; the
  color wheel, the file list's column titles are made so; one that measures
  what it shows gives its view `WMMeasureProcs` (`WMSetWidgetMeasureProcs`),
  as every widget of libwings does.

Containers, not coordinates. The layout is one protocol and a few
managers that share it:

- **measuring** (`src/layout.c`): a widget answers its preferred size and,
  when it wraps, its height for a width; a parent that measures from its
  children asks them, one of a size of its own does not;
- **what a child takes** belongs to the child (`W_LayoutParams` in its view):
  expand, alignment, a size given on one side, a maximum, the space after
  it, its cell in a grid (`WMSetLayout...`); a box reads them along and
  across itself, so a box turned keeps them, and a child moved to another
  box takes them along;
- **the managers**: the box (a row or a column, `src/wbox.c`) and the grid
  (`src/layoutgrid.c`, behind `WMCreateGridBox`, an ordinary `WMBox`); a row
  may wrap (`WMCreateWrapBox`): broken into lines, each laid out as a row;
  `WMAddFormRow` and `WMAddBoxGrid` are made of them. Widgets joined with
  `WMSetLayoutSameWidth` are as wide as the widest wherever they are (the
  labels of a form are one such group);
- **laying out again by invalidation**: a setter that changes what a widget
  needs (a text, a font, items, rows, showing or hiding) only queues it; at
  the flush, before the paint, each queued widget is measured again and,
  when what it needs changed, the layout climbs while the parent measures
  from its children: to the window (which grows if it needs more room), or
  only to the boxes in a page, a tab or a frame of a size of its own. A
  layout running queues nothing more, so there are no cycles; laying out
  and painting are invalidated apart. What a box holds or how it lays it
  out (a widget added, removed, destroyed, its parameters) goes through one
  entry, `W_BoxChanged`: the outermost box is laid out once at the flush,
  or when what holds it shows (a window being made, a page not chosen);
  reading a size (`WMGetViewSize`, `WMWidgetWidth`...) lays out first what
  is pending for it. `WMRelayoutWindow` and `WMRelayoutBox` lay out at
  once, for code that needs the window's new size or minimum right after;
- **one pass in three phases**: measure (each widget's size, from the
  leaves up: a box adds up what its widgets measured), width to height
  (each given its width, how tall it is there) and arrange (each placed
  from what the two found). A pass starts at the outermost layout call and
  each widget is measured once in it, so a layout costs the same at any
  depth of boxes, and a width group finds its widest once; what a widget
  changes during the pass is measured again in it. What a pass measured is
  read only in that pass: a widget whose content changes without telling
  anyone (a text field being typed in) is measured again in the next one,
  as before. Widgets that hold a state from their sizes keep one that does
  not depend on the sizes they went through (a split view keeps the part of
  each pane; a tab row shows the leftmost tabs that keep the selected one in
  sight).

Lists keep the program's data as the model: `WMBeginListUpdate` and
`WMEndListUpdate` around clearing and filling a list keep the selection
(by `WMSetListItemKey`, else `clientData`, else text) and the scroll, and
post one selection notification only when the selection changed. No
generic item model was added: no list in the project shows the same data
in two views kept in step by hand.

No magic numbers: the sizes a layout uses have names. `WINGs.h` holds the
metrics every window shares: the spacings (`WMTightSpacing` 2,
`WMSmallSpacing` 4, `WMCompactSpacing` 6, `WMDefaultSpacing` 8,
`WMLargeSpacing` 12), the margins (`WMDefaultMargin`, `WMPanelMargin`), the
room a control gives its text (`WMControlPadding`, `WMFieldPadding`,
`WMButtonTextMargin`), the measures in letters of the font
(`WMWrapMeasureLetters`, `WMFieldLetters`, `WMListLetters`, with
`WMLettersWidth`), `WMListVisibleRows`, the slider's length and thickness,
`WMMinButtonWidth`, the panels' icon and title. What `W_PaintTextAndImage`
draws and what labels and buttons measure come from the same names
(`W_RELIEF_LEAD`, `W_RELIEF_SIZE`, `W_TEXT_INSET`, `W_IMAGE_GAP`,
`W_IMAGE_RIGHT_GAP`, `W_LINE_PAD` in `WINGsP.h`), so the size asked is the
size drawn; the pop-up button's text and indicator, the text field's
margin, the list's insets the same. What belongs to one panel (the color
wheel's least size, the icon panel's lists) is a `#define` with a comment
in its file; the network and Bluetooth panels take their fonts from the
user's size instead of a fixed one.

The widgets' own drawing follows the same rule: the scroller's slot, arrows,
dimple and fade times, the menu's paddings, check column, close button and
scroll speeds, the list's insets and drop mark, the browser's cells, the
tabs' corners, the ruler's ticks and default margins, the balloon's text
box, the title bar's defaults and edges, the OSD's gaps, the file panel's
cells, grid and columns, the default size of each widget until it is placed:
each a `#define` with what it measures. Shared ones live in `WINGsP.h`
(`W_DIMPLE_SIZE`, `W_RULER_HEIGHT`, `W_WHEEL_LINES`) or, when programs use
them too, in `WINGs.h` (`WMScrollerFadeTime`, `WMScrollerHideDelay`). The
numbers left are the outlines of the vector symbols (the speaker, the sun,
the title bar buttons, the ruler's markers): points of a drawing in its own
box, not sizes of a layout; and pixel arithmetic (channels, sub-samples).

The panels of libwings are made this way (alert, input, generic, font,
color, file, icon, network, Bluetooth); WPrefs' pages too: a box that has
to wrap (a grid of pictures, buttons on more rows) is made again with its
widgets when the number of columns changes, and a row that does not fit
turns into a column (`WMSetBoxHorizontal`).
The rule for new code (Waymaker's programs, the examples): windows are
made of boxes; coordinates only inside a drawing area of one's own.
`examples/layout.c` is the template.

## 3. Widgets and panels

| Wave | Files | Status |
|---|---|---|
| A | `view frame label button textfield scroller list popupbutton box balloon pixmap misc widgets font color` | done |
| B | `window panel application` | done |
| C | `browser tabview splitview slider colorwell progressindicator ruler text scrollview menuitem` | done |
| D | `filepanel fontpanel colorpanel` | done |
| E | `dragsource dragdestination selection inputmethod` | inside the application done; between applications in the backends (F4b) |

## 4. The look

- 3D reliefs in the classic colors (gray `#aeaaae`, dark `#515551`, white, black)
- buttons with alternate image and text, momentary, push on/off, toggle,
  on/off, switch, radio (grouped), tristate; continuous repeat
- classic scroller: arrows together, proportional knob dragged from where
  it was grabbed, page by clicking the slot, auto repeat
- rounded, pointed help balloons with antialiased edges
- browser with titled columns and branch arrows
- color panel with live slider gradients and the color wheel
- `WMText` with ruler, paragraph margins, tab stops, fonts and colors per
  block, embedded images and widgets
- text field selection, blinking cursor, horizontal scrolling
- drag image that follows the pointer

## 5. Acceptance criteria

- ☑ No dependency besides libc and libm (`ldd` of any program linked with
  `libwings.a` shows only those).
- ☑ Every widget and panel has tests that drive it through events; the suite
  is clean under AddressSanitizer and UndefinedBehaviorSanitizer.
- ☑ The example programs (`examples/`) run on the `client` backend.
- ☑ Every widget renders to a picture on the headless backend
  (`make gallery`), to be looked at after a change to the drawing.
