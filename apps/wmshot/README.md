# wmshot

The screenshots of Waymaker: [grim]'s capture and [swappy]'s editor in one
program, written anew in C99 on libwings. No GTK, no cairo, no pixman, no
libwayland.

```
wmshot                       a panel: what to capture, the delay, the pointer
wmshot --screen              every monitor
wmshot --monitor [NAME]      one monitor (the one under the pointer)
wmshot --active              the focused window
wmshot --window              a window chosen with a click
wmshot --area                a part dragged with the mouse (a click: the window under it)
wmshot --window-id ID        that window of --list-windows, even covered or elsewhere
wmshot --geometry "X,Y WxH"  that part of the screen (slurp's format)
wmshot --file FILE           draw on an image ("-": PNG on the standard input)
wmshot --record FILE [WHAT]  a recording (ffmpeg by the extension, else .y4m); Ctrl+C ends it
```

Then the editor opens. `--save` writes the file at once instead (as grim),
`--copy` puts the image on the clipboard, `-o FILE` says where (`-`: the
standard output, for pipes), `-t png|jpeg|ppm` and `-q 1-100` in what
format (else the file's extension says, else PNG). `--delay N` waits, `--cursor` keeps the
pointer in the picture (on Waymaker the seconds are counted down on the
screen), `--no-frame` leaves a window's title bar and borders out.
`--pin` puts the picture in a window kept over the others, `--ocr` prints
and copies its text (tesseract), `--share` gives the file saved to
`ShareCommand`. `--list-outputs` and `--list-windows` print what can be
captured. `man wmshot` says it all.

On Waymaker a window is captured alone, as its program draws it, even
covered or on another workspace, and left where it is; the notification
cards are out of the picture while it is copied, and the capture sound
plays. The rectangle of `--area` shows its size while it is dragged, and
keeps handles to move and resize it until Return takes it.

## The keys of Waymaker

Each capture key runs a command; both are set in WPrefs (Keyboard Shortcuts
for the keys, Session for the commands), or in `~/.config/waymaker/Waymaker`:

| Key | Default | Command key | Default command |
|---|---|---|---|
| `ScreenCaptureKey` | `Mod4+Print` | `ScreenCaptureCommand` | `wmshot --monitor` |
| `FullScreenCaptureKey` | `Control+Print` | `FullScreenCaptureCommand` | `wmshot --screen` |
| `WindowCaptureKey` | `Mod1+Print` | `WindowCaptureCommand` | `wmshot --active` |
| `PickWindowCaptureKey` | `Control+Mod1+Print` | `PickWindowCaptureCommand` | `wmshot --window` |
| `PartialCaptureKey` | `Shift+Print` | `PartialCaptureCommand` | `wmshot --area` |
| `ScreenshotPanelKey` | `Print` | `ScreenshotPanelCommand` | `wmshot --panel` |
| `ScreenRecordKey` | `None` | `ScreenRecordCommand` | `wmshot --area --record` |

`ScreenRecordKey` starts a recording of a part dragged into
`$XDG_VIDEOS_DIR/Screencasts/Screencast from <date>.mp4` (the file is
given last to `ScreenRecordCommand`); pressed again, it ends it.

WPrefs chooses for all of them at once (Session › Screenshot program):
wmshot, the built-in capture, or one program for every key. Another
screenshot program is one command away, for instance
`PartialCaptureCommand = "sh -c 'grim -g \"$(slurp)\" - | swappy -f -'"`
or `flameshot gui`. An empty command, `builtin`, or a program not in `PATH`:
the compositor captures by itself, as before, into
`$XDG_PICTURES_DIR/Screenshots`.

## The editor

A toolbar over the image, two rows of buttons of one size, their divisions
between lines. Above, the tools: select, crop; text, step; brush,
highlighter, line; arrow, rectangle, ellipse; blur, pixelate. Below, the
colors (and one of your own) and the size; filled shapes, translucent
paints, outlined texts and the font; undo, redo, clear; pin, copy its text,
share, copy; save, save as. It takes the whole width of the window; a
narrow one shows the icons alone. `Ctrl+B` (or `--no-decorations`) hides
the buttons. Besides swappy's tools: a highlighter that marks a text
without covering it, numbered steps, pixelate, and the select tool that
takes a paint back to move it, change it or delete it.

| Keys | |
|---|---|
| `b` `t`/`e` `r`/`s` `o` `a` `l` `d` `c` | brush, text, rectangle, ellipse, arrow, line, blur, crop |
| `h` `n` `p` `v` | highlighter, numbered step, pixelate, select |
| `R` `G` `B` `C` | red, green, blue, your color |
| `-` `+` `=` | thinner, thicker, the default size (the text's with the text tool) |
| `f` `T` `O` `F` | filled shapes, translucent paints, outlined texts, the font |
| `x` `k` | every paint gone (one undo brings them back) |
| `Return` | with a crop marked: the picture cut to it, shown alone, and the tool before |
| the crop's handles | with the crop tool: its corners and edges dragged, the crop moved from inside, drawn again from outside; an applied crop too, the whole picture shown around it meanwhile |
| a click on the size | a small field in its place, a blinking caret: Return or a click elsewhere takes it, Escape leaves it |
| `Ctrl+Z`, `Ctrl+Shift+Z` `Ctrl+Y` | undo, redo: every change, a crop applied too, back to the screenshot as taken |
| `Ctrl+S`, `Ctrl+Shift+S`, `Ctrl+C` | save, save as, copy |
| `Ctrl+B` | the buttons hidden or shown |
| `Ctrl+T`, `Ctrl+P`, `Ctrl+U` | copy the text of the picture (tesseract), pin it, share it |
| `Ctrl` and the wheel, `Ctrl+=` `Ctrl+-` | zoom, around the pointer |
| `Ctrl+0`, `Ctrl+1` | fitted to the window, the logical size |
| the wheel, `Shift`+wheel, the middle button | scroll the zoomed picture |
| `Delete`, the arrows, a double click | with a paint selected: delete it, move it, type its text again |
| `Escape` `q` `Ctrl+W` | quit |
| `Shift` / `Ctrl` while dragging | a square or a circle / from the middle |
| `Return`, `Escape` while typing | a new line, the text done |

## Settings

WPrefs › System › Screenshots, or `$XDG_CONFIG_HOME/waymaker/WMShot`, a
property list (every key optional):

```
{
  SaveDirectory = "~/Pictures/Screenshots";
  FileNameFormat = "Screenshot from %Y-%m-%d %H-%M-%S.png";
  LineSize = 5;  TextSize = 20;  PaintMode = brush;
  EarlyExit = NO;  FillShape = NO;  AutoSave = NO;
  CustomColor = "#c17d11";  Transparent = NO;  Transparency = 50;
  CaptureCursor = NO;  Notify = YES;
  ImageFormat = png;  JpegQuality = 90;
  TextFont = "Sans:bold";  TextOutline = YES;  ShowPanel = YES;
  ShareCommand = "curl -F file=@%f https://example.org";   (%f: the file)
  OcrLanguages = "eng+por";
}
```

The panel remembers its last choice in `$XDG_STATE_HOME/waymaker/WMShotPanel`.

## The portal

Sandboxed programs (Flatpak, Snap, the browsers) ask
`xdg-desktop-portal` for a screenshot; in a Waymaker session the
`waymaker` backend (`portal/`) answers it with wmshot: its panel when the
program lets the user choose, else every monitor at once.

## How it works

- `capture.c`: a Wayland connection of its own on libwings' wire
  (`wlwire.h`): `wl_output` and `xdg-output` for the monitors, then
  `zwlr_screencopy_manager_v1` (only the part of a monitor asked for) or
  `ext-image-copy-capture-v1` into `wl_shm` buffers, or dmabufs of plain
  memory (`/dev/udmabuf`) when the compositor offers no shm format wmshot
  reads; each monitor turned by its transform and y-invert as grim does,
  brought to the scale of the sharpest one, laid where it is in the
  layout. A window alone through `ext-foreign-toplevel-list-v1` and
  `ext-foreign-toplevel-image-capture-source-v1`; the frames of a
  recording through the same sessions.
- `waymaker.c`: what Wayland does not tell a client is asked to Waymaker on
  the session bus, `org.waymaker.Screenshot.<WAYLAND_DISPLAY>`
  (`src/shot.c`): the rectangle dragged, the window clicked, the focused
  window, the list of windows, the monitor under the pointer.
- `paint.c`: the paints, filled once each by libwings' anti-aliased canvas
  (a translucent stroke crossing itself is laid once), texts by a painter
  on the same pixels (outlined, in a font of one's choice), blurs as three
  box blurs, pixelation, the highlighter multiplied; numbered steps; undo
  and redo of every edit (added, moved, changed, removed, cleared), crop
  marked or applied (Return).
- `editor.c`: the window, its zoom and scroll; `files.c`: the settings,
  PNG, JPEG (libwings' `RSaveJPEG`) and PPM, the clipboard (kept by
  Waymaker, else by `wmclip` when there is one, so the image stays after
  wmshot quits), the "Screenshot saved" notification and its buttons
  (Open, Edit, Show in Folder), OCR and sharing; `pin.c`: the pinned
  picture; `record.c`: the recordings.

```
make                 # builds libwings first (the top Makefile gives its tree)
make check           # orientation of the monitors, the paints, the editor drawn off screen,
                     # the formats, the notification's buttons on a bus of its own
make check-headless  # against a real Waymaker, headless, on a bus of its own: captures,
                     # covered windows, the countdown, recordings, the pin, the portal
make pot             # po/wmshot.pot, translated in po/ (de, es, fr, he, ja, pt_BR)
```

[grim]: https://gitlab.freedesktop.org/emersion/grim
[swappy]: https://github.com/jtheoof/swappy
