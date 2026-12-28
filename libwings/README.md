# libwings

The widget toolkit of Waymaker, written from scratch for Wayland. Its API
takes the naming of WINGs, Window Maker's toolkit (the `WM*` prefix, the
`WINGs/` headers), but none of its code; it depends on nothing but an ISO
C99 compiler, a POSIX.1-2008 libc and `make`.

```
make            # libwings.a
make check      # the test programs (tests/), each one's count printed
make gallery    # renders every widget to gallery/*.png
make examples   # colorpick fontl puzzle wmquery wmfile mywidget wmapps calc gallery
                # wmalert basics containers fontpanel textview imageview
make install PREFIX=/usr/local
```

Sanitizer run (used during development, must stay clean):

```
make clean check CFLAGS="-std=c99 -g -O1 -fsanitize=address,undefined" \
                 LDFLAGS="-fsanitize=address,undefined"
```

Tested with gcc 15 and clang, `-std=c99 -Wall -Wextra -Wpedantic`, no warnings.

## What is in it

| Part | Headers | Contents |
|---|---|---|
| WUtil | `WINGs/WUtil.h` | memory, strings, UTF-8, `WMArray`, `WMHashTable`, `WMData`, notifications and notification queues, timers / idle / fd handlers on `poll(2)`, property lists (OpenStep text format), user defaults |
| wraster | `wraster.h` | `RImage`, drawing and compositing, gradients, scaling, rotation, flipping, tiling, HSV, X11 color names; PNG reader (own inflate, every color type, Adam7) and writer, XPM and PPM/PGM/PBM/PAM; lossless JPEG XL (`src/jxl.c`) |
| core | `WINGs/WINGs.h` | screen, views, event dispatch (crossing events, implicit grabs, focus, Tab cycling, responder chain), modal loops, software painter, fonts, colors, pixmaps, balloons, selections, drag and drop |
| widgets | `WINGs/WINGs.h` | window/panel, frame, label, button (all types), text field, scroller, list, pop up button and menu items, box, progress indicator, slider, color well, scroll view, split view, tab view, browser, ruler, text |
| panels | `WINGs/WINGs.h` | alert, input and generic panels; open/save panel; font panel; color panel (wheel, gray, RGB, CMYK, HSB, palette, color list, screen picker, opacity) |
| backends | `WINGs/WBackend.h` | the backend interface, the headless backend and the Wayland client backend (wire protocol, `wl_shm`, `xdg-shell`, seat with an XKB keymap parser and dead keys as the usual Compose sequences: on the international and Brazilian layouts `"` + space types `"`, `"` twice `¨`, `"T` types `"T`, `'e` types `é`; clipboard and primary selection; input methods through `text-input-v3`, the text being composed shown in text fields) |
| dockapps | `WINGs/WDockApp.h`, `WINGs/WCanvas.h`, `WINGs/WCmdRun.h` | the host a dockapp runs in (a tile of the Dock through `zwlmaker_icon_manager_v1`, else a small window; repaint, timer, pointer, buttons, windows of its own), an anti-aliased canvas without cairo, programs of the system run without a shell |
| the system's settings | `WINGs/WAudio.h`, `WINGs/WNetConf.h`, `WINGs/WNetPanel.h`, `WINGs/WBtConf.h`, `WINGs/WBtPanel.h`, `WINGs/WPowerSupply.h`, `WINGs/WCmdJob.h`, `WINGs/WDockApps.h` | the sound (pactl), the network (nmcli) and Bluetooth (bluetoothctl) read and changed, their settings in a window of their own or in a frame of another program (WPrefs' pages), the batteries of `/sys`, a program run in the background; the dockapps of Waymaker and what this computer has for them (a battery, an adapter, a sound server), so only what can work is offered |
| the screen | `WINGs/WCapture.h`, `WINGs/WWaymaker.h`, `WINGs/WScreenMap.h` | the pixels of the monitors and of a window alone (wlr-screencopy, ext-image-copy-capture; once, or as a stream for a program's own poll loop), what a program asks Waymaker (the windows, the monitor under the pointer, an area dragged); the monitors drawn as they are placed with what they show and their windows on them, the one chosen lit (`WMScreenMap`), and the panel that asks which monitor or window to share (`WMRunSourceChooser`) — wmshot and wmcast use them |
| compression | `WINGs/WCompress.h` | deflate, zlib and CRC-32 |
| thumbnails from programs | `WINGs/WINGs.h` (`WMAddThumbnailReader`) | the readers a program adds before the installed `.thumbnailer` files |
| the clipboard without a window | `WINGs/WClipboard.h` | what is on the clipboard and the primary selection, its types, its bytes in one of them, each change as it comes; something put on them and served until another program copies (ext-data-control-v1, else zwlr-data-control-v1) — wmclip uses it |

## How it works

**Views without windows.** Only top level views (windows, panels, menus, balloons, drag icons) own a surface;
every other view is a rectangle painted into its top level and found by hit
testing. Damage is collected per top level and repainted once per loop
iteration.

**Painter.** Widgets draw through `WMPainter` (`WMPaintFillRect`,
`WMPaintRelief`, `WMPaintString`, `WMPaintPixmap`, clipping, ...) into
premultiplied ARGB32 buffers, the layout of `WL_SHM_FORMAT_ARGB8888`. The
reliefs, stipples, system images and colors are libwings' own, in the
classic or the modern look.

**Responsive windows, by default.** A new window is built from rows and
columns, not coordinates: `WMCreateWindowBox(win)` gives a column that
fills the window (margins, spacing), `WMCreateRowBox` / `WMCreateColumnBox`
nest in it, and `WMAddBoxWidget(box, widget, expand, fill)` adds a widget
at the size it needs for what it shows (`WMGetWidgetPreferredSize`: a
button from its text in its font and its image, a pop-up button from its
longest item, a box from what it holds). `WMAddBoxSpace(box, 0, True)` is a
spring that pushes what follows to the far end. The window follows its
size and never gets smaller than its content (`WMSetWindowLayout`): a
longer text, another language or a larger font move the widgets instead
of cutting them. Changing a text, a font, an image or the items of a
widget (a list's rows too), or showing or hiding a part of a box, lays its
window out again by itself, once, before the next paint, and only when
what is needed changed (a setter only queues it); a window larger than it
needs is left as it is. In a page, a tab or a frame of its own size, only
the boxes in it are laid out again. What a layout changes meanwhile, a
text cut to fit, asks for no other. Widgets added to a box, removed or
destroyed are laid out once at the flush however many came before, or
when what holds them shows (a window being made); reading a size
(`WMGetViewSize`, `WMWidgetWidth`...) lays out first what is pending for it.
Each layout is one pass in three phases (measure from the leaves up, width
to height, arrange): every widget measured once, however deep its boxes.
`WMRelayoutWindow` lays out at once, only for code that needs the window's
new size or minimum right after. A size of one's own, for a
drawing area or to line up a column of labels: `WMSetWidgetPreferredSize`.
A widget of one's own that measures what it shows (a size that follows
its content, a height that follows its width) gives
its view `WMMeasureProcs` with `WMSetWidgetMeasureProcs`, as each widget of
libwings does when it is made. Texts that wrap are as tall as they need at the
width they get (a label, a switch, a row, a titled frame filled by a box).
The alert, input, font, color and file panels are built this way. `examples/layout.c` is the window to start
from; `tests/test_layout.c` holds the rules.

```c
WMBox *content = WMCreateWindowBox(win), *row = WMCreateRowBox(content);

WMAddBoxWidget(row, label, False, False);    /* its own size */
WMAddBoxWidget(row, field, True, True);      /* the room left */
WMAddBoxWidget(content, row, False, True);   /* the row across the window */
WMAddBoxSpace(content, 0, True);             /* the buttons at the bottom */
```

What a widget takes in a box is the widget's own, for its width and its
height: `WMSetLayoutExpand` (the room left), `WMSetLayoutAlign` (fill,
start, center, end), `WMSetLayoutSize` (given instead of measured) and `WMSetLayoutMaxSize`
(`WMLayoutNatural`: measured), `WMSetLayoutSpaceAfter`. A box reads them
along and across itself; `WMAddBoxChild` adds a widget with the ones it
has, `WMAddBoxWidget(box, w, expand, fill)` sets them for that box. Changed
later, the box lays out again at once; a box turned (`WMSetBoxHorizontal`)
keeps what each widget takes along it and across it.
Widgets joined with `WMSetLayoutSameWidth(w, as)` are as wide as the widest
of them wherever they are (a column of names across frames), again when
one of them changes; a form's labels are one such group.
A grid box (`WMCreateGridBox(parent, columns)`) puts its widgets in the next
free cell row by row, or in the one given with `WMSetLayoutCell` (spanning
columns and rows); a column is as wide as its widest widget, a row as tall
as its tallest, the room left goes to the columns and rows of the widgets
that expand that way. It is an ordinary `WMBox`: the same calls add to it.
A wrap box (`WMCreateWrapBox`) is a row whose widgets go on in the next line
when they do not fit, again at each width (a gallery, translated buttons).
What floats over the others (a mark in a corner, a panel in the middle)
keeps its place with `WMSetViewAlignsInParent`.
A widget moved to another box leaves the one it was in.

A list made again from the program's data keeps what was chosen and
where it was scrolled: between `WMBeginListUpdate` and `WMEndListUpdate`
it is cleared and filled as usual, and at the end the rows chosen before
are chosen again where they are now (known by their key, set with
`WMSetListItemKey` when the text is not who the row is, else their
`clientData`, else their text); one `WMListSelectionDidChangeNotification` is posted, only if
the selection changed. The program's own arrays stay the model.

The parts most windows are made of are one call each, and make ordinary
boxes, frames, labels and buttons: `WMAddBoxRow` / `WMAddBoxColumn` (a box
added to another), `WMAddBoxFrame` (a titled frame and the column inside
it), `WMAddFormRow` (a label and its widget, the labels of a column as
wide as the widest), `WMAddBoxGrid` (widgets of the same size in rows: a
keypad; `WMSetBoxHomogeneous` for any box), `WMAddDialogButtons` (Cancel
with Escape and OK with Return at the bottom right, as wide as each other)
and `WMAddTabViewPage` (a page of a tab view filled by a column). The
widgets have constructors that take what they show
(`WMCreateButtonWithText`, `WMCreateLabelWithText`, `WMAddPopUpButtonItems`,
`WMSetSliderRange`) and actions instead of delegates for the common case
(`WMSetTextFieldAction`: each change of the text). What a program places
itself follows the size of what holds it with `WMSetWidgetResizeAction`
(a window: its zoom too).

**A program.** `WMOpenApplicationScreen(&argc, argv)` opens the screen,
and `WMRunWindow(win)` shows the window and runs the main loop until
`WMBreakMainLoop` (`WMQuitAction` is the action for a close button or a
Quit). With `-snapshot FILE [WxH]` among the arguments the same program
draws off screen and writes the window to a PNG instead of running: the
pictures of the documentation and of the tests, with no code of its own.
`WMSnapshotWindow`, `WMSnapshotScreen` and `WMSaveScreenSnapshot` (images
side by side) are there for a picture made of several states (`calc`,
`containers`, `wmapps`).

```c
int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content;

	WMInitializeApplication("Hello", &argc, argv);
	if ((scr = WMOpenApplicationScreen(&argc, argv)) == NULL)
		return 1;
	win = WMCreateWindow(scr, "hello");
	WMSetWindowCloseAction(win, WMQuitAction, NULL);
	content = WMCreateWindowBox(win);
	WMAddFormRow(content, "Name", (WMWidget *)WMCreateTextField(content), True);
	WMAddBoxSpace(content, 0, True);
	WMAddDialogButtons(content, "Cancel", WMQuitAction, "OK", WMQuitAction, NULL);
	return WMRunWindow(win);
}
```

**Zoom.** Every window and panel zooms with Ctrl + / Ctrl - / Ctrl 0
(50% to 400%, the steps of web browsers), sharp at any step: the
painter renders at the output scale times the zoom. By default the window
keeps its size and the content is laid out again in the room left (the
file panel shows fewer, wider columns); `WMSetWindowZoomResizesWindow`
makes the window grow instead. A widget with its own use of
the keys takes them while focused (`WMSetViewHandlesZoomKeys`, the
terminal changes its font size). `UIZoom` in `WMGLOBAL` sets the default.

**Fonts.** The outlines of GNU FreeSans and FreeMono (regular, bold, italic,
bold italic) are compiled in (`src/fontdata.c`, 2 MB) and rasterized on
demand at any pixel size (`src/fontraster.c`, exact area coverage, cached per
font). They cover Latin with all its extensions, Greek, Cyrillic, IPA,
punctuation, currency, arrows and letterlike symbols; the monospace faces
add Hebrew, Armenian, Georgian, math, technical symbols, box drawing,
blocks, geometric shapes, dingbats and braille. A code point missing in
one family is taken from the other, then U+FFFD. Font names use the
fontconfig syntax (`"Sans:bold:pixelsize=12"`, `"Mono:size=10"`).
Below 32 pixels the partial coverage of the edges is raised (stem
darkening, as FreeType and the desktops do): a one pixel stem that falls
across two pixels, a quote or an l, stays dark instead of two grey ones.
The double quote `"` is made readable too (`WMSetStrongQuotes`): in most
fonts its strokes are about a pixel wide and short, so each one is drawn
at least two pixels wide and 0.3 of the size long (5 pixels at 15, as
GNOME's console) on the pixel grid; every other glyph is drawn as
the font has it; monospace fonts by default (`StrongQuotes = YES | All | NO` in
`WMGLOBAL`), every font in wterm.

**The system fonts.** `"Sans"` and `"Mono"` (also `""`, `monospace`,
`sans-serif`, `fixed`, `Helvetica`, `Courier`) are the system's families:
the ones chosen in WPrefs (`SystemFont`, `MonospaceFont` in `WMGLOBAL`),
else Waymaker Sans and Waymaker Mono (Noto Sans and Adwaita Mono renamed,
kept in `data/fonts` under the SIL Open Font License, installed by `make
install` in `$(PREFIX)/share/fonts/waymaker`); without them Noto,
Adwaita, DejaVu, Liberation..., then the built-in faces above. `FreeSans` and `FreeMono`
always name the built-in ones, and `WINGS_FONTS=builtin` keeps every
generic name on them (the tests, pictures that must not depend on what is
installed).

**Installed fonts.** Any TrueType or OpenType font in `~/.local/share/fonts`,
`~/.fonts` or `$XDG_DATA_DIRS/fonts` can be used by its family name
(`"Adwaita Mono:pixelsize=15"`, `"Noto Serif:bold:size=11"`); `.ttf`, `.otf`,
`.ttc` and `.otc`, with `glyf` or CFF outlines, CID-keyed CJK fonts
included (`src/otfont.c`, no FreeType). `monospace` means the system
monospace family (Adwaita Mono, DejaVu Sans Mono, Noto Sans Mono...).
The index of the font directories is kept in
`$XDG_CACHE_HOME/waymaker/fonts` (about 50 ms for 2 400 faces, then only
stat calls). A glyph missing in a font comes from the other built-in
family, then from an installed font that has it (Noto CJK for Chinese,
Japanese, Korean...), chosen per grapheme cluster so that a mark stays in
the font of its letter. Text is UTF-8; color emoji come from bitmap fonts
(CBDT), Waymaker Emoji first.

**Shaping** (`src/shape.c`, `src/otlayout.c`, no HarfBuzz). A line is cut
into runs of one bidirectional level (`src/bidi.c`, UAX #9), one script
(Unicode's Script property, the common and inherited characters taking
the script around them) and one font file; each run goes through the
font's GSUB (every lookup type: single, multiple, alternate, ligature,
contextual and chained in their three formats, extension, reverse
chained; lookup flags and GDEF classes) with the features shapers turn
on by default (`ccmp`, `locl`, `rlig`, `rclt`, `calt`, `liga`, `clig`),
the letters of joining scripts (Arabic, Syriac, N'Ko, Mongolian...)
first given their forms (`isol`, `fina`, `medi`, `init`) by Unicode's
joining rules; then GPOS puts the marks on their bases, ligatures and
marks (`mark`, `mkmk`, `abvm`, `blwm`), the points of Arabic and Hebrew
and accents made of glyphs of their own. Flags of regional indicators
and emoji joined by ZWJ become the font's single glyphs. A shaped glyph
keeps the bytes it stands for: the caret stops at the grapheme clusters
inside a ligature, its width shared among them. The tables of the
properties are made from the Unicode Character Database by
`tools/genshaping` and `tools/gengrapheme` (`make shapingclass`,
`make graphemeclass`).

**Grapheme clusters** (`src/grapheme.c`, UAX #29, all of its rules): the
cursor of text fields and texts moves over what a reader takes for one
character, and Backspace and Delete take one away: an e and its
combining accent, a flag, an emoji of several, a Hangul syllable of
jamo, an Indic conjunct (`wutf8_next_grapheme`, `wutf8_prev_grapheme`).

The fonts of the widgets come from `WMGLOBAL`:

```
{
  SystemFont = "Inter";            /* default: Waymaker Sans */
  MonospaceFont = "Hack";          /* "Mono", "monospace"; default: Waymaker Mono */
  BoldSystemFont = "Inter:bold";
  DefaultFontSize = 13;            /* pixels; default 12 */
  ScrollerStyle = classic;         /* or modern */
  UIZoom = 1.25;                   /* zoom of new windows and of Ctrl 0; default 1 */
}
```)

**Scaling (HiDPI).** Views keep logical coordinates; a surface has a
`scale` and device sized pixels. The painter maps every primitive to
device pixels (rectangles tile exactly at fractional scales, lines get
thicker, text is rasterized at the real size, images are sampled), so a
window is sharp at 1.25, 1.5 or 2. The Wayland backend follows
`wp_fractional_scale_v1` with `wp_viewporter`, or the integer
`wl_surface.preferred_buffer_scale`; the headless backend takes
`WMHeadlessSetScale()`.

**Overlay scrollers.** `WMSetScrollerOverlay()` turns a scroller into an
overlay, as GTK and GNOME do: the owner places it over the scrolled view, it
takes no space, stays hidden, and fades in when the pointer reaches it or
the owner calls `WMFlashScroller()` (the content scrolled), then fades out
after a delay (`WMSetScrollerFadeTimes()`). Both styles fade, through the
painter opacity (`WMPainterSetOpacity()`), which any widget can use.
`WMSetScrollerThickness()` sets the width (at least 14 pixels in the classic style, so the knob keeps its relief and dimple). `WMSetScrollerColors()` sets the trough and knob colors (the
classic stipple and relief are shaded from them).

**Colors of the GTK and Qt themes.** A theme recolors libwings, it never
reshapes it: reliefs, check marks, stippled scrollers, tabs and title
bar buttons keep their shapes; only the tones change. The colors come
from `WidgetBackColor`, `WidgetTextColor`, `WidgetBaseColor`,
`WidgetSelectedColor`, `WidgetSelectedTextColor` and `WidgetAccentColor`
in `WMGLOBAL` (WPrefs writes them with its themes), or, with

```
{
  WidgetColors = gtk;      /* or qt, or desktop: the toolkit of $XDG_CURRENT_DESKTOP */
}
```

from the theme of the desktop, followed as it changes (`WMGetDesktopColors()`
in `WDesktop.h`, `src/desktopcolors.c`):

- **GTK**: `GTK_THEME`, GNOME's settings in dconf (`gtk-theme`,
  `color-scheme`, `accent-color`; the database is read directly, no
  GSettings), `gtk-{4.0,3.0}/settings.ini`; the theme's `gtk.css` /
  `gtk-dark.css` and what it `@import`s (`@define-color`, `rgb()`,
  `rgba()`, `alpha()`, `mix()`), libadwaita's colors for Adwaita (GTK keeps
  it inside itself), and the user's own `gtk-{3.0,4.0}/gtk.css` last;
- **Qt**: qt6ct/qt5ct custom palettes (`QT_QPA_PLATFORMTHEME`), Kvantum
  (`QT_STYLE_OVERRIDE` or the qtct style), the KDE color scheme of
  `kdeglobals` or the `.colors` file it names; Breeze without any.

What a program paints in colors of its own stays as it made it under any
theme: a widget given `WMSetWidgetBackgroundColor()` keeps that color,
the classic edges around it and black or white text, whichever reads on it (the
tiles of `puzzle`); `WMWhiteColor()` and `WMBlackColor()` are white and
black (the theme's edges are `WMLightEdgeColor()` and
`WMShadowColor()`). Menus and client side title bars of every program
wear the style of the session (`MenuStyle`, `MenuTitleBack`,
`HighlightColor`, `MenuTitleFont`... of Waymaker's domain), so a menu of
a program looks like the root menu of the compositor.

**Title bar buttons** (Wayland, when the compositor does not decorate):
set in `~/.config/waymaker/WMGLOBAL`:

```
{
  TitleBarStyle = classic;                     /* or modern */
  TitleBarButtons = "close:minimize,maximize";  /* left:right */
  TitleBarFont = "Sans:bold";                  /* any family, with :bold or :italic */
  TitleBarFontSize = 14;                       /* pixels */
  TitleBarHeight = 25;                         /* pixels; buttons are 6 less (19) */
}
```

The default follows `InterfaceStyle`, the modern look unless it is
set to `classic`: round colored buttons, their symbols showing under the
pointer, close on the left and minimize and maximize on the right.
`TitleBarStyle = classic` gives the classic look (raised square
buttons with black symbols: × close, − minimize, □ maximize).
`TitleBarButtons` moves any button to either side, e.g.
`"minimize:maximize,close"` for the classic placement.
Double clicking the title bar maximizes.

**Backends.** A `WMBackend` shows the surfaces and feeds input with
`WMHandleEvent()`. The headless backend keeps everything in memory, queues
input, simulates other clients for the clipboard and can snapshot surfaces;
the tests and the gallery use it. The Wayland client backend speaks the
wire protocol itself (no libwayland): `WMOpenScreen(NULL)` connects to
`$WAYLAND_DISPLAY` (or the display named). It uses server side
decorations when the compositor offers `xdg-decoration` and otherwise draws
its own title bar and resize bar. The `embedded` backend lives in the
compositor (`src/embed.c`); nothing in the toolkit changes for it.

**Events.** `WMEvent` carries types, masks and modifiers with the familiar
names (`KeyPress`, `ButtonPressMask`, `ControlMask`) and keysyms as `WK_*`,
with the values of the XKB keysyms (`WK_Return`). Pointer events go to the deepest view that selected
them, with an implicit grab while a button is held and Enter/Leave pairs as
X generates them. Keys go to the focused view and up the responder chain to
the window, which handles button key equivalents.

**Configuration** follows the XDG base directories: user defaults live in
`$XDG_CONFIG_HOME/waymaker/<domain>` (default `~/.config/waymaker`), system
ones in `$XDG_CONFIG_DIRS/waymaker` (default `/etc/xdg/waymaker`), data in
`$XDG_DATA_HOME/waymaker`. The file format is the property list (OpenStep text format).

**Applications and icons** (`WINGs/WDesktop.h`): `.desktop` files as the
Desktop Entry Specification defines them (localized keys, `Exec` field
codes and quoting, visibility rules, launching detached or in the
terminal), the installed applications by desktop file ID, `StartupWMClass`
or `app_id`, the applications menu by category (named by the system's
`.directory` files), and icons by the Icon Theme Specification (the
desktop's theme, its parents, hicolor, `/usr/share/pixmaps`).
`RLoadImage()` reads SVG as well, by content (`RLoadImageAtSize()` renders it
at a size); `WMCreatePixmapFromIconName()` gives a theme icon as a pixmap.
`WMPaintPixmap()` outlines every icon painted over something light, in any
widget or window (`WMSetPixmapOutlined()`, `IconOutline`).

**Animations** (`WINGs/WEffects.h`, `tests/test_effects.c`):
the motion of the window manager's effects without a display, stepped frame by
frame by whoever draws them: the iconification styles Zoom, Twist, Flip
(and random) from a window to its icon and back, the window birth zoom,
the kaboom of an icon removed from a dock, the bounce of an appicon whose
application starts, the eased icon slide, the shade duration and the speed
names (`ultrafast` ... `ultraslow`), the docks' slide step and the easings.
`WMEffectDrawShape()` draws a frame's outlines into ARGB pixels;
`WMEffectShapePieces()` cuts them into straight lines and small slanted
pieces (`WMEffectDrawPiece()`) for a display that shows them cheaply. The
compositor only puts them in its scene (`src/effects.c`, `src/dock.c`).

**Dockapps** (`WINGs/WDockApp.h`, `WINGs/WCanvas.h`, `WINGs/WCmdRun.h`,
`tests/test_canvas.c`, `examples/dockapp.c`): what every dockapp shares, so
a new one is a `DockAppSpec` and its callbacks: `dockapp_run()` opens the
screen and the tile (sized by the compositor; `window = 1` for an ordinary
window), calls `draw` with a `Canvas` the size of the tile and `overlay`
for text in libwings fonts, `tick` every `interval_ms`, `pointer` and
`button` with coordinates from 0 to 1; `dockapp_redraw()` asks for a
repaint. `DockWindow` is a window of the dockapp's own (resizable,
zoomed with Ctrl + and Ctrl -, scrolled, fullscreen on a chosen output).
The canvas fills paths with the non-zero rule, exactly covered (ellipses,
rings, lines, the bezel). `cmd_run()` runs a program without a shell and
returns its output, `cmd_launch()` starts one on its own. The dockapps of
Waymaker (`apps/dockapps/`) and wmdoom are built on it:

    cc -std=c99 -o mydockapp mydockapp.c $(pkg-config --cflags --libs libwings)

**The docks' look** (`WINGs/WDock.h`, `tests/test_dock.c`): the tiles of
the Dock and the appicons (`WMPaintDockTile()`: IconBack, raised or
sunken, the icon with an optional dark outline for light themes, the
dots, the running mark), the Clip (`WMPaintClipTile()`: the paper clip or
the workspaces as a grid, the corners and arrows, the workspace's number
and name), `WMPaintIconOutline()`, and their pictures at any size: the
paper clip (`WMCreateClipIconPixmap()`, an SVG made for it) and the main
tile's logo (`WMCreateDockLogoPixmap()`).
`WMMenu` draws menus with a title bar and those icons;
`WMCreateApplicationsMenu()` builds the applications menu (see
`examples/wmapps`).

## Notable functions

`WMSetFocusToView`, `WMSetButtonKeyEquivalent`, `WMProcessEvents`,
`WMFlushScreen`, `WMMonospaceFontOfSize`, `WMDefaultLargeSystemFont`, `WMGetAvailableFontFamilies/Sizes`,
`WMSelectTextRange` and friends for `WMText`, `WMFilePanelConfirm/Cancel`,
`WMGet*PanelWindow`, `WMOpenScreen`, `WMSetViewHandlesTab`, `WMRedisplayViewRect`,
`WMPainterGetClip`, `WMGetDesktopColors`, `WMLightEdgeColor`, `WMShadowColor`;
the layout: `WMGetWidgetPreferredSize`, `WMSetWidgetPreferredSize`,
`WMCreateRowBox`, `WMCreateColumnBox`, `WMAddBoxWidget`, `WMAddBoxSpace`,
`WMSetBoxSpacing`, `WMSetWindowLayout`, `WMCreateWindowBox`, `WMRelayoutWindow`,
`WMGetWidgetHeightForWidth`, `WMRelayoutBox`, `WMCreateDrawingArea`, `WMLettersWidth` and the named metrics (`WMDefaultSpacing`, `WMControlPadding`, `WMFieldLetters`, ...);
the parts of a window: `WMAddBoxRow`, `WMAddBoxColumn`, `WMAddBoxFrame`, `WMAddFormRow`, `WMAddBoxGrid`,
`WMSetBoxHomogeneous`, `WMAddDialogButtons`, `WMAddTabViewPage`, `WMSetWidgetResizeAction`; a program:
`WMOpenApplicationScreen`, `WMShowWindow`, `WMRunWindow`, `WMQuitAction`, `WMSnapshotWindow`, `WMSaveScreenSnapshot`.

**Who owns what** is said once at the top of `WINGs/WINGs.h`: a string
from a `WMGet...` is borrowed unless marked *new string* (then `wfree`
it); fonts, colors and pixmaps are counted, the caller's from a create,
a copy, a `...OfSize`, the screen's defaults and the named colors
(`WMDefaultSystemFont`, `WMTextColor`, released with `WMRelease...`),
borrowed from a widget's `WMGet...`. Timers and idle handlers with a
widget as client data, and observers about it, go away when it is
destroyed. Progress indicators, color wells, scroll views and texts
measure themselves too (`WMProgressLength`, `WMColorWellWidth`,
`WMTextVisibleLines`...), as sliders, lists and fields do.

## Not here yet

- drag and drop between applications on the client backend (roadmap F4b);
- the text being composed by an input method is shown in text fields, not
  yet in `WMText`;
- of GPOS, kerning (pair adjustments) and cursive attachment (Nastaliq);
  the reordering of Indic and other syllabic scripts (their conjuncts
  come out as the font's default features make them);
- `WAJustified` text is laid out flush left;
- the color panel's screen picker needs a backend with `grabScreenColor`
  (the headless one has it; on Wayland it maps to screencopy).

## Layout of the tree

```
include/          public headers (WUtil.h, WINGs.h, WBackend.h, WDockApp.h, wraster.h...)
data/fonts/       Waymaker Sans, Mono, Sans CJK, Sans Hebrew and Emoji, with their license (tools/mkfonts.c)
src/              the library
data/             Images.xpm and defaultIcon.xpm, compiled in
tests/            unit tests (test.h, testui.h helpers)
examples/         gallery.c and example programs (colorpick, fontl, puzzle,
                  wmquery, wmfile, mywidget, dockapp: the smallest dockapp)
tools/            genkeysyms.c (keysym names from keysymdef.h),
                  genfont.c (OpenType/CFF reader that writes the glyph outlines of
                  src/fontdata.c), genrgb.c (X11 color table)
```

The generated files (`src/fontdata.c`, `src/rgbtable.c`) are committed;
`make fontdata FONTDIR=/usr/share/fonts/gnu-free` and
`make rgbtable RGB_H=.../rgb.h` (a C table of the X11 color names)
regenerate them.

