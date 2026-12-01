# 11. Backends, testes e convenções

## Backends

Um `WMBackend` exibe as superfícies que a libwings desenha e devolve a
entrada por `WMHandleEvent`. O programa escolhe um ao criar a tela:

| Backend | Criado com | Uso |
|---|---|---|
| Cliente Wayland | `WMOpenScreen(NULL)` ou `WMCreateScreen(WMCreateWaylandBackend(display))` | o caso normal |
| Headless | `WMCreateScreen(WMCreateHeadlessBackend(largura, altura))` | testes, imagens, ferramentas sem tela |

O backend Wayland fala o protocolo sozinho (sem libwayland): `wl_shm`,
`xdg-shell`, decorações do lado do servidor quando o compositor as oferece
(senão, a própria barra de título do Window Maker), escala fracionária com
viewporter, formatos de ponteiro, entrada de texto (teclados na tela),
tokens de ativação, keyboard-shortcuts-inhibit, xdg-foreign, os ladrilhos de
dockapp do Waymaker, e um teclado com os layouts do sistema, teclas mortas e
composição.

Escrever um backend (raro: o compositor embute a libwings assim) significa
preencher `WMBackendOps` (`createSurface`, `present`, `dispatch`,
`setSelection`...) e chamar `WMScreenSizeChanged`, `W_DeliverSelectionData`,
`W_ConvertSelection`, `W_LoseSelection`, `W_SetSurfaceScale` quando o display
mandar. `W_ViewSurface(view)` dá a `WMSurface` de uma view de nível superior.

### Decorações de janela

As barras de título e de redimensionar do Window Maker, como o compositor e o
backend Wayland as desenham: `WMDecorationTitleHeight`,
`WMDecorationResizeBarHeight`, `WMDecorationSideWidth`,
`WMPaintDecorationTitle`, `WMPaintDecorationResizeBar`,
`WMDecorationTitleArea` (qual botão está sob um ponto),
`WMDecorationResizeBarArea`, `WMPaintDecorationTitlePreview` e
`WMDecorationButtonAtPreview` (a prévia de um editor),
`WMDecorationButtonMetrics`, `WMDecorationTitleTruncated`,
`WMSetDecorationFont`, `WMReloadDecorationStyle`. Botões omitidos
(`WMDecoration.hidden`) não ocupam espaço: os outros vão para os cantos.

## Testando sem tela

O backend headless mantém tudo em memória, então os widgets podem ser
acionados e os pixels conferidos num teste unitário:

| Função | Para quê |
|---|---|
| `WMHeadlessQueueEvent(backend, &evento)` | entrada para o próximo `WMProcessEvents` (`window == NULL`: a janela com foco) |
| `WMHeadlessSurfaceCount`, `WMHeadlessGetSurface`, `WMHeadlessSurfaceAt` | as superfícies, de baixo para cima |
| `WMHeadlessPixel(superfície, x, y)` | um pixel (`0xAARRGGBB` pré-multiplicado) |
| `WMHeadlessSnapshotScreen`, `WMHeadlessSnapshotSurface` | uma `RImage` da tela ou de uma janela |
| `WMHeadlessSetScale`, `WMHeadlessSetOutputs` | HiDPI, vários monitores |
| `WMHeadlessSetExternalSelection`, `WMHeadlessFetchSelection` | a área de transferência de "outros programas" |
| `WMHeadlessPresentCount`, `WMHeadlessBellCount`, `WMHeadlessCursor` | o que foi exibido, os alertas sonoros, o formato do ponteiro |

`libwings/tests/test.h` e `libwings/tests/testui.h` trazem os auxiliares que
os testes da libwings e das aplicações usam (a partir da árvore de código):

```c
#include "test.h"
#include "testui.h"

static void testGreeting(void)
{
	WMWindow *win = WMCreateWindow(tScreen, "t");
	WMTextField *f = WMCreateTextField(win);

	WMResizeWidget(f, 200, 24);
	WMRealizeWidget(win);
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMSetFocusToWidget(f);
	tType(win, "olá");                         /* one key event per character */
	{
		char *text = WMGetTextFieldText(f);
		CHECK_STR(text, "olá");
		wfree(text);
	}
	tClick(f, 5, 5);                           /* a click at (5, 5) of the widget */
	CHECK(tPixel(f, 1, 1) != WHITE);           /* a pixel, as 0xRRGGBB */
	WMDestroyWidget(win);
}

int main(void)
{
	tOpenScreen();                             /* headless, fonts and settings of the test */
	RUN(testGreeting);
	return testsDone();
}
```

| Auxiliar | Faz |
|---|---|
| `tOpenScreen`, `tCloseScreen`, `tScreen` | uma tela headless sem as configurações e fontes do usuário |
| `tClick`, `tPress`, `tRelease`, `tMotion`, `tDrag`, `tSend` | eventos do ponteiro em coordenadas do widget |
| `tKey(janela, keysym, texto, estado)`, `tType(janela, texto)` | teclas |
| `tPixel`, `tCountNot`, `tSnapshot(scr, arquivo)` | pixels, imagens |
| `CHECK`, `CHECK_INT`, `CHECK_STR`, `RUN`, `testsDone` | asserções e a linha de resumo |

Ambiente para resultados reproduzíveis:

| Variável | Efeito |
|---|---|
| `WINGS_FONTS=builtin` | todo nome genérico de fonte nas fontes embutidas |
| `WINGS_TEST_FONTS=1` | os testes também usam as fontes instaladas |
| `WINGS_TEST_CONFIG=pasta` | uma pasta de configurações só do teste |

Rode os testes com os sanitizers durante o desenvolvimento:

```sh
make clean check CFLAGS="-std=c99 -g -O1 -fsanitize=address,undefined" \
                 LDFLAGS="-fsanitize=address,undefined"
```

## Convenções para aplicações do Waymaker

### Código

- ISO C99 e POSIX.1-2008; `-std=c99 -Wall -Wextra -Wpedantic` sem avisos.
  Nenhuma biblioteca além da libwings e da biblioteca C (uma exceção precisa
  ser combinada, como a libsodium no cofre de senhas).
- Código, comentários e identificadores em inglês; textos para as pessoas em
  inglês, marcados com `_()` / `N_()`, traduzidos por `po/*.po`.
- Um comentário diz o que uma função dá ou faz, numa frase; o cabeçalho é o
  contrato.
- Libere o que é seu (resultados *novos*, referências de `WMCreate…` e dos
  getters de cor/fonte); solte a sua referência depois de entregar um objeto
  a um widget ou a um contêiner.
- Nunca bloqueie o laço principal: trabalho longo em timers, handlers de
  entrada ou processos filhos (`cmdjob_start`).
- Programas do sistema são executados sem shell (`cmd_run`,
  `WMLaunchCommand`); textos vindos das pessoas são argumentos, nunca partes
  de uma linha de comando.

### Janelas

- Montadas com caixas, sem coordenadas (capítulo 3). Tamanhos em letras
  onde o texto decide.
- Métricas com nome (`WMDefaultSpacing`, `WMMinButtonWidth`...) em vez de
  números próprios.
- O botão padrão com `WMSetButtonImageDefault`, Cancelar com Escape.
- `WMSetWindowFixedSize` só em popups de consulta rápida; janelas de trabalho
  continuam redimensionáveis e maximizáveis.
- Mostre só o que o computador tem: uma página de configurações de Wi-Fi só
  com um adaptador Wi-Fi, Bluetooth só com um adaptador (`netpanel_has`,
  `WMHasBluetooth`, `WMDockAppCheck`), com o nome do hardware ("Ethernet"),
  nunca uma lista de todas as possibilidades como alternativa.
- Cores do tema; ícones do tema de ícones pelos nomes freedesktop; ícones
  simbólicos com `WMCreateSymbolicIconPixmap`, para acompanharem temas claros
  e escuros.
- Acompanhe a sessão: observe `WMLanguageDidChangeNotification`,
  `WMSystemFontsDidChangeNotification` e `WMPaletteDidChangeNotification` em
  janelas que vivem muito tempo.
- Acessível: toda ação alcançável pelo teclado, nomes para widgets sem texto
  (`WMSetWidgetAccessibleName`).
- Conferida com zoom de 200%, com uma tradução longa e com um tema escuro:
  nada cortado, nada ilegível.

### Distribuição

- Um arquivo `.desktop` com o nome do app_id (`WMSetApplicationID`), um ícone
  em `share/icons/hicolor/scalable/apps/`.
- Um `make check` que ao menos execute o programa (`--help`); melhor, testes
  unitários com o backend headless.
- Uma página de manual em `data/<programa>.1`.
