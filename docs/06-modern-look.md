# 06 — The modern look (InterfaceStyle)

Waymaker draws in the classic look: square reliefs with a light and a dark
edge. The modern look is a second look for every program at once:

- rounded corners on windows, buttons, fields, menus, panels and cards;
- thin borders and quieter lines;
- the accent color for the chosen state and for a ring around the
  keyboard's focus;
- optional effects: a shadow under the windows and lightly translucent
  menus.

One setting switches everything, and the modern look is the default. The
classic look does not change: set to `classic`, every pixel is the one
drawn before the modern look existed. A test enforces this (section 8).

| Classic | Modern |
|---|---|
| ![The classic look](images/modern-look/classic.png) | ![The modern look](images/modern-look/modern.png) |

## 1. Choosing the look

Choose the look in **WPrefs › Appearance › Style and Themes ›
Interface**:

- **The look:** two pictures show a small window drawn in each look, with
  the name under each picture. Click one to choose it; it applies at once.
- **Rounded corners:** smaller, usual, larger or largest.
- **Window shadow:** off, light, medium or strong.
- **Menu translucency:** off, light, medium or strong.

Choosing a look also sets the style of the title bars and of the scroll
bars. Both can be changed afterwards, one by one, in Windows. While
the classic look is chosen, the options that exist only in the modern look (the
corners and the shadow) are dimmed. The shadow and the menu translucency
are saved as soon as they are chosen, so their effect shows on the screen
without pressing Save.

Running programs follow a change: their windows are drawn again, and
`WMInterfaceStyleDidChangeNotification` tells each program, for what it
draws itself.

## 2. Settings

The settings are property lists in `$XDG_CONFIG_HOME/waymaker`.

**`WMGLOBAL`** (every program):

| Key | Values | Default |
|---|---|---|
| `InterfaceStyle` | `classic`, `modern` | `modern` |
| `InterfaceCornerScale` | `0.5` to `1.5` (WPrefs offers `0.75`, `1`, `1.25`, `1.5`) | `1` |
| `TitleBarStyle` | `classic`, `modern`; unset follows `InterfaceStyle` | unset |
| `ScrollerStyle` | `classic`, `modern`; unset follows `InterfaceStyle` | unset |

**`Waymaker`** (the compositor):

| Key | Values | Default |
|---|---|---|
| `WindowShadow` | `NO`, `Light`, `Medium`, `Strong` (`YES` means `Medium`) | `Light` |
| `TranslucentMenus` | `NO`, `Light` (95 %), `Medium` (90 %), `Strong` (84 %) | `NO` |

**`WTerm`** (the terminal):

| Key | Values | Default |
|---|---|---|
| `opacity` | `50` to `100`, the opacity of the background in percent | `100` |

The wdm greeter wears the person's own `InterfaceStyle` and
`InterfaceCornerScale`, along with their theme.

## 3. Geometry

Every radius comes from one table, multiplied by `InterfaceCornerScale`
(`WMInterfaceCornerRadius`). In the classic look every radius is 0.

| Corner | Radius | Used by |
|---|---|---|
| `WICSmall` | 4 | checks, a chosen row, a tab |
| `WICControl` | 6 | buttons, fields, pop up buttons, the ends of the dock |
| `WICCard` | 8 | boxes, lists, text views, tab views, notifications |
| `WICMenu` | 8 | menus, balloons |
| `WICWindow` | 10 | windows, panels, the shadow |

Rules:

- **Concentric.** A shape inside another has the outer radius minus the
  distance between their edges, never less than 2.
- **Same rectangles.** The modern look draws in the rectangles of the
  classic look, so the sizes and layouts of programs do not change.
- **Colors from the palette.** Borders mix the face with the text. The ring
  and the chosen state use `accent`. There are no fixed colors.
- **What is behind the corners.** Views paint into their top level's
  surface. Outside a rounded shape, the corners are either made transparent
  (on a surface of its own) or painted in the color behind the view (inside
  a window), so a rounded view over a picture keeps the picture in its
  corners. A view placed against its parent's edge keeps square corners.

## 4. What the modern look changes

### Widgets

- **Buttons:** a face lit from above, a thin border, and a pressed state.
  The default button (the one Return activates) is filled with the accent
  and has white text, a darker accent edge, and no return arrow.
- **Switches and radio buttons:** the accent when checked.
- **Text fields:** rounded.
- **Pop up buttons:** chevrons as the indicator. In the list, the lit row fills
  its whole width, and the chosen item has a check mark at its left. The
  check sits in a column outside the button, so the item's text lies over
  the button's text.
- **Lists, browsers, scroll views and text views:** shown as cards. A chosen
  row is a rounded piece, and the text keeps clear of its ends.
- **Frames:** cards. An untitled frame with a relief keeps what is behind it
  in its corners.
- **Tab views:** a strip of tabs above a page drawn as a card.
- **Sliders and progress indicators:** pills, with the progress in the
  accent.
- **Color wells:** rounded.
- **The keyboard focus:** an accent ring in place of the dotted rectangle.

### Menus

- **Panel:** rounded, with clear corners.
- **Title:** on the menu's own color, with a thin line under it and no
  texture.
- **Lit item:** fills the whole row, side to side, in the accent, with
  white text.
- **Separators:** thin lines that stop short of the sides.
- **Submenu indicator:** a thin chevron.
- **Menus drawn inside a window** (the menu editor of WPrefs): the corners
  take the window's color, and the chosen separator is a rounded piece.
- **Torn off menus:** the same round close button as the title bars.

### Windows

- **Title bar:** rounded top corners (transparent) and round buttons, with
  no relief.
- **Resize bar:** rounded bottom corners, with no grips.
- **Client content:** stays square between the bars. Rounding a client's
  own surface would need a mask while composing, which wlroots does not
  offer; revisit if the compositor gets a render pass of its own.

### Surfaces of the system

- **wdm:** the panels are rounded.
- **Balloons:** keep their shape and tip, in the panels' colors (base,
  text, and a quiet line).
- **On-screen displays:** a capsule on the base color, the text's ink, and
  the level in the accent.
- **Notifications:** rounded cards in the panels' colors. A critical one is
  edged in red, and the buttons are rounded.

### The dock

The dock keeps its character:

- **Tiles:** the classic squares, side by side with no space between
  them. Their reliefs are the divisions, and in the modern look those lines
  are quieter, their tones moved toward the tile's face.
- **Rounded corners:** only the outer corners of the dock's shape are
  rounded, discreetly (the control radius at a 64 pixel tile). These are
  its two ends, and any corner where a tile has no neighbor on either side.
  A corner against the screen's edge stays square. Tiles in the middle do
  not change.
- **Who decides:** the compositor knows the cells, so it names the corners
  to round (`WMTileRoundTopLeft`, `…TopRight`, `…BottomLeft`,
  `…BottomRight`); the tile only cuts them. The classic look ignores these
  flags.
- **Coverage:** the same rules apply to the Dock, its dockapps, and the
  Workspaces Dock and its icons, joined or not. Corners are drawn again when
  the tiles around them change.
- **Marks are never cut:** the corners are rounded before the icon and the
  marks are drawn. The three dots sit a little higher on every tile, so they
  stay in line with each other: high enough to keep the curve two and a half
  pixels off them, and never more than 3/64 of the tile. This was checked at
  48, 56 and 64 pixels and at every corner scale. The line around a running
  application's icon follows the curve.

### Programs' own drawings

Pictures that stand for the interface use the common radii. For example,
the page in the touchpad's test area of WPrefs is square in the classic look and
rounded in the modern look. Pictures of physical devices (a touchpad, a
screen) and of fingers keep their own shapes.

## 5. What stays as it is

- **Everything in the classic look.**
- **The virtual keyboard:** keeps its keys in both looks. Its layout is
  that of a physical keyboard, not of a window.
- **The classic scroller's arrows:** they belong to the classic scroll
  bar, which stays available in either look.

## 6. Shadows, translucency and blur

Waymaker is made for limited hardware and for any system: Linux
distributions and the BSDs, with or without a graphics card. The renderer
(GPU, or pixman on the CPU) is whatever wlroots chooses, and nothing below
depends on it. What the modern look adds costs nothing while nothing moves,
and little when something does.

| Effect | Memory | Work | Decision |
|---|---|---|---|
| Shadow under the windows | the pieces of one shadow per depth, a few KB, shared by every window | none per frame; made again only when the radius, the level or the theme changes | yes, in the modern look; four levels, or off |
| Translucent menus, and wterm's background | none | a blend of the surface over what is under it, only where something changes | off by default; light levels only, so that menus read as well |
| Blur behind menus and panels | a copy of what is behind each blurred surface | every frame where anything behind changes: read back, several passes, a larger damaged area | dropped |

How the shadow stays cheap:

- **Drawn once.** libwings draws one picture per depth
  (`WMPaintWindowShadow`): black falling off as a gaussian from the window's
  rounded shape. Nothing is blurred at run time.
- **Cut into eight pieces.** The compositor cuts the picture into four
  corners and four one-pixel edges, which the scene stretches along the
  frame. Every window shows the same pieces.
- **Nothing under the window.** The window hides that area, and a
  translucent window stays clear.
- **Moves are free.** The pieces are nodes of the frame, so a move or a
  resize only places them again.
- **Two depths.** The focused window's shadow is a little deeper than the
  others' (two sets of pieces, chosen, not drawn again).
- **Lit from above.** The shadow's shape is shortened at the top, under the
  title bar, rather than moved down, so no gap opens under the frame.
- **Where there is none:** no shadow under a maximized or a full screen
  window, and none in the classic look.

Translucency:

- **Menus.** The compositor's menus get one opacity as a whole surface.
  The levels stop at 84 %, so the text never fights with what is behind it.
- **wterm.** The terminal's background has its own opacity (a slider in its
  preferences, 50 to 100 %). The text stays solid. The background is set,
  not blended (`WMPaintSetRect`), so painting it again never darkens it.

## 7. For programmers

| Function | Purpose |
|---|---|
| `WMGetInterfaceStyle`, `WMSetInterfaceStyle` | the look in use; a program may keep its own |
| `WMInterfaceStyleDidChangeNotification` | sent when the look changes |
| `WMInterfaceCornerRadius(scr, corner)` | the radius of a kind of corner, scaled; 0 in the classic look |
| `WMPaintRoundRect`, `WMPaintRoundRectOutline` | rounded shapes, antialiased |
| `WMPaintSetRect` | a rectangle set to a color with its alpha, not blended |
| `WMPaintInterfacePreview` | a small window drawn in a given look, whatever look is in use |
| `WMPaintWindowShadow` | the picture of a window's shadow, for a compositor to cut |
| `WMTileRound*` | the corners of a dock tile to round |

Inside libwings:

- **Settings and geometry:** `look.c` reads the settings and holds the
  geometry.
- **Rounded primitives:** `painter.c` holds them. It paints the corners
  outside a shape in the color behind it (`W_PaintRoundCorners`), makes
  them transparent (`W_ClearRoundCorners`), or saves and restores what was
  behind them (`W_SaveRoundCorners`, `W_RestoreRoundCorners`).
- **Rounded views:** `W_RoundViewCorners` and `W_SetViewRoundKind` round a
  view's corners on a top level or inside a window.
- **Bezels:** `W_PaintBezel` takes the place of the reliefs in the widgets.
  In the classic look it calls `WMPaintRelief` as before; in the modern look
  it draws by the kind of widget.
- **Focus:** `W_PaintFocusRect` draws the dotted rectangle or the accent
  ring.

## 8. Tests and checks

### Tests

`libwings/tests/test_look.c`:

- **Classic digests:** it holds digests of the classic drawings: the
  widgets, the focus, a menu, the title and resize bars, a column of dock
  tiles, and an on-screen display. They are checked with `InterfaceStyle`
  set to `classic` (the other tests draw in it too), and any difference
  fails the test; unset gives the modern look.
  `WINGS_LOOK_PRINT=1` prints the digests to set them again after a wanted
  change.
- **Modern look:** it draws the same widgets in the modern look and checks the
  corners, the dock's ends and the marks at every tile size.
- **Pictures to look at:** `WINGS_LOOK_SNAPSHOT=file.png` saves the modern
  screen with a menu, a torn off menu and an open pop up list.
  `WINGS_LOOK_DOCK`, `WINGS_LOOK_DOCK_NEXT`, `WINGS_LOOK_OSD` and
  `WINGS_LOOK_OSD_NEXT` save the dock column and the on-screen display in
  each look.

### Checking in a session

In a session (`make run`), with the modern look chosen:

- move the dock to each side of the screen and try every tile size: only
  the outer corners are rounded, never against the screen's edge, and the
  dots stay whole and in line;
- try each shadow level, and focus another window: the shadow follows at
  once;
- try each menu translucency level on the root menu and on a window menu;
- switch back to the classic look: everything is as before, with no shadow.

### Measuring on limited hardware

To measure the effects on a small machine, move a window in circles for a
minute with the shadow off, then with each level. For each run, note the
compositor's CPU time (`ps -o time` before and after) and the frames
presented. The shadow should add nothing while nothing moves, and only the
placing of eight nodes per move.

The screenshots at the top of this page are made off screen, from a clean
configuration and in English:

```
LANG=C.UTF-8 XDG_CONFIG_HOME=<a folder with WMGLOBAL> \
  src/waymaker --size 1100x760 --screenshot out.png --screenshot-delay 5000 \
  -s "apps/WPrefs/WPrefs appearance"
```
