# 4. Widgets

Todo widget é criado com o pai e adicionado a uma caixa (veja o
[capítulo 3](03-janelas-e-layout.md)). Getters marcados *nova* devolvem uma
cópia que quem chama libera com `wfree`.

## Rótulo — `WMLabel`

Texto, imagem, ou os dois; opcionalmente com quebra de linha e selecionável.

```c
WMLabel *l = WMCreateLabel(parent);
WMSetLabelText(l, _("Folder:"));
WMSetLabelWraps(l, True);                 /* several lines at the width it gets */
WMSetLabelTextAlignment(l, WACenter);     /* WALeft, WACenter, WARight */
```

| Função | Para quê |
|---|---|
| `WMSetLabelText`, `WMGetLabelText` | o texto (o getter devolve o do próprio rótulo) |
| `WMSetLabelFont`, `WMGetLabelFont`, `WMSetLabelTextColor` | aparência |
| `WMSetLabelImage`, `WMGetLabelImage`, `WMSetLabelImagePosition` | uma imagem: `WIPImageOnly`, `WIPLeft`, `WIPRight`, `WIPAbove`, `WIPBelow`, `WIPOverlaps` |
| `WMSetLabelRelief` | `WRFlat`, `WRSunken`, `WRRaised`, `WRGroove`, `WRRidge`... |
| `WMSetLabelWraps`, `WMGetLabelTextHeight(l, largura)` | quebra de linha e a altura que ocupa |
| `WMSetLabelSelectable`, `WMGetLabelSelectable`, `WMGetLabelSelectedText` (*nova*), `WMSelectLabelText` | texto que pode ser escolhido com o ponteiro e copiado com Ctrl C |

## Frame — `WMFrame`

Uma borda com título em volta de um grupo de widgets.

```c
WMFrame *f = WMCreateFrame(content);
WMSetFrameTitle(f, _("Appearance"));
WMSetFrameRelief(f, WRGroove);
WMBox *inside = WMCreateColumnBox(f);
WMSetViewExpandsToParent(WMWidgetView(inside), WMPanelMargin, WMPanelMargin, WMPanelMargin, WMPanelMargin);
```

Também: `WMSetFrameTitlePosition` (`WTPAtTop`, `WTPAboveTop`, ...,
`WTPNoTitle`), `WMSetFrameTitleColor`, `WMGetFrameTitle`. Um frame
preenchido por uma caixa se mede pela caixa.

## Botão — `WMButton`

```c
WMButton *b = WMCreateButton(parent, WBTMomentaryPush);
WMSetButtonText(b, _("Apply"));
WMSetButtonAction(b, apply, app);
```

Tipos (`WMButtonType`):

| Tipo | O que é |
|---|---|
| `WBTMomentaryPush` | um botão de apertar |
| `WBTPushOnPushOff`, `WBTToggle`, `WBTOnOff` | fica apertado até ser apertado de novo |
| `WBTSwitch` | uma caixa de seleção com o texto: uma opção de um diálogo, itens de um conjunto |
| `WBTSlideSwitch` | um interruptor (o botão que desliza) com o texto: um ajuste que vale na hora; mais largo que a caixa |
| `WBTRadio` | um botão de opção (agrupe com `WMGroupButtons`) |
| `WBTTriState` | uma caixa de seleção com estado misto (`WMSetButtonSelected(b, -1)`) |
| `WBTMomentaryChange`, `WBTMomentaryLight` | mudam a imagem ou acendem enquanto apertados |

`WMCreateCustomButton(pai, máscara)` combina os bits de comportamento
(`WBBSpringLoadedMask`, `WBBPushInMask`, `WBBPushLightMask`,
`WBBStateLightMask`...).

| Função | Para quê |
|---|---|
| `WMSetButtonText`, `WMSetButtonAltText`, `WMGetButtonText` | legenda (alt: enquanto apertado/selecionado) |
| `WMSetButtonImage`, `WMSetButtonAltImage`, `WMSetButtonImagePosition` | imagens |
| `WMSetButtonImageDefault` | a seta de Return à direita: o botão padrão de um diálogo |
| `WMSetButtonFont`, `WMSetButtonTextAlignment`, `WMSetButtonTextColor`, `WMSetButtonAltTextColor`, `WMSetButtonDisabledTextColor` | aparência |
| `WMGetButtonPreferredWidth` | a largura de que a legenda precisa |
| `WMSetButtonSelected`, `WMGetButtonSelected` | estado (1, 0, -1 misto) |
| `WMSetButtonEnabled`, `WMGetButtonEnabled`, `WMSetButtonImageDimsWhenDisabled` | habilitar |
| `WMSetButtonBordered` | sem borda (um ícone de barra de ferramentas) |
| `WMSetButtonTag`, `WMGetButtonTag` | um inteiro do programa |
| `WMGroupButtons(primeiro, outro)` | grupo de botões de opção |
| `WMPerformButtonClick` | clique feito pelo programa |
| `WMSetButtonContinuous`, `WMSetButtonPeriodicDelay` | repete a ação enquanto apertado |
| `WMSetButtonKeyEquivalent(b, keysym, mods)` | uma tecla o aciona (`WK_Escape` para Cancelar) |

Botões de opção:

```c
WMButton *a = WMCreateButton(row, WBTRadio), *b = WMCreateButton(row, WBTRadio);
WMSetButtonText(a, _("List"));
WMSetButtonText(b, _("Grid"));
WMGroupButtons(a, b);
WMSetButtonSelected(a, True);
```

## Campo de texto — `WMTextField`

Uma linha de texto editável.

```c
WMTextField *f = WMCreateTextField(row);
WMSetTextFieldPlaceholder(f, _("Search"));
char *text = WMGetTextFieldText(f);   /* new */
wfree(text);
```

| Função | Para quê |
|---|---|
| `WMSetTextFieldText`, `WMGetTextFieldText` (*nova*), `WMInsertTextFieldText`, `WMDeleteTextFieldRange` | conteúdo |
| `WMSetTextFieldPlaceholder`, `WMGetTextFieldPlaceholder` | dica esmaecida enquanto vazio |
| `WMSetTextFieldSecure` | campo de senha |
| `WMSetTextFieldEditable`, `WMGetTextFieldEditable` | só leitura |
| `WMSetTextFieldIcon(f, WTFIconStart/WTFIconEnd, pixmap, ação, data)` | um ícone dentro (uma lupa, o olho de "mostrar senha"), clicável com uma ação |
| `WMSelectTextFieldRange`, `WMGetTextFieldSelectedRange` | seleção (`wmkrange(início, quantidade)`) |
| `WMSetTextFieldCursorPosition`, `WMGetTextFieldCursorPosition` | o cursor |
| `WMSetTextFieldAlignment`, `WMSetTextFieldFont`, `WMGetTextFieldFont`, `WMSetTextFieldBordered`, `WMSetTextFieldBeveled` | aparência |
| `WMSetTextFieldNextTextField`, `WMSetTextFieldPrevTextField` | a ordem do Tab entre campos |
| `WMSetTextFieldDelegate`, `WMGetTextFieldDelegate` | callbacks de edição |

Reagindo à digitação e ao Return:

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

Ou observe `WMTextDidChangeNotification` com o campo como objeto.

## Botão pop-up — `WMPopUpButton`

Uma escolha entre itens (um combo), ou um menu suspenso de ações.

```c
WMPopUpButton *p = WMCreatePopUpButton(row);
WMAddPopUpButtonItem(p, _("Small"));
WMAddPopUpButtonItem(p, _("Large"));
WMSetPopUpButtonSelectedItem(p, 0);
WMSetPopUpButtonAction(p, sizeChosen, app);
int chosen = WMGetPopUpButtonSelectedItem(p);
```

| Função | Para quê |
|---|---|
| `WMAddPopUpButtonItem`, `WMInsertPopUpButtonItem`, `WMRemovePopUpButtonItem` | itens (cada um é um `WMMenuItem`) |
| `WMSetPopUpButtonSelectedItem`, `WMGetPopUpButtonSelectedItem`, `WMSelectPopUpButtonNextItem`, `WMSelectPopUpButtonPreviousItem` | escolha |
| `WMGetPopUpButtonItem` (título), `WMGetPopUpButtonMenuItem`, `WMGetPopUpButtonNumberOfItems` | leitura |
| `WMSetPopUpButtonItemEnabled`, `WMGetPopUpButtonItemEnabled`, `WMSetPopUpButtonEnabled`, `WMGetPopUpButtonEnabled` | habilitar |
| `WMSetPopUpButtonPullsDown(p, True)`, `WMSetPopUpButtonText` | um menu suspenso com legenda fixa |
| `WMIsPopUpButtonMenuVisible` | o menu está aberto |

Ele tem a largura do item mais longo.

## Lista — `WMList`

```c
WMList *list = WMCreateList(content);
WMAddListItem(list, "first");
WMSetListAction(list, chosen, app);          /* a click */
WMSetListDoubleAction(list, opened, app);    /* a double click or Return */
WMAddBoxWidget(content, list, True, True);
```

| Função | Para quê |
|---|---|
| `WMAddListItem` (macro), `WMInsertListItem`, `WMRemoveListItem`, `WMClearList` | itens (`WMListItem`: `text`, `clientData`, `selected`, `disabled`...) |
| `WMSortListItems`, `WMSortListItemsWithComparer` | ordenação |
| `WMGetListItem`, `WMGetListItems`, `WMGetListNumberOfRows`, `WMFindRowOfListItemWithTitle` | leitura |
| `WMSelectListItem`, `WMUnselectListItem`, `WMSelectAllListItems`, `WMUnselectAllListItems`, `WMSetListSelectionToRange`, `WMSelectListItemsInRange` | seleção |
| `WMGetListSelectedItem`, `WMGetListSelectedItemRow`, `WMGetListSelectedItems` | os escolhidos |
| `WMSetListAllowMultipleSelection`, `WMSetListAllowEmptySelection` (e getters) | regras de seleção |
| `WMSetListPosition`, `WMSetListBottomPosition`, `WMGetListPosition`, `WMGetListRowAtY`, `WMGetListItemHeight` | rolagem |
| `WMSetListUserDrawProc`, `WMSetListUserDrawItemHeight`, `WMListItemTextColor` | linhas desenhadas pelo programa |
| `WMSetListFlat` | sem borda, linhas de ponta a ponta (uma barra lateral) |
| `WMBeginListUpdate`, `WMEndListUpdate`, `WMSetListItemKey(item, chave)` | refeita a partir dos dados do programa, mantendo a seleção e a rolagem |

Uma lista refeita a partir dos dados do programa (uma atualização, uma
mudança percebida) mantém o que estava escolhido e onde estava rolada.
Entre `WMBeginListUpdate` e `WMEndListUpdate` ela é limpa e preenchida como
de costume; no fim as linhas escolhidas antes são escolhidas de novo onde
estão agora, reconhecidas pela chave quando têm uma, senão pelo
`clientData`, senão pelo texto. Uma `WMListSelectionDidChangeNotification` é
publicada, só se a seleção mudou. O array do próprio programa continua sendo
o modelo:

```c
WMBeginListUpdate(list);
WMClearList(list);
for (i = 0; i < n; i++)
	WMSetListItemKey(WMAddListItem(list, net[i].name), net[i].uuid);   /* the name may change */
WMEndListUpdate(list);
```

Uma chave, quando definida, decide sozinha: uma linha cuja chave sumiu não é
substituída por outra com o mesmo texto.


Linhas desenhadas pelo programa recebem o fundo (e a seleção) já pintados; o
procedimento desenha o conteúdo:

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

Colunas de listas para uma hierarquia (um navegador de arquivos em colunas). Um
delegate preenche cada coluna quando ela é necessária:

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

Outras funções: `WMSetBrowserPath`, `WMGetBrowserPath` (*nova*),
`WMGetBrowserPaths`, `WMSetBrowserAction`, `WMSetBrowserDoubleAction`,
`WMGetBrowserSelectedItemInColumn`, `WMGetBrowserSelectedColumn`,
`WMGetBrowserSelectedRowInColumn`, `WMGetBrowserListInColumn`,
`WMSetBrowserMaxVisibleColumns`, `WMSetBrowserTitled`,
`WMSetBrowserColumnTitle`, `WMSetBrowserTitleFont`,
`WMSetBrowserAllowMultipleSelection`, `WMSetBrowserAllowEmptySelection`,
`WMSetBrowserHasScroller`, `WMScrollBrowserToColumn`, `WMSortBrowserColumn`,
`WMAddBrowserColumn`, `WMRemoveBrowserItem`.

## Scroll view e scroller

`WMScrollView` mostra uma view maior através de uma janela com barras de
rolagem:

```c
WMScrollView *sv = WMCreateScrollView(content);
WMSetScrollViewHasVerticalScroller(sv, True);
WMSetScrollViewContentView(sv, WMWidgetView(bigThing));
WMSetScrollViewRelief(sv, WRSunken);
WMAddBoxWidget(content, sv, True, True);
```

Também `WMResizeScrollViewContent`, `WMGetScrollViewVisibleRect`,
`WMScrollViewScrollPoint`, `WMSetScrollViewLineScroll`,
`WMSetScrollViewPageScroll`, `WMGetScrollViewHorizontalScroller`,
`WMGetScrollViewVerticalScroller`.

As barras de listas, scroll views, textos e browsers ficam como as do
sistema (WPrefs, Janelas): à direita ou à esquerda (`ScrollerPosition`),
finas sobre o conteúdo e mostradas quando o ponteiro chega ou o conteúdo
rola, ou sempre na própria coluna (`ScrollerVisibility`); mudam assim que
essas opções mudam.

`WMScroller` sozinho: `WMSetScrollerParameters(s, valor, proporçãoDoKnob)`,
`WMGetScrollerValue`, `WMGetScrollerKnobProportion`, `WMGetScrollerHitPart`,
`WMSetScrollerAction`, `WMSetScrollerArrowsPosition`, `WMSetScrollerStyle`
(`WSClassicStyle` ou `WSModernStyle`), `WMSetDefaultScrollerStyle`,
`WMSetScrollerOverlay`, `WMFlashScroller`, `WMSetScrollerFadeTimes`,
`WMSetScrollerThickness`, `WMSetScrollerColors`. `WMScrollerWidth` vale 20.
As barras de rolagem do sistema (WPrefs): `WMGetDefaultScrollerStyle`,
`WMDefaultScrollersOnLeft`, `WMDefaultScrollersAlwaysShown`, e
`WMScrollerDefaultsDidChangeNotification` quando mudam.

## Slider e indicador de progresso

```c
WMSlider *s = WMCreateSlider(content);
WMSetSliderMinValue(s, 0);
WMSetSliderMaxValue(s, 100);
WMSetSliderValue(s, 50);
WMSetSliderContinuous(s, True);          /* the action while dragging */
WMSetSliderAction(s, moved, app);
```

Também `WMGetSliderValue`, `WMGetSliderMinValue`, `WMGetSliderMaxValue`,
`WMSetSliderKnobThickness`, `WMSetSliderImage`. Um slider é vertical quando é
mais alto que largo.

`WMSetSliderDetent(s, 64)` marca um valor de destaque (o padrão): um traço
discreto no trilho, onde o botão arrastado resiste por alguns pixels.
`WMRemoveSliderDetent` o retira.

```c
WMProgressIndicator *p = WMCreateProgressIndicator(row);
WMSetProgressIndicatorMinValue(p, 0);
WMSetProgressIndicatorMaxValue(p, 1000);
WMSetProgressIndicatorValue(p, 250);
```

## Poço de cor — `WMColorWell`

Uma amostra que abre o painel de cores e aceita cores soltas sobre ela:
`WMCreateColorWell`, `WMSetColorWellColor`, `WMGetColorWellColor`,
`WMSetColorWellAction`, `WMSetColorWellBordered`.

## Abas — `WMTabView`

```c
WMTabView *tabs = WMCreateTabView(content);
WMFrame *page = WMCreateFrame(content);
WMSetFrameRelief(page, WRFlat);
WMAddTabViewItemWithView(tabs, WMWidgetView(page), 0, _("General"));
WMAddBoxWidget(content, tabs, True, True);
```

| Função | Para quê |
|---|---|
| `WMCreateTabViewItem(id, rótulo)`, `WMCreateTabViewItemWithIdentifier`, `WMSetTabViewItemView`, `WMAddItemInTabView`, `WMInsertItemInTabView`, `WMRemoveTabViewItem`, `WMDestroyTabViewItem` | páginas |
| `WMSelectTabViewItem`, `WMSelectTabViewItemAtIndex`, `WMSelectFirstTabViewItem`, `WMSelectLastTabViewItem`, `WMSelectNextTabViewItem`, `WMSelectPreviousTabViewItem`, `WMGetSelectedTabViewItem` | escolha |
| `WMGetTabViewItemCount`, `WMGetTabViewItemAtIndex`, `WMTabViewItemAtPoint`, `WMGetTabViewItemIdentifier`, `WMSetTabViewItemLabel`, `WMGetTabViewItemLabel`, `WMGetTabViewItemView`, `WMSetTabViewItemEnabled` | itens |
| `WMSetTabViewType` (`WTTopTabsBevelBorder`, `WTTopTabsUnderline`, `WTNoTabsBevelBorder`, `WTNoTabsLineBorder`, `WTNoTabsNoBorder`), `WMSetDefaultTabViewType(scr, tipo)` | aparência |
| `WMSetTabViewSeparators`, `WMSetTabViewFont`, `WMSetTabViewEnabled`, `WMGetTabViewTabHeight`, `WMGetTabViewContentSize` | detalhes |
| `WMSetTabViewDelegate` | `shouldSelectItem`, `willSelectItem`, `didSelectItem`, `didChangeNumberOfItems` |

## Split view — `WMSplitView`

Painéis separados por divisores que se arrastam: `WMCreateSplitView`,
`WMSetSplitViewVertical`, `WMAddSplitViewSubview(split, view)`,
`WMRemoveSplitViewSubview`, `WMRemoveSplitViewSubviewAt`,
`WMGetSplitViewSubviewsCount`, `WMGetSplitViewSubviewAt`,
`WMAdjustSplitViewSubviews`, `WMSetSplitViewConstrainProc` (mínimo e máximo
de cada painel), `WMSetSplitViewResizeSubviewsProc`,
`WMGetSplitViewDividerThickness`.

## Texto — `WMText` e régua — `WMRuler`

Um editor e visualizador de texto com várias linhas, com fontes, cores,
imagens e widgets embutidos em blocos.

```c
WMText *t = WMCreateText(content);
WMSetTextHasVerticalScroller(t, True);
WMSetTextEditable(t, False);                 /* a viewer */
WMAppendTextStream(t, "Release notes\n...");
WMAddBoxWidget(content, t, True, True);
char *all = WMGetTextStream(t);              /* new */
```

| Grupo | Funções |
|---|---|
| conteúdo | `WMAppendTextStream`, `WMPrependTextStream`, `WMClearText`, `WMGetTextStream`, `WMGetTextSelectedStream`, `WMGetTextObjects`, `WMGetTextSelectedObjects` |
| blocos | `WMCreateTextBlockWithText`, `WMCreateTextBlockWithPixmap`, `WMCreateTextBlockWithObject`, `WMAppendTextBlock`, `WMPrependTextBlock`, `WMRemoveTextBlock`, `WMDestroyTextBlock`, `WMSetTextBlockProperties`, `WMGetTextBlockProperties` |
| aparência | `WMSetTextDefaultFont`, `WMSetTextDefaultColor`, `WMSetTextForegroundColor`, `WMSetTextBackgroundColor`, `WMSetTextBackgroundPixmap`, `WMSetTextRelief`, `WMSetTextAlignment`, `WMSetTextUsesMonoFont` |
| comportamento | `WMSetTextEditable`, `WMSetTextIgnoresNewline`, `WMSetTextIndentNewLines`, `WMSetTextHasHorizontalScroller`, `WMSetTextHasVerticalScroller`, `WMSetTextHasRuler`, `WMShowTextRuler`, `WMSetTextDelegate` |
| seleção e busca | `WMSelectTextRange`, `WMGetTextSelectedRange`, `WMGetTextInsertionPoint`, `WMSetTextInsertionPoint`, `WMSetTextSelectionFont`, `WMSetTextSelectionColor`, `WMSetTextSelectionUnderlined`, `WMFindInTextStream`, `WMReplaceTextSelection` |
| desempenho | `WMFreezeText` / `WMThawText` em volta de muitas mudanças; `WMScrollText`, `WMPageText` |

A régua (`WMCreateRuler`, `WMSetRulerMargins`, `WMGetRulerMargins`,
`WMSetRulerUnits`, `WMSetRulerOffset`, `WMSetRulerMoveAction`,
`WMSetRulerReleaseAction`) edita margens e paradas de tabulação
(`WMRulerMargins`).

## Área de desenho

`WMCreateDrawingArea(pai)` é um widget vazio que o programa pinta,
posicionado pelas caixas no tamanho de `WMSetWidgetPreferredSize`. Veja o
[capítulo 6](06-desenho.md) e `examples/dial.c`.

## Outros widgets

| Widget | Cabeçalho | Capítulo |
|---|---|---|
| `WMMenu`, `WMMenuEditor` | `WINGs.h` | [5](05-menus-e-paineis.md) |
| `WMScreenMap` (monitores e janelas para escolher) | `WScreenMap.h` | [9](09-desktop-e-sistema.md) |
| `WMKeyboardView` (um teclado na tela dentro de uma janela) | `WVirtualKeyboard.h` | [9](09-desktop-e-sistema.md) |
| Configurações de rede e de Bluetooth dentro de um frame | `WNetPanel.h`, `WBtPanel.h` | [9](09-desktop-e-sistema.md) |

## Balões (dicas)

```c
WMSetBalloonTextForView(_("Show hidden files"), WMWidgetView(button));
```

Para a tela toda: `WMSetBalloonEnabled`, `WMSetBalloonDelay`,
`WMSetBalloonFont`, `WMSetBalloonTextColor`, `WMSetBalloonTextAlignment`,
`WMIsBalloonVisible`.
