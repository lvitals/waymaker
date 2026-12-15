# 06 — The soft look (InterfaceStyle)

Waymaker draws in the NeXTSTEP look: square reliefs, a light and a dark
edge. The soft look is a second look for every program at once: rounded
corners on windows, buttons, fields, menus, panels and cards, thin borders,
a ring of the accent color around the keyboard's focus. Radii, margins and
proportions follow one geometry.

The NeXTSTEP look does not change: without the setting, or with
`InterfaceStyle = nextstep`, every pixel is the one drawn before.

## 1. Settings (WMGLOBAL)

| Key | Values | Default |
|---|---|---|
| `InterfaceStyle` | `nextstep`, `macos` | `nextstep` |
| `InterfaceCornerScale` | `0.5` to `1.5` | `1` |
| `ScrollerStyle` | `nextstep`, `macos`; unset: as `InterfaceStyle` | unset |
| `TitleBarStyle` | `nextstep`, `macos`; unset: as `InterfaceStyle` | unset |

WPrefs › Appearance › Interface chooses the style of everything: it writes
`InterfaceStyle`, `TitleBarStyle` and `ScrollerStyle` together and applies
them at once; the title bars and scroll bars can be changed after, in
Window Handling.

Running programs follow a change: the windows are drawn again and
`WMInterfaceStyleDidChangeNotification` tells the program, for what it
draws itself. A program may keep a look of its own with
`WMSetInterfaceStyle`.

## 2. Geometry

All radii come from one table, multiplied by `InterfaceCornerScale`
(`WMInterfaceCornerRadius`):

| Corner | Radius | Used by |
|---|---|---|
| `WICSmall` | 4 | checks, a chosen row, a tab |
| `WICControl` | 6 | buttons, fields, pop up buttons |
| `WICCard` | 8 | boxes, lists, text views, tab views |
| `WICMenu` | 8 | menus, balloons |
| `WICWindow` | 10 | windows, panels |

Rules:

- **Concentric:** a shape inside another has the outer radius minus the
  distance between their edges, never less than 2.
- **Same rectangles:** the soft look draws in the rectangles of the
  NeXTSTEP look. Sizes and layouts of the programs do not change.
- **Colors from the palette:** borders mix the face with the text, the
  ring and the chosen state use `accent`. There are no fixed colors.
- **Corners:** views paint into their top level's surface, so the corners
  outside a rounded shape take the color behind the widget.

## 3. Design

- `look.c` reads the settings and holds the geometry.
- `painter.c` has the rounded primitives: filled, outlined, a ring, the
  corners outside a shape.
- `W_PaintBezel` takes the place of the reliefs in the widgets. In the
  NeXTSTEP look it calls `WMPaintRelief` as before; in the soft look it
  draws by the kind of widget (button, field, list, frame...).
- `W_PaintFocusRect` draws the dotted rectangle or the accent ring.
- `tests/test_look.c` holds a digest of the NeXTSTEP drawings. Any
  difference fails the test.

## 4. Open question: the corners of the content

The title bar and the resize bar are drawn by libwings, so the top and
bottom corners of a server side frame can be rounded. Rounding the client's
own surface needs a mask when composing, which wlroots does not offer.
Chosen: the frame is rounded at the title bar and at the resize bar, the
content between them stays square. Revisit if the compositor gets a render
pass of its own.

## 5. Roadmap

### Phase 0 — the NeXTSTEP look fixed
- [x] `tests/test_look.c`: digests of the widgets, the focus, a menu, the title and resize bars
- [x] checked with `InterfaceStyle` unset and set to `nextstep`

### Phase 1 — setting and geometry
- [x] `InterfaceStyle`, `InterfaceCornerScale` read from WMGLOBAL (`look.c`)
- [x] `WMGetInterfaceStyle`, `WMSetInterfaceStyle`, `WMInterfaceCornerRadius`
- [x] `WMInterfaceStyleDidChangeNotification`, windows drawn again on a change
- [x] `ScrollerStyle` unset follows `InterfaceStyle`
- [x] `TitleBarStyle` unset follows `InterfaceStyle`

### Phase 2 — rounded primitives (painter)
- [x] `WMPaintRoundRect` (filled, antialiased; `W_PaintRoundRect` with a gradient)
- [x] `WMPaintRoundRectOutline` (a line of any width)
- [x] corners outside a shape in the color behind it (`W_PaintRoundCorners`)
- [x] corners made transparent on a surface of its own (`W_ClearRoundCorners`)
- [x] accent focus ring (`W_PaintFocusRect`, `W_PaintFocusRing`)
- [x] a border drawn over the views inside (`W_SetViewOverPaintProc`)

### Phase 3 — the style layer
- [x] `W_PaintBezel`, `W_PaintViewBezel` by kind of widget
- [x] the reliefs of the widgets moved to it, the digests unchanged
- [ ] the virtual keyboard, the dock tiles, the NeXTSTEP scroller's arrows (kept as they are)

### Phase 4 — widgets
- [x] buttons (face lit from above, border, pressed)
- [ ] the default button filled with the accent
- [x] switches and radio buttons (accent when checked)
- [x] text fields, pop up buttons (chevrons as indicator)
- [x] lists, browsers, scroll views, text views (cards)
- [x] frames (cards), tab views (a strip of tabs, the page a card)
- [x] sliders, progress indicators (pills, the progress in the accent)
- [x] color wells
- [x] the lit row of menus and pop up buttons a rounded piece
- [ ] chosen rows of lists and browsers as rounded pieces

### Phase 5 — frames, menus and surfaces
- [x] title bar: rounded top corners (transparent), no relief
- [x] resize bar: rounded bottom corners, no grips
- [x] menus: rounded panel with clear corners, the lit item a piece of the accent
- [ ] balloons, on-screen displays, notifications
- [ ] soft shadows under windows and menus (compositor)

### Phase 6 — settings in WPrefs
- [x] Appearance › Interface: one style for everything, applied as it is chosen (InterfaceStyle, TitleBarStyle and ScrollerStyle written to WMGLOBAL together)
- [x] the corner scale (smaller, usual, larger, largest)
- [x] translations (pt_BR, es, fr, de, ja, he)
- [ ] a preview of both looks beside the choice

### Phase 7 — finishing
- [ ] the programs' own drawings (WPrefs, wterm, dockapps) take `WMInterfaceCornerRadius`
- [ ] screenshots of both looks in the documentation
