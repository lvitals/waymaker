# 1. Introduction and first application

## What libwings is

libwings is the toolkit every program of Waymaker is built on: the file
manager (wmfiles), the terminal (wterm), the preferences (WPrefs), the
screenshot tool (wmshot), the password vault prompt (wmsecrets), the
authentication agent (wmpolkit), the login screen (wdm), the dockapps, and the
compositor itself, which uses it to draw its title bars, menus, docks and
on-screen displays.

It was written from scratch for Waymaker. Its `WM*` names follow WINGs,
the toolkit of Window Maker, but none of its code is taken; it draws in a
classic or a modern look and has no dependencies:

- **ISO C99 and POSIX.1-2008 only.** No GTK, no Qt, no cairo, no FreeType,
  no libwayland, no libpng, no D-Bus library. libwings speaks the Wayland
  wire protocol, reads PNG, JPEG, WebP, GIF, BMP, TIFF, SVG and fonts, and
  talks D-Bus by itself.
- **One library**, `libwings.a` (static) or `libwings.so` (shared: the programs
  of Waymaker load one copy), linked with `-lm`.
- **Responsive by default.** Windows are built from rows and columns; every
  widget knows the size its content needs, so a longer translation, a larger
  font or a zoom moves the widgets instead of cutting them.
- **Sharp at any scale.** Fonts, icons and SVG are rendered at the real
  device resolution (output scale × window zoom).
- **Themeable.** Colors follow the user's theme (WPrefs, or the GTK and Qt
  themes of the desktop); the shapes stay libwings' own.

## The headers

| Header | What it gives |
|---|---|
| `WINGs/WUtil.h` | memory, strings, UTF-8, arrays, hash tables, data buffers, notifications, timers and file descriptor handlers, property lists, user defaults, XDG paths, translations |
| `wraster.h` | `RImage`: images in memory, loading (PNG, JPEG, WebP, GIF, BMP, TIFF, XPM, PPM, SVG) and saving, drawing, scaling, rotating, gradients, colors |
| `WINGs/WINGs.h` | the screen, events, views, every widget, windows, menus, panels, fonts, colors, pixmaps, painting, selections, drag and drop, D-Bus, power |
| `WINGs/WBackend.h` | the backend interface, the Wayland and headless backends, the window decorations, image painters |
| `WINGs/WDesktop.h` | `.desktop` files, installed applications, MIME types, default programs, the applications menu, icon themes, desktop sessions, desktop colors |
| `WINGs/WAccessibility.h` | high contrast, visual bell, sticky/slow/bounce keys, screen reader, speech |
| `WINGs/WAccounts.h` | user accounts, their names and pictures, account management through the accounts service |
| `WINGs/WAudio.h` | sound devices, streams and cards (through `pactl`) |
| `WINGs/WNetConf.h`, `WINGs/WNetPanel.h` | the network (through `nmcli`) and the Network Settings panel |
| `WINGs/WBtConf.h`, `WINGs/WBtPanel.h` | Bluetooth (through `bluetoothctl`) and the Bluetooth Settings panel |
| `WINGs/WPowerSupply.h`, `WINGs/WBacklight.h` | batteries, adapters, screen and keyboard backlight |
| `WINGs/WCmdRun.h`, `WINGs/WCmdJob.h` | running system programs without a shell, in the foreground or in the background |
| `WINGs/WCapture.h`, `WINGs/WWaymaker.h`, `WINGs/WScreenMap.h` | screen capture, questions to the Waymaker compositor, the monitor/window chooser |
| `WINGs/WVirtualKeyboard.h` | an on-screen keyboard |
| `WINGs/WDockApp.h`, `WINGs/WCanvas.h`, `WINGs/WDockApps.h` | the dockapp host, an anti-aliased canvas, the registry of dockapps |
| `WINGs/WDock.h`, `WINGs/WEffects.h` | the look of the docks and the animations of the window manager |

Most programs include only `WINGs/WINGs.h` (it includes `WUtil.h` and
`wraster.h`).

## Building libwings

```sh
cd libwings
make            # libwings.a and libwings.so
make check      # the unit tests (headless: no display needed)
make examples   # the programs of libwings/examples
make install PREFIX=/usr/local   # optional: headers, library, libwings.pc
```

The build needs only a C99 compiler and POSIX `make`. It compiles without
warnings with `-std=c99 -Wall -Wextra -Wpedantic` under gcc and clang.

## Your first application

[`examples/hello.c`](../examples/hello.c) is a complete program: a window
with a text field, a pop-up button, a switch, a clock updated by a timer, a
context menu, two buttons, an alert and a value remembered between runs. The
part that matters:

```c
#include <WINGs/WINGs.h>

static void closeWindow(WMWidget *w, void *data)
{
	WMBreakMainLoop(data);          /* data: the screen */
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content, *row;
	WMLabel *label;
	WMTextField *name;
	WMButton *ok;

	WMInitializeApplication("Hello", &argc, argv);   /* name of its settings */
	WMSetApplicationID("hello");                     /* app_id: hello.desktop */
	scr = WMOpenScreen(NULL);                        /* $WAYLAND_DISPLAY */
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "hello");
	WMSetWindowTitle(win, "Hello");
	WMSetWindowCloseAction(win, closeWindow, scr);

	content = WMCreateWindowBox(win);        /* a column filling the window */
	row = WMCreateRowBox(content);           /* a row in it */
	label = WMCreateLabel(row);
	WMSetLabelText(label, "Name:");
	WMAddBoxWidget(row, label, False, False);        /* its own size */
	name = WMCreateTextField(row);
	WMAddBoxWidget(row, name, True, True);           /* the room left */
	WMAddBoxWidget(content, row, False, True);       /* across the window */

	WMAddBoxSpace(content, 0, True);         /* a spring: what follows goes down */
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);             /* a spring: what follows goes right */
	ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(ok, "Close");
	WMSetButtonAction(ok, closeWindow, scr);
	WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);

	WMRealizeWidget(win);                    /* measured: as large as it needs */
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMScreenMainLoop(scr);                   /* until WMBreakMainLoop */
	return 0;
}
```

What happens, in order:

1. `WMInitializeApplication` names the program. The name is the domain of
   its settings (`~/.config/waymaker/Hello`) and of its messages.
2. `WMOpenScreen(NULL)` connects to the Wayland display. It returns `NULL`
   when there is none; the program should say so and stop.
3. Widgets are created **with their parent**: the first argument of every
   `WMCreate…` is the widget they go in.
4. Boxes place them. No coordinates and no sizes are given: each widget asks
   for what its text, font and image need.
5. `WMRealizeWidget` measures the tree and creates the surface; the window
   becomes exactly as large as its content needs (or larger when resized).
6. `WMMapSubwidgets` / `WMMapWidget` show the widgets and the window.
7. `WMScreenMainLoop` dispatches events, timers and repaints until
   `WMBreakMainLoop` is called.

## Building an application

From the source tree (the way the programs of Waymaker do it):

```sh
cc -std=c99 -D_XOPEN_SOURCE=700 -I libwings/include -o hello hello.c \
   libwings/libwings.a -lm
```

After `make install`:

```sh
cc -std=c99 -o hello hello.c $(pkg-config --cflags --libs libwings)
```

`make install` copies the headers of the toolkit proper (`wraster.h`,
`WUtil.h`, `WINGs.h`, `WBackend.h`, `WDesktop.h`, `WEffects.h`, `WDock.h`,
`WVirtualKeyboard.h`, `WAccessibility.h`, `WAccounts.h`, `WCanvas.h`,
`WDockApp.h`, `WCmdRun.h`). The modules for the system's settings (sound,
network, Bluetooth, capture...) are used from the source tree, with
`-I libwings/include`, as the programs of Waymaker do.

A Makefile in the style of the Waymaker applications:

```make
.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

CC = cc
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wpedantic
LIBS = -lm
WINGS = ../../libwings
CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)
OBJS = main.o catalog.o
PO_FILES = po/pt_BR.po po/de.po

myapp: $(OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS)/libwings.a $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c MyAppCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/myapp.pot *.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a
FORCE:

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<
```

The catalog part is explained in [chapter 8](08-utilities.md#translations).

## Running without a display

Every program can draw into memory with the headless backend. This is how the
tests, the gallery of widgets and the examples of this guide check what they
draw:

```c
#include <WINGs/WBackend.h>

WMScreen *scr = WMCreateScreen(WMCreateHeadlessBackend(800, 600));
/* ... build the window, realize and map it ... */
WMFlushScreen(scr);                                  /* paint what is dirty */
RImage *img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
RSaveImage(img, "window.png", "PNG");
RReleaseImage(img);
```

```sh
./hello -snapshot hello.png
```

Set `WINGS_FONTS=builtin` for pictures that must not depend on the fonts
installed on the machine.

## The desktop file

A program that shows in the applications menu and in the Dock needs a
`.desktop` file whose name is the program's app_id (`WMSetApplicationID`):

```ini
[Desktop Entry]
Type=Application
Name=Hello
Name[pt_BR]=Olá
Comment=Says hello
Exec=hello
Icon=hello
Categories=Utility;
StartupWMClass=hello
```

Install it in `$(PREFIX)/share/applications/hello.desktop` and the icon in
`$(PREFIX)/share/icons/hicolor/scalable/apps/hello.svg`.

## Where to go next

- [Chapter 2](02-core-concepts.md) explains the screen, the main loop, the
  life of a widget and who frees what.
- [Chapter 3](03-windows-and-layout.md) is the one to read before building a
  window.
- [Chapter 4](04-widgets.md) lists every widget.
