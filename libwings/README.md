# libwings

The widget toolkit of Waymaker: the WINGs toolkit of Window Maker, rewritten
without X11. It keeps the `WM*` API, the widgets, the panels and the look of
WINGs, and depends on nothing but an ISO C99 compiler, a POSIX.1-2008 libc
and `make`.

```
make            # libwings.a
make check      # the test programs (tests/), each one's count printed
make gallery    # renders every widget to gallery/*.png
make examples   # colorpick fontl puzzle wmquery wmfile mywidget wmapps calc gallery
                # wmalert basics containers fontpanel textview imageview docview wmbrowser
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
| WUtil | `WINGs/WUtil.h` | memory, strings, UTF-8, `WMArray`, `WMHashTable`, `WMData`, notifications and notification queues, timers / idle / fd handlers on `poll(2)`, property lists (OpenStep text format, as Window Maker writes them), user defaults |
| wraster | `wraster.h` | `RImage`, drawing and compositing, the wrlib gradients (same fixed point stepping), scaling, rotation, flipping, tiling, HSV, X11 color names; PNG reader (own inflate, every color type, Adam7) and writer, XPM and PPM/PGM/PBM/PAM; lossless JPEG XL (`src/jxl.c`) |
| core | `WINGs/WINGs.h` | screen, views, event dispatch (crossing events, implicit grabs, focus, Tab cycling, responder chain), modal loops, software painter, fonts, colors, pixmaps, balloons, selections, drag and drop |
| widgets | `WINGs/WINGs.h` | window/panel, frame, label, button (all types), text field, scroller, list, pop up button and menu items, box, progress indicator, slider, color well, scroll view, split view, tab view, browser, ruler, text |
| panels | `WINGs/WINGs.h` | alert, input and generic panels; open/save panel; font panel; color panel (wheel, gray, RGB, CMYK, HSB, palette, color list, screen picker, opacity) |
| backends | `WINGs/WBackend.h` | the backend interface, the headless backend and the Wayland client backend (wire protocol, `wl_shm`, `xdg-shell`, seat with an XKB keymap parser and dead keys as the Compose file of X and GNOME: on the international and Brazilian layouts `"` + space types `"`, `"` twice `¨`, `"T` types `"T`, `'e` types `é`; clipboard and primary selection) |
| dockapps | `WINGs/WDockApp.h`, `WINGs/WCanvas.h`, `WINGs/WCmdRun.h` | the host a dockapp runs in (a tile of the Dock through `zwlmaker_icon_manager_v1`, else a small window; repaint, timer, pointer, buttons, windows of its own), an anti-aliased canvas without cairo, programs of the system run without a shell |
| the system's settings | `WINGs/WAudio.h`, `WINGs/WNetConf.h`, `WINGs/WNetPanel.h`, `WINGs/WBtConf.h`, `WINGs/WBtPanel.h`, `WINGs/WPowerSupply.h`, `WINGs/WCmdJob.h`, `WINGs/WDockApps.h` | the sound (pactl), the network (nmcli) and Bluetooth (bluetoothctl) read and changed, their settings in a window of their own or in a frame of another program (WPrefs' pages), the batteries of `/sys`, a program run in the background; the dockapps of Waymaker and what this computer has for them (a battery, an adapter, a sound server), so only what can work is offered |
| the screen | `WINGs/WCapture.h`, `WINGs/WWaymaker.h`, `WINGs/WScreenMap.h` | the pixels of the monitors and of a window alone (wlr-screencopy, ext-image-copy-capture; once, or as a stream for a program's own poll loop), what a program asks Waymaker (the windows, the monitor under the pointer, an area dragged); the monitors drawn as they are placed with what they show and their windows on them, the one chosen lit (`WMScreenMap`), and the panel that asks which monitor or window to share (`WMRunSourceChooser`) — wmshot and wmcast use them |
| the engines | `WINGs/WEngines.h`, `WINGs/WDocumentView.h`, `WINGs/WWebView.h`, `WINGs/WCompress.h` | the web engine, Sextant (`../libsextant`), and the document engine, Quill (`../libquill`), are libraries of their own; libwings joins them in `src/engines/` and brings them with it (a program links `-lwings` alone): the platform (`WMSextantPlatform`), pages as `RImage`s, the widgets of a document and of a web page, the thumbnails of documents; deflate, zlib and CRC-32 stay in libwings (`WCompress.h`). See `../libsextant/README.md`, `../libquill/README.md` and the guide, `docs/libwings/*/13-*` |
| the clipboard without a window | `WINGs/WClipboard.h` | what is on the clipboard and the primary selection, its types, its bytes in one of them, each change as it comes; something put on them and served until another program copies (ext-data-control-v1, else zwlr-data-control-v1) — wmclip uses it |

## How it works

**Views without windows.** In WINGs every view was an X window. Here only top
level views (windows, panels, menus, balloons, drag icons) own a surface;
every other view is a rectangle painted into its top level and found by hit
testing. Damage is collected per top level and repainted once per loop
iteration.

**Painter.** Widgets draw through `WMPainter` (`WMPaintFillRect`,
`WMPaintRelief`, `WMPaintString`, `WMPaintPixmap`, clipping, ...) into
premultiplied ARGB32 buffers, the layout of `WL_SHM_FORMAT_ARGB8888`. The
reliefs, stipples, system images and colors are those of WINGs.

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
of cutting them; `WMRelayoutWindow` after changing texts. A size of one's
own, for a drawing area or to line up a column of labels:
`WMSetWidgetPreferredSize`. Texts that wrap are as tall as they need at the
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
fontconfig syntax WINGs used (`"Sans:bold:pixelsize=12"`, `"Mono:size=10"`).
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
Japanese, Korean...). Text is UTF-8; no color emoji (bitmap fonts), no
complex shaping or bidi.

The fonts of the widgets come from `WMGLOBAL`, as in WINGs:

```
{
  SystemFont = "Inter";            /* default: Waymaker Sans */
  MonospaceFont = "Hack";          /* "Mono", "monospace"; default: Waymaker Mono */
  BoldSystemFont = "Inter:bold";
  DefaultFontSize = 13;            /* pixels; default 12 */
  ScrollerStyle = nextstep;        /* or macos */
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
`WMSetScrollerThickness()` sets the width (at least 14 pixels in the NeXTSTEP style, so the knob keeps its relief and dimple). `WMSetScrollerColors()` sets the trough and knob colors (the
NeXTSTEP stipple and relief are shaded from them).

**Colors of the GTK and Qt themes.** A theme recolors libwings, it never
reshapes it: reliefs, NeXT check marks, stippled scrollers, tabs and title
bar buttons keep the WINGs shapes; only the tones change. The colors come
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
NeXT's edges around it and black or white text, whichever reads on it (the
tiles of `puzzle`); `WMWhiteColor()` and `WMBlackColor()` are white and
black, as in WINGs (the theme's edges are `WMLightEdgeColor()` and
`WMShadowColor()`). Menus and client side title bars of every program
wear the style of the session (`MenuStyle`, `MenuTitleBack`,
`HighlightColor`, `MenuTitleFont`... of Waymaker's domain), so a menu of
a program looks like the root menu of the compositor.

**Title bar buttons** (Wayland, when the compositor does not decorate):
set in `~/.config/waymaker/WMGLOBAL`:

```
{
  TitleBarStyle = nextstep;                    /* or macos */
  TitleBarButtons = "close:minimize,maximize";  /* left:right */
  TitleBarFont = "Sans:bold";                  /* any family, with :bold or :italic */
  TitleBarFontSize = 14;                       /* pixels */
  TitleBarHeight = 25;                         /* pixels; buttons are 6 less (19) */
}
```

The default keeps the NeXTSTEP look of Window Maker (raised square buttons
with black symbols: × close, − minimize, □ maximize), with close on the
left and minimize and maximize on the right.
`TitleBarButtons` moves any button to either side, e.g.
`"minimize:maximize,close"` for the classic Window Maker placement.
`TitleBarStyle = macos` gives round colored buttons instead, their symbols
showing under the pointer. Double clicking the title bar maximizes.

**Backends.** A `WMBackend` shows the surfaces and feeds input with
`WMHandleEvent()`. The headless backend keeps everything in memory, queues
input, simulates other clients for the clipboard and can snapshot surfaces;
the tests and the gallery use it. The Wayland client backend speaks the
wire protocol itself (no libwayland): `WMOpenScreen(NULL)` connects to
`$WAYLAND_DISPLAY` (or the display named). It uses server side
decorations when the compositor offers `xdg-decoration` and otherwise draws
a Window Maker title bar and resize bar itself. The `embedded` backend
(inside the compositor) is the next step; nothing in the toolkit changes
for it.

**Events.** `WMEvent` replaces `XEvent` and keeps the X names and values for
types, masks, modifiers and keysyms (`WK_Return` = `XK_Return`), so ported
code changes little. Pointer events go to the deepest view that selected
them, with an implicit grab while a button is held and Enter/Leave pairs as
X generates them. Keys go to the focused view and up the responder chain to
the window, which handles button key equivalents.

**Configuration** follows the XDG base directories: user defaults live in
`$XDG_CONFIG_HOME/waymaker/<domain>` (default `~/.config/waymaker`), system
ones in `$XDG_CONFIG_DIRS/waymaker` (default `/etc/xdg/waymaker`), data in
`$XDG_DATA_HOME/waymaker`. The file format is the property list format of
Window Maker.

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

**Window Maker's animations** (`WINGs/WEffects.h`, `tests/test_effects.c`):
the motion of Window Maker's effects without a display, stepped frame by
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
Window Maker's Dock and appicons (`WMPaintDockTile()`: IconBack, raised or
sunken, the icon with an optional dark outline for light themes, the
dots, the running mark), the Clip (`WMPaintClipTile()`: the paper clip or
the workspaces as a grid, the corners and arrows, the workspace's number
and name), `WMPaintIconOutline()`, and their pictures at any size: the
paper clip (`WMCreateClipIconPixmap()`, an SVG made for it) and the main
tile's logo (`WMCreateDockLogoPixmap()`).
`WMMenu` draws menus in the look of Window Maker with those icons;
`WMCreateApplicationsMenu()` builds the applications menu (see
`examples/wmapps`).

## Differences from the WINGs API

| WINGs | libwings |
|---|---|
| `WMCreateScreen(Display *, int)` | `WMCreateScreen(WMBackend *)` |
| `XEvent`, `WMHandleEvent(XEvent *)` | `WMEvent`, `WMHandleEvent(WMEvent *)` |
| `Drawable`, `GC`, `WMDrawString(scr, d, ...)` | `WMPainter`, `WMPaintString(p, ...)`; `WMSetViewPaintProc()` for custom views |
| `WMListDrawProc(..., Drawable d, ...)` | `WMListDrawProc(..., WMPainter *p, ...)` |
| selections by `Atom` | `WMSelectionPrimary` / `WMSelectionClipboard` and MIME types |
| `WMCreatePixmapFromXPixmaps()`, `WMScreenDisplay()`, `WMWidgetXID()` | removed |
| `~/GNUstep/Defaults` | XDG directories (above) |
| `XK_*` keysyms | `WK_*` with the same values |

Additions: `WMSetFocusToView`, `WMSetButtonKeyEquivalent`, `WMProcessEvents`,
`WMFlushScreen`, `WMMonospaceFontOfSize`, `WMGetAvailableFontFamilies/Sizes`,
`WMSelectTextRange` and friends for `WMText`, `WMFilePanelConfirm/Cancel`,
`WMGet*PanelWindow`, `WMOpenScreen`, `WMSetViewHandlesTab`, `WMRedisplayViewRect`,
`WMPainterGetClip`, `WMGetDesktopColors`, `WMLightEdgeColor`, `WMShadowColor`;
the layout: `WMGetWidgetPreferredSize`, `WMSetWidgetPreferredSize`,
`WMCreateRowBox`, `WMCreateColumnBox`, `WMAddBoxWidget`, `WMAddBoxSpace`,
`WMSetBoxSpacing`, `WMSetWindowLayout`, `WMCreateWindowBox`, `WMRelayoutWindow`,
`WMGetWidgetHeightForWidth`, `WMRelayoutBox`, `WMCreateDrawingArea`, `WMLettersWidth` and the named metrics (`WMDefaultSpacing`, `WMControlPadding`, `WMFieldLetters`, ...).

## Not here yet

- the `embedded` backend, and drag and drop between applications on the
  client backend (roadmap F4b);
- input method preedit (`text-input-v3`) and fractional scaling on Wayland;
- `WAJustified` text is laid out flush left;
- the color panel's screen picker needs a backend with `grabScreenColor`
  (the headless one has it; on Wayland it maps to screencopy).

## Layout of the tree

```
include/          public headers (WUtil.h, WINGs.h, WBackend.h, WDockApp.h, wraster.h...)
data/fonts/       Waymaker Sans and Waymaker Mono, with their license (tools/mkfonts.c)
src/              the library
data/             Images.xpm and defaultIcon.xpm of WINGs, compiled in
tests/            unit tests (test.h, testui.h helpers)
examples/         gallery.c and the WINGs examples (colorpick, fontl, puzzle,
                  wmquery, wmfile, mywidget, dockapp: the smallest dockapp)
tools/            genkeysyms.c (keysym names from keysymdef.h),
                  genfont.c (OpenType/CFF reader that writes the glyph outlines of
                  src/fontdata.c), genrgb.c (X11 color table)
```

The generated files (`src/fontdata.c`, `src/rgbtable.c`) are committed;
`make fontdata FONTDIR=/usr/share/fonts/gnu-free` and
`make rgbtable RGB_H=.../WINGs/rgb.h` regenerate them.

