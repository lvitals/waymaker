# Sextant, o motor web

O Sextant lê HTML e XML para uma árvore, aplica CSS a ela e a dispõe
(layout), depois pinta o layout por um **contexto gráfico**: uma tabela
de operações de desenho que o programa preenche. É código do próprio
projeto, em C99, só sobre a biblioteca C. O que depende do sistema (as
fontes instaladas, os bytes por trás de uma URL, o tamanho natural de
uma imagem, as cores do sistema, as classes bidi dos caracteres) o
Sextant pede a uma **plataforma**, um `SXPlatform` que o programa dá à
cascata e ao layout.

O Sextant é uma biblioteca à parte, a `libsextant` (`libsextant.a`,
`libsextant.so`, `pkg-config libsextant`), na árvore `libsextant/`, e
não conhece toolkit nenhum. O Quill, o motor de documentos, desenha as
páginas pelo contexto gráfico do Sextant. Um programa da libwings linka o
Sextant ao lado da libwings e lhe dá uma plataforma feita da API da
libwings: o guia da libwings, [capítulo 13](../../libwings/pt-BR/13-motores.md).

O plano do motor está em
[`docs/07-web-engine.md`](../../07-web-engine.md) (em inglês).

## 1 Primeiros passos

```c
#include <Sextant/Sextant.h>

const char *html = "<h1>Olá</h1><p>Um <a href='proxima.html'>link</a>.</p>";
SXNode *document = SXParseHTML(html, strlen(html), 0);
SXCascadeOptions cascadeOptions = {
	.media = { .type = "screen", .width = 800, .height = 600, .color = 8 },
	.platform = platform,
};
SXLayoutOptions layoutOptions = { 800, 600, "file:///home/eu/pagina.html", platform };
SXCascade *cascade = SXNewCascade(&cascadeOptions);
SXLayout *layout;

SXCascadeAddHTMLStyle(cascade, document);              /* a folha do agente de usuário para HTML */
SXCascadeAddDocumentStyle(cascade, document, layoutOptions.base);   /* <style>, <link rel=stylesheet> */
layout = SXLayoutDocument(cascade, document, &layoutOptions);

SXPaintLayout(layout, device, SXIdentityMatrix);       /* um px CSS por unidade da página do dispositivo */

SXFreeLayout(layout);
SXFreeCascade(cascade);
SXFreeNode(document);
```

`platform` é o `SXPlatform` do programa; `device` é um `SXDevice`:
pixels (`SXNewRasterDevice`, [seção 5](#5-o-contexto-gráfico)), o texto da
página ou os links dela (`SXText.h`), uma gravação. Compile com
`cc -std=c99 programa.c $(pkg-config --cflags --libs libsextant)`.

O exemplo completo é `libsextant/examples/wmbrowser/` (`make examples`):
um visualizador de páginas web sobre um widget próprio, com links,
fragmentos, voltar e avançar, e um modo sem tela (`-snapshot`).

## 2 Conceitos

**Tipos opacos.** `SXNode` (um nó de uma árvore: documento, elemento,
texto...), `SXCascade` (as folhas de estilo e o meio), `SXStyle` (os
valores computados de um elemento), `SXLayout` (as caixas dispostas). O
programa guarda ponteiros e pergunta por funções.

**Tempos de vida.** Um layout se refere à sua cascata e ao seu
documento: os dois vivem mais que ele e nenhum muda enquanto ele vive.
Uma cascata vive mais que os estilos computados dela. `SXFreeNode` de um
documento libera a árvore inteira.

**Unidades.** O layout é em pixels CSS, y para baixo, a partir do canto
superior esquerdo do bloco de contenção inicial (o viewport das
opções). A pintura recebe uma matriz, `cssToPage`, de pixels CSS para a
página do dispositivo.

**Plataforma.** Cada operação de um `SXPlatform` pode faltar; o que
precisa dela fica sem: sem fonte, nenhum caractere é desenhado nem ocupa
espaço; sem `load`, nenhuma folha é buscada e nenhuma imagem aparece;
sem `systemColor`, as cores do sistema não são conhecidas; sem
`bidiClass`, todo caractere é neutro. `data` volta a toda operação.

**Memória.** Strings e vetores novos que o Sextant entrega são da
biblioteca C: `free()`. Os bytes que o `load` de uma plataforma devolve
são de `malloc`: o Sextant os libera.

**Texto.** UTF-8 em tudo. O `SXUnicode.h` decodifica e codifica
(`SXUtf8Decode`, `SXUtf8Encode`, `SX_UTF8_MAX`,
`SX_REPLACEMENT_CHARACTER`).

## 3 Referência

### Documentos: `SXDOM.h`

| Declaração | Faz |
|---|---|
| `SXNode *SXParseHTML(const char *text, size_t length, int scripting)` | HTML (UTF-8) lido como o HTML Standard manda; `scripting` 0: o `noscript` mostra o conteúdo |
| `SXNode *SXParseHTMLBytes(bytes, size, transportLabel, scripting)` | o mesmo a partir de bytes, a codificação detectada (BOM, o rótulo do transporte, `<meta charset>`) |
| `SXNode *SXParseXML(bytes, size, url, transportLabel, error)` | XML 1.0 com namespaces; NULL e o erro fatal quando não é bem formado |
| `void SXFreeNode(SXNode *)` | um nó e tudo sob ele |
| `SXGetNodeType`, `SXNodeParent`, `SXNodeFirstChild`, `SXNodeLastChild`, `SXNodePreviousSibling`, `SXNodeNextSibling`, `SXNodeFollowing`, `SXNodeOwnerDocument` | percorrer a árvore |
| `SXNodeName`, `SXNodeNamespace`, `SXNodeData`, `SXNodeTextContent` | o que um nó é e guarda |
| `SXElementAttribute`, `SXElementAttributeCount`, `SXElementAttributeAt`, `SXElementIsHTML` | atributos |
| `SXDocumentElement`, `SXGetElementById`, `SXQuerySelector`, `SXQuerySelectorAll` | achar elementos (Selectors 4) |
| `SXDocumentIsXML`, `SXDocumentIsQuirks`, `SXDocumentEncoding`, `SXDocumentBaseURL` | sobre o documento |
| `SXNewDocument`, `SXNewElement`, `SXNewText`, `SXNewComment`, `SXCloneNode`, `SXInsertBefore`, `SXAppendChild`, `SXRemoveNode`, `SXSetAttribute`, `SXSetAttributeNS`, `SXAppendData` | construir e mudar uma árvore |
| `char *SXSerializeXML(const SXNode *, size_t *length)` | uma árvore gravada como XML (DOM Parsing and Serialization) |

### Estilo: `SXStyle.h`

| Declaração | Faz |
|---|---|
| `SXCascade *SXNewCascade(const SXCascadeOptions *)` | uma cascata para um meio (`SXMedia`: tipo, viewport, dispositivo, resolução, bits de cor, características discretas como `prefers-color-scheme`), com os valores de `env()` e a plataforma |
| `SXCascadeAddStyleSheet(cascade, origin, text, url)` | uma folha de uma origem (agente de usuário, usuário, autor), os `@import` dela buscados pela plataforma |
| `SXCascadeAddDocumentStyle(cascade, document, url)` | as do próprio documento: `<style>`, `<link rel=stylesheet>`, atributos `style` |
| `SXCascadeAddHTMLStyle(cascade, document)` | a folha do agente de usuário para HTML |
| `SXStyle *SXComputeStyle(cascade, element, parent, pseudo)` | os valores computados de um elemento, ou de um pseudoelemento |
| `SXStyleCache *SXNewStyleCache()`, `SXFreeStyleCache(cache)` | o que as cascatas de uma página compartilham (`SXCascadeOptions.cache`): as folhas dela analisadas uma vez, não de novo a cada cascata que uma nova largura faz |
| `char *SXStyleValueText(const SXStyle *, const char *property)` | um valor computado como texto CSS |

### Layout: `SXLayout.h`

| Declaração | Faz |
|---|---|
| `SXLayout *SXLayoutDocument(cascade, document, const SXLayoutOptions *)` | o documento disposto: viewport, URL base, plataforma |
| `void SXLayoutSize(layout, double *width, double *height)` | até onde o conteúdo vai |
| `void SXPaintLayout(layout, SXDevice *, SXMatrix cssToPage)` | pintado por um dispositivo, na ordem do CSS 2.1, apêndice E; cada `a` com `href` dado ao dispositivo como link (`addLink`), o endereço resolvido |
| `void SXPaintLayoutScrolled(layout, SXDevice *, SXMatrix cssToPage, double scrollX, double scrollY)` | o mesmo, como a viewport o mostra rolada até `scrollX`, `scrollY` px CSS: cada caixa `position: fixed` movida com a viewport, cada `sticky` presa às bordas que seus insets dão, dentro do bloco de contenção (Positioned Layout 3); `SXPaintLayout` é este sem rolagem |
| `SXLayoutBorderBox`, `SXLayoutLineCount`, `SXLayoutLine`, `SXLayoutLineText`, `SXLayoutMarker` | a caixa de um elemento, as linhas e o texto delas, o marcador de um item de lista |
| `int SXLayoutColor(layout, element, property, double rgba[4])` | uma cor usada |
| `int SXPaginate(layout, double height, SXPage **pages)` | o layout cortado em páginas (disponha com o meio "print", a área da página como viewport) |
| `void SXPaintPage(layout, const SXPage *, SXDevice *, SXMatrix)` | uma página pintada |
| `void SXPageGeometry(cascade, root, name, pseudos, w, h, SXPageBox *)` | a caixa da página que o `@page` dá |

### Texto e links: `SXText.h`

Dois dispositivos do próprio Sextant guardam o que é desenhado por eles
como texto e como links. Qualquer um que desenha lhes dá os seus glifos
e links: uma página disposta, uma página de um documento do Quill.

| Declaração | Faz |
|---|---|
| `SXDevice *SXNewTextDevice(void)`, `SXText *SXFinishTextDevice(SXDevice *)` | os glifos desenhados feitos texto na ordem de leitura, o dispositivo liberado; NULL se faltar memória |
| `SXTextString`, `SXTextLength`, `SXTextCharBox`, `SXTextCharOffset`, `SXCopyText` | o texto em UTF-8, os caracteres (pontos de código), a `SXBox` de cada um na página |
| `int SXFindText(text, needle, from, options, int *length)` | busca (`SXFindIgnoreCase`, `SXFindBackwards`, `SXFindWholeWords`); espaço em branco casa com fim de linha |
| `SXTextCharAt`, `SXTextSelect`, `SXTextRangeBoxes` | o caractere num ponto, o que um arrasto seleciona, uma caixa por linha para destacar |
| `SXDevice *SXNewLinkDevice(void)`, `SXLinks *SXFinishLinkDevice(SXDevice *)` | os links dados a ele, guardados (as strings copiadas) |
| `SXLinkCount`, `SXLinkAt`, `SXLinkAtPoint` | os links; o que está sob um ponto é o último desenhado ali |

Glifos numa mesma linha de base fazem uma linha, um espaço posto onde há
um vão da largura de um; linhas próximas fazem um bloco. Cada linha
termina com `"\n"`, cada bloco menos o último com mais um. As distâncias
são em ems dos glifos, então valem em qualquer tamanho e para texto
girado.

### A plataforma: `SXPlatform.h`

| Operação | Dá |
|---|---|
| `findFont(data, family, style, &mono)` | uma fonte instalada de uma família e estilo (`SXFontBold`, `SXFontItalic`) como `SXFont` |
| `fallbackFont(data, codepoint, mono, &glyph)` | uma fonte que tem um caractere que nenhuma das escolhidas tem |
| `genericFamily(data, mono)` | a família que `monospace` ou a da interface representam |
| `load(data, url, &size)` | os bytes de uma URL absoluta (URLs `data:` nunca chegam aqui) |
| `releaseLoaded(data, bytes)` | os bytes que o `load` deu, com que o motor terminou: a plataforma que os guarda os empresta sem cópia e é avisada aqui; NULL: o motor os libera |
| `loading(data, url)` | se os bytes que o `load` não deu estão a caminho: o motor espera por eles |
| `systemColor(data, which, rgba)` | uma cor do sistema (CSS Color 4, 6.2) |
| `imageSize(data, bytes, size, &w, &h, &ratio)` | o tamanho natural de uma imagem |
| `bidiClass(data, codepoint)` | a classe bidi de um caractere (UAX #9) |
| `inflate`, `inflatePrefix`, `deflate`, `crc32` | compressão (RFC 1951) e CRC-32, num `SXCompressLevel` |
| `brotliDecode(data, bytes, size, maxOut, &outSize)` | um stream Brotli (RFC 7932) decodificado: fontes WOFF 2 |
| `imageFormat(data, bytes, size)` | o formato de uma imagem pelos bytes: "PNG", "JPEG"... |
| `turnImage(data, bytes, size, quarterTurns, &outSize)` | uma imagem girada no sentido horário e codificada de novo |
| `decodeImage(data, bytes, size, w, h, maxPixels, &outW, &outH, &scalable)` | os pixels RGBA de uma imagem (uma escalável desenhada em w × h) |
| `releaseImage(data, rgba)` | os pixels que o `decodeImage` deu, que não são mais desenhados: a plataforma que os guarda (um cache) os empresta sem cópia e é avisada aqui quando o motor termina; NULL: o motor os libera |
| `encodeImage(data, rgba, w, h, &outSize)` | pixels RGBA codificados como figura |
| `decodesImageType(data, mimeType)` | se o `decodeImage` decodifica um tipo MIME: o `<source>` de um `<picture>` de outro tipo é pulado |
| `openFont(data, bytes, size)`, `closeFont(data, font)` | uma fonte do documento (`@font-face`) a partir dos bytes de um arquivo TrueType ou OpenType (o WOFF e o WOFF 2 o motor desempacota) |

O próprio Sextant pede as sete primeiras, o `loading`, o `decodeImage`, o `releaseImage`, o `decodesImageType`, o `openFont`, o `closeFont` e o `inflate` (fontes WOFF); o Quill pede as outras também.

## 4 A árvore do motor

```
include/Sextant/   os cabeçalhos públicos (Sextant.h inclui os outros)
api/               as funções finas da API sobre o núcleo
base/              alocação, strings e tabelas do próprio Sextant (webbaseP.h)
core/              codificações, URLs, HTML, XML, o DOM, CSS (sintaxe, valores,
                   seletores, cascata, contadores), quebra de linha, layout, pintura
graphics/          o vocabulário do contexto gráfico; os dispositivos de texto e de links
tools/             os geradores das tabelas
tests/             os testes, os dados deles (cada suíte com a sua licença) e a plataforma de teste
```

## 5 O contexto gráfico

Quem desenha não sabe onde desenha. Chama as operações do dispositivo,
as do modelo de imagem do PDF, por `SXFillPath`, `SXStrokePath`,
`SXDrawImage`, `SXPushClip`, `SXFillGlyph`, `SXAddLink` e as outras do
`SXGraphics.h`, que pulam o que um dispositivo deixa NULL: um
dispositivo que não guarda links deixa de fora o `addLink`. As
coordenadas são unidades da página, y para baixo; cada operação recebe a
matriz do seu espaço para a página (`ctm`, um `SXMatrix`). O vocabulário
é do próprio Sextant: `SXMatrix`, `SXPath` (verbos e pontos como ditos,
nunca achatados), `SXFillRule`, `SXStrokeStyle`, `SXColor`,
`SXGradient`, `SXImage`.

| Operação | Desenha |
|---|---|
| `fillPath(device, path, ctm, rule, paint)` | um `SXPath` preenchido, nonzero ou even-odd |
| `strokePath(device, path, ctm, style, paint)` | o traço dele; os comprimentos do `SXStrokeStyle` no espaço do usuário, largura 0 uma linha fina |
| `drawImage(device, image, placement, alpha, blend)` | uma `SXImage` (os bytes de uma figura, que o dispositivo decodifica, ou pixels RGBA) no quadrado unitário que `placement` leva à página, como o PDF põe imagens |
| `pushClip(device, path, ctm, rule)` / `popClip(device)` | o que vem depois recortado também pelo caminho, até o pop correspondente |
| `beginGroup(device, alpha, blend)` / `endGroup(device)` | o que vem depois composto como um grupo isolado |
| `fillGlyph(device, font, glyph, glyphToPage, paint, text)` | um glifo de uma `SXFont`; `text` é o que ele representa, para os dispositivos que guardam texto |
| `addLink(device, link)` | um `SXLink`: a caixa dele e uma `uri`, ou com `uri` NULL uma `page` do mesmo documento e o ponto dela |
| `filterGroup(device, steps, count, ctm)` | o grupo aberto mais interno filtrado antes de ir para a página, passo a passo: um `SXFilter` é uma matriz de cor (r, g, b, a em sRGB, sem pré-multiplicar), um desfoque gaussiano ou uma sombra da forma do grupo por baixo dele, os comprimentos no espaço do usuário que `ctm` mapeia (Filter Effects 1; `filter` e `box-shadow` do CSS); um dispositivo sem ela compõe o grupo sem filtro |

Um `SXPaint` é uma cor sólida, um `SXGradient` (linear ou radial, pad,
reflect ou repeat) ou um ladrilho de padrão repetido pelo plano, que
ocupa o quadrado unitário do seu espaço: uma `SXImage`, ou um gradiente
visto pelo ladrilho (`gradientToTile`), que o dispositivo amostra em
cada pixel, de modo que o motor nunca gera pixels; posto por
`paintToPage`, com um `alpha` constante e um `SXBlendMode`: normal, os
modos separáveis e os não separáveis. `SXSolidPaint(r, g, b)` faz o caso
comum.

Uma fonte só é consultada pela `SXFont`: um glifo para um caractere, o
contorno e o avanço de um glifo em ems, e as `SXFontMetrics` dela
(ascendente, descendente, entrelinha, alturas de x e de maiúscula,
sublinhado, tachado, sub e sobrescrito, em ems). Quem faz uma fonte
preenche as operações dela: as fontes instaladas vêm da plataforma, já
como `SXFont`. Texto traçado ou como recorte passa por `strokePath` e
`pushClip` com o contorno do glifo.

Um dispositivo é uma struct cujo primeiro campo é um `SXDevice` (os
`ops` e o `pageToDevice`); as operações convertem o ponteiro de volta:

```c
typedef struct {
	SXDevice device;	/* primeiro */
	int fills;
} Counter;

static void countFill(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule, const SXPaint *paint)
{
	((Counter *)d)->fills++;
}

static const SXDeviceOps counterOps = { .fillPath = countFill };	/* as outras puladas */
```

### Pixels: `SXRaster.h`

O dispositivo raster do Sextant desenha cada operação em pixels RGBA, 8
bits por canal, não pré-multiplicados, o buffer pintado de branco antes:

```c
unsigned char *rgba = malloc((size_t)largura * altura * 4);
SXDevice *device = SXNewRasterDevice(rgba, largura, altura, pixelsPorPonto, platform);

SXPaintLayout(layout, device, SXIdentityMatrix);
if (!SXFinishRasterDevice(device))        /* libera o dispositivo */
	;                                  /* faltou memória: os pixels não estão inteiros */
```

`SXRasterSize(largura, altura, pixelsPorPonto, &l, &a)` dá os pixels de
uma página desse tamanho em pontos, ou 0 quando é grande demais. As
figuras viram pixels pelo `decodeImage` da plataforma, decodificadas de
novo no tamanho desenhado quando são escaláveis (SVG). As formas são
cobertas com exatidão (nonzero e even-odd), os traços construídos no
espaço do usuário, os recortes são máscaras, os grupos camadas
transparentes, e os 16 modos de mistura do PDF os compõem.

## 6 Convenções do motor

- **O motor só pergunta à sua plataforma.** A cascata e o layout
  recebem um `SXPlatform` nas opções e nada solto.
- **O motor tem a sua própria base.** O núcleo aloca com `SX_Alloc`,
  `SX_Realloc`, `SX_Free`, `SX_Strdup`, `SX_Strndup` e indexa tabelas
  por strings com `SX_StringTable` (`base/webbaseP.h`).
- **Só sobre a biblioteca C.** O `make check-layers` falha se um arquivo
  incluir um cabeçalho de qualquer outra coisa ou não compilar sem
  caminho de inclusão além dos do Sextant; um cabeçalho público só
  inclui outros públicos e a biblioteca C.
- **Só a API exportada.** A biblioteca é compilada com
  `-fvisibility=hidden` e os cabeçalhos públicos exportam o que
  declaram; o `make check-exports` falha se a `libsextant.so` exportar
  um nome que não seja `SX`. O `make check-version` confere que a versão
  de `Sextant.h` é a do Makefile.
- **Testes sobre uma plataforma própria.** `tests/testplatform.h`:
  classes bidi das escritas em que os testes escrevem, uma fonte
  sintética de métricas fixas para toda família (um quadrado de meio
  em), os arquivos de uma pasta como os recursos de um site
  (`testFolderPlatform`: uma URL sob `http://t/` é um arquivo de
  `tests/data/site/`) e um dispositivo que guarda o que lhe pedem para
  desenhar como linhas de texto (`TestDrawList`), para comparar com o
  que um teste espera sem nenhum pixel. O `tests/test_api.c` usa só a
  API; as suítes do html5lib, do WPT, do xmlconf e dos testes de leitura
  de CSS rodam sobre o núcleo. Os pixels são testados na libwings, onde
  está o dispositivo que os gera.
- **Sem números mágicos.** Valores de uma especificação têm nome e
  citação.
