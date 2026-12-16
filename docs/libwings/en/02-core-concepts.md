# 2. Core concepts

## The application and the screen

```c
void WMInitializeApplication(const char *applicationName, int *argc, char **argv);
void WMSetApplicationID(const char *id);        /* WUtil.h: the Wayland app_id */
WMScreen *WMOpenScreen(const char *display);    /* NULL: $WAYLAND_DISPLAY */
WMScreen *WMCreateScreen(WMBackend *backend);   /* any backend (headless...) */
void WMReleaseApplication(void);
```

- **The application name** (`WMInitializeApplication`) is the domain of the
  program's settings: `WMGetStandardUserDefaults()` reads and writes
  `$XDG_CONFIG_HOME/waymaker/<name>`. Call it first, before anything else of
  libwings.
- **The application ID** (`WMSetApplicationID`) is what the compositor knows
  the windows by. It must be the name of the program's `.desktop` file
  without `.desktop`, so that the Dock and the window list find its icon and
  name. It defaults to the application name.
- **The screen** (`WMScreen`) is the connection to the display: every window,
  font, color and pixmap belongs to one. A program has one screen.

Other screen functions:

| Function | Purpose |
|---|---|
| `WMScreenWidth`, `WMScreenHeight` | size of the whole screen (all monitors), logical pixels |
| `WMScreenOutputCount` | the monitors a fullscreen window can go to |
| `WMGetScreenAreaAt(scr, x, y)` | the box of the monitor at a point |
| `WMScreenBackend` | the backend the screen was made on |
| `WMSetApplicationIconImage`, `WMSetApplicationIconPixmap`, `WMGetApplicationIconImage`, `WMGetApplicationIconPixmap` | the program's icon (alerts, miniwindows); posts `WMApplicationIconDidChangeNotification` |
| `WMCreateApplicationIconBlendedPixmap` | the icon blended on a color |
| `WMBell` | the bell (a flash with the visual bell on) |
| `WMSetResourcePath`, `WMPathForResourceOfType` | where the program's own files are looked for |
| `WMDestroyScreen` | closes the screen |

## The main loop

libwings is single threaded and event driven. Everything — input, timers,
file descriptors, repaints — happens in one loop:

```c
void WMScreenMainLoop(WMScreen *scr);     /* runs until WMBreakMainLoop */
void WMBreakMainLoop(WMScreen *scr);
Bool WMProcessEvents(WMScreen *scr, int timeout_ms);  /* one iteration */
Bool WMScreenPending(WMScreen *scr);
void WMFlushScreen(WMScreen *scr);        /* repaint and present what is dirty now */
```

One iteration dispatches the events of the backend, runs the timers that are
due, the idle handlers when nothing else is pending, the handlers of ready
file descriptors, and repaints the views marked dirty. Repaints are
**collected**: calling `WMRedisplayWidget` ten times paints once.

A program with its own loop (rare) calls `WMProcessEvents(scr, timeout)`
repeatedly; `timeout_ms < 0` waits until something happens, `0` only polls.

**Never block the loop.** A `sleep`, a `waitpid` without `WNOHANG` or a
synchronous network request freezes every window of the program. Long work
goes to a timer slice, an input handler on a pipe, or a child process
(`WCmdJob.h`, [chapter 9](09-desktop-and-system.md)).

### Modal loops

```c
void WMRunModalLoop(WMScreen *scr, WMView *view);   /* until WMBreakModalLoop */
void WMBreakModalLoop(WMScreen *scr);
```

A modal loop is a nested loop that delivers input only to one window (a
dialog) while the others keep repainting. `WMRunAlertPanel` and the file
panels use one. Code after `WMRunModalLoop` runs once the dialog was
answered:

```c
while (!answered)
	WMRunModalLoop(scr, WMWidgetView(dialog));
```

Prefer the non-modal variants when the program must keep working while the
question is open (`WMShowAlertPanel`, `WMShowInputPanel`).

## Timers, idle work and file descriptors

From `WUtil.h`:

```c
WMHandlerID WMAddTimerHandler(int milliseconds, WMCallback *callback, void *cdata);  /* once */
WMHandlerID WMAddPersistentTimerHandler(int milliseconds, WMCallback *callback, void *cdata);
void WMDeleteTimerHandler(WMHandlerID handlerID);
void WMDeleteTimerWithClientData(void *cdata);
WMHandlerID WMAddIdleHandler(WMCallback *callback, void *cdata);   /* once, when idle */
void WMDeleteIdleHandler(WMHandlerID handlerID);
WMHandlerID WMAddInputHandler(int fd, int condition, WMInputProc *proc, void *clientData);
void WMDeleteInputHandler(WMHandlerID handlerID);
```

- A one-shot timer is gone after it ran: do not delete it then. Keep its ID
  only to cancel it before it fires.
- An idle handler runs once, when no event is waiting: the place for work
  cut in slices (process a part, add the idle handler again).
- An input handler is called when `fd` is readable (`WIReadMask`), writable
  (`WIWriteMask`) or in error (`WIExceptMask`). Read until `EAGAIN` or end
  of file, then delete the handler and close the descriptor.

```c
static void readable(int fd, int mask, void *data)
{
	char buf[4096];
	ssize_t n = read(fd, buf, sizeof(buf));

	if (n <= 0) {                          /* end of file or error */
		WMDeleteInputHandler(*(WMHandlerID *)data);
		close(fd);
		return;
	}
	/* use buf[0..n) */
}
```

## Widgets and views

Every widget is drawn by a **view** (`WMView`), a rectangle in its parent.
Only top level views (windows, menus, balloons, drag icons) have a surface on
the display; the views inside are painted into it. `WMWidgetView(widget)`
gives a widget's view; `WMWidgetOfView(view)` the other way.

Widgets are typed (`WMButton *`, `WMList *`...) and every widget can be
passed where a `WMWidget *` is expected (`WMWidget` is `void`).

### The life of a widget

1. **Created** with its parent: `WMCreateButton(parent, WBTMomentaryPush)`.
   The parent is a window, a box, a frame, a tab page or any widget.
2. **Placed**: added to a box (`WMAddBoxWidget`), or moved and resized by
   hand (`WMMoveWidget`, `WMResizeWidget`) in a parent that is not a box.
3. **Realized**: `WMRealizeWidget(window)` realizes the window and every
   widget in it; the sizes are measured and the surface is created. Widgets
   created after the window was realized are realized when shown.
4. **Mapped** (shown): `WMMapWidget(w)`, or `WMMapSubwidgets(parent)` for all
   the children of a parent. A widget is visible when it and all its parents
   are mapped. `WMUnmapWidget` hides it; a hidden widget takes no room in a
   box.
5. **Destroyed**: `WMDestroyWidget(w)` destroys the widget **and every widget
   inside it**. Destroying a window destroys its whole tree.

```c
WMRealizeWidget(win);
WMMapSubwidgets(win);     /* the window's direct children */
WMMapWidget(win);         /* the window itself: now it shows */
```

> `WMAddBoxWidget` maps the widget it adds (and moves it into the box when it
> was created in another parent), so a window made of boxes needs only
> `WMMapSubwidgets(win)` for the box of `WMCreateWindowBox` and
> `WMMapWidget(win)`. A widget placed by hand in a frame, a tab page or a
> view must be mapped by the program. When something does not show, check
> that it and every parent are mapped.

### Generic widget functions

| Function | Purpose |
|---|---|
| `WMWidgetScreen`, `WMWidgetView`, `WMWidgetOfView` | navigation |
| `WMMapWidget`, `WMUnmapWidget`, `WMWidgetIsMapped`, `WMMapSubwidgets`, `WMUnmapSubwidgets` | showing |
| `WMRealizeWidget` | measuring and creating the surface |
| `WMMoveWidget`, `WMResizeWidget`, `WMWidgetWidth`, `WMWidgetHeight` | geometry by hand |
| `WMRaiseWidget`, `WMLowerWidget` | stacking among siblings |
| `WMReparentWidget(w, newParent, x, y)` | moving to another parent |
| `WMDestroyWidget` | destroying with the children |
| `WMSetWidgetBackgroundColor`, `WMGetWidgetBackgroundColor`, `WMSetWidgetBackgroundPixmap`, `WMGetWidgetBackgroundPixmap` | background of one's own |
| `WMRedisplayWidget` | asks a repaint |
| `WMSetWidgetCursor(w, WCText)` | pointer shape over it |
| `WMWidgetIsFocusable` | whether it takes the keyboard |
| `WMHangData`, `WMGetHangedData` | one pointer of the program's own kept on the widget |

`WMHangData` is the way to reach the program's state from a callback that
only receives the widget:

```c
WMHangData(list, app);
...
App *app = WMGetHangedData(list);
```

## Memory and ownership

libwings has fixed rules of ownership, and the header says which applies to each
function:

- **"new string" / "new array"**: the caller owns the result and frees it
  (`wfree` for strings; `WMFreeArray` for arrays). Example:
  `WMGetTextFieldText`, `WMGetBrowserPath`, `wstrprintf`, `wstrdup`.
- **Plain getters of text** return the widget's own string, valid until it
  changes; do not free it: `WMGetLabelText`, `WMGetButtonText`,
  `WMGetWindowTitle`, `WMGetPopUpButtonItem`.
- **Reference counted objects** — colors, fonts, pixmaps, images, property
  lists, data, notifications — have `Retain`/`Release` pairs. Every
  `WMCreate…` and every getter of the screen's colors and fonts
  (`WMTextColor`, `WMSystemFontOfSize`, `WMGetSystemPixmap`...) returns a
  reference **the caller must release**. A widget that is given one retains
  it for itself:

```c
WMColor *dim = WMSecondaryTextColor(scr);   /* +1 for us */
WMSetLabelTextColor(label, dim);            /* the label takes its own +1 */
WMReleaseColor(dim);                        /* ours given back */
```

- **Widgets** are freed by `WMDestroyWidget` (with their children). Panels
  have their own destroy functions (`WMDestroyAlertPanel`,
  `WMFreeFilePanel`...).
- Memory comes from `wmalloc` (zero filled; it aborts on failure, so no
  check is needed), `wrealloc`, `wfree`.

## Callbacks: actions, delegates and notifications

libwings tells the program what happened in three ways.

**Actions** — one function for the main thing a widget does:

```c
typedef void WMAction(WMWidget *self, void *clientData);
WMSetButtonAction(button, clicked, app);
WMSetListAction(list, chosen, app);
WMSetListDoubleAction(list, opened, app);
```

**Delegates** — a structure of optional functions for widgets with several
moments (text fields, text, browsers, tab views):

```c
static WMTextFieldDelegate fieldDelegate = {
	NULL,            /* data */
	NULL,            /* didBeginEditing */
	fieldChanged,    /* didChange */
	fieldEnded,      /* didEndEditing */
	NULL, NULL       /* shouldBeginEditing, shouldEndEditing */
};
WMSetTextFieldDelegate(field, &fieldDelegate);
```

**Notifications** — named messages anyone can observe (`WUtil.h`):

```c
static void sizeChanged(void *observer, WMNotification *n)
{
	WMView *view = WMGetNotificationObject(n);
	/* ... */
}

WMSetViewNotifySizeChanges(view, True);
WMAddNotificationObserver(sizeChanged, app, WMViewSizeDidChangeNotification, view);
...
WMRemoveNotificationObserver(app);        /* before app is freed */
```

`name == NULL` observes every name, `object == NULL` every sender. Programs
post their own with `WMPostNotificationName(name, object, clientData)`, or
queue them (`WMEnqueueNotification` with `WMPostWhenIdle`, `WMPostASAP`,
`WMPostNow`; `WMEnqueueCoalesceNotification` merges repeated ones).

Notifications libwings posts:

| Name | Object | When |
|---|---|---|
| `WMViewSizeDidChangeNotification` | the view | a view changed size (after `WMSetViewNotifySizeChanges`) |
| `WMViewRealizedNotification` | the view | a view was realized |
| `WMViewFocusDidChangeNotification` | the view | the focus moved |
| `WMWindowZoomDidChangeNotification` | the window | the zoom changed |
| `WMTextDidChangeNotification`, `WMTextDidBeginEditingNotification`, `WMTextDidEndEditingNotification` | the text field or text | editing (end: client data is a `WM…TextMovement`) |
| `WMListDidScrollNotification`, `WMListSelectionDidChangeNotification` | the list | scrolling, selection |
| `WMScrollerDidScrollNotification` | the scroller | scrolling |
| `WMScrollViewDidScrollNotification` | the scroll view | its content moved: scrolled, or clamped after a resize |
| `WMSplitViewWillResizeSubviewsNotification`, `WMSplitViewDidResizeSubviewsNotification` | the split view | the divider moved |
| `WMColorPanelColorChangedNotification`, `WMColorPanelDidCloseNotification` | the color panel | color chosen, panel closed |
| `WMFontPanelFontChangedNotification` | the font panel | font chosen |
| `WMLanguageDidChangeNotification` | the screen | the session's language changed |
| `WMSystemFontsDidChangeNotification` | the screen | the system fonts changed |
| `WMPaletteDidChangeNotification` | the screen | the theme colors changed |
| `WMApplicationIconDidChangeNotification` | the screen | the program's icon changed |
| `WMUserDefaultsDidChangeNotification` | the defaults | a settings file changed |

The last four matter for every application: see [chapter 8](08-utilities.md)
and [chapter 6](06-drawing.md#theme-changes).

## Events in one paragraph

Input arrives as `WMEvent` (keys, buttons, motion, crossing, focus, touch,
close requests). Pointer events go to the deepest view under the pointer that
asked for them; keys go to the view with the focus, then up the **responder
chain** to the window. Widgets handle their own events; a program adds
handlers with `WMCreateEventHandler(view, mask, proc, data)`. All of it is in
[chapter 7](07-events-and-input.md).

## Errors and messages

```c
wmessage("loaded %d files", n);    /* information */
wwarning("no icon for %s", name);  /* something odd */
werror("cannot read %s", path);    /* an error */
wsyserror("open %s", path);        /* with strerror(errno) */
wfatal("out of memory");           /* then the program ends */
```

They print to standard error with the program's name; `wsetmessagehook`
sends them elsewhere (a log, a test).
