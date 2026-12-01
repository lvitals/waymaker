# 11. Backends, testing and conventions

## Backends

A `WMBackend` shows the surfaces libwings draws and feeds input back through
`WMHandleEvent`. A program picks one when it makes its screen:

| Backend | Made with | Use |
|---|---|---|
| Wayland client | `WMOpenScreen(NULL)` or `WMCreateScreen(WMCreateWaylandBackend(display))` | the normal case |
| Headless | `WMCreateScreen(WMCreateHeadlessBackend(width, height))` | tests, pictures, tools without a display |

The Wayland backend speaks the protocol itself (no libwayland): `wl_shm`,
`xdg-shell`, server side decorations when the compositor offers them (its
own Window Maker title bar otherwise), fractional scale with viewporter,
cursor shapes, text input (on-screen keyboards), activation tokens,
keyboard-shortcuts-inhibit, xdg-foreign, the Waymaker dockapp tiles, and a
keyboard with the system's layouts, dead keys and compose.

Writing a backend (rare: the compositor embeds libwings this way) means
filling `WMBackendOps` (`createSurface`, `present`, `dispatch`,
`setSelection`...) and calling `WMScreenSizeChanged`,
`W_DeliverSelectionData`, `W_ConvertSelection`, `W_LoseSelection`,
`W_SetSurfaceScale` when the display says so. `W_ViewSurface(view)` gives
the `WMSurface` of a top level view.

### Window decorations

The title and resize bars of Window Maker, as both the compositor and the
Wayland backend draw them: `WMDecorationTitleHeight`,
`WMDecorationResizeBarHeight`, `WMDecorationSideWidth`,
`WMPaintDecorationTitle`, `WMPaintDecorationResizeBar`,
`WMDecorationTitleArea` (which button is under a point),
`WMDecorationResizeBarArea`, `WMPaintDecorationTitlePreview` and
`WMDecorationButtonAtPreview` (an editor's preview),
`WMDecorationButtonMetrics`, `WMDecorationTitleTruncated`,
`WMSetDecorationFont`, `WMReloadDecorationStyle`. Buttons left out
(`WMDecoration.hidden`) take no room: the others move to the corners.

## Testing without a display

The headless backend keeps everything in memory, so widgets can be driven
and their pixels checked in a unit test:

| Function | Purpose |
|---|---|
| `WMHeadlessQueueEvent(backend, &event)` | input for the next `WMProcessEvents` (`window == NULL`: the focused window) |
| `WMHeadlessSurfaceCount`, `WMHeadlessGetSurface`, `WMHeadlessSurfaceAt` | the surfaces, bottom first |
| `WMHeadlessPixel(surface, x, y)` | a pixel (premultiplied `0xAARRGGBB`) |
| `WMHeadlessSnapshotScreen`, `WMHeadlessSnapshotSurface` | an `RImage` of the screen or a window |
| `WMHeadlessSetScale`, `WMHeadlessSetOutputs` | HiDPI, several monitors |
| `WMHeadlessSetExternalSelection`, `WMHeadlessFetchSelection` | the clipboard of "other programs" |
| `WMHeadlessPresentCount`, `WMHeadlessBellCount`, `WMHeadlessCursor` | what was shown, rung, the pointer shape |

`libwings/tests/test.h` and `libwings/tests/testui.h` hold the helpers the
tests of libwings and of the applications use (from the source tree):

```c
#include "test.h"
#include "testui.h"

static void testGreeting(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMTextField *f = WMCreateTextField(win);

	WMResizeWidget(f, 200, 24);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(f);
	tType(win, "olá");                         /* one key event per character */
	{
		char *text = WMGetTextFieldText(f);
		CHECK_STR(text, "olá");
		wfree(text);
	}
	tClick(f, 5, 5);                           /* a click at (5, 5) of the widget */
	CHECK(tPixel(f, 1, 1) != WHITE);           /* a pixel, as 0xRRGGBB */
	WMDestroyWidget(win);
}

int main(void)
{
	tOpenScreen();                             /* headless, fonts and settings of the test */
	RUN(testGreeting);
	return testsDone();
}
```

| Helper | Does |
|---|---|
| `tOpenScreen`, `tCloseScreen`, `tScreen` | a headless screen without the user's settings and fonts |
| `tClick`, `tPress`, `tRelease`, `tMotion`, `tDrag`, `tSend` | pointer events at widget coordinates |
| `tKey(window, keysym, text, state)`, `tType(window, text)` | keys |
| `tPixel`, `tCountNot`, `tSnapshot(scr, file)` | pixels, pictures |
| `CHECK`, `CHECK_INT`, `CHECK_STR`, `RUN`, `testsDone` | assertions and the summary line |

Environment for reproducible results:

| Variable | Effect |
|---|---|
| `WINGS_FONTS=builtin` | every generic font name on the built-in faces |
| `WINGS_TEST_FONTS=1` | the tests use the installed fonts too |
| `WINGS_TEST_CONFIG=dir` | a settings folder of the test's own |

Run the tests under the sanitizers while developing:

```sh
make clean check CFLAGS="-std=c99 -g -O1 -fsanitize=address,undefined" \
                 LDFLAGS="-fsanitize=address,undefined"
```

## Conventions for Waymaker applications

### Code

- ISO C99 and POSIX.1-2008; `-std=c99 -Wall -Wextra -Wpedantic` without
  warnings. No library beyond libwings and the C library (an exception must
  be agreed on, as libsodium for the password vault).
- Code, comments and identifiers in English; texts for people in English,
  marked `_()` / `N_()`, translated through `po/*.po`.
- A comment says what a function gives or does, in a sentence; the header
  is the contract.
- Free what you own (*new* results, references from `WMCreate…` and the
  color/font getters); release your reference after giving an object to a
  widget or a container.
- Never block the main loop: long work in timers, input handlers or child
  processes (`cmdjob_start`).
- System programs are run without a shell (`cmd_run`, `WMLaunchCommand`);
  texts from people are arguments, never parts of a command line.

### Windows

- Built from boxes, no coordinates (chapter 3). Sizes in letters where text
  decides.
- Named metrics (`WMDefaultSpacing`, `WMMinButtonWidth`...) instead of
  numbers of one's own.
- The default button with `WMSetButtonImageDefault`, Cancel with Escape.
- `WMSetWindowFixedSize` only for popups looked at briefly; working windows
  stay resizable and maximizable.
- Show only what the computer has: a page of Wi-Fi settings only with a Wi-Fi
  adapter, Bluetooth only with an adapter (`netpanel_has`, `WMHasBluetooth`,
  `WMDockAppCheck`), named after the hardware ("Ethernet"), never a list of
  every possibility as a fallback.
- Colors of the theme; icons of the icon theme by their freedesktop names;
  symbolic icons with `WMCreateSymbolicIconPixmap` so they follow light and
  dark themes.
- Follow the session: observe `WMLanguageDidChangeNotification`,
  `WMSystemFontsDidChangeNotification` and `WMPaletteDidChangeNotification`
  in windows that live long.
- Accessible: every action reachable from the keyboard, names for widgets
  without text (`WMSetWidgetAccessibleName`).
- Checked at zoom 200%, with a long translation and with a dark theme:
  nothing cut, nothing unreadable.

### Shipping

- A `.desktop` file named after the app_id (`WMSetApplicationID`), an icon
  in `share/icons/hicolor/scalable/apps/`.
- `make check` that at least runs the program (`--help`), better unit tests
  with the headless backend.
- A manual page in `data/<program>.1`.
