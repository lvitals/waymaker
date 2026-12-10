# 13. Os motores na libwings

A Waymaker tem dois motores próprios, cada um uma biblioteca à parte que
não conhece a libwings:

- **Sextant**, o motor web (`libsextant/`): HTML e XML, o DOM, CSS,
  layout e um contexto gráfico para pintar. O guia dele:
  [`docs/libsextant/pt-BR`](../../libsextant/pt-BR/01-sextant.md).
- **Quill**, o motor de documentos (`libquill/`): documentos e livros
  (CBZ, CBT e CB7 hoje), arquivos compactados (ZIP, tar, 7z) e LZMA,
  sobre o Sextant. O guia dele:
  [`docs/libquill/pt-BR`](../../libquill/pt-BR/01-quill.md).

A libwings os liga ao mundo dela em `libwings/src/engines/`, dentro da
`libwings.so`, e só pelas APIs públicas deles: o que os motores pedem ao
sistema é respondido com as fontes, os arquivos, as cores, a compressão
e as imagens da libwings; as páginas deles viram pixels pelo
rasterizador da libwings; e dois widgets os mostram. Um programa da
libwings linka só `-lwings`: a `libwings.so` traz consigo a
`libquill.so` e a `libsextant.so` (instaladas ao lado dela; o
`libwings.pc` as cita em `Requires.private`).

```
programa ── WEngines.h, WDocumentView.h, WWebView.h ──┐
                                                        ▼
                          libwings.so: src/engines/ ── Quill.h ──► libquill.so
                                │                   └─ Sextant/ ─► libsextant.so
                                ▼
                     o resto da libwings (fontes, wraster, WPath.h, WCompress.h...)
```

## 13.1 A plataforma: `WEngines.h`

```c
#include <WINGs/WEngines.h>

const SXPlatform *platform = WMSextantPlatform();     /* uma pela vida do programa */
QLDocument *doc = QLOpenDocument("livro.cbz", platform, &status);
```

`WMSextantPlatform()` é o `SXPlatform` da libwings: as fontes
instaladas do banco de fontes dela (`findFont`, `fallbackFont`,
`genericFamily`), URLs `file:` (`load`), as cores da paleta dela
(`systemColor`: as da tela como estão, alto contraste incluído, ou sem
tela as que os padrões dão; relidas a cada
`WMPaletteDidChangeNotification`), imagens pela wraster (`imageSize`,
`imageFormat`, `turnImage`: um JPEG girado continua JPEG com qualidade
90, qualquer outra vira PNG), as classes bidi do `WBidi.h`, o deflate e
o CRC-32 do `WCompress.h`, e o `drawPicture`: uma figura desenhada pelo
dispositivo raster abaixo e codificada em PNG.

| Declaração | Faz |
|---|---|
| `const SXPlatform *WMSextantPlatform(void)` | a plataforma da libwings (nunca liberada) |
| `RImage *WMRenderDocumentPage(QLDocument *, int page, double pixelsPerPoint, QLDocumentStatus *)` | uma página desenhada sobre papel branco (`QLDrawDocumentPage` no dispositivo raster); `RReleaseImage` |
| `RImage *WMRenderDocumentPageToFit(QLDocument *, int page, int maxW, int maxH, QLDocumentStatus *)` | a maior que cabe em `maxW × maxH`, para miniaturas |
| `QLDocumentStatus WMInsertDocumentRImage(QLDocument *, int at, RImage *)` | uma página feita de uma `RImage`, codificada em PNG e inserida como qualquer figura |
| `void WMReadDocumentThumbnails(void)` | as miniaturas de arquivos (o painel de arquivos, o wmfiles) desenhadas também pelo Quill: a primeira página de um documento, a capa de um livro, feitas em segundo plano sem rodar programa; chame uma vez |

Para mostrar uma página a 100% numa tela, desenhe a `96.0 / 72.0`
pixels por ponto, vezes o zoom, vezes a escala da tela
(`WMPainterDeviceScale`).

## 13.2 Documentos: `WDocumentView.h`

O `WMDocumentView` mostra um documento do Quill numa janela: as páginas
uma sob a outra, roladas como uma só, num zoom ou ajustadas à largura,
cada uma desenhada quando aparece e guardada desenhada por um tempo. O
texto é selecionado arrastando (uma palavra com clique duplo) e
oferecido como seleção primária; Ctrl+C o copia. Um clique num link
para uma página do documento vai até ela; num link para um endereço
chama a ação de links. A busca realça a ocorrência e a traz à vista. A
view é dona do documento: quando o arquivo muda no disco (um evento da
pasta do arquivo, sem polling) ela o reabre no lugar, mantendo página e
zoom, a menos que o documento tenha alterações próprias; então avisa o
programa (`WMDocumentViewFileChanged`) e não o reabre.

```c
WMDocumentView *view = WMCreateDocumentView(box);

WMSetDocumentViewAction(view, viewChanged, NULL);     /* página, zoom, seleção, reaberto, arquivo mudou */
WMSetDocumentViewLinkAction(view, openLink, NULL);    /* WMOpenURI(scr, win, uri) o abre como o desktop */
WMSetDocumentViewDocument(view, QLOpenDocument(path, WMSextantPlatform(), NULL));
WMFindInDocumentView(view, "capítulo", SXFindIgnoreCase);
```

| Declaração | Faz |
|---|---|
| `WMSetDocumentViewDocument` / `WMGetDocumentViewDocument` | o documento mostrado, da view |
| `WMDocumentViewDocumentChanged` | depois que o programa o editou ou salvou: páginas relidas, o lugar mantido |
| `WMGetDocumentViewPage`, `WMShowDocumentViewPage`, `WMShowDocumentViewPoint`, `WMScrollDocumentViewScreens` | onde a view está |
| `WMSetDocumentViewZoom`, `WMSetDocumentViewFit` | o zoom (1: tamanho impresso a 96 pixels por polegada), ou um que ajusta a largura (`WMDocumentViewFitWidth`) ou a página inteira (`WMDocumentViewFitPage`) conforme a view muda de tamanho |
| `WMFindInDocumentView`, `WMClearDocumentViewFind` | busca pelas páginas, voltando à primeira |
| `WMGetDocumentViewSelection`, `WMClearDocumentViewSelection` | o texto selecionado |
| `WMDocumentViewPagePoint` | a página e o ponto sob um ponto da view |

`examples/docview.c` é um visualizador e editor completo feito com ele.

## 13.3 Páginas web: `WWebView.h`

O `WMWebView` mostra uma página disposta pelo Sextant: a de uma URL que
a plataforma lê (`file:`), ou HTML dado como texto, disposta na largura
da view, um pixel CSS por pixel lógico, o meio uma tela daquela largura.
Uma largura nova a dispõe de novo; uma altura nova só mostra mais dela.
O que aparece é desenhado pelo dispositivo raster na resolução da tela.
Um clique num link avisa o programa; sem ação de links, a própria view
o segue. Um link para um fragmento da página mostrada rola até o
elemento que ele nomeia.

```c
WMWebView *web = WMCreateWebView(box);

WMSetWebViewAction(web, loaded, NULL);         /* WMWebViewLoaded: URL e título novos */
WMSetWebViewLinkAction(web, followed, NULL);   /* NULL: a view segue os links sozinha */
if (!WMLoadWebViewURL(web, "file:///home/eu/index.html"))
	...                                       /* não pôde ser lida: a página mostrada fica */
WMSetWebViewHTML(web, "<p>Olá</p>", NULL);
```

| Declaração | Faz |
|---|---|
| `Bool WMLoadWebViewURL(WMWebView *, const char *url)` | a página de uma URL; False quando não pode ser lida; um fragmento da página mostrada só rola |
| `void WMSetWebViewHTML(WMWebView *, const char *html, const char *baseURL)` | uma página a partir do texto |
| `const char *WMGetWebViewURL(WMWebView *)` | o endereço da página |
| `char *WMGetWebViewTitle(WMWebView *)` | o `title` dela, espaços colapsados (`wfree`); NULL se não tem |
| `const char *WMGetWebViewLinkAt(WMWebView *, int x, int y)` | o link num ponto do conteúdo |
| `WMSetWebViewAction`, `WMSetWebViewLinkAction` | o que o programa fica sabendo |

Teclas: Page Up, Page Down, Espaço, Cima, Baixo, Home, End.
`examples/wmbrowser.c` é um visualizador de páginas feito com ele: um
campo de endereço (uma URL ou o caminho de um arquivo), voltar e
avançar (Alt+Esquerda, Alt+Direita) e `-snapshot` sem tela.

## 13.4 Por dentro de `src/engines/`

| Arquivo | Guarda |
|---|---|
| `webportwings.c` | a plataforma, `WMSextantPlatform()` |
| `docraster.c`, `rasterdeviceP.h` | o dispositivo raster: o contexto gráfico do Sextant desenhado numa `RImage` |
| `docfont.c`, `docfontP.h` | um arquivo de fonte como `SXFont` |
| `docpictures.c` | `WMRenderDocumentPage[ToFit]`, `WMInsertDocumentRImage`, o `drawPicture` da plataforma |
| `wdocumentview.c` | `WMDocumentView` |
| `wwebview.c` | `WMWebView` |
| `docthumbnails.c` | as miniaturas de documentos |

O **dispositivo raster** (`W_RasterDevice`) recebe o vocabulário do
próprio contexto (`SXGraphics.h`) e o traduz para o da libwings
(`WPath.h`) ao desenhar: o mesmo caminho refeito verbo a verbo,
gradientes e traços copiados. Compõe como manda a ISO 32000-2, 11.3.6,
em floats. Imagens em pé são escaladas com média de área; as outras são
amostradas bilinearmente; a decodificação de uma imagem fica guardada
na `SXImage`, um SVG renderizado no tamanho em que é desenhado.
Recortes são máscaras e grupos são camadas do tamanho do alvo.
`W_FinishRasterDevice` fecha o que a página deixou aberto e diz se
faltou memória (`WMRenderDocumentPage` devolve então
`QLDocumentErrorNoMemory`).

Um **`W_DocFont`** (`docfontP.h`) é um arquivo de fonte como `SXFont`
(`W_DocFontHandle`): uma instalada, guardada pela vida do programa como
o banco de fontes guarda os arquivos, ou uma da memória,
`W_DocOpenFont(data, size, faceIndex)`: TrueType, OpenType, CFF puro ou
Type 1. `W_DocFontGlyph` dá o contorno de um glifo em ems, y para cima,
e o seu avanço. Os códigos viram glifos pelo arquivo da fonte
(`WFontFile.h`).

As interfaces da libwings sobre as quais esses arquivos se apoiam são
públicas (capítulo 8, "Interfaces para os motores"): `WPath.h`,
`WFontFile.h`, `WSystemFonts.h`, `WBidi.h`, `WCompress.h`, `WXML.h`,
`WCrypto.h`.

## 13.5 As camadas, conferidas

- O `make check-layers` (libwings) falha se um arquivo fora de
  `src/engines/` incluir os cabeçalhos dos motores (`Sextant/`,
  `Quill/`, `WEngines.h`, `WDocumentView.h`, `WWebView.h`), se um
  arquivo de `src/engines/` incluir um cabeçalho privado de um motor, ou
  se um teste ou exemplo o fizer.
- O `make check-exports` (libwings) falha se a `libwings.so` exportar um
  nome que os cabeçalhos públicos não declaram, ou esconder um que eles
  declaram (um arquivo que define uma função pública sem incluir o
  cabeçalho dela). A libwings é compilada com `-fvisibility=hidden`; os
  cabeçalhos públicos exportam o que declaram.
- Os motores conferem as próprias camadas nas suas árvores: nenhum
  inclui nada da libwings, e cada um só exporta o seu prefixo (`SX`,
  `QL`).
- Os pixels e os widgets são testados aqui (`tests/test_device.c`,
  `test_docfont.c`, `test_doctext.c`, `test_csslayout.c`,
  `test_documentview.c`, `test_webview.c`), sobre o backend headless.
