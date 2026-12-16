# 1. Introdução e primeira aplicação

## O que é a libwings

A libwings é o toolkit sobre o qual todo programa do Waymaker é construído:
o gerenciador de arquivos (wmfiles), o terminal (wterm), as preferências
(WPrefs), a ferramenta de captura de tela (wmshot), o pedido de senha do
cofre (wmsecrets), o agente de autenticação (wmpolkit), a tela de login
(wdm), as dockapps e o próprio compositor, que a usa para desenhar barras de
título, menus, docks e avisos na tela.

Ela foi escrita do zero para o Waymaker. Os nomes `WM*` seguem o WINGs,
o toolkit do Window Maker, mas nenhum código dele foi aproveitado; ela
desenha no visual clássico ou no moderno e não tem dependências:

- **Só ISO C99 e POSIX.1-2008.** Sem GTK, Qt, cairo, FreeType, libwayland,
  libpng nem biblioteca de D-Bus. A libwings fala o protocolo Wayland, lê
  PNG, JPEG, WebP, GIF, BMP, TIFF, SVG e fontes, e conversa com o D-Bus por
  conta própria.
- **Uma biblioteca**, `libwings.a` (estática) ou `libwings.so` (compartilhada: os
  programas do Waymaker carregam uma cópia só), ligada com `-lm`.
- **Responsiva por padrão.** Janelas são montadas com linhas e colunas;
  cada widget sabe o tamanho de que seu conteúdo precisa, então uma tradução
  mais longa, uma fonte maior ou um zoom movem os widgets em vez de cortá-los.
- **Nítida em qualquer escala.** Fontes, ícones e SVG são renderizados na
  resolução real do dispositivo (escala da saída × zoom da janela).
- **Com temas.** As cores seguem o tema escolhido (no WPrefs, ou os temas
  GTK e Qt do desktop); as formas continuam as da própria libwings.

## Os cabeçalhos

| Cabeçalho | O que oferece |
|---|---|
| `WINGs/WUtil.h` | memória, strings, UTF-8, arrays, tabelas hash, buffers de dados, notificações, timers e handlers de descritores de arquivo, property lists, configurações do usuário, caminhos XDG, traduções |
| `wraster.h` | `RImage`: imagens em memória, leitura (PNG, JPEG, WebP, GIF, BMP, TIFF, XPM, PPM, SVG) e gravação, desenho, escala, rotação, degradês, cores |
| `WINGs/WINGs.h` | a tela, eventos, views, todos os widgets, janelas, menus, painéis, fontes, cores, pixmaps, pintura, seleções, arrastar e soltar, D-Bus, energia |
| `WINGs/WBackend.h` | a interface de backend, os backends Wayland e headless, as decorações de janela, painters sobre imagens |
| `WINGs/WDesktop.h` | arquivos `.desktop`, aplicativos instalados, tipos MIME, programas padrão, o menu de aplicativos, temas de ícones, sessões, cores do desktop |
| `WINGs/WAccessibility.h` | alto contraste, alerta visual, teclas de aderência/lentas/de repercussão, leitor de tela, fala |
| `WINGs/WAccounts.h` | contas de usuário, nomes e fotos, gerenciamento de contas pelo serviço de contas |
| `WINGs/WAudio.h` | dispositivos, fluxos e placas de som (via `pactl`) |
| `WINGs/WNetConf.h`, `WINGs/WNetPanel.h` | a rede (via `nmcli`) e o painel Configurações de Rede |
| `WINGs/WBtConf.h`, `WINGs/WBtPanel.h` | Bluetooth (via `bluetoothctl`) e o painel Configurações de Bluetooth |
| `WINGs/WPowerSupply.h`, `WINGs/WBacklight.h` | baterias, adaptadores, brilho da tela e luz do teclado |
| `WINGs/WCmdRun.h`, `WINGs/WCmdJob.h` | executar programas do sistema sem shell, em primeiro ou segundo plano |
| `WINGs/WCapture.h`, `WINGs/WWaymaker.h`, `WINGs/WScreenMap.h` | captura de tela, perguntas ao compositor Waymaker, o seletor de monitor/janela |
| `WINGs/WVirtualKeyboard.h` | um teclado na tela |
| `WINGs/WDockApp.h`, `WINGs/WCanvas.h`, `WINGs/WDockApps.h` | o hospedeiro de dockapps, um canvas com anti-aliasing, o registro de dockapps |
| `WINGs/WDock.h`, `WINGs/WEffects.h` | o visual das docks e as animações do gerenciador de janelas |

A maioria dos programas inclui só `WINGs/WINGs.h` (que inclui `WUtil.h` e
`wraster.h`).

## Compilando a libwings

```sh
cd libwings
make            # libwings.a e libwings.so
make check      # os testes unitários (headless: sem precisar de tela)
make examples   # os programas de libwings/examples
make install PREFIX=/usr/local   # opcional: cabeçalhos, biblioteca, libwings.pc
```

A compilação precisa só de um compilador C99 e do `make` POSIX. Compila sem
avisos com `-std=c99 -Wall -Wextra -Wpedantic` no gcc e no clang.

## Sua primeira aplicação

[`examples/hello.c`](../examples/hello.c) é um programa completo: uma janela
com um campo de texto, um botão pop-up, uma caixa de seleção, um relógio
atualizado por timer, um menu de contexto, dois botões, um alerta e um valor
lembrado entre execuções. A parte essencial:

```c
#include <WINGs/WINGs.h>

static void closeWindow(WMWidget *w, void *data)
{
	WMBreakMainLoop(data);          /* data: the screen */
}

int main(int argc, char **argv)
{
	WMScreen *scr;
	WMWindow *win;
	WMBox *content, *row;
	WMLabel *label;
	WMTextField *name;
	WMButton *ok;

	WMInitializeApplication("Hello", &argc, argv);   /* name of its settings */
	WMSetApplicationID("hello");                     /* app_id: hello.desktop */
	scr = WMOpenScreen(NULL);                        /* $WAYLAND_DISPLAY */
	if (scr == NULL)
		return 1;

	win = WMCreateWindow(scr, "hello");
	WMSetWindowTitle(win, "Hello");
	WMSetWindowCloseAction(win, closeWindow, scr);

	content = WMCreateWindowBox(win);        /* a column filling the window */
	row = WMCreateRowBox(content);           /* a row in it */
	label = WMCreateLabel(row);
	WMSetLabelText(label, "Name:");
	WMAddBoxWidget(row, label, False, False);        /* its own size */
	name = WMCreateTextField(row);
	WMAddBoxWidget(row, name, True, True);           /* the room left */
	WMAddBoxWidget(content, row, False, True);       /* across the window */

	WMAddBoxSpace(content, 0, True);         /* a spring: what follows goes down */
	row = WMCreateRowBox(content);
	WMAddBoxSpace(row, 0, True);             /* a spring: what follows goes right */
	ok = WMCreateButton(row, WBTMomentaryPush);
	WMSetButtonText(ok, "Close");
	WMSetButtonAction(ok, closeWindow, scr);
	WMAddBoxWidget(row, ok, False, False);
	WMAddBoxWidget(content, row, False, True);

	WMRealizeWidget(win);                    /* measured: as large as it needs */
	WMMapSubwidgets(win);
	WMMapWidget(win);
	WMScreenMainLoop(scr);                   /* until WMBreakMainLoop */
	return 0;
}
```

O que acontece, em ordem:

1. `WMInitializeApplication` dá nome ao programa. O nome é o domínio das
   configurações dele (`~/.config/waymaker/Hello`) e das mensagens.
2. `WMOpenScreen(NULL)` conecta ao display Wayland. Devolve `NULL` quando
   não há display; o programa deve avisar e encerrar.
3. Widgets são criados **com o pai**: o primeiro argumento de todo
   `WMCreate…` é o widget onde ele fica.
4. As caixas (boxes) os posicionam. Não se dá coordenada nem tamanho: cada
   widget pede o que seu texto, fonte e imagem precisam.
5. `WMRealizeWidget` mede a árvore e cria a superfície; a janela fica
   exatamente do tamanho de que o conteúdo precisa (ou maior, se for
   redimensionada).
6. `WMMapSubwidgets` / `WMMapWidget` exibem os widgets e a janela.
7. `WMScreenMainLoop` despacha eventos, timers e repinturas até que
   `WMBreakMainLoop` seja chamado.

## Compilando uma aplicação

A partir da árvore de código (do jeito que os programas do Waymaker fazem):

```sh
cc -std=c99 -D_XOPEN_SOURCE=700 -I libwings/include -o hello hello.c \
   libwings/libwings.a -lm
```

Depois de `make install`:

```sh
cc -std=c99 -o hello hello.c $(pkg-config --cflags --libs libwings)
```

O `make install` copia os cabeçalhos do toolkit propriamente dito
(`wraster.h`, `WUtil.h`, `WINGs.h`, `WBackend.h`, `WDesktop.h`,
`WEffects.h`, `WDock.h`, `WVirtualKeyboard.h`, `WAccessibility.h`,
`WAccounts.h`, `WCanvas.h`, `WDockApp.h`, `WCmdRun.h`). Os módulos das
configurações do sistema (som, rede, Bluetooth, captura...) são usados a
partir da árvore de código, com `-I libwings/include`, como fazem os
programas do Waymaker.

Um Makefile no estilo das aplicações do Waymaker:

```make
.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

CC = cc
CFLAGS = -std=c99 -O2 -g -Wall -Wextra -Wpedantic
LIBS = -lm
WINGS = ../../libwings
CPPFLAGS_ALL = -D_XOPEN_SOURCE=700 -I$(WINGS)/include $(CPPFLAGS)
OBJS = main.o catalog.o
PO_FILES = po/pt_BR.po po/de.po

myapp: $(OBJS) $(WINGS)/libwings.a
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(WINGS)/libwings.a $(LIBS)

catalog.c: $(WINGS)/tools/po2c $(PO_FILES)
	$(WINGS)/tools/po2c MyAppCatalogs $@ $(PO_FILES)

$(WINGS)/tools/po2c: $(WINGS)/tools/po2c.c
	cd $(WINGS) && $(MAKE) tools/po2c

pot: $(WINGS)/tools/po2c
	$(WINGS)/tools/po2c -x po/myapp.pot *.c

$(WINGS)/libwings.a: FORCE
	cd $(WINGS) && $(MAKE) libwings.a
FORCE:

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS_ALL) -c -o $@ $<
```

A parte do catálogo é explicada no [capítulo 8](08-utilitarios.md#traduções).

## Executando sem tela

Todo programa pode desenhar em memória com o backend headless. É assim que
os testes, a galeria de widgets e os exemplos deste guia conferem o que
desenham:

```c
#include <WINGs/WBackend.h>

WMScreen *scr = WMCreateScreen(WMCreateHeadlessBackend(800, 600));
/* ... build the window, realize and map it ... */
WMFlushScreen(scr);                                  /* paint what is dirty */
RImage *img = WMHeadlessSnapshotSurface(W_ViewSurface(WMWidgetView(win)));
RSaveImage(img, "window.png", "PNG");
RReleaseImage(img);
```

```sh
./hello -snapshot hello.png
```

Use `WINGS_FONTS=builtin` para imagens que não podem depender das fontes
instaladas na máquina.

## O arquivo .desktop

Um programa que aparece no menu de aplicativos e na Dock precisa de um
arquivo `.desktop` cujo nome é o app_id do programa (`WMSetApplicationID`):

```ini
[Desktop Entry]
Type=Application
Name=Hello
Name[pt_BR]=Olá
Comment=Says hello
Comment[pt_BR]=Diz olá
Exec=hello
Icon=hello
Categories=Utility;
StartupWMClass=hello
```

Instale-o em `$(PREFIX)/share/applications/hello.desktop` e o ícone em
`$(PREFIX)/share/icons/hicolor/scalable/apps/hello.svg`.

## Próximos passos

- O [capítulo 2](02-conceitos.md) explica a tela, o laço principal, a vida
  de um widget e quem libera o quê.
- O [capítulo 3](03-janelas-e-layout.md) é o que se deve ler antes de montar
  uma janela.
- O [capítulo 4](04-widgets.md) lista todos os widgets.
