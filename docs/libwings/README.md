# libwings — Developer Guide / Guia de Desenvolvimento

libwings is the widget toolkit of Waymaker: windows, widgets, panels, menus,
drawing, desktop integration and system services for applications that run on
the Waymaker session (and on any Wayland compositor), written in ISO C99 with
nothing to link but the C library.

A libwings é o toolkit de widgets do Waymaker: janelas, widgets, painéis,
menus, desenho, integração com o desktop e serviços do sistema para
aplicações que rodam na sessão do Waymaker (e em qualquer compositor
Wayland), escrita em ISO C99, sem nada a ligar além da biblioteca C.

| English | Português |
|---|---|
| [1. Introduction and first application](en/01-introduction.md) | [1. Introdução e primeira aplicação](pt-BR/01-introducao.md) |
| [2. Core concepts](en/02-core-concepts.md) | [2. Conceitos fundamentais](pt-BR/02-conceitos.md) |
| [3. Windows and layout](en/03-windows-and-layout.md) | [3. Janelas e layout](pt-BR/03-janelas-e-layout.md) |
| [4. Widgets](en/04-widgets.md) | [4. Widgets](pt-BR/04-widgets.md) |
| [5. Menus and panels](en/05-menus-and-panels.md) | [5. Menus e painéis](pt-BR/05-menus-e-paineis.md) |
| [6. Drawing, fonts, colors and images](en/06-drawing.md) | [6. Desenho, fontes, cores e imagens](pt-BR/06-desenho.md) |
| [7. Events, input and accessibility](en/07-events-and-input.md) | [7. Eventos, entrada e acessibilidade](pt-BR/07-eventos-e-entrada.md) |
| [8. Utilities, settings and translations](en/08-utilities.md) | [8. Utilitários, configurações e traduções](pt-BR/08-utilitarios.md) |
| [9. Desktop integration and system services](en/09-desktop-and-system.md) | [9. Integração com o desktop e serviços do sistema](pt-BR/09-desktop-e-sistema.md) |
| [10. Dockapps, docks and effects](en/10-dockapps.md) | [10. Dockapps, docks e efeitos](pt-BR/10-dockapps.md) |
| [11. Backends, testing and conventions](en/11-testing-and-conventions.md) | [11. Backends, testes e convenções](pt-BR/11-testes-e-convencoes.md) |
| [12. Reference complement](en/12-reference-complement.md) | [12. Complemento de referência](pt-BR/12-complemento-de-referencia.md) |
| [13. Programs with the engines](en/13-engines.md) | [13. Programas com os motores](pt-BR/13-motores.md) |

The examples of the guide are in [`examples/`](examples/): `hello.c` (a form
window, menu, timer, alert and settings) and `dial.c` (a widget drawn by the
program). Both build with one command and render to a PNG without a display.

Os exemplos do guia estão em [`examples/`](examples/): `hello.c` (uma janela
de formulário, menu, timer, alerta e configurações) e `dial.c` (um widget
desenhado pelo programa). Os dois compilam com um comando e são renderizados
em PNG sem precisar de tela.

The headers are the reference: `libwings/include/WINGs/*.h` and
`libwings/include/wraster.h`. Every function the guide names is declared there,
with a comment that states its contract.

Os cabeçalhos são a referência: `libwings/include/WINGs/*.h` e
`libwings/include/wraster.h`. Toda função citada no guia está declarada lá,
com um comentário que descreve seu contrato.
