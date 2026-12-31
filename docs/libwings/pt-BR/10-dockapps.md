# 10. Dockapps, docks e efeitos

## Dockapps — `WDockApp.h`

Uma dockapp é uma pequena imagem viva num ladrilho da Dock (um relógio, um
gráfico de CPU, a bateria), como no Window Maker. No Waymaker (e em qualquer
compositor com `zwlmaker_icon_manager_v1`), a superfície dela vira o conteúdo
de um ladrilho, com o tamanho definido pelo compositor; em outros lugares, é
uma janela pequena. O hospedeiro faz todo o resto: abre a tela, repinta, roda
o timer, repassa o ponteiro e encerra com Escape ou Q.

Uma dockapp é um `DockAppSpec` e seus callbacks:

```c
#include <WINGs/WDockApp.h>

static void draw(DockApp *app, Canvas *cv, void *data)
{
	double w = canvas_width(cv), h = canvas_height(cv);

	canvas_clear(cv, 0xff202830u);                       /* 0xAARRGGBB, straight */
	canvas_ellipse_ring(cv, w / 2, h / 2, w / 2 - 4, h / 2 - 4, 3, 3, 0xff3a4a5au);
	canvas_bezel(cv, 0, 0, w, h, 1, 0);                  /* the sunken display */
}

static void overlay(DockApp *app, WMPainter *p, unsigned width, unsigned height, void *data)
{
	WMScreen *scr = dockapp_screen(app);
	WMFont *font = WMBoldSystemFontOfSize(scr, 18);
	WMColor *fill = WMWhiteColor(scr), *outline = WMBlackColor(scr);

	dockapp_outlined_string(p, font, fill, outline, 8, 8, "42");
	WMReleaseFont(font);
	WMReleaseColor(fill);
	WMReleaseColor(outline);
}

static void tick(DockApp *app, void *data)
{
	dockapp_redraw(app);
}

int main(int argc, char **argv)
{
	DockAppSpec spec;

	memset(&spec, 0, sizeof(spec));
	spec.name = "WayExample";           /* app_id: the Dock keeps the tile by it */
	spec.title = N_("Example");         /* shown in the session's language */
	spec.draw = draw;
	spec.overlay = overlay;
	spec.tick = tick;
	spec.interval_ms = 1000;
	spec.align_second = 1;              /* on the full second */
	return dockapp_run(&argc, argv, &spec);
}
```

| Campo de `DockAppSpec` | Significado |
|---|---|
| `name`, `title` | app_id; título em inglês marcado com `N_()` |
| `width`, `height` | 0: `DOCKAPP_SIZE` (o compositor pode escolher outro) |
| `window` | uma janela comum redimensionável em vez de um ladrilho |
| `draw(app, cv, data)` | a imagem, num `Canvas` do tamanho do ladrilho |
| `overlay(app, painter, w, h, data)` | texto por cima, em fontes da libwings |
| `pointer(app, x, y, data)` | o ponteiro, `x`, `y` de 0 a 1 (além disso: fora) |
| `button(app, b, x, y, data)` | um botão apertado (1 esquerdo, 2 do meio, 3 direito) |
| `tick(app, data)`, `interval_ms`, `align_second` | o timer |
| `data` | do programa |

Funções: `dockapp_run`, `dockapp_redraw`, `dockapp_quit`, `dockapp_screen`,
`dockapp_output_count`, `dockapp_outlined_string`.
[`libwings/examples/dockapp.c`](../../../libwings/examples/dockapp.c) é a
menor dockapp completa; `apps/dockapps/` traz as do Waymaker.

### Uma janela da própria dockapp — `DockWindow`

Um calendário, um gráfico detalhado: uma janela desenhada num canvas como a
dockapp. Fechá-la a esconde; na Dock, ela pertence ao ladrilho da dockapp.

```c
DockWindowSpec ws;
memset(&ws, 0, sizeof(ws));
ws.name = "WayExampleDetails";
ws.title = N_("Details");
ws.width = 320;
ws.height = 200;
ws.resizable = 1;
ws.draw = drawDetails;                 /* paints every pixel */
DockWindow *w = dockwindow_create(app, &ws);
dockwindow_show(w);
```

`DockWindowSpec` também aceita `fullscreen`, `button`, `key`, `drag`,
`content_size` (uma imagem maior que a janela rola), `max_zoom`,
`list_scroll`. Funções: `dockwindow_create`, `dockwindow_create_on_output`,
`dockwindow_show`, `dockwindow_hide`, `dockwindow_destroy`,
`dockwindow_visible`, `dockwindow_redraw`, `dockwindow_redraw_rect` e
`dockwindow_partial` (uma animação: só uma parte redesenhada), `dockwindow_size`,
`dockwindow_zoom`, `dockwindow_set_list`, `dockwindow_list_room`,
`dockwindow_set_selection`.

### O canvas — `WCanvas.h`

Desenho 2D com anti-aliasing, sem cairo, em pixels ARGB32 pré-multiplicados.
As cores são dadas diretas, como `0xAARRGGBB`.

| Função | Para quê |
|---|---|
| `canvas_create`, `canvas_destroy`, `canvas_clear`, `canvas_get` | o buffer |
| `canvas_move_to`, `canvas_line_to`, `canvas_close_path`, `canvas_rectangle`, `canvas_ellipse` | um caminho de contornos fechados |
| `canvas_fill(cv, argb)`, `canvas_clear_path` | preenchido pela regra non-zero |
| `canvas_fill_rect`, `canvas_line`, `canvas_ellipse_ring`, `canvas_bezel` | atalhos |
| `canvas_set_scale(cv, k, ox, oy)`, `canvas_width`, `canvas_height` | um layout feito para um tamanho desenhado nítido em outro |
| `canvas_zoom`, `canvas_frame_width`, `canvas_frame_height` | o zoom e a janela em volta |
| `canvas_to_rgba` | bytes RGBA (uma `RImage`) |

### Entrando na lista de dockapps — `WDockApps.h`

O WPrefs e a Dock oferecem as dockapps instaladas que funcionam neste
computador. Uma dockapp feita fora do Waymaker entra na lista com uma
entrada .desktop em `~/.local/share/waymaker/dockapps/` ou
`/usr/share/waymaker/dockapps/`, com o nome do programa:

```ini
[Desktop Entry]
Type=Application
Name=Example
Name[pt_BR]=Exemplo
Comment=What it shows; what a click does
Exec=wayexample
Icon=wayexample
X-Waymaker-Needs=battery
```

`X-Waymaker-Needs` é `proc`, `battery`, `sound` ou `bluetooth` (opcional).
Funções: `WMDockAppCount`, `WMDockAppAt`, `WMDockAppFind`, `WMDockAppCheck`
(disponível, não instalada, não pode rodar aqui e por quê),
`WMRescanDockApps`, `WMProgramInstalled`, `WMProgramRunning`, e as
verificações `WMHas…` do [capítulo 9](09-desktop-e-sistema.md).

## O visual das docks — `WDock.h`

Programas que mostram docks ou lançadores desenham os mesmos ladrilhos que o
Waymaker:

| Função | Desenha |
|---|---|
| `WMPaintDockTile(scr, pixels, tamanho, stride, ícone, flags)` | um ladrilho: `WMTileHover`, `WMTilePressed`, `WMTileNotRunning` (três pontos), `WMTileRunningMark`, `WMTileRunningDot`, `WMTileActive`, `WMTileOutline`, `WMTileDimmed`... |
| `WMPaintClipTile(scr, pixels, tamanho, stride, &clip)` | o Clip (`WMClipClassic`, o clipe de papel, ou `WMClipGrid`, as áreas de trabalho) |
| `WMPaintIconOutline` | uma linha escura em volta de um ícone claro |
| `WMCreateClipIconPixmap`, `WMCreateDockLogoPixmap`, `WMCreateWorkspaceGridPixmap` | as imagens deles em qualquer tamanho |
| `WMDockIconSize(tamanhoDoLadrilho)` | o espaço do ícone num ladrilho |

## Animações — `WEffects.h`

O movimento dos efeitos, sem tela: cada um é um pequeno estado avançado
quadro a quadro; quem o exibe desenha o quadro e espera o intervalo dele.

| Efeito | Funções |
|---|---|
| iconificação (Zoom, Twist, Flip, aleatória) | `WMIconifyAnimationStart`, `WMIconifyAnimationStep`, `WMIconifyStyleFromName`, `WMIconifyStyleName`, `WMWindowBirthBox` |
| formas de um quadro | `WMEffectShapeBounds`, `WMEffectDrawShape`, `WMEffectShapePieces`, `WMEffectDrawPiece` |
| explosão de um ícone (Explode, Spread, Bounce, Dissolve, Zoom, Fall, Fade, Twist) | `WMKaboomStart`, `WMKaboomStartStyle`, `WMKaboomStep`, `WMKaboomPieceX`, `WMKaboomDrawTwist`, `WMKaboomStyleFromName` |
| pulo de um appicon iniciando | `WMBounceDirectionFor`, `WMBounceStart`, `WMBounceStep` |
| uma marca entrando e saindo (Slide, Fade, Pulse, Nudge) | `WMMarkEffectFromName`, `WMMarkEffectDuration`, `WMMarkEffectAt` |
| um painel deslizando para dentro e para fora | `WMRevealStyleFromName`, `WMRevealDuration`, `WMRevealAt` |
| velocidades e suavização | `WMIconSlideSteps`, `WMIconSlideAt`, `WMAnimationSpeedScale`, `WMShadeDuration`, `WMDockSlideStep`, `WMEaseInOut`, `WMEaseOut` |
| a ondulação de um canto ativo | `WMDrawCornerRipple` |

```c
WMIconifyAnimation a;
WMEffectShape shape;

if (WMIconifyAnimationStart(&a, WMIconifyZoom, windowBox, iconBox, NULL))
	while (WMIconifyAnimationStep(&a, &shape)) {
		draw(&shape);              /* WMEffectDrawShape into a buffer */
		wait(a.delay);             /* from a timer, never sleeping in the loop */
	}
```
