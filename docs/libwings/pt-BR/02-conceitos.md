# 2. Conceitos fundamentais

## A aplicação e a tela

```c
void WMInitializeApplication(const char *applicationName, int *argc, char **argv);
void WMSetApplicationID(const char *id);        /* WUtil.h: the Wayland app_id */
WMScreen *WMOpenScreen(const char *display);    /* NULL: $WAYLAND_DISPLAY */
WMScreen *WMCreateScreen(WMBackend *backend);   /* any backend (headless...) */
void WMReleaseApplication(void);
```

- **O nome da aplicação** (`WMInitializeApplication`) é o domínio das
  configurações do programa: `WMGetStandardUserDefaults()` lê e grava
  `$XDG_CONFIG_HOME/waymaker/<nome>`. Chame-o primeiro, antes de qualquer
  outra coisa da libwings.
- **O ID da aplicação** (`WMSetApplicationID`) é como o compositor conhece as
  janelas. Deve ser o nome do arquivo `.desktop` do programa sem `.desktop`,
  para que a Dock e a lista de janelas achem o ícone e o nome. O padrão é o
  nome da aplicação.
- **A tela** (`WMScreen`) é a conexão com o display: toda janela, fonte, cor
  e pixmap pertence a uma. Um programa tem uma tela.

Outras funções da tela:

| Função | Para quê |
|---|---|
| `WMScreenWidth`, `WMScreenHeight` | tamanho da tela inteira (todos os monitores), em pixels lógicos |
| `WMScreenOutputCount` | os monitores para onde uma janela em tela cheia pode ir |
| `WMGetScreenAreaAt(scr, x, y)` | a área do monitor num ponto |
| `WMScreenBackend` | o backend em que a tela foi criada |
| `WMSetApplicationIconImage`, `WMSetApplicationIconPixmap`, `WMGetApplicationIconImage`, `WMGetApplicationIconPixmap` | o ícone do programa (alertas, miniaturas); publica `WMApplicationIconDidChangeNotification` |
| `WMCreateApplicationIconBlendedPixmap` | o ícone mesclado sobre uma cor |
| `WMBell` | o alerta sonoro (um flash com o alerta visual ligado) |
| `WMSetResourcePath`, `WMPathForResourceOfType` | onde os arquivos próprios do programa são procurados |
| `WMDestroyScreen` | fecha a tela |

## O laço principal

A libwings tem uma única thread e é orientada a eventos. Tudo — entrada,
timers, descritores de arquivo, repinturas — acontece num laço só:

```c
void WMScreenMainLoop(WMScreen *scr);     /* runs until WMBreakMainLoop */
void WMBreakMainLoop(WMScreen *scr);
Bool WMProcessEvents(WMScreen *scr, int timeout_ms);  /* one iteration */
Bool WMScreenPending(WMScreen *scr);
void WMFlushScreen(WMScreen *scr);        /* repaint and present what is dirty now */
```

Uma iteração despacha os eventos do backend, roda os timers vencidos, os
handlers ociosos quando não há mais nada pendente, os handlers de
descritores prontos, e repinta as views marcadas como sujas. As repinturas
são **acumuladas**: chamar `WMRedisplayWidget` dez vezes pinta uma vez.

Um programa com laço próprio (raro) chama `WMProcessEvents(scr, timeout)`
repetidamente; `timeout_ms < 0` espera até algo acontecer, `0` só consulta.

**Nunca bloqueie o laço.** Um `sleep`, um `waitpid` sem `WNOHANG` ou uma
requisição de rede síncrona congelam todas as janelas do programa. Trabalho
longo vai para fatias de timer, um handler de entrada num pipe ou um
processo filho (`WCmdJob.h`, [capítulo 9](09-desktop-e-sistema.md)).

### Laços modais

```c
void WMRunModalLoop(WMScreen *scr, WMView *view);   /* until WMBreakModalLoop */
void WMBreakModalLoop(WMScreen *scr);
```

Um laço modal é um laço aninhado que entrega entrada só a uma janela (um
diálogo) enquanto as outras continuam se repintando. `WMRunAlertPanel` e os
painéis de arquivo usam um. O código depois de `WMRunModalLoop` roda quando
o diálogo foi respondido:

```c
while (!answered)
	WMRunModalLoop(scr, WMWidgetView(dialog));
```

Prefira as variantes não modais quando o programa precisa continuar
funcionando com a pergunta aberta (`WMShowAlertPanel`, `WMShowInputPanel`).

## Timers, trabalho ocioso e descritores de arquivo

De `WUtil.h`:

```c
WMHandlerID WMAddTimerHandler(int milliseconds, WMCallback *callback, void *cdata);  /* once */
WMHandlerID WMAddPersistentTimerHandler(int milliseconds, WMCallback *callback, void *cdata);
void WMDeleteTimerHandler(WMHandlerID handlerID);
void WMDeleteTimerWithClientData(void *cdata);
WMHandlerID WMAddIdleHandler(WMCallback *callback, void *cdata);   /* once, when idle */
void WMDeleteIdleHandler(WMHandlerID handlerID);
WMHandlerID WMAddInputHandler(int fd, int condition, WMInputProc *proc, void *clientData);
void WMDeleteInputHandler(WMHandlerID handlerID);
```

- Um timer de disparo único some depois de rodar: não o apague nessa hora.
  Guarde o ID só para cancelá-lo antes que dispare.
- Um handler ocioso roda uma vez, quando nenhum evento espera: o lugar para
  trabalho dividido em fatias (processe uma parte, adicione o handler de novo).
- Um handler de entrada é chamado quando `fd` pode ser lido (`WIReadMask`),
  escrito (`WIWriteMask`) ou tem erro (`WIExceptMask`). Leia até `EAGAIN` ou
  o fim do arquivo, depois apague o handler e feche o descritor.

```c
static void readable(int fd, int mask, void *data)
{
	char buf[4096];
	ssize_t n = read(fd, buf, sizeof(buf));

	if (n <= 0) {                          /* end of file or error */
		WMDeleteInputHandler(*(WMHandlerID *)data);
		close(fd);
		return;
	}
	/* use buf[0..n) */
}
```

## Widgets e views

Todo widget é desenhado por uma **view** (`WMView`), um retângulo dentro do
pai. Só as views de nível superior (janelas, menus, balões, ícones de
arrastar) têm uma superfície no display; as de dentro são pintadas nela.
`WMWidgetView(widget)` dá a view de um widget; `WMWidgetOfView(view)` faz o
caminho inverso.

Widgets têm tipo (`WMButton *`, `WMList *`...) e qualquer widget pode ser
passado onde se espera um `WMWidget *` (`WMWidget` é `void`).

### A vida de um widget

1. **Criado** com o pai: `WMCreateButton(pai, WBTMomentaryPush)`. O pai é
   uma janela, uma caixa, um frame, uma página de abas ou qualquer widget.
2. **Posicionado**: adicionado a uma caixa (`WMAddBoxWidget`), ou movido e
   redimensionado à mão (`WMMoveWidget`, `WMResizeWidget`) num pai que não é
   caixa.
3. **Realizado**: `WMRealizeWidget(janela)` realiza a janela e todos os
   widgets dela; os tamanhos são medidos e a superfície é criada. Widgets
   criados depois que a janela foi realizada são realizados ao serem exibidos.
4. **Mapeado** (exibido): `WMMapWidget(w)`, ou `WMMapSubwidgets(pai)` para
   todos os filhos de um pai. Um widget é visível quando ele e todos os pais
   estão mapeados. `WMUnmapWidget` o esconde; um widget escondido não ocupa
   espaço numa caixa.
5. **Destruído**: `WMDestroyWidget(w)` destrói o widget **e todos os widgets
   dentro dele**. Destruir uma janela destrói a árvore inteira.

```c
WMRealizeWidget(win);
WMMapSubwidgets(win);     /* the window's direct children */
WMMapWidget(win);         /* the window itself: now it shows */
```

> `WMAddBoxWidget` mapeia o widget que adiciona (e o move para dentro da
> caixa quando ele foi criado em outro pai), então uma janela feita de caixas
> só precisa de `WMMapSubwidgets(win)` para a caixa de `WMCreateWindowBox` e
> de `WMMapWidget(win)`. Um widget posicionado à mão num frame, numa página
> de abas ou numa view precisa ser mapeado pelo programa. Quando algo não
> aparece, confira se ele e todos os pais estão mapeados.

### Funções genéricas de widget

| Função | Para quê |
|---|---|
| `WMWidgetScreen`, `WMWidgetView`, `WMWidgetOfView` | navegação |
| `WMMapWidget`, `WMUnmapWidget`, `WMWidgetIsMapped`, `WMMapSubwidgets`, `WMUnmapSubwidgets` | exibição |
| `WMRealizeWidget` | medir e criar a superfície |
| `WMMoveWidget`, `WMResizeWidget`, `WMWidgetWidth`, `WMWidgetHeight` | geometria à mão |
| `WMRaiseWidget`, `WMLowerWidget` | empilhamento entre irmãos |
| `WMReparentWidget(w, novoPai, x, y)` | mudar de pai |
| `WMDestroyWidget` | destruir junto com os filhos |
| `WMSetWidgetBackgroundColor`, `WMGetWidgetBackgroundColor`, `WMSetWidgetBackgroundPixmap`, `WMGetWidgetBackgroundPixmap` | fundo próprio |
| `WMRedisplayWidget` | pede uma repintura |
| `WMSetWidgetCursor(w, WCText)` | formato do ponteiro sobre ele |
| `WMWidgetIsFocusable` | se recebe o teclado |
| `WMHangData`, `WMGetHangedData` | um ponteiro do programa guardado no widget |

`WMHangData` é o jeito de chegar ao estado do programa num callback que só
recebe o widget:

```c
WMHangData(list, app);
...
App *app = WMGetHangedData(list);
```

## Memória e posse

A libwings tem regras fixas de posse, e o cabeçalho diz qual vale para cada
função:

- **"new string" / "new array"**: quem chama é dono do resultado e o libera
  (`wfree` para strings; `WMFreeArray` para arrays). Exemplos:
  `WMGetTextFieldText`, `WMGetBrowserPath`, `wstrprintf`, `wstrdup`.
- **Getters simples de texto** devolvem a string do próprio widget, válida
  até ela mudar; não a libere: `WMGetLabelText`, `WMGetButtonText`,
  `WMGetWindowTitle`, `WMGetPopUpButtonItem`.
- **Objetos com contagem de referências** — cores, fontes, pixmaps, imagens,
  property lists, dados, notificações — têm pares `Retain`/`Release`. Todo
  `WMCreate…` e todo getter de cores e fontes da tela (`WMTextColor`,
  `WMSystemFontOfSize`, `WMGetSystemPixmap`...) devolve uma referência que
  **quem chama precisa liberar**. Um widget que recebe uma retém a sua
  própria:

```c
WMColor *dim = WMSecondaryTextColor(scr);   /* +1 for us */
WMSetLabelTextColor(label, dim);            /* the label takes its own +1 */
WMReleaseColor(dim);                        /* ours given back */
```

- **Widgets** são liberados por `WMDestroyWidget` (com os filhos). Painéis
  têm funções próprias (`WMDestroyAlertPanel`, `WMFreeFilePanel`...).
- A memória vem de `wmalloc` (zerada; aborta se faltar, então não precisa
  conferir), `wrealloc`, `wfree`.

## Callbacks: ações, delegates e notificações

A libwings conta ao programa o que aconteceu de três jeitos.

**Ações** — uma função para a coisa principal que um widget faz:

```c
typedef void WMAction(WMWidget *self, void *clientData);
WMSetButtonAction(button, clicked, app);
WMSetListAction(list, chosen, app);
WMSetListDoubleAction(list, opened, app);
```

**Delegates** — uma estrutura de funções opcionais para widgets com vários
momentos (campos de texto, texto, browsers, abas):

```c
static WMTextFieldDelegate fieldDelegate = {
	NULL,            /* data */
	NULL,            /* didBeginEditing */
	fieldChanged,    /* didChange */
	fieldEnded,      /* didEndEditing */
	NULL, NULL       /* shouldBeginEditing, shouldEndEditing */
};
WMSetTextFieldDelegate(field, &fieldDelegate);
```

**Notificações** — mensagens com nome que qualquer um pode observar
(`WUtil.h`):

```c
static void sizeChanged(void *observer, WMNotification *n)
{
	WMView *view = WMGetNotificationObject(n);
	/* ... */
}

WMSetViewNotifySizeChanges(view, True);
WMAddNotificationObserver(sizeChanged, app, WMViewSizeDidChangeNotification, view);
...
WMRemoveNotificationObserver(app);        /* before app is freed */
```

`name == NULL` observa todos os nomes, `object == NULL` todos os remetentes.
Programas publicam as suas com `WMPostNotificationName(nome, objeto,
clientData)`, ou as enfileiram (`WMEnqueueNotification` com
`WMPostWhenIdle`, `WMPostASAP`, `WMPostNow`; `WMEnqueueCoalesceNotification`
junta as repetidas).

Notificações que a libwings publica:

| Nome | Objeto | Quando |
|---|---|---|
| `WMViewSizeDidChangeNotification` | a view | uma view mudou de tamanho (depois de `WMSetViewNotifySizeChanges`) |
| `WMViewRealizedNotification` | a view | uma view foi realizada |
| `WMViewFocusDidChangeNotification` | a view | o foco mudou |
| `WMWindowZoomDidChangeNotification` | a janela | o zoom mudou |
| `WMTextDidChangeNotification`, `WMTextDidBeginEditingNotification`, `WMTextDidEndEditingNotification` | o campo ou o texto | edição (no fim, o client data é um `WM…TextMovement`) |
| `WMListDidScrollNotification`, `WMListSelectionDidChangeNotification` | a lista | rolagem, seleção |
| `WMScrollerDidScrollNotification` | o scroller | rolagem |
| `WMScrollViewDidScrollNotification` | o scroll view | o conteúdo se moveu: rolado, ou ajustado depois de um redimensionamento |
| `WMSplitViewWillResizeSubviewsNotification`, `WMSplitViewDidResizeSubviewsNotification` | o split view | o divisor foi movido |
| `WMColorPanelColorChangedNotification`, `WMColorPanelDidCloseNotification` | o painel de cores | cor escolhida, painel fechado |
| `WMFontPanelFontChangedNotification` | o painel de fontes | fonte escolhida |
| `WMLanguageDidChangeNotification` | a tela | o idioma da sessão mudou |
| `WMSystemFontsDidChangeNotification` | a tela | as fontes do sistema mudaram |
| `WMPaletteDidChangeNotification` | a tela | as cores do tema mudaram |
| `WMApplicationIconDidChangeNotification` | a tela | o ícone do programa mudou |
| `WMUserDefaultsDidChangeNotification` | as configurações | um arquivo de configurações mudou |

As quatro últimas importam para toda aplicação: veja o
[capítulo 8](08-utilitarios.md) e o [capítulo 6](06-desenho.md).

## Eventos em um parágrafo

A entrada chega como `WMEvent` (teclas, botões, movimento, entrada/saída do
ponteiro, foco, toque, pedidos de fechar). Eventos do ponteiro vão para a
view mais funda sob o ponteiro que os pediu; teclas vão para a view com o
foco e depois sobem pela **cadeia de responders** até a janela. Widgets
tratam os próprios eventos; um programa adiciona handlers com
`WMCreateEventHandler(view, mask, proc, data)`. Tudo isso está no
[capítulo 7](07-eventos-e-entrada.md).

## Erros e mensagens

```c
wmessage("loaded %d files", n);    /* information */
wwarning("no icon for %s", name);  /* something odd */
werror("cannot read %s", path);    /* an error */
wsyserror("open %s", path);        /* with strerror(errno) */
wfatal("out of memory");           /* then the program ends */
```

Elas escrevem na saída de erro com o nome do programa; `wsetmessagehook`
as manda para outro lugar (um log, um teste).
