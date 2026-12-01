# 7. Eventos, entrada e acessibilidade

## O evento

```c
typedef struct WMEvent {
	int type;                /* KeyPress, ButtonPress, MotionNotify... */
	WMView *window;          /* top level view that received it */
	WMView *view;            /* view it is delivered to */
	unsigned long time;      /* milliseconds */
	int x, y;                /* pointer, relative to view */
	int x_root, y_root;      /* pointer, screen coordinates */
	unsigned int state;      /* modifiers and buttons before the event */
	unsigned int button;     /* ButtonPress, ButtonRelease */
	unsigned int keysym;     /* KeyPress, KeyRelease */
	char text[8];            /* KeyPress: the UTF-8 the key types */
	int width, height;       /* ConfigureNotify */
	int detail;              /* crossing/focus detail, ClientMessage kind */
	int touchId;             /* TouchBegin...: the finger */
} WMEvent;
```

| Tipo | Máscara | Quando |
|---|---|---|
| `KeyPress`, `KeyRelease` | `KeyPressMask`, `KeyReleaseMask` | uma tecla (para a view com foco) |
| `ButtonPress`, `ButtonRelease` | `ButtonPressMask`, `ButtonReleaseMask` | um botão; `Button4`/`Button5` a roda para cima/baixo, `Button6`/`Button7` esquerda/direita, `Button8`/`Button9` voltar/avançar |
| `MotionNotify` | `PointerMotionMask`, `ButtonMotionMask` | o ponteiro se moveu (com botão apertado: `ButtonMotionMask`) |
| `EnterNotify`, `LeaveNotify` | `EnterWindowMask`, `LeaveWindowMask` | o ponteiro entrou, saiu |
| `FocusIn`, `FocusOut` | `FocusChangeMask` | o foco do teclado |
| `Expose` | `ExposureMask` | uma repintura (procedimentos de pintura são mais simples) |
| `ConfigureNotify` | `StructureNotifyMask` | o novo tamanho de uma janela (`detail == WMConfigureExact`: imposto pelo compositor) |
| `MapNotify`, `UnmapNotify`, `DestroyNotify` | `StructureNotifyMask` | exibida, escondida, destruída |
| `ClientMessage` | `ClientMessageMask` | `detail == WMWindowCloseRequest`: a pessoa fecha a janela |
| `TouchBegin`, `TouchUpdate`, `TouchEnd`, `TouchCancel` | `TouchMask` | dedos numa tela de toque |

Modificadores em `state`: `ShiftMask`, `LockMask`, `ControlMask`,
`Mod1Mask` (Alt), `Mod2Mask` (Num Lock), `Mod4Mask` (Super), e
`Button1Mask`...`Button5Mask` para os botões apertados.

## Tratando eventos

```c
static void pressed(WMEvent *event, void *data)
{
	if (event->button == Button3)
		showMenu(data, event->x_root, event->y_root);
	else if (event->button == Button1 && WMIsDoubleClick(event))
		open(data);
}

WMCreateEventHandler(WMWidgetView(widget), ButtonPressMask, pressed, app);
WMDeleteEventHandler(WMWidgetView(widget), ButtonPressMask, pressed, app);
```

- Eventos do ponteiro vão para a **view mais funda sob o ponteiro que os
  pediu**. Enquanto um botão está apertado, a view que recebeu o clique
  continua recebendo o movimento e a soltura (uma captura implícita).
- `WMIsDoubleClick(event)` identifica um segundo clique dentro do intervalo
  (`WMSetDoubleClickDelay`).
- `WMHookEventHandler(hook)` vê todo evento antes do despacho (devolva
  diferente de zero para consumi-lo); retorna o hook anterior, para
  encadear.
- `WMHandleEvent(event)` entrega um evento criado pelo programa (testes,
  entrada sintética).

## O teclado

### Teclas

`event->keysym` traz o símbolo da tecla (os valores que o xkbcommon dá) e
`event->text` o UTF-8 que ela digita, com o layout, as teclas mortas e a
composição já aplicados. A libwings define as teclas que usa como `WK_*`:
`WK_Return`, `WK_KP_Enter`, `WK_Escape`, `WK_Tab`, `WK_ISO_Left_Tab`,
`WK_BackSpace`, `WK_Delete`, `WK_Home`, `WK_End`, `WK_Left`, `WK_Right`,
`WK_Up`, `WK_Down`, `WK_Page_Up`, `WK_Page_Down`, `WK_Insert`, `WK_Menu`,
`WK_F1`...`WK_F12`, `WK_space`, os modificadores e as teclas do teclado
numérico. Letras são o próprio código (`'a'`).

```c
unsigned plus = WMKeysymForName("plus");   /* by name; 0 if unknown */
const char *name = WMNameForKeysym(event->keysym);
```

### Foco e a cadeia de responders

Uma tecla vai para a **view com foco** da janela. Se essa view não a usa,
ela sobe pela cadeia de responders (o próximo responder de cada view, por
padrão o pai) até a janela, que trata os **equivalentes de teclado** dos
botões:

```c
WMSetButtonKeyEquivalent(cancel, WK_Escape, 0);
WMSetButtonImageDefault(ok);                     /* Return */
WMSetButtonKeyEquivalent(save, 's', ControlMask);
```

| Função | Para quê |
|---|---|
| `WMSetFocusToWidget(w)`, `WMSetFocusToView(v)` | dar o foco |
| `WMGetFocusedView(janela)` | quem o tem |
| `WMSetViewAcceptsFocus(view, True)` | uma view própria recebe o foco (e o Tab chega a ela) |
| `WMSetViewHandlesTab(view, True)` | o Tab vai para a view em vez de mover o foco |
| `WMSetViewNextResponder`, `WMRelayToNextResponder` | a cadeia, para views próprias |
| `WMSetTextFieldNextTextField`, `WMSetTextFieldPrevTextField` | a ordem do Tab entre campos |

Tab e Shift+Tab movem o foco entre os widgets da janela que o recebem.

### Teclas globais de zoom

Ctrl +, Ctrl − e Ctrl 0 aplicam zoom à janela
([capítulo 3](03-janelas-e-layout.md#zoom)); uma view que precisa dessas
teclas fica com elas usando `WMSetViewHandlesZoomKeys`.

## Telas de toque

Um toque é entregue como um clique, e arrastar um dedo como o ponteiro,
então todo widget funciona com os dedos. Views que querem os dedos em si
selecionam `TouchMask` e recebem `TouchBegin`, `TouchUpdate`, `TouchEnd`,
`TouchCancel`, cada um com seu `touchId`. Dois dedos rolam a view sob eles;
`WMTouchscreenNaturalScrolling()` informa a direção escolhida pela pessoa e
`WMScrollViewAt(top, x, y, dx, dy)` rola a view num ponto.

## O formato do ponteiro

```c
WMSetWidgetCursor(link, WCPointer);   /* WCDefault, WCText, WCPointer, WCMove, WCResizeH,
                                         WCResizeV, WCWait, WCCrosshair, WCNotAllowed */
```

## Área de transferência e seleção primária

O caso simples, texto:

```c
WMSetSelectionText(WMWidgetView(win), WMSelectionClipboard, "copied text");

static void pasted(WMView *view, WMSelectionType sel, const char *mime, WMData *data, void *cdata)
{
	if (data)
		insert(cdata, WMDataBytes(data), WMGetDataLength(data));
}
WMRequestSelection(WMWidgetView(win), WMSelectionClipboard, "text/plain;charset=utf-8", pasted, app);
```

`WMSelectionPrimary` é a seleção colada com o botão do meio. Campos de
texto, texto e rótulos selecionáveis fazem tudo isso sozinhos.

Oferecendo outros tipos (arquivos como `text/uri-list`, uma imagem):

```c
static WMData *convert(WMView *view, WMSelectionType sel, const char *mime, void *cdata)
{
	if (strcmp(mime, "text/uri-list") == 0)
		return WMCreateDataWithBytes(uris, (unsigned)strlen(uris));
	return NULL;
}
static WMSelectionProcs procs = { convert, lost, NULL };
static const char *const types[] = { "text/uri-list", NULL };

WMCreateSelectionHandlerWithTypes(view, WMSelectionClipboard, &procs, app, types);
```

`WMDeleteSelectionHandler` abre mão dela; `selectionLost` avisa quando outro
programa a pegou; `WMGetSelectionOwnerView` diz qual view do programa é a
dona.

## Arrastar e soltar

Uma **origem** descreve o que oferece:

```c
static WMArray *dropTypes(WMView *self)
{
	WMArray *a = WMCreateArray(1);
	WMAddToArray(a, "text/uri-list");
	return a;
}
static WMData *fetch(WMView *self, char *type) { return WMCreateDataWithBytes(uris, n); }
static WMDragSourceProcs source = { dropTypes, NULL, NULL, NULL, NULL, NULL, fetch };

WMSetViewDraggable(view, &source, dragImage);
```

Um **destino** registra os tipos que aceita e os recebe:

```c
static void perform(WMView *self, WMArray *dropData, WMArray *operations, WMPoint *where)
{
	WMData *d = WMGetFromArray(dropData, 0);   /* the data of the first type asked */
	/* ... */
}
static WMDragDestinationProcs dest = { NULL, NULL, NULL, NULL, perform, NULL };
WMArray *types = WMCreateArray(1);

WMAddToArray(types, "text/uri-list");
WMRegisterViewForDraggedTypes(view, types);
WMSetViewDragDestinationProcs(view, &dest);
```

Deixados `NULL`, `requiredDataTypes` aceita todos os tipos oferecidos e
`allowedOperation` a operação que a origem quer. As operações são
`WDOperationCopy`, `WDOperationMove`, `WDOperationLink`, `WDOperationAsk` (um
menu na hora de soltar); `allowedOperation` escolhe pelos tipos e
`WMGetDragLocationInView` diz onde o arrasto está. Também:
`WMDragImageFromView`, `WMIsDraggingFromView`, `WMSetViewDragImage`,
`WMReleaseViewDragImage`, `WMUnsetViewDraggable`,
`WMUnregisterViewDraggedTypes`, `WMCreateDragOperationArray`,
`WMCreateDragOperationItem`.

## Acessibilidade — `WAccessibility.h`

Todo programa ganha estes recursos incluindo o cabeçalho; a tela de login e
o WPrefs os oferecem à pessoa.

| Recurso | Funções |
|---|---|
| Alto contraste: widgets em preto e branco, mesmas formas | `WMSetHighContrast`, `WMGetHighContrast` |
| Alerta visual: `WMBell` pisca as janelas | `WMSetVisualBell`, `WMGetVisualBell`, `WMFlashScreen` |
| Teclas de aderência: modificadores seguros para a próxima tecla | `WMSetStickyKeys`, `WMGetStickyKeys`, `WMGetStickyModifiers`, `WMGetStickyLockedModifiers` |
| Teclas lentas: uma tecla só conta se segurada por um tempo | `WMSetSlowKeys(ms)`, `WMGetSlowKeys` (`WMDefaultSlowKeysDelay`) |
| Teclas de repercussão: uma tecla repetida cedo demais é ignorada | `WMSetBounceKeys(ms)`, `WMGetBounceKeys` (`WMDefaultBounceKeysDelay`) |
| Leitor de tela: o widget com foco é falado | `WMSetScreenReader`, `WMGetScreenReader`, `WMDescribeWidget` |
| Fala | `WMSpeechAvailable`, `WMSpeak(texto, interromper)`, `WMStopSpeaking` |
| Filtro de teclas para um laço próprio | `WMFilterAccessKeyEvent` |

O que o programa faz por eles:

- Dar um nome a widgets sem texto (um botão de imagem, um campo ao lado de
  um ícone): `WMSetWidgetAccessibleName(button, _("Search"))`.
- Falar o que importa com `WMSpeak` quando o leitor de tela está ligado (um
  erro, um resultado): `if (WMGetScreenReader(scr)) WMSpeak(text, False);`.
- Usar as cores do tema, nunca cores próprias para texto sobre o fundo do
  tema, para o alto contraste funcionar.
- Deixar toda ação alcançável pelo teclado (foco, Return, Escape,
  equivalentes de teclado).
