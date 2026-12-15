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
- [x] the dock's tiles: a digest of a column (the clip, the main tile, each state, its ends)
- [x] an on-screen display: its digest in NeXTSTEP's look, a picture of the soft one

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
- [x] a view's corners clear on a top level, in the color behind inside a window (`W_RoundViewCorners`)
- [x] accent focus ring (`W_PaintFocusRect`, `W_PaintFocusRing`)
- [x] a border drawn over the views inside (`W_SetViewOverPaintProc`)

### Phase 3 — the style layer
- [x] `W_PaintBezel`, `W_PaintViewBezel` by kind of widget
- [x] the reliefs of the widgets moved to it, the digests unchanged
- [ ] the virtual keyboard, the NeXTSTEP scroller's arrows (kept as they are)

### Phase 4 — widgets
- [x] buttons (face lit from above, border, pressed)
- [x] the default button (what Return does: a key equivalent, or a panel's) filled with the accent,
  white text, a darker accent edge, no return arrow
- [x] switches and radio buttons (accent when checked)
- [x] text fields, pop up buttons (chevrons as indicator)
- [x] lists, browsers, scroll views, text views (cards)
- [x] frames (cards), tab views (a strip of tabs, the page a card)
- [x] sliders, progress indicators (pills, the progress in the accent)
- [x] color wells
- [x] the lit row of menus and pop up buttons a rounded piece
- [x] the item chosen in a pop up button's list checked at its left, in a column out of the button
  (its text over the button's), not the NeXTSTEP square
- [x] chosen rows of lists and browsers as rounded pieces, the text clear of their ends

### Phase 5 — frames, menus and surfaces
- [x] title bar: rounded top corners (transparent), no relief
- [x] resize bar: rounded bottom corners, no grips
- [x] menus: rounded panel with clear corners, the lit item a piece of the accent
- [x] menus polished: the title on the menu's color with a thin line under it, no textures, white
  text on the accent, separators as thin lines clear of the sides, thin chevrons for submenus
- [x] menus drawn inside a window (the menu editor of WPrefs): corners in the window's color, the
  chosen separator a rounded piece
- [x] a torn off menu: the round close button of the title bars (its symbol while pressed)
- [x] a rounded view inside another keeps what is behind in its corners (a picture too):
  `W_SetViewRoundKind`, untitled frames with a relief; square against its parent's edge
- [x] wdm: the panels rounded; the person's InterfaceStyle and InterfaceCornerScale worn with
  their theme
- [x] balloons: their shape and tip kept, in the panels' colors (base, text, a quiet line)
- [x] on-screen displays: the capsule on the base, the text's ink, the level in the accent
- [x] notifications (compositor): rounded cards in the panels' colors, clear outside, a critical
  one edged in red; their buttons rounded
- [x] soft shadows under the windows (compositor): see 6, made once and kept, off on the software
  renderer unless asked

### Phase 5b — the dock

The dock keeps its look: the tiles stay the NeXTSTEP squares, side by side with no space between
them, their reliefs as divisions. Only the outer corners of its shape (its two ends, and where a
tile has no neighbour on either side of a corner) are rounded, discreetly (the control radius at
a 64 pixel tile); a corner against the screen's edge stays square. The relief's lines, the
divisions, are quieter: their tones moved toward the tile's face. The compositor names the corners
(`WMTileRound*`, from the cells it knows); the tile only cuts them.

- [x] `WMTileRoundTopLeft`, `...TopRight`, `...BottomLeft`, `...BottomRight` (NeXTSTEP ignores them)
- [x] the compositor: the outer corners of the Dock's tiles, its dockapps, the Workspaces Dock
  and its icons, joined or not; drawn again as the tiles around change
- [x] the divisions softer (the relief in tones nearer the face), the end arcs in the same tones
- [x] the marks never cut, at any corner scale: the corners rounded before the icon and the marks
  are drawn; the dots a little higher on every tile (in line), as much as keeps the curve two
  pixels and a half off them, at most 3 / 64 of the tile (checked at 48, 56 and 64 pixels); the
  line around a running application's icon along the curve
- [x] the tiles in the middle unchanged; the digest of the NeXTSTEP column unchanged
- [ ] checked in the compositor (`make run`) on each side of the screen and at every tile size

### Phase 6 — settings in WPrefs
- [x] Appearance › Interface: one style for everything, applied as it is chosen (InterfaceStyle, TitleBarStyle and ScrollerStyle written to WMGLOBAL together)
- [x] the corner scale (smaller, usual, larger, largest)
- [x] translations (pt_BR, es, fr, de, ja, he)
- [x] a picture of each look beside the choice (`WMPaintInterfacePreview`: a small window drawn in
  that look whatever look is in use), the one in use ringed in the accent; a click chooses it

### Phase 7 — finishing
- [ ] the programs' own drawings (WPrefs, wterm, dockapps) take `WMInterfaceCornerRadius`
- [ ] screenshots of both looks in the documentation

## 6. Shadows, transparency and blur: what they cost

Waymaker is made for limited hardware: what the soft look adds must cost nothing while nothing
moves, and little when something does. The compositor draws with the GPU when there is one
(wlroots chooses the renderer) and with pixman, on the CPU, when there is none.

| Effect | Memory | Work | Decision |
|---|---|---|---|
| Shadow under windows and menus | one picture of a corner and one of an edge per radius, a few KB, shared by every window | none per frame: the scene shows the pieces as it shows any buffer; made again only when the radius or the theme changes | yes, in the soft look; a switch to turn it off, the same on every system and renderer |
| Transparency of menus (a whole surface at an opacity) and of wterm's background | none | a blend of the surface over what is under it, only where it changes (the damage stays the same) | a switch, off by default; menus at a fixed light opacity |
| Blur behind menus and panels | a copy of what is behind each blurred surface | every frame where anything behind changes: read back, several passes, the damaged area grown by the blur's radius; on pixman, CPU work on each change | no: dropped |

How the shadow is made, so that it stays cheap:

- eight pieces around the frame (four corners, four edges; nothing under the window, which hides
  it): the corners drawn once as a gaussian falloff, the edges a one pixel strip stretched by the
  scene; no shadow is ever blurred at run time;
- the pieces drawn with the frame's own nodes, moved with it, so a move or a resize only places
  them again;
- under the focused window a little deeper than under the others (two sets of pieces, chosen, not
  drawn);
- none under a maximized or a full screen window; none while windows are moved fast, if
  measuring says it matters.

- [x] the shadow pieces (libwings `WMPaintWindowShadow`: drawn once per radius and depth) and the
  frame's eight nodes, the shape shortened at the top rather than moved down (no gap under the frame)
- [x] `WindowShadow` (NO, Light, Medium by default, Strong; the `Waymaker` domain), a pop up in WPrefs ›
  Appearance › Interface, saved as it is chosen so that it is seen at once: the same whatever draws
  the screen (a GPU or not), on any system
- [x] `TranslucentMenus` (NO by default, Light 95 %, Medium 90 %, Strong 84 %): the compositor's
  menus never so see-through that they read less well; a pop up, saved as it is chosen; no blur
- [x] wterm: `opacity` (50–100 %, 100 by default) of its background, a slider in its preferences; the
  text stays solid (`WMPaintSetRect`: the background set, not blended, so it never darkens)
- [ ] measured on limited hardware: frames per second and CPU while moving a window, with and
  without
