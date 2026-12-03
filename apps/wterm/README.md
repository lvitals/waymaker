# wterm

The terminal emulator of Waymaker, after rxvt-unicode: an xterm compatible
terminal on libwings, running as a native Wayland client. ISO C99, POSIX,
plain `make`, no dependencies beyond libwings and libc.

```
make            # builds ../../libwings first, then wterm
make test       # 15 tests: the emulator and the widget (headless backend)
make install PREFIX=/usr/local   # wterm, wterm.desktop and the icons
make uninstall PREFIX=/usr/local
```

`make install` puts the binary in `$PREFIX/bin`, `data/wterm.desktop` in
`$PREFIX/share/applications` and the icons (`data/wterm.svg`,
`data/wterm-symbolic.svg`) in `$PREFIX/share/icons/hicolor`, so WTerm shows
up in the GNOME application grid. For a user install use
`make install PREFIX=$HOME/.local`.

## Running

```
wterm                                   # $SHELL in 100x30
wterm -geometry 100x30 -fn "Mono:pixelsize=16" -fg "#d0d0d0" -bg "#1c1c1c"
wterm -sl 5000 -sr -e htop              # scroll bar on the right, run htop
wterm -hold -e make                     # keep the window when make ends
```

Options follow rxvt-unicode: `-geometry`, `-fn` (an `xft:` prefix is
accepted), `-fg`, `-bg`, `-cr`, `-color0`…`-color15`, `-sl`, `-sb/+sb`,
`-sr/+sr`, `-sp/+sp`, `-ss nextstep|macos`, `-si/+si`, `-sk/+sk`, `-b`, `-T`/`-title`, `-name`, `-tn`, `-cd`,
`-ls/+ls`, `-hold/+hold`, `-vb/+vb`, `-bc/+bc`, `-e`, `-print-config`. `wterm -help` lists them.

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
`~/.config/waymaker/WTerm`), then `/etc/xdg/waymaker/WTerm`, in the property
list format of Window Maker (`/* comments */` allowed). Start from the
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
| `scrollBarWidth` | `14` (`10` macos, `20` pinned) | pixels; the NeXTSTEP knob needs at least 14 to keep its shape |
| `scrollBarFadeTime`, `scrollBarHideDelay` | `150`, `800` | fade duration and how long it stays, in ms |
| `troughColor`, `scrollColor` | `#555555`, the NeXTSTEP gray | behind the knob (darker, so the knob stands out); the knob |
| `scrollBarAutoHide` | `YES` | pinned only: shown only when there is scrollback (hidden for full screen programs) |
| `scrollStyle` | `nextstep` | `nextstep` or `macos` |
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
| `TitleBarStyle`, `TitleBarButtons` | `nextstep`, `"close:minimize,maximize"` | title bar (also in `WMGLOBAL`) |
| `TitleBarFont`, `TitleBarFontSize`, `TitleBarHeight` | `"Sans:bold"`, `14`, `25` | |

A key binding is a list of keys separated by spaces: modifiers `Ctrl`,
`Shift`, `Alt` and `Super`, then an X key name (`c`, `plus`, `Page_Up`,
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
(`+sb`, `scrollBar = NO`) and drawn in the NeXTSTEP (default) or macOS
style (`-ss macos`, `scrollStyle = macos`).

The title bar buttons are shared by every libwings application; see
`TitleBarStyle` and `TitleBarButtons` in [../../libwings/README.md](../../libwings/README.md).

## Keys and mouse

| Action | Binding |
|---|---|
| select | drag with button 1; double click: word; triple click: line |
| menu: Copy (with text selected), Paste, Select All, Preferences... | button 3 (Shift+button 3 when a program takes the mouse) |
| extend the selection | Shift+button 1, Shift+button 3 |
| select all | Ctrl+Shift+A, or the menu |
| paste PRIMARY | button 2, Shift+Insert |
| copy / paste CLIPBOARD | Ctrl+Shift+C / Ctrl+Shift+V (also Ctrl+Alt+C/V) |
| scroll back | Shift+Page Up/Down, Shift+Up/Down, wheel (Shift: a page, Ctrl: a line), the scroller |
| zoom in / out / back to the default | Ctrl+plus (or Ctrl+=), Ctrl+minus, Ctrl+0 (keypad keys too) |

Programs that ask for the mouse (modes 9, 1000, 1002, 1003 with motion
without buttons once per cell, so menus of cedit or mc follow the pointer,
and SGR 1006)
get it; hold Shift to select text anyway. In the alternate screen (less,
vim, …) the wheel sends arrow keys. Keys send what xterm sends: `ESC [ A`
or `ESC O A` for the arrows, `ESC [ 1 ; 5 A` with modifiers, `DEL` for
Backspace, Alt as an `ESC` prefix.

Programs can copy too, with OSC 52 (`ESC ] 52 ; c ; <base64> BEL`, as
tmux, neovim or a CLI with its own selection send it): `c` and `s` set the
CLIPBOARD, `p` the PRIMARY, up to some 768 KiB of text. Reading them back
(`?`) is never answered, so a program in the terminal cannot see what was
copied elsewhere.

## Files

```
main.c        options and defaults, the window
prefs.c       the Preferences window
termview.c    the widget: painting, keys, mouse, selections, scrollback
vt.c, vt.h    the emulator (no toolkit code; tested alone)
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
- No URL matching, no Perl extensions, no daemon mode.

## License

GPL-3.0-or-later.
