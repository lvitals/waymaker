# 4. Widgets

Every widget is created with its parent and added to a box (see
[chapter 3](03-windows-and-layout.md)). Getters marked *new* return a copy
the caller frees with `wfree`.

## Label — `WMLabel`

Text, an image, or both; optionally wrapped and selectable.

```c
WMLabel *l = WMCreateLabel(parent);
WMSetLabelText(l, _("Folder:"));
WMSetLabelWraps(l, True);                 /* several lines at the width it gets */
WMSetLabelTextAlignment(l, WACenter);     /* WALeft, WACenter, WARight */
```

| Function | Purpose |
|---|---|
| `WMSetLabelText`, `WMGetLabelText` | the text (the getter returns the label's own) |
| `WMSetLabelFont`, `WMGetLabelFont`, `WMSetLabelTextColor` | look |
| `WMSetLabelImage`, `WMGetLabelImage`, `WMSetLabelImagePosition` | an image: `WIPImageOnly`, `WIPLeft`, `WIPRight`, `WIPAbove`, `WIPBelow`, `WIPOverlaps` |
| `WMSetLabelRelief` | `WRFlat`, `WRSunken`, `WRRaised`, `WRGroove`, `WRRidge`... |
| `WMSetLabelWraps`, `WMGetLabelTextHeight(l, width)` | wrapping and the height it takes |
| `WMSetLabelSelectable`, `WMGetLabelSelectable`, `WMGetLabelSelectedText` (*new*), `WMSelectLabelText` | text that can be chosen with the pointer and copied with Ctrl C |

## Frame — `WMFrame`

A titled border around a group of widgets.

```c
WMFrame *f = WMCreateFrame(content);
WMSetFrameTitle(f, _("Appearance"));
WMSetFrameRelief(f, WRGroove);
WMBox *inside = WMCreateColumnBox(f);
WMSetViewExpandsToParent(WMWidgetView(inside), WMPanelMargin, WMPanelMargin, WMPanelMargin, WMPanelMargin);
```

Also: `WMSetFrameTitlePosition` (`WTPAtTop`, `WTPAboveTop`, ...,
`WTPNoTitle`), `WMSetFrameTitleColor`, `WMGetFrameTitle`. A frame filled by a
box measures itself from the box.

## Button — `WMButton`

```c
WMButton *b = WMCreateButton(parent, WBTMomentaryPush);
WMSetButtonText(b, _("Apply"));
WMSetButtonAction(b, apply, app);
```

Types (`WMButtonType`):

| Type | What it is |
|---|---|
| `WBTMomentaryPush` | a push button |
| `WBTPushOnPushOff`, `WBTToggle`, `WBTOnOff` | stays pressed until pressed again |
| `WBTSwitch` | a check box with its text: an option of a dialog, items of a set |
| `WBTSlideSwitch` | a switch (the knob that slides) with its text: a setting that takes effect at once; wider than the check box |
| `WBTRadio` | a radio button (group them with `WMGroupButtons`) |
| `WBTTriState` | a check box with a mixed state (`WMSetButtonSelected(b, -1)`) |
| `WBTMomentaryChange`, `WBTMomentaryLight` | change their image or light while pressed |

`WMCreateCustomButton(parent, mask)` combines the behaviour bits
(`WBBSpringLoadedMask`, `WBBPushInMask`, `WBBPushLightMask`,
`WBBStateLightMask`...).

| Function | Purpose |
|---|---|
| `WMSetButtonText`, `WMSetButtonAltText`, `WMGetButtonText` | caption (alt: while pressed/selected) |
| `WMSetButtonImage`, `WMSetButtonAltImage`, `WMSetButtonImagePosition` | images |
| `WMSetButtonImageDefault` | the return arrow at its right: the default button of a dialog |
| `WMSetButtonFont`, `WMSetButtonTextAlignment`, `WMSetButtonTextColor`, `WMSetButtonAltTextColor`, `WMSetButtonDisabledTextColor` | look |
| `WMGetButtonPreferredWidth` | the width its caption needs |
| `WMSetButtonSelected`, `WMGetButtonSelected` | state (1, 0, -1 mixed) |
| `WMSetButtonEnabled`, `WMGetButtonEnabled`, `WMSetButtonImageDimsWhenDisabled` | enabling |
| `WMSetButtonBordered` | without border (a toolbar icon) |
| `WMSetButtonTag`, `WMGetButtonTag` | an integer of the program's |
| `WMGroupButtons(first, other)` | radio group |
| `WMPerformButtonClick` | click from the program |
| `WMSetButtonContinuous`, `WMSetButtonPeriodicDelay` | repeat the action while held |
| `WMSetButtonKeyEquivalent(b, keysym, mods)` | a key clicks it (`WK_Escape` for Cancel) |

Radio buttons:

```c
WMButton *a = WMCreateButton(row, WBTRadio), *b = WMCreateButton(row, WBTRadio);
WMSetButtonText(a, _("List"));
WMSetButtonText(b, _("Grid"));
WMGroupButtons(a, b);
WMSetButtonSelected(a, True);
```

## Text field — `WMTextField`

A single line of editable text.

```c
WMTextField *f = WMCreateTextField(row);
WMSetTextFieldPlaceholder(f, _("Search"));
char *text = WMGetTextFieldText(f);   /* new */
wfree(text);
```

| Function | Purpose |
|---|---|
| `WMSetTextFieldText`, `WMGetTextFieldText` (*new*), `WMInsertTextFieldText`, `WMDeleteTextFieldRange` | content |
| `WMSetTextFieldPlaceholder`, `WMGetTextFieldPlaceholder` | dimmed hint while empty |
| `WMSetTextFieldSecure` | a password field |
| `WMSetTextFieldEditable`, `WMGetTextFieldEditable` | read only |
| `WMSetTextFieldIcon(f, WTFIconStart/WTFIconEnd, pixmap, action, data)` | an icon inside (a magnifier, a "show password" eye), clickable with an action |
| `WMSelectTextFieldRange`, `WMGetTextFieldSelectedRange` | selection (`wmkrange(start, count)`) |
| `WMSetTextFieldCursorPosition`, `WMGetTextFieldCursorPosition` | the cursor |
| `WMSetTextFieldAlignment`, `WMSetTextFieldFont`, `WMGetTextFieldFont`, `WMSetTextFieldBordered`, `WMSetTextFieldBeveled` | look |
| `WMSetTextFieldNextTextField`, `WMSetTextFieldPrevTextField` | Tab order between fields |
| `WMSetTextFieldDelegate`, `WMGetTextFieldDelegate` | editing callbacks |

Reacting to typing and to Return:

```c
static void changed(WMTextFieldDelegate *self, WMNotification *n)
{
	App *app = self->data;
	/* the text changed */
}

static void ended(WMTextFieldDelegate *self, WMNotification *n)
{
	if ((intptr_t)WMGetNotificationClientData(n) == WMReturnTextMovement)
		search(self->data);
}

static WMTextFieldDelegate delegate = { NULL, NULL, changed, ended, NULL, NULL };
...
delegate.data = app;
WMSetTextFieldDelegate(field, &delegate);
```

Or observe `WMTextDidChangeNotification` with the field as object.

## Pop-up button — `WMPopUpButton`

A choice among items (a combo), or a pull-down menu of actions.

```c
WMPopUpButton *p = WMCreatePopUpButton(row);
WMAddPopUpButtonItem(p, _("Small"));
WMAddPopUpButtonItem(p, _("Large"));
WMSetPopUpButtonSelectedItem(p, 0);
WMSetPopUpButtonAction(p, sizeChosen, app);
int chosen = WMGetPopUpButtonSelectedItem(p);
```

| Function | Purpose |
|---|---|
| `WMAddPopUpButtonItem`, `WMInsertPopUpButtonItem`, `WMRemovePopUpButtonItem` | items (each a `WMMenuItem`) |
| `WMSetPopUpButtonSelectedItem`, `WMGetPopUpButtonSelectedItem`, `WMSelectPopUpButtonNextItem`, `WMSelectPopUpButtonPreviousItem` | choice |
| `WMGetPopUpButtonItem` (title), `WMGetPopUpButtonMenuItem`, `WMGetPopUpButtonNumberOfItems` | reading |
| `WMSetPopUpButtonItemEnabled`, `WMGetPopUpButtonItemEnabled`, `WMSetPopUpButtonEnabled`, `WMGetPopUpButtonEnabled` | enabling |
| `WMSetPopUpButtonPullsDown(p, True)`, `WMSetPopUpButtonText` | a pull-down with a fixed caption |
| `WMIsPopUpButtonMenuVisible` | the menu is open |

It is as wide as its longest item.

## List — `WMList`

```c
WMList *list = WMCreateList(content);
WMAddListItem(list, "first");
WMSetListAction(list, chosen, app);          /* a click */
WMSetListDoubleAction(list, opened, app);    /* a double click or Return */
WMAddBoxWidget(content, list, True, True);
```

| Function | Purpose |
|---|---|
| `WMAddListItem` (macro), `WMInsertListItem`, `WMRemoveListItem`, `WMClearList` | items (`WMListItem`: `text`, `clientData`, `selected`, `disabled`...) |
| `WMSortListItems`, `WMSortListItemsWithComparer` | sorting |
| `WMGetListItem`, `WMGetListItems`, `WMGetListNumberOfRows`, `WMFindRowOfListItemWithTitle` | reading |
| `WMSelectListItem`, `WMUnselectListItem`, `WMSelectAllListItems`, `WMUnselectAllListItems`, `WMSetListSelectionToRange`, `WMSelectListItemsInRange` | selection |
| `WMGetListSelectedItem`, `WMGetListSelectedItemRow`, `WMGetListSelectedItems` | the chosen ones |
| `WMSetListAllowMultipleSelection`, `WMSetListAllowEmptySelection` (and getters) | selection rules |
| `WMSetListPosition`, `WMSetListBottomPosition`, `WMGetListPosition`, `WMGetListRowAtY`, `WMGetListItemHeight` | scrolling |
| `WMSetListUserDrawProc`, `WMSetListUserDrawItemHeight`, `WMListItemTextColor` | rows drawn by the program |
| `WMSetListFlat` | no border, rows edge to edge (a sidebar) |
| `WMBeginListUpdate`, `WMEndListUpdate`, `WMSetListItemKey(item, key)` | made again from the program's data, the selection and the scroll kept |

A list made again from the program's data (a refresh, a change seen) keeps
what was chosen and where it was scrolled. Between `WMBeginListUpdate` and
`WMEndListUpdate` it is cleared and filled as usual; at the end the rows
chosen before are chosen again where they are now, known by their key when
they have one, else by their `clientData`, else by their text. One
`WMListSelectionDidChangeNotification` is posted, only if the selection
changed. The program's own array stays the model:

```c
WMBeginListUpdate(list);
WMClearList(list);
for (i = 0; i < n; i++)
	WMSetListItemKey(WMAddListItem(list, net[i].name), net[i].uuid);   /* the name may change */
WMEndListUpdate(list);
```

A key, when set, decides alone: a row whose key is gone is not replaced by
another with the same text.


Rows drawn by the program get their background (and the selection) already
painted; the procedure draws the content:

```c
static void drawRow(WMList *l, int index, WMPainter *p, char *text, int state, WMRect *r)
{
	WMScreen *scr = WMWidgetScreen(l);
	WMColor *ink = WMListItemTextColor(scr, state);   /* right for selected rows */
	WMFont *font = WMDefaultSystemFont(scr);

	WMPaintPixmap(p, iconOf(index), r->pos.x + 4, r->pos.y + 2);
	WMPaintString(p, font, ink, r->pos.x + 28, r->pos.y + 4, text, (int)strlen(text));
	WMReleaseFont(font);
	WMReleaseColor(ink);
}
WMSetListUserDrawProc(list, drawRow);
WMSetListUserDrawItemHeight(list, 24);
```

## Browser — `WMBrowser`

Columns of lists for a hierarchy (a file browser in columns). A delegate fills each
column when it is needed:

```c
static void fillColumn(WMBrowserDelegate *self, WMBrowser *b, int column, WMList *list)
{
	char *path = WMGetBrowserPathToColumn(b, column);   /* new */
	/* WMInsertBrowserItem(b, column, -1, name, isFolder) for each entry */
	wfree(path);
}
static WMBrowserDelegate delegate = { NULL, fillColumn, NULL, NULL, NULL };

WMBrowser *b = WMCreateBrowser(content);
WMSetBrowserDelegate(b, &delegate);
WMSetBrowserPathSeparator(b, "/");
WMLoadBrowserColumnZero(b);
```

Other functions: `WMSetBrowserPath`, `WMGetBrowserPath` (*new*),
`WMGetBrowserPaths`, `WMSetBrowserAction`, `WMSetBrowserDoubleAction`,
`WMGetBrowserSelectedItemInColumn`, `WMGetBrowserSelectedColumn`,
`WMGetBrowserSelectedRowInColumn`, `WMGetBrowserListInColumn`,
`WMSetBrowserMaxVisibleColumns`, `WMSetBrowserTitled`,
`WMSetBrowserColumnTitle`, `WMSetBrowserTitleFont`,
`WMSetBrowserAllowMultipleSelection`, `WMSetBrowserAllowEmptySelection`,
`WMSetBrowserHasScroller`, `WMScrollBrowserToColumn`, `WMSortBrowserColumn`,
`WMAddBrowserColumn`, `WMRemoveBrowserItem`.

## Scroll view and scroller

`WMScrollView` shows a larger view through a window with scrollers:

```c
WMScrollView *sv = WMCreateScrollView(content);
WMSetScrollViewHasVerticalScroller(sv, True);
WMSetScrollViewContentView(sv, WMWidgetView(bigThing));
WMSetScrollViewRelief(sv, WRSunken);
WMAddBoxWidget(content, sv, True, True);
```

Also `WMResizeScrollViewContent`, `WMGetScrollViewVisibleRect`,
`WMScrollViewScrollPoint`, `WMSetScrollViewLineScroll`,
`WMSetScrollViewPageScroll`, `WMGetScrollViewHorizontalScroller`,
`WMGetScrollViewVerticalScroller`.

The scrollers of lists, scroll views, texts and browsers are placed as
the system's (WPrefs, Windows): at the right or the left
(`ScrollerPosition`), thin over the content and shown when the pointer
comes or the content scrolls, or always in their own column
(`ScrollerVisibility`); they move as soon as these change.

`WMScroller` alone: `WMSetScrollerParameters(s, value, knobProportion)`,
`WMGetScrollerValue`, `WMGetScrollerKnobProportion`, `WMGetScrollerHitPart`,
`WMSetScrollerAction`, `WMSetScrollerArrowsPosition`, `WMSetScrollerStyle`
(`WSClassicStyle` or `WSModernStyle`), `WMSetDefaultScrollerStyle`,
`WMSetScrollerOverlay`, `WMFlashScroller`, `WMSetScrollerFadeTimes`,
`WMSetScrollerThickness`, `WMSetScrollerColors`. `WMScrollerWidth` is 20.
The system's scroll bars (WPrefs): `WMGetDefaultScrollerStyle`,
`WMDefaultScrollersOnLeft`, `WMDefaultScrollersAlwaysShown`, and
`WMScrollerDefaultsDidChangeNotification` when they change.

## Slider and progress indicator

```c
WMSlider *s = WMCreateSlider(content);
WMSetSliderMinValue(s, 0);
WMSetSliderMaxValue(s, 100);
WMSetSliderValue(s, 50);
WMSetSliderContinuous(s, True);          /* the action while dragging */
WMSetSliderAction(s, moved, app);
```

Also `WMGetSliderValue`, `WMGetSliderMinValue`, `WMGetSliderMaxValue`,
`WMSetSliderKnobThickness`, `WMSetSliderImage`. A slider is vertical when
it is taller than wide.

`WMSetSliderDetent(s, 64)` marks a value that stands out (the default): a faint
line on the track, where a knob dragged over it holds for a few pixels.
`WMRemoveSliderDetent` takes it away.

```c
WMProgressIndicator *p = WMCreateProgressIndicator(row);
WMSetProgressIndicatorMinValue(p, 0);
WMSetProgressIndicatorMaxValue(p, 1000);
WMSetProgressIndicatorValue(p, 250);
```

## Color well — `WMColorWell`

A swatch that opens the color panel and takes colors dropped on it:
`WMCreateColorWell`, `WMSetColorWellColor`, `WMGetColorWellColor`,
`WMSetColorWellAction`, `WMSetColorWellBordered`.

## Tab view — `WMTabView`

```c
WMTabView *tabs = WMCreateTabView(content);
WMFrame *page = WMCreateFrame(content);
WMSetFrameRelief(page, WRFlat);
WMAddTabViewItemWithView(tabs, WMWidgetView(page), 0, _("General"));
WMAddBoxWidget(content, tabs, True, True);
```

| Function | Purpose |
|---|---|
| `WMCreateTabViewItem(id, label)`, `WMCreateTabViewItemWithIdentifier`, `WMSetTabViewItemView`, `WMAddItemInTabView`, `WMInsertItemInTabView`, `WMRemoveTabViewItem`, `WMDestroyTabViewItem` | pages |
| `WMSelectTabViewItem`, `WMSelectTabViewItemAtIndex`, `WMSelectFirstTabViewItem`, `WMSelectLastTabViewItem`, `WMSelectNextTabViewItem`, `WMSelectPreviousTabViewItem`, `WMGetSelectedTabViewItem` | choosing |
| `WMGetTabViewItemCount`, `WMGetTabViewItemAtIndex`, `WMTabViewItemAtPoint`, `WMGetTabViewItemIdentifier`, `WMSetTabViewItemLabel`, `WMGetTabViewItemLabel`, `WMGetTabViewItemView`, `WMSetTabViewItemEnabled` | items |
| `WMSetTabViewType` (`WTTopTabsBevelBorder`, `WTTopTabsUnderline`, `WTNoTabsBevelBorder`, `WTNoTabsLineBorder`, `WTNoTabsNoBorder`), `WMSetDefaultTabViewType(scr, type)` | look |
| `WMSetTabViewSeparators`, `WMSetTabViewFont`, `WMSetTabViewEnabled`, `WMGetTabViewTabHeight`, `WMGetTabViewContentSize` | details |
| `WMSetTabViewDelegate` | `shouldSelectItem`, `willSelectItem`, `didSelectItem`, `didChangeNumberOfItems` |

## Split view — `WMSplitView`

Panes separated by draggable dividers: `WMCreateSplitView`,
`WMSetSplitViewVertical`, `WMAddSplitViewSubview(split, view)`,
`WMRemoveSplitViewSubview`, `WMRemoveSplitViewSubviewAt`,
`WMGetSplitViewSubviewsCount`, `WMGetSplitViewSubviewAt`,
`WMAdjustSplitViewSubviews`, `WMSetSplitViewConstrainProc` (minimum and
maximum of each pane), `WMSetSplitViewResizeSubviewsProc`,
`WMGetSplitViewDividerThickness`.

## Text — `WMText` and ruler — `WMRuler`

A multi-line text editor and viewer, with fonts, colors, images and
embedded widgets in blocks.

```c
WMText *t = WMCreateText(content);
WMSetTextHasVerticalScroller(t, True);
WMSetTextEditable(t, False);                 /* a viewer */
WMAppendTextStream(t, "Release notes\n...");
WMAddBoxWidget(content, t, True, True);
char *all = WMGetTextStream(t);              /* new */
```

| Group | Functions |
|---|---|
| content | `WMAppendTextStream`, `WMPrependTextStream`, `WMClearText`, `WMGetTextStream`, `WMGetTextSelectedStream`, `WMGetTextObjects`, `WMGetTextSelectedObjects` |
| blocks | `WMCreateTextBlockWithText`, `WMCreateTextBlockWithPixmap`, `WMCreateTextBlockWithObject`, `WMAppendTextBlock`, `WMPrependTextBlock`, `WMRemoveTextBlock`, `WMDestroyTextBlock`, `WMSetTextBlockProperties`, `WMGetTextBlockProperties` |
| look | `WMSetTextDefaultFont`, `WMSetTextDefaultColor`, `WMSetTextForegroundColor`, `WMSetTextBackgroundColor`, `WMSetTextBackgroundPixmap`, `WMSetTextRelief`, `WMSetTextAlignment`, `WMSetTextUsesMonoFont` |
| behaviour | `WMSetTextEditable`, `WMSetTextIgnoresNewline`, `WMSetTextIndentNewLines`, `WMSetTextHasHorizontalScroller`, `WMSetTextHasVerticalScroller`, `WMSetTextHasRuler`, `WMShowTextRuler`, `WMSetTextDelegate` |
| selection and search | `WMSelectTextRange`, `WMGetTextSelectedRange`, `WMGetTextInsertionPoint`, `WMSetTextInsertionPoint`, `WMSetTextSelectionFont`, `WMSetTextSelectionColor`, `WMSetTextSelectionUnderlined`, `WMFindInTextStream`, `WMReplaceTextSelection` |
| speed | `WMFreezeText` / `WMThawText` around many changes; `WMScrollText`, `WMPageText` |

The ruler (`WMCreateRuler`, `WMSetRulerMargins`, `WMGetRulerMargins`,
`WMSetRulerUnits`, `WMSetRulerOffset`, `WMSetRulerMoveAction`,
`WMSetRulerReleaseAction`) edits margins and tab stops (`WMRulerMargins`).

## Drawing area

`WMCreateDrawingArea(parent)` is an empty widget the program paints, laid
out by boxes at `WMSetWidgetPreferredSize`. See
[chapter 6](06-drawing.md#custom-widgets) and `examples/dial.c`.

## Other widgets

| Widget | Header | Chapter |
|---|---|---|
| `WMMenu`, `WMMenuEditor` | `WINGs.h` | [5](05-menus-and-panels.md) |
| `WMScreenMap` (monitors and windows to choose) | `WScreenMap.h` | [9](09-desktop-and-system.md#screen-capture) |
| `WMKeyboardView` (an on-screen keyboard in a window) | `WVirtualKeyboard.h` | [9](09-desktop-and-system.md#on-screen-keyboard) |
| Network and Bluetooth settings embedded in a frame | `WNetPanel.h`, `WBtPanel.h` | [9](09-desktop-and-system.md) |

## Balloons (tooltips)

```c
WMSetBalloonTextForView(_("Show hidden files"), WMWidgetView(button));
```

Screen-wide: `WMSetBalloonEnabled`, `WMSetBalloonDelay`, `WMSetBalloonFont`,
`WMSetBalloonTextColor`, `WMSetBalloonTextAlignment`, `WMIsBalloonVisible`.
