# 5. Menus e painéis

## Menus — `WMMenu`

Menus com o visual do Window Maker: barra de título, entradas em relevo,
ícones à esquerda, submenus à direita, uma cópia destacada que fica na tela.
São popups: abertos, ficam com o ponteiro até uma entrada ser escolhida ou o
menu ser fechado.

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

### Exibindo um menu

| Função | Para quê |
|---|---|
| `WMPopUpMenu(menu, dono, x, y)`, `WMPopUpMenuFromView` | em coordenadas da tela (canto superior esquerdo) |
| `WMPopUpMenuAtPoint(menu, dono, x, y)` | centralizado sob um clique, inteiro no monitor dele |
| `WMPopUpMenuForKeyboard` | aberto pelo teclado, com a primeira entrada selecionada |
| `WMCloseMenu`, `WMIsMenuVisible`, `WMGetMenuView`, `WMGetMenuSize` | estado |

### Entradas

| Função | Para quê |
|---|---|
| `WMAddMenuItem(menu, título, ação, data)` | uma entrada; a ação recebe o item como widget |
| `WMAddMenuSubmenu`, `WMAddMenuSeparator` | estrutura |
| `WMGetMenuItemCount`, `WMGetMenuItemAt`, `WMRemoveMenuItemAt`, `WMRemoveAllMenuItems` | edição |
| `WMSetMenuItemTitle`, `WMSetMenuItemEnabled` | a entrada |
| `WMSetMenuItemShortcut`, `WMSetMenuItemShortcutModifierMask` | o atalho mostrado à direita (texto e modificadores); ligar a tecla é tarefa do programa |
| `WMSetMenuItemIconName(menu, item, nome)`, `WMSetMenuItemPixmap` | o ícone (nome do tema ou arquivo) |
| `WMSetMenuItemState`, `WMSetMenuShowsIndicators(menu, True)` | uma coluna de marca (1) ou quadradinho (2) |
| `WMSetMenuItemOnStatePixmap`, `...OffStatePixmap`, `...MixedStatePixmap` | imagens dos estados |
| `WMSetMenuItemRepresentedObject`, `WMGetMenuItemRepresentedObject` | um ponteiro do programa |
| `WMPerformMenuItem` | roda uma entrada como se fosse escolhida |
| `WMMenuChanged(menu)` | depois de mudar entradas de um menu aberto ou destacado |

### Comportamento

| Função | Para quê |
|---|---|
| `WMSetMenuFillAction(menu, preencher, data)` | chamada toda vez antes de o menu aparecer: monte as entradas nessa hora (uma lista de janelas abertas) |
| `WMSetMenuModifiers`, `WMSetMenuRefillsOnModifiers` | entradas que mudam enquanto Shift está apertado |
| `WMSetMenuCloseAction` | avisada quando ele fecha |
| `WMTearOffMenu`, `WMIsMenuTornOff`, `WMGetTornOffCopy`, `WMSetMenuTearOffAction` | cópias destacadas |
| `WMGetTornOffMenusState`, `WMRestoreTornOffMenus` | salvá-las e restaurá-las |
| `WMSetMenusTearOffInside(scr, True)` | menus destacados mantidos dentro da única janela do programa (um quiosque, uma tela de login) |
| `WMSetMenuFonts`, `WMSetMenuDefaultFonts`, `WMSetMenuIconSize` | aparência (por padrão, o estilo de menus da sessão) |
| `WMSetMenuBehaviour(dentroDaTela, rolável, velocidade, alinharSubmenus, teclasVi)` | as preferências de menu do Window Maker, para todos os menus |

### Menus a partir de uma descrição

Um menu pode ser lido de uma property list no formato do menu raiz do Window
Maker:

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

`WMCreateMenuFromPropList` recebe a lista já lida; `WMReadMenuDescription`
lê os dois formatos de arquivo para um editor; `WMForEachMenuShortcut`
percorre os atalhos; `OPEN_MENU` lê um arquivo, uma pasta ou a saída de um
comando.

### O menu de aplicativos

```c
WMMenu *apps = WMCreateApplicationsMenu(scr, _("Applications"));
```

Os programas instalados por categoria, com os ícones; escolher um o executa.

### Editando menus

`WMMenuEditor` mostra os menus como são desenhados, como o editor de menus
do WPrefs: `WMCreateMenuEditor`, `WMSetMenuEditorMenu`, `WMMenuEditorSelect`,
`WMGetMenuEditorSelectedMenu`, `WMGetMenuEditorSelectedIndex`,
`WMSetMenuEditorSelectAction`, `WMSetMenuEditorMoveAction`,
`WMSetMenuEditorAcceptAction`, `WMMenuEditorRefresh`. O ícone que uma
entrada de arquivo de menu mostra: `WMSetMenuItemIconForCommand`,
`WMMenuEntryIconName`.

## Painéis de alerta

```c
int WMRunAlertPanel(WMScreen *scr, WMWindow *owner, const char *title, const char *msg,
                    const char *defaultButton, const char *alternateButton, const char *otherButton);
```

Uma pergunta modal: devolve `WAPRDefault` (o botão padrão ou Return),
`WAPRAlternate` (Escape ou o segundo botão), `WAPROther`. Botões passados
como `NULL` não aparecem.

```c
if (WMRunAlertPanel(scr, win, _("Delete Permanently?"),
                    _("The 12 items chosen will be deleted for good."),
                    _("Delete"), _("Cancel"), NULL) == WAPRDefault)
	deleteThem();
```

Sem laço modal, a resposta vai para uma função e o painel é destruído
depois dela:

```c
static void answered(WMAlertPanel *panel, int result, void *data)
{
	if (result == WAPRDefault)
		deleteThem(data);
}
WMShowAlertPanel(scr, win, title, msg, _("Delete"), _("Cancel"), NULL, answered, app);
```

`WMCreateAlertPanel` devolve o painel para ajustar antes de exibir
(`panel->win`, `panel->defBtn`...; `WMSetAlertPanelIconName(panel,
"dialog-warning")`); rode-o com `WMRunModalLoop` e libere com
`WMDestroyAlertPanel`.

## Painéis de entrada

```c
char *name = WMRunInputPanel(scr, win, _("Rename"), _("New name:"), old,
                             _("Rename"), _("Cancel"));   /* new, NULL if cancelled */
```

`WMShowInputPanel(..., done, data)` é a variante não modal (`done` recebe o
texto, `NULL` se cancelado); `WMCreateInputPanel` / `WMDestroyInputPanel`
dão o painel para ajustar (`panel->text` é o campo).

## Painéis genéricos

Um painel com o cabeçalho, os botões e uma área de conteúdo do programa:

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

## Painéis de arquivo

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

`WMGetSavePanel(scr)` pede um nome para salvar (`WMSetFilePanelFileName` dá
o inicial; `WMGetFilePanelFileName` o caminho escolhido, *nova*).

| Função | Para quê |
|---|---|
| `WMSetFilePanelDirectory`, `WMGetFilePanelDirectory` | a pasta mostrada |
| `WMSetFilePanelView(painel, WFPListView/WFPGridView/WFPColumnView)`, `WMSetFilePanelVisibleColumns` | lista, ícones ou colunas |
| `WMSetFilePanelShowsHiddenFiles` | arquivos ocultos (com ponto) |
| `WMSetFilePanelAutoCompletion` | completar o nome digitado |
| `WMSetFilePanelAccessoryView(painel, view)` | widgets do programa abaixo dos arquivos (uma opção) |
| `WMSetFilePanelOKButtonText` | a legenda do OK |
| `WMFilePanelConfirm`, `WMFilePanelCancel`, `WMFilePanelEditLocation` | acionados pelo programa |
| `WMGetFilePanelWindow` | a janela dele |
| `WMFreeFilePanel` | ao terminar |

### Uma janela de gerenciador de arquivos

`WMCreateFileManagerPanel(scr, abrir, data)` é a janela do wmfiles: sem OK
nem Cancelar, não modal; pastas são abertas nela mesma, arquivos abertos vão
para `abrir`. Junto vêm `WMShowFilePanelDirectory`, `WMSetFilePanelSplit`
(dois painéis), `WMSelectFilePanelPaths`, `WMShowFilePanelProperties`,
`WMShowFilePanelRecentFiles`. Cópias, movimentações e exclusões que ela
inicia rodam em segundo plano, na janela "Operações com arquivos".

### Abrindo arquivos como um gerenciador de arquivos

```c
WMArray *paths = WMCreateArray(1);
WMAddToArray(paths, "/home/me/report.pdf");
WMOpenFiles(scr, win, paths);          /* by the default program of each type */
WMRunOpenWithPanel(scr, win, paths);   /* asks which program */
WMFreeArray(paths);
WMOpenURI(scr, win, "https://example.org/");   /* by the program of its scheme; file: as WMOpenFiles */
```

## Painel de fontes

```c
WMFontPanel *fp = WMGetFontPanel(scr);
WMSetFontPanelFont(fp, "Sans:pixelsize=14");
WMSetFontPanelAction(fp, fontChosen, app);   /* WMAction2: (panel, data) */
WMShowFontPanel(fp);
...
WMFont *f = WMGetFontPanelFont(fp);          /* retained */
char *name = WMGetFontPanelFontName(fp);     /* new */
```

Também `WMHideFontPanel`, `WMFreeFontPanel`, `WMGetFontPanelWindow`.

## Painel de cores

```c
WMColorPanel *cp = WMGetColorPanel(scr);
WMSetColorPanelColor(cp, color);
WMSetColorPanelPickerMode(cp, WMWheelModeColorPanel);
WMSetColorPanelAction(cp, colorChosen, app);
WMShowColorPanel(cp);
```

Modos: roda, cinza, RGB, CMYK, HSB, paleta, lista de cores. Também
`WMGetColorPanelColor`, `WMGetColorPanelPickerMode`, `WMCloseColorPanel`,
`WMFreeColorPanel`, `WMGetColorPanelWindow`. Um `WMColorWell` o abre sozinho.

## Seletor de ícones

```c
char *icon = WMRunIconChooserPanel(scr, win, _("Choose an Icon"), current);  /* new; "" none; NULL cancelled */
```

Os ícones do tema por categoria, desenhados, com uma prévia.

## Painéis da sessão

| Função | Cabeçalho | Para quê |
|---|---|---|
| `WMRunSourceChooser` | `WScreenMap.h` | qual monitor ou janela compartilhar |
| `netpanel_show`, `btpanel_show` | `WNetPanel.h`, `WBtPanel.h` | as configurações de rede e de Bluetooth |

Veja o [capítulo 9](09-desktop-e-sistema.md).
