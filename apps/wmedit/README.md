# wmedit

The text editor of Waymaker, in two modes from the same text layer:

- `wmedit`, the window: a libwings program with its own widgets (menu bar,
  text view, scrollers, side bar, status bar, find bar, panels), running as
  a native Wayland client;
- `wmed`, the console: the same editor in a terminal.

ISO C99, POSIX threads, plain `make`; no dependencies beyond libwings (the
window only) and libc.

```
make            # wmed, wmedit (builds libwings first (the top Makefile gives its tree)) and the icons
make wmed       # the console alone: no libwings
make check      # the tests: the text (core, text layer) and the window (headless)
make pot        # po/wmedit.pot from the texts marked _() and N_()
make install PREFIX=/usr/local   # wmedit, wmed, the icons, wmedit.desktop
make uninstall PREFIX=/usr/local
```

`make install` puts the programs in `$PREFIX/bin`, the icons of the files
in `$PREFIX/share/waymaker/wmedit/icons`, `data/wmedit.desktop` in
`$PREFIX/share/applications` and `data/wmedit.svg` in
`$PREFIX/share/icons/hicolor`. Waymaker's `make install` installs it as its
text editor: Waymaker's default applications (`waymaker-mimeapps.list`,
installed by wmfiles) open plain text and source files with it.

## Running

```
wmedit                      # a new document
wmedit notes.txt main.c     # files, each a document
wmedit ~/src/project        # a folder: the project (the Explorer, Open File in Project...)
wmedit -g main.c:120:5      # a file at a line and a character
wmedit -f COMMIT_EDITMSG    # stays attached to the terminal until the window closes
wmed main.c                 # in the terminal
```

`wmedit -h` lists the options.

## What it does

- Text of any size: a piece tree (a balanced tree of pieces, each node with
  the bytes and newlines under it; undo by pieces); a large file is mapped,
  not read, its lines counted when idle; only the rows on the screen are
  laid out. A line of gigabytes too (a file with no newline): its end is
  looked for in steps when idle, a column far in it is its byte, Word Wrap
  breaks it in 64 KB blocks.
- 158 languages highlighted; line numbers (relative too), the current
  line, matching brackets, indent guides, tabs, line ends, a ruler, word
  wrap.
- Multiple cursors (Ctrl+D, Shift+Alt+Up/Down), expand and shrink the
  selection, go to a line:column, a matching bracket, back and forward, a
  mark; complete a word (Ctrl+Space); filter through a command (Alt+|).
- Find and Replace (Ctrl+F, Ctrl+R): match case, whole word, regular
  expressions with `$1`..`$9`.
- The project: Open File in Project (Alt+P, fuzzy) and Search in Project
  (Alt+/, on every core), docked at the top of the window; the Explorer
  (Ctrl+E), a side bar with the project's tree, what `.gitignore` leaves out
  dimmer, a search, and what is done to files (new, rename, cut, copy,
  paste, Trash, delete, properties; in its menu Delete Permanently takes
  the place of Move to Trash while Shift is held), and Open Terminal Here:
  in `wmedit` the terminal of the desktop, in `wmed` the shell in place of
  the editor, back to it on `exit`.
- The documents in tabs; the right button on one: Close, Close Others,
  Close to the Right, Close Saved, Close All (those with changes asked one
  by one), Copy Path, Copy Relative Path, Copy File Name, Reveal in
  Explorer, Open Containing Folder.
- The desktop's clipboard: Ctrl+C, Ctrl+X, Ctrl+V (also with Shift, as in
  a terminal, and Ctrl+Insert, Shift+Delete, Shift+Insert) paste what any
  program copied; the middle button pastes the primary selection.
- Encodings: UTF-8 (with or without BOM), UTF-16, the 8-bit code pages;
  reopen in one, or convert to one.
- Zoom of the whole window (Ctrl + - 0, Ctrl and the wheel).
- Themes: System (Waymaker's, followed as it changes), Light, Dark, on the
  whole window and its menus.
- Translated into German, Spanish, French, Hebrew, Japanese and Brazilian
  Portuguese (`po/`, built in by libwings' `po2c`).

## Configuration

File > Preferences opens a panel: the theme, the font (libwings' font
panel), the ruler, the tab width and spaces, the options of the text, the
Explorer's side. Each change shows at once and is kept in
`~/.config/waymaker/wmedit/settings.json` (Settings File, in the panel,
opens it as a document). The View menu's options and the zoom are kept
there too.

## Sources

| Folder | Used by | |
|---|---|---|
| `src/core/` | both | the text: piece table, undo, encodings, regular expressions, UTF-8 and the columns of a character, paths |
| `src/lang/` | both | the languages, the lexer of lines |
| `src/text/` | both | the documents and what is done to them, with no screen (`text.h`); the project (`project.h`): its files, its tree, its text, the finder |
| `src/platform/` | both | files, threads, commands run (POSIX) |
| `src/console/` | `wmed` | the terminal: cells, the widgets, menus, dialogs, Explorer |
| `src/wings/` | `wmedit` | libwings: the window, the text view, the menus, the side bar, the status bar, the find bar, the quick open, the panels, Preferences |
| `tools/mkicons.c` | the build | the icons of the languages (`data/icons/langs`) from their table |
| `data/icons/files/` | `wmedit` | the icons of the other kinds of files, drawn |

What libwings lacks is added to libwings, with its tests, not worked around
here.
