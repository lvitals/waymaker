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

### Formulários e as partes de uma janela

As partes de que a maioria das janelas é feita são uma chamada cada, e
criam caixas, frames, rótulos e botões comuns:

```c
WMBox *WMAddBoxRow(WMBox *column, Bool expand);        /* a row added to a column */
WMBox *WMAddBoxColumn(WMBox *row, Bool expand);        /* a column added to a row */
WMBox *WMAddBoxFrame(WMBox *box, const char *title, Bool expand);   /* a titled frame, the column in it */
WMBox *WMAddFormRow(WMBox *column, const char *label, WMWidget *widget, Bool expand);
WMBox *WMAddBoxGrid(WMBox *box, WMWidget **widgets, int count, int columns, Bool expand);
WMBox *WMAddDialogButtons(WMBox *column, const char *cancel, WMAction *cancelAction,
			  const char *ok, WMAction *okAction, void *clientData);
```

`WMAddFormRow` põe um rótulo antes do seu widget; os rótulos das linhas de
formulário de uma coluna ficam da largura do mais largo, e se alinham de
novo quando um deles ganha um texto mais longo (outro idioma).
`WMAddDialogButtons` cria Cancelar (Escape) e OK (Return) embaixo à
direita, da mesma largura.

```c
content = WMCreateWindowBox(win);
WMAddFormRow(content, _("Name"), (WMWidget *)name, True);
WMAddFormRow(content, _("Folder"), (WMWidget *)folder, True);
WMAddBoxSpace(content, 0, True);
WMAddDialogButtons(content, _("Cancel"), cancel, _("Create"), create, app);
```

### Alinhando widgets que não estão num formulário

Widgets em linhas diferentes, até em frames diferentes, ficam da largura do
mais largo deles quando são juntados:

```c
void WMSetLayoutSameWidth(WMWidget *w, WMWidget *as);   /* NULL: on its own again */

WMSetLayoutSameWidth(colorName, textureName);   /* a column of names across two frames */
WMSetLayoutSameWidth(fontName, textureName);
```

Cada um do grupo continua medindo o próprio texto; o grupo acompanha
quando um deles muda, e um widget destruído sai dele. Não há nada a
liberar: o grupo dura enquanto durar um dos seus widgets.

### O que um widget ocupa na sua caixa

O que um widget ocupa numa caixa é do próprio widget, na largura e na
altura; `WMAddBoxWidget(box, w, expand, fill)` define os usuais, e estas
dizem o resto:

```c
void WMSetLayoutExpand(WMWidget *w, Bool horizontal, Bool vertical);   /* the room left */
void WMSetLayoutAlign(WMWidget *w, WMLayoutAlign horizontal, WMLayoutAlign vertical);
void WMSetLayoutSize(WMWidget *w, int width, int height);      /* WMLayoutNatural: measured */
void WMSetLayoutMaxSize(WMWidget *w, int width, int height);   /* 0: no limit */
void WMSetLayoutSpaceAfter(WMWidget *w, int space);
void WMAddBoxChild(WMBox *box, WMWidget *widget);              /* added with the ones it has */
```

- **Tamanho natural**: o que o widget mede a partir do que mostra
  (`WMGetWidgetPreferredSize`). `WMSetLayoutSize` dá um tamanho num lado no
  lugar dele (o outro `WMLayoutNatural`).
- **Expand**: ele fica com uma parte do espaço que sobra ao longo da caixa,
  nunca mais que o seu máximo (o que ele não usa vai para os outros). Com
  menos espaço do que precisam, os que expandem devolvem primeiro.
- **Alinhamento**: `WMLayoutAlignFill` (o espaço inteiro), `Start`,
  `Center`, `End`; `WMLayoutAlignDefault` é centralizado através de uma
  linha, no início através de uma coluna.

Uma caixa virada com `WMSetBoxHorizontal` mantém o que cada widget ocupa ao
longo dela e através dela. Um widget movido para outra caixa sai da que
estava.

### Grades

```c
WMBox *WMCreateGridBox(WMWidget *parent, int columns);
void WMSetLayoutCell(WMWidget *w, int column, int row, int columnSpan, int rowSpan);
```

Uma caixa em grade põe os widgets na próxima célula livre, linha a linha,
ou na dada com `WMSetLayoutCell` (abrangendo colunas e linhas). Uma coluna
tem a largura do seu widget mais largo, uma linha a altura do mais alto; o
espaço que sobra vai para as colunas e linhas dos widgets que expandem
naquela direção. É um `WMBox` comum: as mesmas chamadas adicionam a ela, e
`WMSetBoxHomogeneous` deixa todas as células iguais (um teclado numérico,
que `WMAddBoxGrid` cria numa chamada).

### Linhas que quebram

```c
WMBox *WMCreateWrapBox(WMWidget *parent);
```

Uma linha cujos widgets continuam na linha seguinte quando não cabem, como
as palavras de um texto, de novo a cada largura: botões com textos
traduzidos, as fotos de uma galeria. Cada linha tem a altura do seu widget
mais alto, e os que expandem dividem o que sobra dela. Adicionada a uma
coluna com fill, recebe a altura de que precisa na largura da coluna.

```c
WMBox *gallery = WMCreateWrapBox(column);

WMSetBoxHomogeneous(gallery, True);              /* todas iguais, em colunas: quantas couberem */
WMAddBoxWidget(gallery, picture, True, False);   /* expandindo: de borda a borda */
WMAddBoxWidget(column, gallery, False, True);
```

Uma linha com espaço sobrando fica no meio quando o seu primeiro widget
pede: `WMSetLayoutAlign(w, WMLayoutAlignCenter, WMLayoutAlignDefault)`.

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

Não é preciso chamar nada. Mudar um texto, uma fonte, uma imagem ou os
itens de um widget (as linhas de uma lista também), exibir ou esconder um
widget, ou mudar o que ele ocupa na caixa, refaz o layout da janela
sozinho: uma vez, antes da próxima pintura, e só quando o necessário mudou.
Uma janela cresce quando o conteúdo precisa de mais espaço; uma maior do que
precisa fica como está. Numa página, numa aba ou num frame de tamanho
próprio, só as caixas dentro dele são refeitas.

Acrescentar widgets a uma caixa, removê-los ou destruí-los, ou mudar como a
caixa os arranja não custa nada a cada chamada: a caixa é arranjada uma vez,
no próximo flush, por mais mudanças que venham antes; no que ainda não
aparece (uma janela sendo montada, uma página não escolhida), uma vez,
quando aparece. Ler um tamanho (`WMGetViewSize`, `WMGetViewPosition`,
`WMWidgetWidth`, `WMWidgetHeight`) arranja antes o que está pendente para
ele, então o código que posiciona algo pelo tamanho de uma caixa lê o
tamanho certo. O tamanho da própria janela acompanha no flush.

Cada layout é um passe: cada widget é medido uma vez nele, o seu tamanho e
depois a sua altura na largura que recebe, por mais fundo que as caixas se
aninhem.

```c
void WMRelayoutWindow(WMWindow *win);   /* at once: the window's size and minimum too */
void WMRelayoutBox(WMBox *box);         /* at once: one box and the boxes in it */
void WMFitWindow(WMWindow *win);        /* the window at its content's size, smaller too */
```

Chame `WMRelayoutWindow` só quando o código precisa do novo tamanho ou do
novo mínimo da janela logo depois (uma janela que cresce para uma parte
acrescentada e depois posiciona algo a partir dela). `WMFitWindow` deixa a
janela exatamente do tamanho do conteúdo, menor também — antes de exibir de
novo um diálogo reaproveitado com um texto mais curto.

Widgets escondidos (`WMUnmapWidget`) não ocupam espaço: exibir ou esconder
uma parte de um diálogo (uma linha de erro, uma seção avançada) é mapeá-la ou
desmapeá-la.

### Um widget que se mede

Um widget próprio (uma área de desenho que mostra algo cujo tamanho depende
do que mostra) informa o seu tamanho às caixas com procedimentos de medida:

```c
typedef struct WMMeasureProcs {
	Bool (*measures)(WMWidget *w);              /* NULL: always; False now: the size it was given */
	WMSize (*preferredSize)(WMWidget *w);       /* the size it needs for what it shows */
	int (*heightForWidth)(WMWidget *w, int width);   /* NULL, or -1: as tall at any width */
} WMMeasureProcs;

void WMSetWidgetMeasureProcs(WMWidget *w, const WMMeasureProcs *procs);   /* procs: a static table */
```

Quando o que ele mostra muda, `WMSetWidgetPreferredSize(w, 0, 0)` (os dois
lados medidos) avisa o layout, que o mede de novo antes da próxima pintura;
cada widget da libwings é feito assim. Os procedimentos são chamados uma vez
em cada passe de layout (`preferredSize` para o tamanho, `heightForWidth`
na largura que ele recebe); um widget que segura outros os lê com
`WMGetWidgetPreferredSize` e `WMGetWidgetHeightForWidth`, que durante um
passe respondem o que o passe mediu. Um widget sem procedimentos de
medida fica com o tamanho com que foi adicionado, ou com o dado por
`WMSetWidgetPreferredSize`.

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
- Rótulos de formulário com `WMAddFormRow`, colunas entre frames com
  `WMSetLayoutSameWidth`; nenhuma largura calculada à mão.
- Nada de `WMRelayoutWindow` depois que textos mudam: o layout acompanha
  sozinho. Uma janela que vive muito tempo observa
  `WMLanguageDidChangeNotification` e `WMSystemFontsDidChangeNotification`
  para definir de novo os textos e as fontes.
- Testada com zoom de 200% e com uma tradução longa: nada cortado.
