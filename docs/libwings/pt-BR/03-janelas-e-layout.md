# 3. Janelas e layout

## Criando janelas

```c
WMWindow *WMCreateWindow(WMScreen *screen, const char *name);
WMWindow *WMCreateWindowWithStyle(WMScreen *screen, const char *name, int style);
WMWindow *WMCreatePanelForWindow(WMWindow *owner, const char *name);
WMWindow *WMCreatePanelWithStyleForWindow(WMWindow *owner, const char *name, int style);
```

- `name` identifica o tipo de janela dentro do programa (não aparece).
- Um **painel** é uma janela que pertence a outra (um diálogo): o compositor
  o mantém sobre a dona e o posiciona ali. `WMChangePanelOwner` o passa para
  outra dona.
- `style` combina `WMTitledWindowMask` (barra de título),
  `WMClosableWindowMask` (botão de fechar), `WMMiniaturizableWindowMask`,
  `WMResizableWindowMask`; `WMBorderlessWindowMask` é nenhum.
  `WMCreateWindow` usa os quatro.

### Funções de janela

| Função | Para quê |
|---|---|
| `WMSetWindowTitle`, `WMGetWindowTitle` | o título |
| `WMSetWindowCloseAction(win, ação, data)` | chamada quando a pessoa fecha a janela (o botão de fechar, o menu ou as teclas do compositor); sem ela, a janela só é escondida |
| `WMCloseWindow(win)` | como se a pessoa fechasse: roda a ação de fechar, ou esconde |
| `WMSetWindowLevel(win, nível)` | `WMNormalWindowLevel`, `WMFloatingWindowLevel`, `WMModalPanelWindowLevel`... |
| `WMSetWindowMinSize`, `WMSetWindowMaxSize` | limites, em pixels lógicos |
| `WMSetWindowFixedSize(win, True)` | um tamanho só: o do conteúdo (veja abaixo) |
| `WMSetWindowAspectRatio`, `WMSetWindowBaseSize`, `WMSetWindowResizeIncrements` | dicas de tamanho |
| `WMSetWindowInitialPosition`, `WMSetWindowUserPosition` | um desejo; quem posiciona janelas é o compositor |
| `WMSetWindowFullscreen(win, True)` | a tela inteira, sem moldura (antes de realizar) |
| `WMSetWindowFullscreenOutput(win, n)` | tela cheia no monitor `n` (1 .. `WMScreenOutputCount`) |
| `WMSetWindowDocumentEdited(win, True)` | alterações não salvas (uma marca na barra de título) |
| `WMSetWindowMiniwindowTitle`, `WMSetWindowMiniwindowImage`, `WMSetWindowMiniwindowPixmap` | título e imagem quando miniaturizada |
| `WMSetWindowRefusesKeyboard(win, True)` | nunca recebe o teclado (uma imagem mostrada em outro monitor) |
| `WMSetWindowInhibitsShortcuts(win, True)` | os atalhos do próprio compositor chegam à janela (para capturar uma tecla) |
| `WMSetWindowForeignParent(win, handle)` | o diálogo de uma janela de outro programa (handle do xdg-foreign) |
| `WMSetNextWindowActivationToken(scr, token)` | a próxima janela exibida vem para a frente com um token dado por outro programa |
| `WMIsWindowSizeImposed(win)` | maximizada, em tela cheia ou lado a lado: não salve esse tamanho |
| `WMGetWindowBounds(win, &w, &h)` | o maior espaço que o compositor tem (a tela menos docks e painéis) |
| `WMGetWindowStyle` | o estilo com que foi criada |

### Salvando e restaurando o tamanho de uma janela

```c
/* at close */
if (!WMIsWindowSizeImposed(win)) {
	WMSetUDIntegerForKey(ud, WMWidgetWidth(win), "WindowWidth");
	WMSetUDIntegerForKey(ud, WMWidgetHeight(win), "WindowHeight");
}
/* at start, after realizing: never below what the content needs */
WMResizeWidget(win, WMGetUDIntegerForKey(ud, "WindowWidth"), WMGetUDIntegerForKey(ud, "WindowHeight"));
```

## Layout: linhas e colunas

Uma janela é montada com **caixas** (boxes). Uma caixa distribui os filhos
numa direção, cada um no tamanho de que precisa, e a janela nunca fica menor
que o conteúdo. Nunca calcule coordenadas para os widgets de uma janela.

```c
WMBox *WMCreateWindowBox(WMWindow *win);   /* a column filling the window, margins, spacing */
WMBox *WMCreateRowBox(WMWidget *parent);   /* horizontal, WMDefaultSpacing */
WMBox *WMCreateColumnBox(WMWidget *parent);/* vertical, WMDefaultSpacing */

void WMAddBoxWidget(WMBox *box, WMWidget *widget, Bool expand, Bool fill);
void WMAddBoxWidgetAtEnd(WMBox *box, WMWidget *widget, Bool expand, Bool fill);
void WMAddBoxSpace(WMBox *box, int size, Bool expand);
```

- **`expand`**: o widget ocupa o espaço que sobra ao longo da caixa (um campo
  de texto numa linha, uma lista numa coluna). Vários filhos que expandem
  dividem esse espaço.
- **`fill`**: o widget ocupa toda a espessura da caixa no outro sentido (uma
  linha adicionada a uma coluna com `fill` atravessa a largura da janela).
- **`WMAddBoxSpace(box, 0, True)`** é uma mola: o que vem depois vai para a
  outra ponta. `WMAddBoxSpace(box, n, False)` é um espaço fixo.
- **`WMAddBoxWidgetAtEnd`** empilha a partir da outra ponta (a direita de
  uma linha, o fundo de uma coluna).

Os formatos de sempre:

```c
/* a label and its field */
row = WMCreateRowBox(content);
WMAddBoxWidget(row, label, False, False);
WMAddBoxWidget(row, field, True, True);
WMAddBoxWidget(content, row, False, True);

/* a list that takes the room of the window */
WMAddBoxWidget(content, list, True, True);

/* the buttons at the bottom right */
WMAddBoxSpace(content, 0, True);
row = WMCreateRowBox(content);
WMAddBoxSpace(row, 0, True);
WMAddBoxWidget(row, cancel, False, False);
WMAddBoxWidget(row, ok, False, False);
WMAddBoxWidget(content, row, False, True);
```

### Alinhando os rótulos de um formulário

Rótulos de comprimentos diferentes ficam da largura do mais largo:

```c
unsigned widest = 0;
for (i = 0; i < n; i++)
	widest = WMAX(widest, WMGetWidgetPreferredSize(labels[i]).width);
for (i = 0; i < n; i++)
	WMSetWidgetPreferredSize(labels[i], widest, 0);   /* 0: height measured */
```

### Tamanhos

| Função | Para quê |
|---|---|
| `WMGetWidgetPreferredSize(w)` | o que o widget precisa para o que mostra |
| `WMSetWidgetPreferredSize(w, largura, altura)` | um tamanho próprio; 0 num lado o mantém medido |
| `WMGetWidgetHeightForWidth(w, largura)` | a altura de que precisa numa largura (textos com quebra) |
| `WMLettersWidth(fonte, n)` | a largura de `n` letras: medida para campos, listas, rótulos com quebra |
| `WMSetBoxSpacing(box, n)`, `WMSetBoxBorderWidth(box, n)` | espaço entre os filhos e em volta |
| `WMSetBoxHorizontal(box, flag)` | a direção de uma caixa criada com `WMCreateBox` |
| `WMSetBoxSubviewSize(box, view, expand, tamanho)` | muda um filho já na caixa (`WMBoxNaturalSize`: medido) |
| `WMRemoveBoxSubview(box, view)` | tira um filho |
| `WMAddBoxSubview(box, view, expand, fill, min, max, espaço)` | adiciona uma view (não um widget) com limites |
| `WMCreateDrawingArea(pai)` | uma view para pintar que as caixas posicionam ([capítulo 6](06-desenho.md)) |

Use tamanhos em letras, não em pixels, para o que contém texto:

```c
WMSetWidgetPreferredSize(field, (unsigned)WMLettersWidth(font, WMFieldLetters), 0);
WMSetWidgetPreferredSize(message, (unsigned)WMLettersWidth(font, WMWrapMeasureLetters), 0);
WMSetLabelWraps(message, True);
```

### As métricas com nome

As janelas usam estas em vez de números próprios, para que todos os
programas da sessão fiquem parecidos:

| Nome | Valor | Uso |
|---|---|---|
| `WMTightSpacing` | 2 | um título sobre o que ele nomeia |
| `WMSmallSpacing` | 4 | botões de barra de ferramentas, linhas de uma lista de campos |
| `WMCompactSpacing` | 6 | painéis cheios |
| `WMDefaultSpacing` | 8 | entre os widgets de uma linha ou coluna |
| `WMLargeSpacing` | 12 | entre grupos |
| `WMDefaultMargin` | 14 | em volta do conteúdo de uma janela |
| `WMPanelMargin` | 10 | dentro de um frame |
| `WMControlPadding` | 10 | a linha de texto de um botão e mais isso |
| `WMFieldPadding` | 8 | a linha de texto de um campo e mais isso |
| `WMButtonTextMargin` | 12 | o texto de um botão afastado de cada lado |
| `WMMinButtonWidth` | 80 | os botões de um painel, todos iguais |
| `WMWrapMeasureLetters` | 50 | letras por linha de um texto com quebra |
| `WMFieldLetters` | 20 | letras de um campo de texto |
| `WMListLetters` | 20 | letras de uma lista |
| `WMListVisibleRows` | 5 | linhas que uma lista pede |
| `WMSliderLength`, `WMSliderThickness` | 140, 18 | um slider |
| `WMPanelIconSize` | 64 | o ícone de um alerta |
| `WMPanelTitlePixels` | 24 | o título em negrito de um painel |
| `WMConnectionListHeight` | 210 | as listas dos painéis de conexão |

Os botões de um diálogo ficam iguais assim:

```c
WMSetWidgetPreferredSize(ok, (unsigned)WMAX(WMMinButtonWidth, (int)WMGetButtonPreferredWidth(ok)), 0);
```

### Quando o conteúdo muda

A janela mede o conteúdo ao ser realizada e quando mandam:

```c
void WMRelayoutWindow(WMWindow *win);   /* measured again: the minimum, the size if smaller */
void WMRelayoutBox(WMBox *box);         /* one box and the boxes in it */
void WMFitWindow(WMWindow *win);        /* the window at its content's size, smaller too */
```

Chame `WMRelayoutWindow` depois de mudar textos que mudam tamanhos (um
rótulo com quebra, os itens de um botão pop-up, um widget exibido ou
escondido). Uma janela só cresce sozinha; `WMFitWindow` a deixa exatamente
do tamanho do conteúdo, menor também — antes de exibir de novo um diálogo
reaproveitado com um texto mais curto.

Widgets escondidos (`WMUnmapWidget`) não ocupam espaço: exibir ou esconder
uma parte de um diálogo (uma linha de erro, uma seção avançada) é mapeá-la ou
desmapeá-la e chamar `WMRelayoutWindow`.

### Layout à mão

Um pai que não é caixa (um frame, uma página de abas, uma view simples)
posiciona os filhos por coordenadas: `WMMoveWidget`, `WMResizeWidget`, e
`WMSetViewExpandsToParent(view, topo, esquerda, direita, baixo)` para
acompanhar o tamanho do pai com margens. Prefira uma caixa dentro dele:

```c
WMBox *box = WMCreateColumnBox(frame);
WMSetViewExpandsToParent(WMWidgetView(box), 0, 0, 0, 0);
```

## Janelas de tamanho fixo

```c
void WMSetWindowFixedSize(WMWindow *win, Bool flag);
```

Uma janela de tamanho fixo tem exatamente o tamanho do conteúdo: é ajustada
de novo quando o conteúdo muda (encolhendo também, para não sobrar espaço
vazio), o compositor é informado de que o menor e o maior tamanho são iguais,
e ela não oferece redimensionar nem maximizar (sem botão de maximizar, uma
borda fina no lugar da barra de redimensionar). Ela cresce e encolhe com o
zoom.

**Use só em popups de consulta rápida**, tenham pouca ou muita informação:
um alerta, um pedido de senha, o progresso de uma operação, um texto para
ler com rolagem. Nunca numa janela em que a pessoa trabalha por muito tempo,
redimensiona ou fica movendo: nessas, mais espaço e maximizar são escolha
dela.

```c
dialog = WMCreatePanelForWindow(owner, "askName");
content = WMCreateWindowBox(dialog);
/* ... */
WMSetWindowMinSize(dialog, (unsigned)WMLettersWidth(font, 40), 0);  /* a width of its own, optional */
WMSetWindowFixedSize(dialog, True);   /* WMCreateWindowBox already set the layout */
WMRealizeWidget(dialog);
```

Num diálogo de tamanho fixo, dê a uma mensagem com quebra a largura
preferida 1 (`WMSetWidgetPreferredSize(label, 1, 0)`), para que ela quebre na
largura da janela e a deixe mais alta em vez de mais larga.

## Zoom

Toda janela tem zoom com **Ctrl +**, **Ctrl −** e **Ctrl 0**, de 50% a
400%, nítida em todos os passos. Por padrão, a janela mantém o tamanho e o
conteúdo é redistribuído no espaço que ela tem (o gerenciador de arquivos
mostra menos colunas, mais largas). Janelas de tamanho fixo crescem e
encolhem em vez disso, nunca além do espaço da tela.

| Função | Para quê |
|---|---|
| `WMSetWindowZoom(win, z)`, `WMGetWindowZoom(win)` | o zoom (0,5 a 4) |
| `WMSetWindowZoomEnabled(win, False)` | as teclas não fazem nada |
| `WMSetWindowZoomResizesWindow(win, True)` | a janela cresce em vez de redistribuir |
| `WMSetViewHandlesZoomKeys(view, True)` | uma view com foco fica com as teclas (o tamanho da fonte de um terminal) |
| `WMNextZoomStep(z, direção)`, `WMZoomKeyDirection(evento)` | os passos, para um zoom próprio |

`UIZoom` no `WMGLOBAL` é o zoom com que novas janelas começam (e para onde
Ctrl 0 volta). `WMWindowZoomDidChangeNotification` avisa a mudança.

## Escala (HiDPI)

As coordenadas são pixels lógicos em todo lugar. Cada superfície tem uma
escala (a da saída: 1; 1,25; 1,5; 2...) e o painter renderiza texto, ícones
e SVG na resolução do dispositivo. O programa não precisa fazer nada, exceto
para imagens que ele mesmo gera: use `WMCreatePixmapWithRenderer`,
`WMCreateScalableIconPixmap` ou `WMPaintDeviceARGB` com
`WMPainterDeviceScale` para que fiquem nítidas ([capítulo 6](06-desenho.md)).

## Lista de conferência de uma janela

- Montada com `WMCreateWindowBox` e linhas/colunas; sem coordenadas.
- Textos em `_()`; tamanhos em letras (`WMLettersWidth`) onde o texto decide.
- Botões de um diálogo iguais (`WMMinButtonWidth`), o padrão com
  `WMSetButtonImageDefault` (Return), o de cancelar com
  `WMSetButtonKeyEquivalent(cancel, WK_Escape, 0)`.
- Uma ação de fechar (`WMSetWindowCloseAction`).
- `WMRelayoutWindow` depois que textos mudam; observar
  `WMLanguageDidChangeNotification` e `WMSystemFontsDidChangeNotification`
  quando a janela vive muito tempo.
- Testada com zoom de 200% e com uma tradução longa: nada cortado.
