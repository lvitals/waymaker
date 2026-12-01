# 12. Complemento de referência

Os capítulos anteriores mostram como usar a libwings; este lista, agrupados,
os nomes públicos que eles não citaram, para que o guia cubra a API inteira.
Os cabeçalhos continuam sendo a referência de cada assinatura.

## Getters dos setters descritos

Cada um destes lê de volta o que o `Set` correspondente (descrito nos
capítulos) define:

| Área | Getters |
|---|---|
| aplicação | `WMGetApplicationName`, `WMApplicationName`, `WMApplicationID` (e `WMSetApplicationName`, que dá nome ao domínio de configurações sem inicializar) |
| tela | `WMScreenDepth` (sempre 32), `WMIsWindowDocked` (uma janela de dockapp exibida como ladrilho da Dock) |
| views | `WMGetViewOpacity`, `WMRedisplayView`, `WMUnmapView`, `WMDestroyView` |
| browser | `WMGetBrowserFirstVisibleColumn`, `WMGetBrowserMaxVisibleColumns`, `WMGetBrowserNumberOfColumns`, `WMBrowserAllowsEmptySelection`, `WMBrowserAllowsMultipleSelection`, `WMSortBrowserColumnWithComparer` |
| lista | `WMListAllowsEmptySelection`, `WMListAllowsMultipleSelection` |
| indicador de progresso | `WMGetProgressIndicatorValue`, `WMGetProgressIndicatorMinValue`, `WMGetProgressIndicatorMaxValue` |
| scroller, scroll view | `WMGetScrollerOverlay`, `WMGetScrollerStyle`, `WMSetScrollViewHasHorizontalScroller`, `WMCreateScroller` (um scroller sozinho) |
| split view, abas | `WMGetSplitViewVertical`, `WMGetTabViewSeparators` |
| texto | `WMGetTextDefaultColor`, `WMGetTextDefaultFont`, `WMGetTextEditable`, `WMGetTextIgnoresNewline`, `WMGetTextRulerShown`, `WMGetTextSelectionColor`, `WMGetTextSelectionFont`, `WMGetTextSelectionUnderlined`, `WMGetTextUsesMonoFont`, `WMCreateTextForDocumentType(pai, parser, writer)` (`WMCreateText` é ele sem parser) |
| régua | `WMGetGrabbedRulerMargin`, `WMGetReleasedRulerMargin` (qual margem, `WRulerLeft`...), `WMGetRulerOffset`, `WMIsMarginEqualToMargin`, `WMFreeRulerMargins` |
| painel de arquivos | `WMGetFilePanelAccessoryView`, `WMGetFilePanelGridView`, `WMSetFilePanelGridView`, `WMGetFilePanelShowsHiddenFiles`, `WMGetFilePanelSplit`, `WMGetFilePanelView` |
| mapa de telas | `WMGetScreenMapChoice`, `WMGetScreenMapMonitorCount`, `WMGetScreenMapWindowCount`, `WMSetScreenMapClickable`, `WMSetScreenMapDoubleAction`, `WMSetScreenMapWindowImageProc` |
| acessibilidade | `WMGetWidgetAccessibleName` |
| configurações | `WMSetUDStringForKey`, `WMSetUDFloatForKey` |
| efeitos | `WMMarkEffectName`, `WMRevealStyleName` |
| teclado na tela | `WMGetKeyboardViewKeyboard` (o `WMVirtualKeyboard` dele) |
| poço de cor | `WSetColorWellBordered` (o nome antigo de `WMSetColorWellBordered`) |

## Itens de menu, um a um

Um `WMMenuItem` pode ser criado e lido fora de um menu (os botões pop-up os
guardam): `WMCreateMenuItem`, `WMCreateMenuItemSeparator`,
`WMDestroyMenuItem`, `WMMenuItemIsSeparator`, `WMSetMenuItemAction`,
`WMGetMenuItemAction`, `WMGetMenuItemData`, `WMGetMenuItemTitle`,
`WMGetMenuItemEnabled`, `WMGetMenuItemState`, `WMGetMenuItemShortcut`,
`WMGetMenuItemShortcutModifierMask`, `WMGetMenuItemPixmap`,
`WMSetMenuItemSubmenu`, `WMGetMenuItemSubmenu`, `WMGetMenuItemHasSubmenu`,
`WMSetMenuItemOffStatePixmap`, `WMGetMenuItemOffStatePixmap`,
`WMSetMenuItemMixedStatePixmap`, `WMGetMenuItemMixedStatePixmap`,
`WMGetMenuItemOnStatePixmap`. Menus: `WMSetMenuTitle`, `WMGetMenuTitle`,
`WMGetMenuScreen`, `WMGetMenuModifiers`, `WMDestroyMenu` (com os submenus
que ele possui), `WMGetMenuEditorOpenCount`.

## Entradas .desktop, chave por chave

`WMDesktopEntryID`, `WMDesktopEntryPath`, `WMDesktopEntryType`,
`WMDesktopEntryGenericName`, `WMDesktopEntryIcon`, `WMDesktopEntryExec`,
`WMDesktopEntryStartupWMClass`, `WMDesktopEntryTerminal`,
`WMDesktopEntryCategories`, `WMDesktopEntryKeywords`,
`WMDesktopEntryKeyFile` (qualquer outra chave pelas funções de key file).

## Notificações em detalhe

`WMCreateNotification(nome, objeto, clientData)`, `WMPostNotification`,
`WMRetainNotification`, `WMReleaseNotification`, `WMGetNotificationName`,
`WMRemoveNotificationObserverWithName(observador, nome, objeto)` (uma
observação em vez de todas do observador), `WMGetDefaultNotificationQueue`,
`WMCreateNotificationQueue`, `WMDequeueNotificationMatching`.

## Dados, seleções e arrastos

`WMSetData`, `WMGetDataFormat`, `WMGetDataBytesWithLength`,
`WMGetDataBytesWithRange`; `WMCreateSelectionHandler` (só texto: a forma
simples de `WMCreateSelectionHandlerWithTypes`);
`WMSetViewDragSourceProcs` (os procedimentos sem tornar a view arrastável),
`WMGetDragOperationItemType`, `WMGetDragOperationItemText`.

## Janelas, telas e painéis

| Nome | Para quê |
|---|---|
| `WMSetWindowLayout(win, box)` | a caixa que preenche a janela (`WMCreateWindowBox` a chama) |
| `WMAddBoxSubviewAtEnd` | uma view adicionada a partir da outra ponta de uma caixa, com limites |
| `WMCreateDockAppWindow`, `WMSetDockAppFollowsPointer` | uma janela de dockapp feita à mão (o hospedeiro de `WDockApp.h` faz isso) |
| `WMCreateSimpleApplicationScreen` | o mesmo que `WMCreateScreen` (o nome que os programas simples do WINGs usavam) |
| `WMCreateScaledAlertPanel`, `WMCreateScaledInputPanel` | os painéis na escala do WINGs (iguais aos simples hoje) |
| `WMRetainFont` | outra referência a uma fonte |
| `wmkpoint`, `wmksize`, `wmkrect`, `WMIN`, `WMAX` | auxiliares: um ponto, um tamanho, um retângulo, o menor e o maior de dois |
| `WMDecorationSideColor`, `WMDecorationRepaintsOnHover` | a cor das laterais de uma moldura; se passar o mouse nos botões da barra de título os repinta (o estilo macOS) |
| `W_ScaledLength(comprimento, escala)` | os pixels do dispositivo de um comprimento lógico |
| `W_GetScrollerWidth` | a espessura dos scrollers (20) |

## O laço de eventos por baixo

`WHandleEvents(timeout)` roda uma iteração só das fontes de eventos (timers,
handlers ociosos, descritores de arquivo), sem tela; `W_CheckTimerHandlers`,
`W_CheckIdleHandlers`, `W_HaveTimerHandlers`, `W_MillisecondsToNextTimer`
são as partes dela, para um programa com laço `poll` próprio.
`W_getconf_mouseWheelUp`, `W_getconf_mouseWheelDown`,
`W_setconf_doubleClickDelay` leem e definem os botões da roda e o intervalo
do clique duplo da configuração. `WMHeadlessQueuedEvents` conta os eventos
enfileirados num backend headless.

## Tipos de callback e de função

Os tipos das funções que os programas entregam à libwings:

| Tipo | Para |
|---|---|
| `WMAction`, `WMAction2` | ações de widgets |
| `WMEventProc`, `WMEventHook` | handlers de eventos, o hook de eventos |
| `WMViewPaintProc` | procedimentos de pintura |
| `WMListDrawProc`, `WMListReorderProc` | listas desenhadas e reordenadas pelo programa |
| `WMBrowserFillColumnProc` | preencher uma coluna de browser |
| `WMSplitViewConstrainProc`, `WMSplitViewResizeSubviewsProc` | split views |
| `WMMenuEditorSelectProc`, `WMMenuEditorMoveProc`, `WMMenuEditorAcceptProc` | o editor de menus |
| `WMFilePanelOpenProc` | os arquivos abertos num painel de gerenciador de arquivos |
| `WMSelectionConvertProc`, `WMSelectionLostProc`, `WMSelectionCallback` | seleções |
| `WMPixmapRenderProc` | pixmaps refeitos no tamanho do dispositivo |
| `WMScreenMapWindowImageProc` | a imagem de uma janela num mapa de telas |
| `WMNotificationObserverAction` | observadores |
| `WMCompareDataProc`, `WMMatchDataProc`, `WMFreeDataProc` | arrays e tabelas hash |
| `CmdJobDone` | o fim de um comando em segundo plano |
| `wmessage_hook` | para onde vão as mensagens |

## O modelo do teclado na tela

Para um compositor que mostra o teclado ele mesmo:
`WMVirtualKeyboardPreferredSize`, `WMVirtualKeyboardSetSize`,
`WMVirtualKeyboardGetSize`, `WMVirtualKeyboardKeyCount`,
`WMVirtualKeyboardKeyKind`, `WMVirtualKeyboardKeyBox`,
`WMVirtualKeyboardKeyLabel`, `WMVirtualKeyboardInHandle` (a barra para
arrastá-lo), `WMVirtualKeyboardCancel`, `WMVirtualKeyboardKeyRepeats`,
`WMVirtualKeyboardRepeat`, `WMVirtualKeyboardShifted`,
`WMVirtualKeyboardCapsLock`, `WMVirtualKeyboardAccents`,
`WMVirtualKeyboardSymbols`, `WMVirtualKeyboardReset`,
`WMVirtualKeyboardKeysyms` (todo keysym que ele pode enviar, para um
keymap), `WMDestroyVirtualKeyboard`.

## Imagens

`RImageHasAlpha`, `RSetImageBackground` (a cor sobre a qual o alfa é
achatado), `ROperateLines`.

## Parsers dos módulos do sistema

Os módulos leem a saída dos programas do sistema com parsers que os testes
alimentam com amostras; um programa pode usá-los num texto que já tem:

| Módulo | Parsers |
|---|---|
| som | `audio_parse`, `audio_parse_cards`, `audio_profile_index`, `audio_ascii` (uma descrição sem acentos) |
| rede | `netconf_split`, `netconf_parse_general`, `netconf_parse_devices`, `netconf_parse_wifi`, `netconf_parse_connections`, `netconf_parse_details`, `netconf_link_saved` |
| Bluetooth | `bt_parse_show`, `bt_parse_devices`, `bt_parse_info`, `bt_tidy` |
| comandos | `cmd_child_env` (o ambiente em que um filho roda: mensagens em inglês, UTF-8) |

`netpanel_main` e `btpanel_main` são os programas inteiros
`waynetwork --settings` e `waybluetooth --settings`.

## Detalhes da captura

`shot_stream_pixels` (um quadro como o compositor o escreveu),
`shot_stream_free`, `shot_stream_dmabuf_format`, `shot_stream_unwrap`,
`shot_stream_buffer`, `shot_orient` (um buffer endireitado),
`shot_box_intersect`; `wm_ask_show_window`, `wm_ask_last_window` (a moldura,
o conteúdo e o identificador da última janela respondida),
`wm_ask_without_frame`, `wm_ask_without_frame_set`.

## Ganchos de teste

Funções que apontam um módulo para uma pasta ou programa do teste em vez dos
do sistema; programas não as chamam: `W_SetAccountsServiceRoot`,
`W_SetBacklightRoot`, `W_SetDockAppsRoot`, `W_SetPasswdProgram`,
`W_SetSessionPowerRoot`, `W_SetSpeechProgram`, `W_LastSpokenText`.
