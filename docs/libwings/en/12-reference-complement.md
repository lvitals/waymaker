# 12. Reference complement

The chapters before describe how to use libwings; this one lists the public
names they did not mention, grouped, so that the guide covers the whole API.
The headers stay the reference for each signature.

## Getters of the setters described

Each of these reads back what its `Set` counterpart (described in the
chapters) sets:

| Area | Getters |
|---|---|
| application | `WMGetApplicationName`, `WMApplicationName`, `WMApplicationID` (and `WMSetApplicationName`, which names the defaults domain without initializing) |
| screen | `WMScreenDepth` (always 32), `WMIsWindowDocked` (a dockapp window shown as a Dock tile) |
| views | `WMGetViewOpacity`, `WMRedisplayView`, `WMUnmapView`, `WMDestroyView` |
| browser | `WMGetBrowserFirstVisibleColumn`, `WMGetBrowserMaxVisibleColumns`, `WMGetBrowserNumberOfColumns`, `WMBrowserAllowsEmptySelection`, `WMBrowserAllowsMultipleSelection`, `WMSortBrowserColumnWithComparer` |
| list | `WMListAllowsEmptySelection`, `WMListAllowsMultipleSelection` |
| progress indicator | `WMGetProgressIndicatorValue`, `WMGetProgressIndicatorMinValue`, `WMGetProgressIndicatorMaxValue` |
| scroller, scroll view | `WMGetScrollerOverlay`, `WMGetScrollerStyle`, `WMSetScrollViewHasHorizontalScroller`, `WMCreateScroller` (a scroller alone) |
| split view, tab view | `WMGetSplitViewVertical`, `WMGetTabViewSeparators` |
| text | `WMGetTextDefaultColor`, `WMGetTextDefaultFont`, `WMGetTextEditable`, `WMGetTextIgnoresNewline`, `WMGetTextRulerShown`, `WMGetTextSelectionColor`, `WMGetTextSelectionFont`, `WMGetTextSelectionUnderlined`, `WMGetTextUsesMonoFont`, `WMCreateTextForDocumentType(parent, parser, writer)` (`WMCreateText` is it with no parser) |
| ruler | `WMGetGrabbedRulerMargin`, `WMGetReleasedRulerMargin` (which margin, `WRulerLeft`...), `WMGetRulerOffset`, `WMIsMarginEqualToMargin`, `WMFreeRulerMargins` |
| file panel | `WMGetFilePanelAccessoryView`, `WMGetFilePanelGridView`, `WMSetFilePanelGridView`, `WMGetFilePanelShowsHiddenFiles`, `WMGetFilePanelSplit`, `WMGetFilePanelView` |
| screen map | `WMGetScreenMapChoice`, `WMGetScreenMapMonitorCount`, `WMGetScreenMapWindowCount`, `WMSetScreenMapClickable`, `WMSetScreenMapDoubleAction`, `WMSetScreenMapWindowImageProc` |
| accessibility | `WMGetWidgetAccessibleName` |
| user defaults | `WMSetUDStringForKey`, `WMSetUDFloatForKey` |
| effects | `WMMarkEffectName`, `WMRevealStyleName` |
| keyboard view | `WMGetKeyboardViewKeyboard` (its `WMVirtualKeyboard`) |
| color well | `WSetColorWellBordered` (the old name of `WMSetColorWellBordered`) |

## Menu items one by one

A `WMMenuItem` can be made and read apart from a menu (pop-up buttons hold
them): `WMCreateMenuItem`, `WMCreateMenuItemSeparator`, `WMDestroyMenuItem`,
`WMMenuItemIsSeparator`, `WMSetMenuItemAction`, `WMGetMenuItemAction`,
`WMGetMenuItemData`, `WMGetMenuItemTitle`, `WMGetMenuItemEnabled`,
`WMGetMenuItemState`, `WMGetMenuItemShortcut`,
`WMGetMenuItemShortcutModifierMask`, `WMGetMenuItemPixmap`,
`WMSetMenuItemSubmenu`, `WMGetMenuItemSubmenu`, `WMGetMenuItemHasSubmenu`,
`WMSetMenuItemOffStatePixmap`, `WMGetMenuItemOffStatePixmap`,
`WMSetMenuItemMixedStatePixmap`, `WMGetMenuItemMixedStatePixmap`,
`WMGetMenuItemOnStatePixmap`. Menus: `WMSetMenuTitle`, `WMGetMenuTitle`,
`WMGetMenuScreen`, `WMGetMenuModifiers`, `WMDestroyMenu` (with the submenus
it owns), `WMGetMenuEditorOpenCount`.

## Desktop entries, key by key

`WMDesktopEntryID`, `WMDesktopEntryPath`, `WMDesktopEntryType`,
`WMDesktopEntryGenericName`, `WMDesktopEntryIcon`, `WMDesktopEntryExec`,
`WMDesktopEntryStartupWMClass`, `WMDesktopEntryTerminal`,
`WMDesktopEntryCategories`, `WMDesktopEntryKeywords`,
`WMDesktopEntryKeyFile` (any other key through the key file functions).

## Notifications in detail

`WMCreateNotification(name, object, clientData)`, `WMPostNotification`,
`WMRetainNotification`, `WMReleaseNotification`, `WMGetNotificationName`,
`WMRemoveNotificationObserverWithName(observer, name, object)` (one
observation instead of all of the observer's), `WMGetDefaultNotificationQueue`,
`WMCreateNotificationQueue`, `WMDequeueNotificationMatching`.

## Data, selections and drags

`WMSetData`, `WMGetDataFormat`, `WMGetDataBytesWithLength`,
`WMGetDataBytesWithRange`; `WMCreateSelectionHandler` (text only: the plain
form of `WMCreateSelectionHandlerWithTypes`);
`WMSetViewDragSourceProcs` (the procs without making the view draggable),
`WMGetDragOperationItemType`, `WMGetDragOperationItemText`.

## Windows, screens and panels

| Name | Purpose |
|---|---|
| `WMSetWindowLayout(win, box)` | the box that fills the window (`WMCreateWindowBox` calls it) |
| `WMAddBoxSubviewAtEnd` | a view added from the far end of a box, with limits |
| `WMCreateDockAppWindow`, `WMSetDockAppFollowsPointer` | a dockapp window made by hand (the host of `WDockApp.h` does it) |
| `WMCreateSimpleApplicationScreen` | the same as `WMCreateScreen` (the name WINGs' simple programs used) |
| `WMCreateScaledAlertPanel`, `WMCreateScaledInputPanel` | the panels at WINGs' scale (the same as the plain ones now) |
| `WMRetainFont` | another reference to a font |
| `wmkpoint`, `wmksize`, `wmkrect`, `WMIN`, `WMAX` | small helpers: a point, a size, a rectangle, the least and the most of two |
| `WMDecorationSideColor`, `WMDecorationRepaintsOnHover` | the color of a frame's sides; whether hovering the title bar buttons repaints them (the macOS style) |
| `W_ScaledLength(length, scale)` | the device pixels of a logical length |
| `W_GetScrollerWidth` | the thickness of scrollers (20) |

## The event loop underneath

`WHandleEvents(timeout)` runs one iteration of the event sources alone
(timers, idle handlers, file descriptors) without a screen; `W_CheckTimerHandlers`,
`W_CheckIdleHandlers`, `W_HaveTimerHandlers`, `W_MillisecondsToNextTimer`
are its parts, for a program with a poll loop of its own.
`W_getconf_mouseWheelUp`, `W_getconf_mouseWheelDown`,
`W_setconf_doubleClickDelay` read and set the wheel buttons and the double
click delay of the configuration. `WMHeadlessQueuedEvents` counts the events
queued in a headless backend.

## Callback and function types

The types of the functions programs give libwings:

| Type | For |
|---|---|
| `WMAction`, `WMAction2` | widget actions |
| `WMEventProc`, `WMEventHook` | event handlers, the event hook |
| `WMViewPaintProc` | paint procedures |
| `WMListDrawProc`, `WMListReorderProc` | lists drawn and reordered by the program |
| `WMBrowserFillColumnProc` | filling a browser column |
| `WMSplitViewConstrainProc`, `WMSplitViewResizeSubviewsProc` | split views |
| `WMMenuEditorSelectProc`, `WMMenuEditorMoveProc`, `WMMenuEditorAcceptProc` | the menu editor |
| `WMFilePanelOpenProc` | a file manager panel's opened files |
| `WMSelectionConvertProc`, `WMSelectionLostProc`, `WMSelectionCallback` | selections |
| `WMPixmapRenderProc` | pixmaps made again at their device size |
| `WMScreenMapWindowImageProc` | the image of a window in a screen map |
| `WMNotificationObserverAction` | observers |
| `WMCompareDataProc`, `WMMatchDataProc`, `WMFreeDataProc` | arrays and hash tables |
| `CmdJobDone` | the end of a background command |
| `wmessage_hook` | where messages go |

## The on-screen keyboard model

For a compositor that shows the keyboard itself:
`WMVirtualKeyboardPreferredSize`, `WMVirtualKeyboardSetSize`,
`WMVirtualKeyboardGetSize`, `WMVirtualKeyboardKeyCount`,
`WMVirtualKeyboardKeyKind`, `WMVirtualKeyboardKeyBox`,
`WMVirtualKeyboardKeyLabel`, `WMVirtualKeyboardInHandle` (the bar to drag
it by), `WMVirtualKeyboardCancel`, `WMVirtualKeyboardKeyRepeats`,
`WMVirtualKeyboardRepeat`, `WMVirtualKeyboardShifted`,
`WMVirtualKeyboardCapsLock`, `WMVirtualKeyboardAccents`,
`WMVirtualKeyboardSymbols`, `WMVirtualKeyboardReset`,
`WMVirtualKeyboardKeysyms` (every keysym it can send, for a keymap),
`WMDestroyVirtualKeyboard`.

## Images

`RImageHasAlpha`, `RSetImageBackground` (the color alpha is flattened on),
`ROperateLines`.

## Parsers of the system modules

The modules read the output of system programs with parsers that the tests
feed with samples; a program can use them on text it already has:

| Module | Parsers |
|---|---|
| sound | `audio_parse`, `audio_parse_cards`, `audio_profile_index`, `audio_ascii` (a description without accents) |
| network | `netconf_split`, `netconf_parse_general`, `netconf_parse_devices`, `netconf_parse_wifi`, `netconf_parse_connections`, `netconf_parse_details`, `netconf_link_saved` |
| Bluetooth | `bt_parse_show`, `bt_parse_devices`, `bt_parse_info`, `bt_tidy` |
| commands | `cmd_child_env` (the environment a child runs with: English messages, UTF-8) |

`netpanel_main` and `btpanel_main` are the whole programs
`waynetwork --settings` and `waybluetooth --settings`.

## Capture details

`shot_stream_pixels` (a frame as the compositor wrote it),
`shot_stream_free`, `shot_stream_dmabuf_format`, `shot_stream_unwrap`,
`shot_stream_buffer`, `shot_orient` (a buffer turned upright),
`shot_box_intersect`; `wm_ask_show_window`, `wm_ask_last_window` (the frame,
content and identifier of the last window answered), `wm_ask_without_frame`,
`wm_ask_without_frame_set`.

## Test hooks

Functions that point a module at a directory or program of the test instead
of the system's; programs do not call them: `W_SetAccountsServiceRoot`,
`W_SetBacklightRoot`, `W_SetDockAppsRoot`, `W_SetPasswdProgram`,
`W_SetSessionPowerRoot`, `W_SetSpeechProgram`, `W_LastSpokenText`.
