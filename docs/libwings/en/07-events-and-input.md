# 7. Events, input and accessibility

## The event

```c
typedef struct WMEvent {
	int type;                /* KeyPress, ButtonPress, MotionNotify... */
	WMView *window;          /* top level view that received it */
	WMView *view;            /* view it is delivered to */
	unsigned long time;      /* milliseconds */
	int x, y;                /* pointer, relative to view */
	int x_root, y_root;      /* pointer, screen coordinates */
	unsigned int state;      /* modifiers and buttons before the event */
	unsigned int button;     /* ButtonPress, ButtonRelease */
	unsigned int keysym;     /* KeyPress, KeyRelease */
	char text[8];            /* KeyPress: the UTF-8 the key types */
	int width, height;       /* ConfigureNotify */
	int detail;              /* crossing/focus detail, ClientMessage kind */
	int touchId;             /* TouchBegin...: the finger */
} WMEvent;
```

| Type | Mask | When |
|---|---|---|
| `KeyPress`, `KeyRelease` | `KeyPressMask`, `KeyReleaseMask` | a key (to the focused view) |
| `ButtonPress`, `ButtonRelease` | `ButtonPressMask`, `ButtonReleaseMask` | a button; `Button4`/`Button5` the wheel up/down, `Button6`/`Button7` left/right, `Button8`/`Button9` back/forward |
| `MotionNotify` | `PointerMotionMask`, `ButtonMotionMask` | the pointer moved (with a button held: `ButtonMotionMask`) |
| `EnterNotify`, `LeaveNotify` | `EnterWindowMask`, `LeaveWindowMask` | the pointer came in, went out |
| `FocusIn`, `FocusOut` | `FocusChangeMask` | the keyboard focus |
| `Expose` | `ExposureMask` | a repaint (paint procedures are simpler) |
| `ConfigureNotify` | `StructureNotifyMask` | a window's new size (`detail == WMConfigureExact`: imposed by the compositor) |
| `MapNotify`, `UnmapNotify`, `DestroyNotify` | `StructureNotifyMask` | shown, hidden, destroyed |
| `ClientMessage` | `ClientMessageMask` | `detail == WMWindowCloseRequest`: the person closes the window |
| `TouchBegin`, `TouchUpdate`, `TouchEnd`, `TouchCancel` | `TouchMask` | fingers on a touchscreen |

Modifiers in `state`: `ShiftMask`, `LockMask`, `ControlMask`, `Mod1Mask`
(Alt), `Mod2Mask` (Num Lock), `Mod4Mask` (Super), and
`Button1Mask`...`Button5Mask` for the buttons held.

## Handling events

```c
static void pressed(WMEvent *event, void *data)
{
	if (event->button == Button3)
		showMenu(data, event->x_root, event->y_root);
	else if (event->button == Button1 && WMIsDoubleClick(event))
		open(data);
}

WMCreateEventHandler(WMWidgetView(widget), ButtonPressMask, pressed, app);
WMDeleteEventHandler(WMWidgetView(widget), ButtonPressMask, pressed, app);
```

- Pointer events go to the **deepest view under the pointer that asked for
  them**. While a button is held, the view that got the press keeps getting
  the motion and the release (an implicit grab).
- `WMIsDoubleClick(event)` tells a second click within the delay
  (`WMSetDoubleClickDelay`).
- `WMHookEventHandler(hook)` sees every event before dispatch (return non
  zero to consume it); it returns the previous hook, to chain.
- `WMHandleEvent(event)` delivers an event made by the program (tests,
  synthetic input).

## The keyboard

### Keys

`event->keysym` holds the key's symbol (the values xkbcommon gives) and
`event->text` the UTF-8 it types, with the layout, dead keys and compose
already applied. libwings defines the keys it uses as `WK_*`:
`WK_Return`, `WK_KP_Enter`, `WK_Escape`, `WK_Tab`, `WK_ISO_Left_Tab`,
`WK_BackSpace`, `WK_Delete`, `WK_Home`, `WK_End`, `WK_Left`, `WK_Right`,
`WK_Up`, `WK_Down`, `WK_Page_Up`, `WK_Page_Down`, `WK_Insert`, `WK_Menu`,
`WK_F1`...`WK_F12`, `WK_space`, the modifiers and the keypad keys.
Letters are their own code (`'a'`).

```c
unsigned plus = WMKeysymForName("plus");   /* by name; 0 if unknown */
const char *name = WMNameForKeysym(event->keysym);
```

### Focus and the responder chain

A key goes to the **focused view** of the window. If that view does not use
it, it goes up the responder chain (each view's next responder, by default
its parent) to the window, which handles the **key equivalents** of its
buttons:

```c
WMSetButtonKeyEquivalent(cancel, WK_Escape, 0);
WMSetButtonImageDefault(ok);                     /* Return */
WMSetButtonKeyEquivalent(save, 's', ControlMask);
```

| Function | Purpose |
|---|---|
| `WMSetFocusToWidget(w)`, `WMSetFocusToView(v)` | give the focus |
| `WMGetFocusedView(window)` | who has it |
| `WMSetViewAcceptsFocus(view, True)` | a view of one's own takes the focus (and Tab reaches it) |
| `WMSetViewHandlesTab(view, True)` | Tab goes to the view instead of moving the focus |
| `WMSetViewNextResponder`, `WMRelayToNextResponder` | the chain, for views of one's own |
| `WMSetTextFieldNextTextField`, `WMSetTextFieldPrevTextField` | Tab order between fields |

Tab and Shift+Tab move the focus between the widgets of the window that take
it.

### Global zoom keys

Ctrl +, Ctrl − and Ctrl 0 zoom the window ([chapter 3](03-windows-and-layout.md#zoom));
a view that needs those keys takes them with `WMSetViewHandlesZoomKeys`.

## Touchscreens

A tap is delivered as a click and a drag of one finger as the pointer, so
every widget works with fingers. Views that want the fingers themselves
select `TouchMask` and get `TouchBegin`, `TouchUpdate`, `TouchEnd`,
`TouchCancel`, each with its `touchId`. Two fingers scroll the view under
them; `WMTouchscreenNaturalScrolling()` tells the direction the person chose
and `WMScrollViewAt(top, x, y, dx, dy)` scrolls the view at a point.

## The pointer's shape

```c
WMSetWidgetCursor(link, WCPointer);   /* WCDefault, WCText, WCPointer, WCMove, WCResizeH,
                                         WCResizeV, WCWait, WCCrosshair, WCNotAllowed */
```

## Clipboard and primary selection

The simple case, text:

```c
WMSetSelectionText(WMWidgetView(win), WMSelectionClipboard, "copied text");

static void pasted(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	if (data)
		insert(cdata, WMDataBytes(data), WMGetDataLength(data));
}
WMRequestSelection(WMWidgetView(win), WMSelectionClipboard, "text/plain;charset=utf-8", pasted, app);
```

`WMSelectionPrimary` is the selection pasted with the middle button. Text
fields, text and selectable labels do all this by themselves.

Offering other types (files as `text/uri-list`, an image):

```c
static WMData *convert(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	if (strcmp(mime, "text/uri-list") == 0)
		return WMCreateDataWithBytes(uris, (unsigned)strlen(uris));
	return NULL;
}
static WMSelectionProcs procs = { convert, lost, NULL };
static const char *const types[] = { "text/uri-list", NULL };

WMCreateSelectionHandlerWithTypes(view, WMSelectionClipboard, &procs, app, types);
```

`WMDeleteSelectionHandler` gives it up; `selectionLost` tells when another
program took it; `WMGetSelectionOwnerView` says which view of the program
owns it.

## Drag and drop

A **source** describes what it offers:

```c
static WMArray *dropTypes(WMView *self)
{
	WMArray *a = WMCreateArray(1);
	WMAddToArray(a, "text/uri-list");
	return a;
}
static WMData *fetch(WMView *self, char *type) { return WMCreateDataWithBytes(uris, n); }
static WMDragSourceProcs source = { dropTypes, NULL, NULL, NULL, NULL, NULL, fetch };

WMSetViewDraggable(view, &source, dragImage);
```

A **destination** registers the types it takes and receives them:

```c
static void perform(WMView *self, WMArray *dropData, WMArray *operations, WMPoint *where)
{
	WMData *d = WMGetFromArray(dropData, 0);   /* the data of the first type asked */
	/* ... */
}
static WMDragDestinationProcs dest = { NULL, NULL, NULL, NULL, perform, NULL };
WMArray *types = WMCreateArray(1);

WMAddToArray(types, "text/uri-list");
WMRegisterViewForDraggedTypes(view, types);
WMSetViewDragDestinationProcs(view, &dest);
```

Left `NULL`, `requiredDataTypes` takes every type offered and
`allowedOperation` the one the source wants. Operations are `WDOperationCopy`, `WDOperationMove`, `WDOperationLink`,
`WDOperationAsk` (a menu at the drop); `allowedOperation` chooses by the
types and `WMGetDragLocationInView` tells where the drag is. Also:
`WMDragImageFromView`, `WMIsDraggingFromView`, `WMSetViewDragImage`,
`WMReleaseViewDragImage`, `WMUnsetViewDraggable`,
`WMUnregisterViewDraggedTypes`, `WMCreateDragOperationArray`,
`WMCreateDragOperationItem`.

## Accessibility — `WAccessibility.h`

Every program gets these by including the header; the login screen and WPrefs
offer them to the person.

| Feature | Functions |
|---|---|
| High contrast: widgets in black and white, same shapes | `WMSetHighContrast`, `WMGetHighContrast` |
| Visual bell: `WMBell` flashes the windows | `WMSetVisualBell`, `WMGetVisualBell`, `WMFlashScreen` |
| Sticky keys: modifiers held for the next key | `WMSetStickyKeys`, `WMGetStickyKeys`, `WMGetStickyModifiers`, `WMGetStickyLockedModifiers` |
| Slow keys: a key counts when held for a while | `WMSetSlowKeys(ms)`, `WMGetSlowKeys` (`WMDefaultSlowKeysDelay`) |
| Bounce keys: a key repeated too soon is ignored | `WMSetBounceKeys(ms)`, `WMGetBounceKeys` (`WMDefaultBounceKeysDelay`) |
| Screen reader: the focused widget said aloud | `WMSetScreenReader`, `WMGetScreenReader`, `WMDescribeWidget` |
| Speech | `WMSpeechAvailable`, `WMSpeak(text, interrupt)`, `WMStopSpeaking` |
| Key filter for a loop of one's own | `WMFilterAccessKeyEvent` |

What the program does for them:

- Give a name to widgets without text (an image button, a field next to an
  icon): `WMSetWidgetAccessibleName(button, _("Search"))`.
- Say what matters with `WMSpeak` when the screen reader is on (an error,
  a result): `if (WMGetScreenReader(scr)) WMSpeak(text, False);`.
- Use the theme's colors, never colors of one's own for text on the theme's
  background, so high contrast works.
- Make every action reachable from the keyboard (focus, Return, Escape, key
  equivalents).
