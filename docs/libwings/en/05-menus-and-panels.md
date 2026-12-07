# 5. Menus and panels

## Menus — `WMMenu`

Menus in the look of Window Maker: a title bar, raised entries, icons at the
left, submenus to the right, a tear-off copy that stays on the screen. They
are popups: shown, they take the pointer until an entry is picked or the menu
is closed.

```c
WMMenu *menu = WMCreateMenu(scr, _("File"));        /* NULL title: no title bar */
WMMenuItem *open = WMAddMenuItem(menu, _("Open..."), openFile, app);
WMSetMenuItemShortcut(open, "Ctrl+O");      /* the text at its right: the program binds the key itself */
WMSetMenuItemIconName(menu, open, "document-open");
WMAddMenuSeparator(menu);

WMMenu *recent = WMCreateMenu(scr, _("Recent"));
WMAddMenuSubmenu(menu, _("Recent"), recent);        /* destroyed with menu */

/* a right click */
WMPopUpMenuAtPoint(menu, WMWidgetView(win), event->x_root, event->y_root);
```

### Showing a menu

| Function | Purpose |
|---|---|
| `WMPopUpMenu(menu, owner, x, y)`, `WMPopUpMenuFromView` | at screen coordinates (top left) |
| `WMPopUpMenuAtPoint(menu, owner, x, y)` | centered under a click, whole on its monitor |
| `WMPopUpMenuForKeyboard` | opened from the keyboard, the first entry selected |
| `WMCloseMenu`, `WMIsMenuVisible`, `WMGetMenuView`, `WMGetMenuSize` | state |

### Entries

| Function | Purpose |
|---|---|
| `WMAddMenuItem(menu, title, action, data)` | an entry; the action gets the item as widget |
| `WMAddMenuSubmenu`, `WMAddMenuSeparator` | structure |
| `WMGetMenuItemCount`, `WMGetMenuItemAt`, `WMRemoveMenuItemAt`, `WMRemoveAllMenuItems` | editing |
| `WMSetMenuItemTitle`, `WMSetMenuItemEnabled` | the entry |
| `WMSetMenuItemShortcut`, `WMSetMenuItemShortcutModifierMask` | the shortcut shown at its right (text and modifiers); binding the key is the program's |
| `WMSetMenuItemIconName(menu, item, name)`, `WMSetMenuItemPixmap` | its icon (theme name or file) |
| `WMSetMenuItemState`, `WMSetMenuShowsIndicators(menu, True)` | a check mark (1) or square (2) column |
| `WMSetMenuItemOnStatePixmap`, `...OffStatePixmap`, `...MixedStatePixmap` | pictures of the states |
| `WMSetMenuItemRepresentedObject`, `WMGetMenuItemRepresentedObject` | a pointer of the program's |
| `WMPerformMenuItem` | runs an entry as if picked |
| `WMMenuChanged(menu)` | after changing entries of a shown or torn off menu |

### Behaviour

| Function | Purpose |
|---|---|
| `WMSetMenuFillAction(menu, fill, data)` | called each time before the menu shows: make the entries then (a list of open windows) |
| `WMSetMenuModifiers`, `WMSetMenuRefillsOnModifiers` | entries that change while Shift is held |
| `WMSetMenuCloseAction` | told when it closes |
| `WMTearOffMenu`, `WMIsMenuTornOff`, `WMGetTornOffCopy`, `WMSetMenuTearOffAction` | torn off copies |
| `WMGetTornOffMenusState`, `WMRestoreTornOffMenus` | save and restore them |
| `WMSetMenusTearOffInside(scr, True)` | torn off menus kept inside the program's one window (a kiosk, a login screen) |
| `WMSetMenuFonts`, `WMSetMenuDefaultFonts`, `WMSetMenuIconSize` | look (by default the session's menu style) |
| `WMSetMenuBehaviour(wrapInside, scrollable, speed, alignSubmenus, viKeys)` | Window Maker's menu preferences, for every menu |

### Menus from a description

A menu can be read from a property list in the format of Window Maker's root
menu:

```
("Tools",
  ("Terminal", SHORTCUT, "Control+T", ICON, "utilities-terminal", EXEC, "wterm"),
  ("Applications", APPLICATIONS_MENU),
  SEPARATOR,
  ("Exit", EXIT))
```

```c
static void run(const char *command, const char *parameter, void *data)
{
	/* EXEC, SHEXEC, EXIT... come here */
}
static const WMMenuCommands commands = { run, NULL, NULL };

WMMenu *m = WMCreateMenuFromFile(scr, path, &commands);
```

`WMCreateMenuFromPropList` takes the parsed list; `WMReadMenuDescription`
reads either file format for an editor; `WMForEachMenuShortcut` walks the
shortcuts; `OPEN_MENU` reads a file, a folder or the output of a command.

### The applications menu

```c
WMMenu *apps = WMCreateApplicationsMenu(scr, _("Applications"));
```

The installed programs by category, with their icons; picking one launches it.

### Editing menus

`WMMenuEditor` shows menus where they are drawn, as WPrefs' menu editor:
`WMCreateMenuEditor`, `WMSetMenuEditorMenu`, `WMMenuEditorSelect`,
`WMGetMenuEditorSelectedMenu`, `WMGetMenuEditorSelectedIndex`,
`WMSetMenuEditorSelectAction`, `WMSetMenuEditorMoveAction`,
`WMSetMenuEditorAcceptAction`, `WMMenuEditorRefresh`. The icon an entry of a
menu file shows: `WMSetMenuItemIconForCommand`, `WMMenuEntryIconName`.

## Alert panels

```c
int WMRunAlertPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *msg,
                    const char *defaultButton, const char *alternateButton, const char *otherButton);
```

A modal question: returns `WAPRDefault` (the default button or Return),
`WAPRAlternate` (Escape or the second button), `WAPROther`. Buttons given as
`NULL` are not shown.

```c
if (WMRunAlertPanel(scr, win, _("Delete Permanently?"),
                    _("The 12 items chosen will be deleted for good."),
                    _("Delete"), _("Cancel"), NULL) == WAPRDefault)
	deleteThem();
```

Without a modal loop, the answer comes to a function and the panel is
destroyed after it:

```c
static void answered(WMAlertPanel *panel, int result, void *data)
{
	if (result == WAPRDefault)
		deleteThem(data);
}
WMShowAlertPanel(scr, win, title, msg, _("Delete"), _("Cancel"), NULL, answered, app);
```

`WMCreateAlertPanel` returns the panel to adjust before showing it
(`panel->win`, `panel->defBtn`...; `WMSetAlertPanelIconName(panel,
"dialog-warning")`); run it with `WMRunModalLoop` and free it with
`WMDestroyAlertPanel`.

## Input panels

```c
char *name = WMRunInputPanel(scr, win, _("Rename"), _("New name:"), old,
                             _("Rename"), _("Cancel"));   /* new, NULL if cancelled */
```

`WMShowInputPanel(..., done, data)` is the non-modal variant (`done` gets the
text, `NULL` when cancelled); `WMCreateInputPanel` / `WMDestroyInputPanel`
give the panel to adjust (`panel->text` is the field).

## Generic panels

A panel with the header, buttons and a content area of the program's own:

```c
WMGenericPanel *g = WMCreateGenericPanel(scr, win, _("Options"), _("Apply"), _("Cancel"));
WMBox *box = WMCreateColumnBox(g->content);
WMSetViewExpandsToParent(WMWidgetView(box), 0, 0, 0, 0);
/* widgets in box */
WMMapWidget(g->win);
WMRunModalLoop(scr, WMWidgetView(g->win));
if (g->result == WAPRDefault)
	apply();
WMDestroyGenericPanel(g);
```

## File panels

```c
WMOpenPanel *op = WMGetOpenPanel(scr);
WMSetFilePanelCanChooseFiles(op, True);
WMSetFilePanelCanChooseDirectories(op, False);
WMSetFilePanelAllowsMultipleSelection(op, True);
char *types[] = { "png", "jpg", NULL };        /* extensions, any case; NULL: every file */
char *pictures = WMUserDirectory("PICTURES", "Pictures");   /* new */
if (WMRunModalFilePanelForDirectory(op, win, pictures, NULL, types)) {
	WMArray *files = WMGetFilePanelFileNames(op);           /* new array of new strings */
	/* ... */
	WMFreeArray(files);
}
wfree(pictures);
```

`WMGetSavePanel(scr)` asks a name to save under (`WMSetFilePanelFileName`
gives the initial one; `WMGetFilePanelFileName` the chosen path, *new*).

| Function | Purpose |
|---|---|
| `WMSetFilePanelDirectory`, `WMGetFilePanelDirectory` | the folder shown |
| `WMSetFilePanelView(panel, WFPListView/WFPGridView/WFPColumnView)`, `WMSetFilePanelVisibleColumns` | list, icons or columns |
| `WMSetFilePanelShowsHiddenFiles` | dot files |
| `WMSetFilePanelAutoCompletion` | completing the typed name |
| `WMSetFilePanelAccessoryView(panel, view)` | widgets of the program's under the files (an option) |
| `WMSetFilePanelOKButtonText` | the caption of OK |
| `WMFilePanelConfirm`, `WMFilePanelCancel`, `WMFilePanelEditLocation` | from the program |
| `WMGetFilePanelWindow` | its window |
| `WMFreeFilePanel` | when done |

### A file manager window

`WMCreateFileManagerPanel(scr, open, data)` is the window of wmfiles: no OK
nor Cancel, not modal; folders are entered, files opened are given to
`open`. With it come `WMShowFilePanelDirectory`, `WMSetFilePanelSplit` (two
panes), `WMSelectFilePanelPaths`, `WMShowFilePanelProperties`,
`WMShowFilePanelRecentFiles`. Copies, moves and deletions it starts run in
the background, in the "File Operations" window.

### Opening files as a file manager does

```c
WMArray *paths = WMCreateArray(1);
WMAddToArray(paths, "/home/me/report.pdf");
WMOpenFiles(scr, win, paths);          /* by the default program of each type */
WMRunOpenWithPanel(scr, win, paths);   /* asks which program */
WMFreeArray(paths);
WMOpenURI(scr, win, "https://example.org/");   /* by the program of its scheme; file: as WMOpenFiles */
```

## Font panel

```c
WMFontPanel *fp = WMGetFontPanel(scr);
WMSetFontPanelFont(fp, "Sans:pixelsize=14");
WMSetFontPanelAction(fp, fontChosen, app);   /* WMAction2: (panel, data) */
WMShowFontPanel(fp);
...
WMFont *f = WMGetFontPanelFont(fp);          /* retained */
char *name = WMGetFontPanelFontName(fp);     /* new */
```

Also `WMHideFontPanel`, `WMFreeFontPanel`, `WMGetFontPanelWindow`.

## Color panel

```c
WMColorPanel *cp = WMGetColorPanel(scr);
WMSetColorPanelColor(cp, color);
WMSetColorPanelPickerMode(cp, WMWheelModeColorPanel);
WMSetColorPanelAction(cp, colorChosen, app);
WMShowColorPanel(cp);
```

Modes: wheel, gray, RGB, CMYK, HSB, palette, color list. Also
`WMGetColorPanelColor`, `WMGetColorPanelPickerMode`, `WMCloseColorPanel`,
`WMFreeColorPanel`, `WMGetColorPanelWindow`. A `WMColorWell` opens it by
itself.

## Icon chooser

```c
char *icon = WMRunIconChooserPanel(scr, win, _("Choose an Icon"), current);  /* new; "" none; NULL cancelled */
```

The icons of the theme by category, drawn, with a preview.

## Panels for the session

| Function | Header | Purpose |
|---|---|---|
| `WMRunSourceChooser` | `WScreenMap.h` | which monitor or window to share |
| `netpanel_show`, `btpanel_show` | `WNetPanel.h`, `WBtPanel.h` | the network and Bluetooth settings |

See [chapter 9](09-desktop-and-system.md).
