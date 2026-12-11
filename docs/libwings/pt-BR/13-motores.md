# 13. Programas com os motores

A Waymaker tem dois motores próprios, cada um uma biblioteca à parte:

- **Sextant**, o motor web (`libsextant/`): HTML e XML, o DOM, CSS,
  layout, um contexto gráfico para pintar e um dispositivo raster que
  gera pixels (`Sextant/SXRaster.h`). O guia dele:
  [`docs/libsextant/pt-BR`](../../libsextant/pt-BR/01-sextant.md).
- **Quill**, o motor de documentos (`libquill/`): documentos e livros,
  arquivos compactados (ZIP, tar, 7z) e LZMA, sobre o Sextant; páginas
  desenhadas em pixels (`QLRenderDocumentPage`) e as miniaturas de
  arquivos (`Quill/QLThumbnail.h`). O guia dele:
  [`docs/libquill/pt-BR`](../../libquill/pt-BR/01-quill.md).

A libwings é só o toolkit: não os linka, não inclui nenhum cabeçalho
deles, e eles não incluem nenhum dela. Cada biblioteca tem a sua API e
uma responsabilidade. Um **programa** que mostra documentos ou páginas
web os linka ao lado da libwings e compõe as três:

```
programa ──► libwings.so    (widgets, fontes, wraster, WCompress.h, WBidi.h...)
         ├─► libquill.so  ──► libsextant.so ──► libc
         └─► libsextant.so
```

```sh
cc -std=c99 programa.c -lwings -lquill -lsextant
```

## 13.1 A plataforma

O que os motores precisam do sistema eles pedem a um `SXPlatform`, uma
tabela de operações que o programa lhes dá (`Sextant/SXPlatform.h`):
fontes, arquivos, cores do sistema, classes bidi, compressão, os
formatos, tamanhos e pixels das imagens (`decodeImage`, `encodeImage`,
`turnImage`). Um programa da libwings a preenche com a API pública da
libwings:

| operação | libwings |
|---|---|
| fontes | `W_FindSystemFont`, `W_FallbackFont`, `W_SystemFamilyForGeneric` (`WINGs/WSystemFonts.h`), arquivos de fonte (`WINGs/WFontFile.h`) |
| cores do sistema | `WMTextColor`, `WMBaseColor`, `WMSelectedColor`, `WMAccentColor`... da tela |
| classes bidi | `WINGs/WBidi.h` |
| inflate, deflate, CRC-32, Brotli | `WINGs/WCompress.h` |
| imagens | wraster: `RGetImageDataFormat`, `RDecodeImageData`, `RRenderSVG`, `RSavePNGToMemory`, `RRotateImage` |

`libquill/examples/docview/platform.c` é uma completa;
`libsextant/examples/wmbrowser/platform.c`, a parte de que a web precisa.

## 13.2 Pixels

O dispositivo raster do Sextant desenha em pixels RGBA (8 bits por
canal, não pré-multiplicados, papel branco antes):

```c
unsigned char *rgba = malloc((size_t)largura * altura * 4);
SXDevice *device = SXNewRasterDevice(rgba, largura, altura, pixelsPorPonto, platform);

SXPaintLayout(layout, device, SXIdentityMatrix);   /* ou QLDrawDocumentPage(doc, pagina, device) */
SXFinishRasterDevice(device);
```

Uma página de documento vem desenhada inteira com
`QLRenderDocumentPage(doc, pagina, pixelsPorPonto, &largura, &altura, &status)`
ou `QLRenderDocumentPageToFit`. Na tela os pixels passam por
`WMPaintDeviceARGB` num procedimento de pintura, ou vão para uma `RImage`.

## 13.3 Widgets do próprio programa

A visão de um documento ou de uma página web é um widget do programa,
feito com a API pública da libwings para widgets próprios
([capítulo 6](06-desenho.md)): uma estrutura que começa com
`int widgetClass; WMView *view;`, uma classe de `W_RegisterUserWidget()`,
a view de `WMCreateView`, um procedimento de pintura
(`WMSetViewPaintProc`), eventos (`WMCreateEventHandler`), o tamanho
acompanhado por `WMViewSizeDidChangeNotification`, o foco com
`WMSetViewAcceptsFocus` e `WMSetFocusToWidget`. Um arquivo vigiado usa
`WMWatchFolder` (`WINGs/WDesktop.h`).

## 13.4 Miniaturas de documentos

O painel de arquivos e o wmfiles mostram miniaturas pelos leitores que
um programa acrescenta (`WMAddThumbnailReader`, `WINGs/WINGs.h`), depois
pelos arquivos `.thumbnailer` instalados. O Quill faz miniaturas de todo
formato que lê (`QLReadsDocumentFile`, `QLDocumentThumbnail` de
`Quill/QLThumbnail.h`); o wmfiles junta os dois
(`apps/wmfiles/documents.c`):

```c
static Bool reads(const char *path, const char *type) { return QLReadsDocumentFile(path, type); }
static RImage *draw(const char *path, int pixels)
{
	int w, h;
	unsigned char *rgba = QLDocumentThumbnail(path, pixels, &platform, &w, &h);
	/* ... os pixels numa RImage de RRGBAFormat ... */
}
static const WMThumbnailReader documents = { reads, draw };

WMAddThumbnailReader(&documents);
```

## 13.5 Os exemplos

- `libquill/examples/docview/`: visualizador e editor de todo formato
  que o Quill lê. `documentview.c` é o widget dele (páginas roladas como
  uma só, zoom, seleção, busca, links, o arquivo aberto de novo quando
  muda no disco), `platform.c` e `pictures.c` a plataforma e as páginas
  como `RImage`, `docfont.c` as fontes que ele dá aos motores.
- `libsextant/examples/wmbrowser/`: visualizador de páginas web sobre o
  Sextant. `webview.c` é o widget dele (links, fragmentos, voltar e
  avançar, recarregar mantendo a rolagem, e zoom: a página disposta na
  largura que o zoom deixa em pixels CSS e pintada em escala, como o
  zoom de um navegador muda a viewport), `platform.c` a plataforma, `fetch.c` o que ele lê: arquivos
  e HTTP/1.1 (redirecionamentos, chunks, gzip, deflate e br) sobre os
  sockets da libc, e HTTPS pelo OpenSSL (os certificados em que o
  sistema confia; só o wmbrowser o linka, `-lssl -lcrypto`). A thread
  da janela nunca espera a rede: o `loader.c` baixa em threads e entrega
  o que chega ao laço de eventos (um pipe, `WMAddInputHandler`); a cópia
  da plataforma da própria view responde ao motor com o que já chegou e
  refaz o layout da página conforme o resto chega. As imagens também são
  decodificadas nessas threads (os leitores do wraster não guardam
  estado; o `RErrorCode` é por thread), no máximo tantas quantos os
  processadores menos um, e ficam guardadas com o que foi baixado: um
  layout novo ou uma pintura não as decodifica de novo. A cascata
  fica de um layout para o outro até mudar a largura ou uma folha de
  estilo, e a página não é refeita mais vezes do que o último layout
  levou. A plataforma diz que tipos de figura decodifica pelo
  `RSupportedDataFormats` da wraster, e um `<picture>` cai para um
  `<source>` que ela consegue mostrar. As conexões ficam abertas entre pedidos ao
  mesmo servidor (conexões persistentes do HTTP/1.1; uma ociosa é
  conferida antes do uso e trocada uma vez se o servidor a fechou), no
  máximo seis downloads ao mesmo tempo de um servidor; o que não pôde
  ser lido é pedido de novo um pouco depois, duas vezes. As fontes da
  página (`@font-face`) são abertas uma vez e ficam até a página sair;
  a plataforma diz ao motor o que ainda está chegando (`loading`), e
  uma lista de fontes espera o arquivo em vez de baixar o formato
  seguinte.

Cada um fica na árvore do motor que demonstra (o wmbrowser em
`libsextant/examples/`, o docview em `libquill/examples/`) e tem seu
próprio `Makefile`, que declara as bibliotecas que linka (docview:
libwings, libquill, libsextant; wmbrowser: libwings, libsextant,
OpenSSL, threads) e compila seus testes (`tests/`): `make` e `make
check` na pasta dele, ou `make examples` e `make check-examples` na
árvore do motor. Os testes rodam no backend headless.

## 13.6 O que mantém assim

- `make check-layers` (libwings) falha se um arquivo da libwings, dos
  testes ou dos exemplos de widgets incluir um cabeçalho de motor
  (`Sextant/`, `Quill/`); o wmbrowser e o docview, programas nas árvores
  dos motores, incluem. O check-layers dos motores não lê nenhum arquivo
  dos `examples/` deles.
- `make check-exports` (libwings) falha se a `libwings.so` exportar um
  nome que os cabeçalhos públicos não declaram, ou esconder um que
  declaram.
- Os motores verificam as próprias camadas nas árvores deles: nenhum
  inclui nada da libwings, e cada um exporta só o seu prefixo (`SX`, `QL`).
