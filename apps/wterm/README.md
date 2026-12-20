# wterm

The terminal emulator of Waymaker, after rxvt-unicode: an xterm compatible
terminal on libwings, running as a native Wayland client. ISO C99, POSIX,
plain `make`, no dependencies beyond libwings and libc.

```
make            # builds libwings first (the top Makefile gives its tree), then wterm
make test       # 43 tests: the emulator and the widget (headless backend)
make install PREFIX=/usr/local   # wterm, wterm.desktop and the icons
make uninstall PREFIX=/usr/local
```

`make install` puts the binary in `$PREFIX/bin`, `data/wterm.desktop` in
`$PREFIX/share/applications` and the icons (`data/wterm.svg`,
`data/wterm-symbolic.svg`) in `$PREFIX/share/icons/hicolor`, so WTerm shows
up among the installed applications. For a user install use
`make install PREFIX=$HOME/.local`.

## Running

```
wterm                                   # $SHELL in 100x30
wterm -geometry 100x30 -fn "Mono:pixelsize=16" -fg "#d0d0d0" -bg "#1c1c1c"
wterm -sl 5000 -sr -e htop              # scroll bar on the right, run htop
wterm -hold -e make                     # keep the window when make ends
wterm -show photo.jpg drawing.svg       # the pictures, in the terminal this runs in
```

Options follow rxvt-unicode: `-geometry`, `-fn` (an `xft:` prefix is
accepted), `-fg`, `-bg`, `-cr`, `-color0`…`-color15`, `-sl`, `-sb/+sb`,
`-sr/+sr`, `-sp/+sp`, `-ss classic|modern`, `-si/+si`, `-sk/+sk`, `-b`, `-T`/`-title`, `-name`, `-tn`, `-cd`,
`-ls/+ls`, `-hold/+hold`, `-vb/+vb`, `-bc/+bc`, `-e`, `-print-config`. `wterm -help` lists them.

`wterm -show FILE...` opens no window: it shows the pictures in the
terminal it runs in, one below the other, and ends. Every format libwings
reads is read (PNG, JPEG, SVG, PNM, XPM, JPEG XL, and WebP, AVIF, HEIC,
GIF, BMP and TIFF when their converters are installed), and sent with the
kitty graphics protocol as pixels: it works in any terminal that speaks
the protocol, over ssh too. A picture wider than the terminal is scaled
down to its width.

## Configuration

Preferences... at the end of the menu of the right button opens a window
for the font, the colors (text, background, cursor, the 16 of the palette),
the cursor, the bell and the scroll bar. Each change shows at once in the
terminal and is written to the WTerm file below, so the next windows start
with it; Default takes the key out of the file. The scrollback length
(or Unlimited) counts for the next windows only. Writing the file drops its comments.

The scroll bar's side, style and showing are the system's at first: those
of Windows › Behavior in WPrefs (`ScrollerPosition`, `ScrollerStyle`,
`ScrollerVisibility` in WMGLOBAL), followed as they change there. As the
system's (`scrollBarSystem`) turned off lets the terminal have its own;
`-sr`, `-sp` and `-ss` on the command line do the same.

Everything is set in `$XDG_CONFIG_HOME/waymaker/WTerm` (default
`~/.config/waymaker/WTerm`), then `/etc/xdg/waymaker/WTerm`, as a property
list (`/* comments */` allowed). Start from the
complete file wterm prints with every setting at its current value:

```
mkdir -p ~/.config/waymaker
wterm -print-config > ~/.config/waymaker/WTerm
```

| Key | Default | Meaning |
|---|---|---|
| `font` | `"monospace:pixelsize=15"` | any installed family; `monospace` is the system one |
| `fontSize` | — | pixel size, replaces the size in `font` |
| `geometry` | `"100x30"` | columns x rows |
| `title`, `termName` | `wterm`, `xterm-256color` | window title, `$TERM` |
| `shell` | `$SHELL` | `"/usr/bin/fish"` or `("/bin/bash", "--norc")` |
| `workingDirectory` | current directory | `~` is expanded |
| `loginShell`, `hold` | `NO`, `NO` | login shell; keep the window after the program exits |
| `foreground`, `background` | `#e5e5e5`, `black` | |
| `cursorColor` | foreground | |
| `highlightColor`, `highlightTextColor` | reverse video | selection colors |
| `color0` … `color15` | rxvt-unicode palette | |
| `boldIsBright` | `YES` | bold text in colors 0–7 uses 8–15 |
| `cursorShape` | `block` | `block`, `underline` or `bar` (programs may change it) |
| `cursorBlink`, `cursorBlinkTime` | `NO`, `500` | blinking and its period in ms |
| `visualBell` | `NO` | flash instead of beeping |
| `saveLines` | `1000` | scrollback lines |
| `unlimitedScrollback` | `NO` | keep every line (`saveLines` ignored) |
| `scrollBarSystem` | `YES` | the side, style and showing of the system's (WPrefs); `scrollBar_right`, `scrollBarPinned` and `scrollStyle` ignored |
| `scrollBar`, `scrollBar_right` | `YES`, `YES` | have one; on the right |
| `scrollBarPinned` | `NO` | `NO`: drawn over the text without taking space, hidden, faded in when the pointer reaches the edge, faded out after; a thin line shows the position as the pointer moves over the text or it scrolls; `YES`: its own column, as rxvt-unicode |
| `scrollBarWidth` | `14` (`10` modern, `20` pinned) | pixels; the classic knob needs at least 14 to keep its shape |
| `scrollBarFadeTime`, `scrollBarHideDelay` | `150`, `800` | fade duration and how long it stays, in ms |
| `troughColor`, `scrollColor` | `#555555`, the classic gray | behind the knob (darker, so the knob stands out); the knob |
| `scrollBarAutoHide` | `YES` | pinned only: shown only when there is scrollback (hidden for full screen programs) |
| `scrollStyle` | `classic` | `classic` or `modern` |
| `scrollTtyOutput`, `scrollTtyKeypress` | `NO`, `YES` | jump to the bottom on output / on a key |
| `wheelScrollLines` | `3` | lines per wheel step |
| `internalBorder` | `2` | pixels around the text |
| `cutchars` | as rxvt-unicode (see `-print-config`) | characters that end a word for double click |
| `keyCopy`, `keyPaste` | `"Ctrl+Shift+C Ctrl+Alt+C"`, `"Ctrl+Shift+V Ctrl+Alt+V"` | clipboard |
| `keyPastePrimary` | `"Shift+Insert"` | paste the selection |
| `keyZoomIn`, `keyZoomOut`, `keyZoomReset` | `"Ctrl+plus Ctrl+equal Ctrl+KP_Add"`, `"Ctrl+minus …"`, `"Ctrl+0 …"` | text size |
| `keyScrollPageUp`, `keyScrollPageDown` | `"Shift+Page_Up"`, `"Shift+Page_Down"` | scrollback by pages |
| `keyScrollLineUp`, `keyScrollLineDown` | `"Shift+Up"`, `"Shift+Down"` | scrollback by lines |
| `keySelectAll` | `"Ctrl+Shift+A"` | select the scrollback and the screen |
| `keyFind` | `"Ctrl+Shift+F"` | the search bar |
| `keyNewWindow` | `"Ctrl+Shift+N"` | a new window, in the folder the shell said it is in (OSC 7) |
| `keyPreviousPrompt`, `keyNextPrompt` | `"Ctrl+Shift+Up"`, `"Ctrl+Shift+Down"` | from prompt to prompt (OSC 133) |
| `TitleBarStyle`, `TitleBarButtons` | `classic`, `"close:minimize,maximize"` | title bar (also in `WMGLOBAL`) |
| `TitleBarFont`, `TitleBarFontSize`, `TitleBarHeight` | `"Sans:bold"`, `14`, `25` | |

A key binding is a list of keys separated by spaces: modifiers `Ctrl`,
`Shift`, `Alt` and `Super`, then a key name (`c`, `plus`, `Page_Up`,
`KP_Add`, `F5`). An empty string disables the action.

A paste goes to the program as fast as it reads it, while what it prints
is still shown: a long text pasted into a program that answers with as
much output (an editor, an assistant redrawing its input) never hangs
both. An image on the clipboard (a screenshot copied in wmshot) is put in
a file of `$XDG_RUNTIME_DIR`, removed when the terminal closes, and its
path pasted. Command line options win over the file. Lines are reflowed when the width changes
(the main screen and the scrollback; full screen programs redraw
themselves), so a long prompt cut in a narrow window joins again when it
gets wider. The default font is the system
monospace font at 15 px: Waymaker Mono, which Waymaker installs
(`libwings/data/fonts`), or the one chosen in WPrefs (`MonospaceFont`); any installed family
works (`-fn "Liberation Mono:pixelsize=16"`), and glyphs it lacks come from
other installed fonts, CJK included. Zooming (Ctrl+plus, Ctrl+minus,
Ctrl+0) changes only the text size: the window stays as it is and holds
more or fewer columns and rows. On a HiDPI output the text is rendered at
the output scale, fractional ones included. The scroll bar can be hidden
(`+sb`, `scrollBar = NO`) and drawn in the classic (default) or modern
style (`-ss modern`, `scrollStyle = modern`).

The title bar buttons are shared by every libwings application; see
`TitleBarStyle` and `TitleBarButtons` in [../../libwings/README.md](../../libwings/README.md).

## Keys and mouse

| Action | Binding |
|---|---|
| select | drag with button 1; double click: word; triple click: line |
| menu: Open Link and Copy Link (on a link), Copy (with text selected), Paste, Select All, Select Command Output (on one), New Window, Preferences... | button 3 (Ctrl+Shift+button 3 when a program takes the mouse: Shift+button 3 is the program's) |
| extend the selection | Shift+button 1, Shift+button 3 |
| select all | Ctrl+Shift+A, or the menu |
| find in the scrollback and the screen | Ctrl+Shift+F: the bar at the top right; typed: found up from the rows in sight; Return or Previous: older, Next: newer; Escape closes |
| open a link | Ctrl held over it shows it (the hand, underlined, its address); Ctrl+click opens it (Ctrl+Shift+click when a program takes the mouse); the menu: Open Link, Copy Link |
| new window | Ctrl+Shift+N, or the menu |
| from prompt to prompt | Ctrl+Shift+Up / Ctrl+Shift+Down; the menu over a command's output: Select Command Output |
| paste PRIMARY | button 2, Shift+Insert |
| copy / paste CLIPBOARD | Ctrl+Shift+C / Ctrl+Shift+V (also Ctrl+Alt+C/V) |
| scroll back | Shift+Page Up/Down, Shift+Up/Down, wheel (Shift: a page, Ctrl: a line), the scroller |
| zoom in / out / back to the default | Ctrl+plus (or Ctrl+=), Ctrl+minus, Ctrl+0 (keypad keys too) |

A selection is of its text, not of a place: as lines are written below
it goes up with them, into the scrollback, and its highlight goes once
the text is gone (past the top of the scrollback, written over, erased).
What was copied stays to be pasted.

Programs that ask for the mouse (modes 9, 1000, 1002, 1003 with motion
without buttons once per cell, so menus of cedit or mc follow the pointer,
and SGR 1006)
get it; hold Shift to select text anyway. In the alternate screen (less,
vim, …) the wheel sends arrow keys. Keys send what xterm sends: `ESC [ A`
or `ESC O A` for the arrows, `ESC [ 1 ; 5 A` with modifiers, `DEL` for
Backspace, Alt as an `ESC` prefix. A program that asks for the kitty
keyboard protocol (`CSI > flags u`) gets every flag: Esc, Alt and Ctrl told
apart, the keys repeated (`:2`) and let go (`:3`), the modifiers alone, the
key without Shift and the shifted one, the keypad and the media keys with
their own codes, the text of the key.

The search finds a text as it was written: a line cut by the edge of the
window is joined again, the case of any language folded unless Match Case.
The match shown is selected (copied with Ctrl+Shift+C), the others marked.

Links are those a program marks (OSC 8) and the addresses in the text
(`http`, `https`, `ftp`, `file` of this computer, `mailto`), across wrapped
rows, the punctuation that ends a sentence left out. They open with the
program the desktop has for them (mimeapps.list: `x-scheme-handler/https`,
or a file's type), started as the session starts programs.

Programs can copy too, with OSC 52 (`ESC ] 52 ; c ; <base64> BEL`, as
tmux, neovim or a CLI with its own selection send it): `c` and `s` set the
CLIPBOARD, `p` the PRIMARY, up to some 768 KiB of text. Reading them back
(`?`) is never answered, so a program in the terminal cannot see what was
copied elsewhere.

## What programs may ask

- Colors: SGR with 16, 256 and direct colors; underlines single, double,
  curly, dotted and dashed (`4:1` to `4:5`) with a color of their own
  (`58`, `59`). The palette, the text, the background and the cursor asked
  (OSC 4, 10, 11, 12 with `?`), set and brought back (OSC 104, 110 to 112):
  for that window only, never in the preferences.
- Synchronized updates (mode 2026): the frame painted whole when it ends,
  150 ms at most.
- What the terminal can do: DA1 (`?62;4;22c`: a VT220 with sixels and
  colors), DA2, XTVERSION (`wterm 0.1`), DECRQM (each mode's state),
  DECRQSS (SGR, the margins, the cursor's style), XTGETTCAP (`TN`, `Co`,
  `RGB`, `Smulx`, `Setulc`, `Ms`, `Sync`), XTSMGRAPHICS.
- The title, pushed and brought back (`CSI 22 t`, `23 t`), made valid UTF-8
  (a `cat` of a picture may send anything); the sizes in pixels, of a cell
  and in characters (`CSI 14 t`, `16 t`, `18 t`). Those that move, resize or
  raise the window are left to its manager.
- The shell's folder (OSC 7, of this computer) and its marks (OSC 133: where
  prompts and the output of commands begin).
- Notifications (OSC 9, OSC 777 `notify`), through the notification service
  of the session, while the window is not in front.
- The pointer over the text (OSC 22: `text`, `default`, `pointer`,
  `crosshair`, the resize ones..., as CSS or the cursor themes name them;
  `>` pushes one, `<` brings the one before back, an empty name resets).
  Unasked, where the mouse selects it is the I-beam over the text and over
  the row being typed (the cursor's), the arrow over the empty rest; while a
  program takes the mouse (modes 1000 to 1003) it is the arrow, Shift held
  giving the I-beam back over the text as it gives the selection.
- Pictures: sixels (DCS `q`) and the kitty graphics protocol (APC `G`:
  direct, file or temporary file transmission; RGB, RGBA, PNG, zlib;
  transmit, show, put again, query, delete by id or all). The cells hold
  them: they scroll with the text, go to the scrollback, are gone where text
  is written and follow the zoom. A narrower window does not cut them in
  strips: their rows stay whole, the part past the right side hidden until
  the window is wide enough again. 4096 pixels a side; 256 MiB for all of
  them, those no cell shows going first, then the oldest.
- An input method (text-input-v3): told the cursor's cell; the text it
  composes shown there, underlined; the text it writes typed.

The answers (device attributes, the cursor's place, colors, settings, the
pictures' OK) go only to a program that reads them: one that took the
terminal out of canonical mode or turned its echo off to ask. With the
line discipline canonical and echoing (the shell running a command, `cat`
of a binary file whose bytes happen to ask) they are dropped, else they
would be shown and then read by the shell as a command typed.

## Files

```
main.c        options and defaults, the window
prefs.c       the Preferences window
termview.c    the widget: painting, keys, mouse, selections, scrollback
vt.c, vt.h    the emulator (no toolkit code; tested alone)
sixel.c, .h   the sixel decoder (fed as the bytes come)
show.c, .h    wterm -show: pictures sent with the kitty graphics protocol
wcwidth.c     character widths (Unicode 15 wide and zero width ranges)
pty.c, pty.h  the pseudo terminal and the child process
tests/        test_vt.c, test_termview.c
```

## Limits

- Text is UTF-8: Latin with every extension, Greek, Cyrillic, Hebrew,
  Armenian, Georgian, math, arrows, box drawing, braille, with bold, italic
  and combining marks (decomposed accents are drawn over their letter).
  The built-in GNU FreeFont faces have no CJK or emoji glyphs: wide
  characters take two cells but show a replacement box.
- No tabs or splits: one terminal a window (the window manager places
  them).
- An input method reaches the terminal through a compositor that relays
  one (input-method-v2 to text-input-v3), as Waymaker's does.
- The kitty graphics protocol: no Unicode placeholders, no animation, no
  deleting by cell, column, row or z-index, no shared memory transmission.
- No Perl extensions, no daemon mode.

## License

GPL-3.0-or-later.
