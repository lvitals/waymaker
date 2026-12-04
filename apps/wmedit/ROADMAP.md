# wmedit — roadmap (temporary: removed when every box is checked)

Waymaker's text editor in two modes, from the same text layer:

- `wmed`, the console mode (a terminal);
- `wmedit`, the graphical mode: a libwings program, its own widgets
  (menu bar, text view, scrollers, status bar, find bar, panels); no
  terminal emulation, nothing drawn as cells.

Both with every feature, the text of any size included: a piece table (a
balanced tree of pieces, undo by pieces), a large file mapped and not
read, its lines counted lazily and when idle, the search of a project on
every core.

## Layers

| Layer | Used by | |
|---|---|---|
| `src/core/` | both | the text: piece table, undo, encodings, regular expressions, UTF-8 and the columns of a character, paths |
| `src/lang/` | both | 158 languages, the lexer of lines |
| `src/text/` | both | the documents and what is done to them, with no screen (`text.h`): the rows and columns of the view, the commands at the cursors, selection, edits, indentation, multiple cursors, brackets and blocks, expand selection, jumps, find and replace, word completion, filter, the settings file, the highlighting and the line numbers of the rows shown; the project (`project.h`): its files, its text, the finder, the preview |
| `src/platform/` | both | files, threads, commands run (POSIX) |
| `src/console/` | `wmed` | the terminal (`term.h`): cells, the immediate mode widgets, the text area, menus, dialogs, Explorer, the finder's list |
| `src/wings/` | `wmedit` | libwings: the window, the text view (a WMView laid out with a monospaced WMFont), WMMenuBar and WMMenu, WMScroller, the status bar, the find bar, libwings' panels, alerts, file panels and file manager |

What libwings lacks is added to libwings, with its tests (not worked
around in wmedit).

## Phases

### 0. Scaffold
- [x] The features and the layers
- [x] The sources in `apps/wmedit`, with Waymaker's names: `wmed`, `wmedit`, `~/.config/waymaker/wmedit/settings.json`
- [x] No Help menu (File, Edit, View)
- [x] Makefile (POSIX make, as wterm's)
- [x] Theme setting: System, Light, Dark (`"theme"`), in the View menu
- [x] Test of the text: load, edit, undo, redo, save; a 5 GB file mapped, read at its end, edited
- [x] README; catalog for translations (po/, made into src/wings/catalog.c by libwings' po2c)

### 1. libwings
- [x] WMMenuBar: the titles of a window's menus in a row, each opening its WMMenu; Alt+letter, F10, Left and Right from menu to menu, the pointer moving across the bar with a menu open
- [x] WMMenu: shortcuts shown at the right of the entries, check marks (indicators) as the View options need (already in libwings); Left/Right past its edges told to the bar (WMSetMenuEdgeAction)
- [x] Tests of both (test_desktop: testMenuBar)

### 2. The text layer (`src/text/`), out of the console's code
- [x] The documents (open, save, close, reload, reopen in an encoding, untitled), the project's folder and root
- [x] The commands on a document with no screen: moves (characters, words, lines, Home to the indentation), selection, typing, overtype, Enter keeping the indentation, Backspace taking it, Tab and Shift+Tab on lines, delete to line start/end, move lines, cut/copy/paste (a whole line without a selection), undo/redo, select all/line
- [x] Visual rows (word wrap) laid out in columns of a monospaced font, given the width: shared by both modes
- [x] Multiple cursors, matching brackets and blocks, expand/shrink selection, mark, go to line:column, go back/forward
- [x] Search and replace (match case, whole word, regex, `$1`..`$9`), complete word, filter through a command
- [x] The settings file (every View and Find option, numbers, font, theme)
- [x] The project: open file in project (fuzzy), search in project (threads)
- [x] Tests of the commands, each with no screen (`tests/test_text.c`)

### 3. The console mode (`wmed`) on the text layer
- [x] `src/console/`: the terminal, the cells, the widgets, the menus, the dialogs, the Explorer, the finder, the status bar
- [x] Everything as it was; the tests pass; runs in a terminal (typing, saving, menus, more cursors, find, the finder)
- [x] The window's leftovers out of the console: zoom, font, `term_lower`, `-f`; no About (no Help menu)

### 4. The graphical mode (`wmedit`), libwings
- [x] The window: WMMenuBar (File, Edit, View, with mnemonics: WMSetMenuItemMnemonic), the text view, the status bar; the title, the app id (the icon: phase 5)
- [x] The text view (a widget of its own on WMView): lines painted with a monospaced WMFont, syntax colours of the theme, line numbers (relative too), current line, matching brackets, indent guides, tabs, line ends, end of file, ruler, word wrap, the cursor blinking, the selection, multiple cursors
- [x] WMScroller vertical and horizontal; the wheel, Shift+wheel, Ctrl+wheel (zoom)
- [x] Keys: every shortcut of the menus, as libwings' events; the mouse: click, double, triple, drag past the edges, Alt+click, middle button (primary selection), right button (a WMMenu: Cut, Copy, Paste, Select All, Find)
- [x] Clipboard and primary selection of libwings
- [x] Status bar: language, LF/CRLF, encoding, project, indentation (buttons, a WMMenu of tabs/spaces and widths), line:column, OVR, modified, name
- [x] Find bar: WMTextFields, switches (Match Case, Whole Word, Use Regex), Replace, Replace All, Close
- [x] Open File, Save As, Open Project Folder: libwings' file panels; overwrite asked
- [x] ~~Explorer (Ctrl+E): libwings' file manager at the project's folder~~ replaced by the side bar below
- [x] Open File in Project, Search in Project: a panel with a WMList and a preview (previewview.c)
- [x] Go to Line, Go to File, Filter, Encodings, Unsaved Changes, errors, reload: libwings panels and alerts
- [x] Complete Word: a list at the cursor
- [x] In text/settings.c for Preferences: settings_set_font, settings_set_tab_width, settings_set_expand_tabs, settings_set_ruler, settings_option/settings_set_option (tested in test_text)
- [x] Preferences (`src/wings/prefs.c`): a panel of the window (its zoom), libwings' controls: theme, font with WMFontPanel (its size), ruler, tab width, insert spaces, the options of the text, the Explorer shown and its side; each change at once, kept; Settings File opens the file (testPrefs)
- [x] Menus: theme icons on the main items (New, Open, Save, Close, Exit, Undo, Cut, Copy, Paste, Find, Go to...), what is reached for less in submenus (Edit: Selection, Delete, Mark, Indentation; View: Show, Highlight, Theme) so that each menu fits a screen
- [x] Zoom: libwings' zoom of the window, all of it (the text, the menu bar, the menus opened from it, the status bar, the find bar); Zoom In, Zoom Out, Actual Size in the View menu, Ctrl + - 0 wherever the focus is, Ctrl and the wheel; kept ("zoom", percent). "font_size" is the size of the text alone (Preferences)
- [x] The wheel and the scrollers move the view alone: the view is not brought back to the cursor after them (only what moves the cursor moves it)
- [x] Status bar buttons: lit while held, the text not moved (a pushed relief wrapped it)
- [x] File > Open: the panel's names freed once (a double free); no title passed as the proposed name (Open, Save As, Open Project Folder)
- [x] The Explorer's tree and what it does to files in the text layer (`src/text/tree.c`, project.h: tree_*, fs_*), tested in test_text
- [x] wmed's Explorer (console/explorer.c) on tree.c: its own copy of that code removed
- [x] Explorer as a side bar (`src/wings/sidebar.c`; File > Explorer, checked: shown), as VS Code's: the project's tree (folders opened and closed, a click opens a file), a search field, the context menu of wmed's Explorer (Open, Set as Project Folder, New File, New Folder, Cut, Copy, Paste, Rename, Move to Trash, Delete Permanently, Collapse All, Properties; also Copy To, Move To, Copy Path, Copy Relative Path, Reveal Active File, Show Hidden Files, Explorer at the Right) and its keys (Enter, Left/Right, F2, Del, Shift+Del, Ctrl+X/C/V, Menu); the active file revealed; its width dragged (a WMSplitView; WMSetSplitViewSubviewSize keeps it as the window is resized); at the left or the right; kept ("explorer", "explorer_side", "explorer_width"); tested in test_wings (testExplorer)
- [x] wmedit's own vector icons (SVG) for the file types and the languages: a badge of each language (its colour, its short name drawn as paths, made by a tool of the tree from the languages' table), drawn ones for the common kinds (folder, image, archive, Makefile, git, Markdown...): `tools/mkicons` writes data/icons/langs (made by `make`, not kept in git), data/icons/files has the drawn ones (folder, open folder, file, image, archive, audio, video, PDF, font, git, lock, licence, binary, config); `src/wings/icons.c` chooses one by the name alone (lang_by_name: no file read)
- [x] Theme: System (Waymaker's theme, followed as it changes), Light, Dark
- [x] Tests (headless backend: tests/test_wings.c): File > Open through the panel, the menus' groups, the zoom
- [x] Status bar menus open over their button at any zoom (WMPopUpMenuAbove in libwings; the menu bar's menus under their title too), tested in libwings and test_wings (testStatusBar)
- [x] The theme on the whole window: Light and Dark lay the editor's colours over libwings' palette and Window Maker's menu style (WMSetUDGlobalOverrides, no file written); System leaves the desktop's (testTheme)
- [x] Panels keep the zoom of their window when resized, and follow it (libwings: wwindow.c, testPanelZoom)
- [x] Open File in Project, Search in Project: docked at the top of the window over the editor (not a window), sized to the window and to the results, the count beside the query, icons, the name then its folder; closes when the focus leaves it (testQuickOpen)
- [x] The side bar as an editor's: an EXPLORER heading, the project's row (bold, closed by a click), chevrons for the folders, icons in their place for the files, guides, what .gitignore leaves out dimmer (the repository's rules above the project too: struct ignore of walk.c, tree.c's ignored); the icons glyphs without a page
- [x] Open Project Folder: the folder chosen is the project's root (not the repository above it), the Explorer shown with it
- [x] More tests: Go to Line (an error said too), Filter Through Command, File Changed, Encoding, Go to File (testDialogs)
- [x] The side bar: the search field in a margin, the heading small; the divider a line (WMSetSplitViewThinDividers), the resize cursor over it (libwings, testSplitView)

### 5. Waymaker
- [x] `wmedit.desktop` (text/plain and the source types), its icon (data/wmedit.svg)
- [x] The default text editor of Waymaker (waymaker-mimeapps.list, wmfiles'), built, tested and installed by Waymaker's `make`, `make check`, `make install`
- [x] Install the icons (data/icons/files and langs) in $(PREFIX)/share/waymaker/wmedit/icons, built with `-DWMEDIT_DATA=$(PREFIX)/share/waymaker/wmedit` (icons.c looks beside the program first)
- [x] Translations (de, es, fr, he, ja, pt_BR)
- [x] README; this file removed (left for the last commit: README.md has what stays of it)
