# 13. O motor de documentos

A libwings lê, edita e cria documentos e livros com uma só interface:
`<WINGs/WDocument.h>`. Por baixo dela há os arquivos compactados
(`<WINGs/WArchive.h>`), que também podem ser usados sozinhos. Tudo é
código da própria biblioteca, em C99, sem nada linkado e sem programas
externos. O que depende do sistema (deflate e CRC-32, por ora) o motor
pede a uma **plataforma**, o `SXPlatform` do Sextant: a libwings dá a
dela, `WMSextantPlatform()` de `<WINGs/WEngines.h>`, sobre o deflate de
`<WINGs/WCompress.h>`.

O motor é uma biblioteca à parte, a **libwdoc**, sobre a libwings: um
programa que lê documentos linka `-lwdoc -lwings` (`pkg-config libwdoc`);
os outros carregam só a libwings. `WArchive.h` (com o LZMA),
`WDocument.h`, `WDocumentView.h` e `WEngines.h` são da libwdoc;
`WCompress.h` (deflate) é da libwings.

O plano, com cada formato e a fase que o traz, está em
[`docs/06-documents.md`](../../06-documents.md) (em inglês).

| Formato | Ler | Editar | Criar | Desde |
|---|---|---|---|---|
| CBZ (quadrinhos em ZIP) | ✓ | ✓ | ✓ | fase 1 |
| CBT (quadrinhos em tar) | ✓ | ✓ | ✓ | fase 1 |
| CB7 (quadrinhos em 7z) | ✓ | ✓ | ✓ | fase 1 |
| CBR, HTML5, EPUB, FB2, MOBI, Markdown, ODT, PDF, XPS, PS, DVI, DjVu, fax, CHM, Plucker | — | — | — | ver o plano, seção 3 |

Um programa escrito com `WDocument.h` passa a ler cada formato novo sem
mudança: `WMDocumentFormatCount` e `WMDocumentFormatAt` listam o que a
biblioteca sabe fazer no momento.

## 13.1 Primeiros passos

```c
#include <WINGs/WDocument.h>
#include <WINGs/WEngines.h>

WMDocumentStatus status;
WMDocument *doc = WMOpenDocument("livro.cbz", WMSextantPlatform(), &status);

if (doc == NULL) {
	fprintf(stderr, "%s\n", _(WMDocumentStatusString(status)));
	return 1;
}
printf("%s, %d páginas\n", WMDocumentFormatName(WMGetDocumentFormat(doc)), WMDocumentPageCount(doc));

/* a primeira página a 2 pixels por ponto (144 dpi) */
RImage *page = WMRenderDocumentPage(doc, 0, 2.0, &status);
RSaveImage(page, "pagina1.png", "PNG");
RReleaseImage(page);

WMSetDocumentMetadata(doc, WMDocumentTitle, "Um título");
WMSaveDocument(doc, "livro.cbz", NULL);            /* no próprio formato */
WMCloseDocument(doc);
```

Compile com `cc -std=c99 programa.c -Ilibwings/include libwings/libwings.a -lm`.

O exemplo completo é `libwings/examples/docview.c` (`make examples`): um
visualizador e editor de qualquer formato registrado, com rolagem contínua,
zoom, propriedades, inserção, remoção e reordenação de páginas, Salvar como
em qualquer formato gravável, e modos sem tela (`-info`, `-convert`,
`-snapshot`).

## 13.2 Conceitos

**Documento.** Um `WMDocument` é um arquivo aberto (`WMOpenDocument`) ou um
documento novo (`WMCreateDocument`). Ele sabe seu formato, seu caminho
(`WMGetDocumentPath`, NULL se nunca foi salvo) e se foi alterado
(`WMIsDocumentModified`).

**Plataforma.** Um documento e um arquivo compactado recebem, ao abrir ou
criar, o `SXPlatform` a que vão pedir o que depende do sistema: CRC-32,
inflate e deflate. Um programa da libwings passa `WMSextantPlatform()`;
um teste pode passar a sua. NULL (ou uma plataforma sem uma operação) dá
o que não precisa de nenhuma: o tar abre e é gravado; ZIP e 7z dão
`WMArchiveErrorUnsupported`, assim como uma entrada deflate sem
inflate; um ZIP gravado sem deflate guarda as entradas sem comprimir. Os
níveis de compressão são o `SXCompressLevel` da plataforma
(`SXCompressFastest`, `SXCompressDefault`, `SXCompressSmallest`), em
`WMDocumentSaveOptions` e `WMSetArchiveWriterLevel`.

**Formato.** Um `WMDocumentFormat` descreve um formato: nome (`"CBZ"`),
descrição (em inglês), tipo MIME, extensões e **capacidades**. É da
biblioteca: nunca é liberado.

| Capacidade | Significa |
|---|---|
| `WMDocumentCanRead` | abre arquivos do formato |
| `WMDocumentCanWrite` | grava: documentos novos e conversões |
| `WMDocumentCanEditPages` | insere, remove e move páginas |
| `WMDocumentCanEditMetadata` | muda os metadados |
| `WMDocumentReflowable` | o texto segue a largura dada (livros, páginas web) |

Uma operação que o formato não tem devolve `WMDocumentErrorNotAllowed`.
Consulte as capacidades para habilitar a interface, como o docview faz.

**Detecção pelo conteúdo.** `WMOpenDocument` descobre o formato pelos
bytes, não pelo nome. Um `.cbz` que na verdade é tar abre como CBT. A
extensão só desempata entre formatos igualmente prováveis.

**Geometria.** Páginas medem em **pontos** (1/72 polegada), com origem no
canto superior esquerdo e y para baixo. Uma página que é uma imagem sem
resolução própria mede um pixel CSS (1/96 polegada) por pixel. As constantes
são `WMDocumentPointsPerInch` e `WMDocumentCSSPixelsPerInch`. Para mostrar a
100% numa tela, use `pixelsPorPonto = 96.0 / 72.0` vezes o zoom vezes a
escala da tela (`WMPainterDeviceScale`).

**Páginas** são numeradas de 0. Um número fora do intervalo devolve
`WMDocumentErrorInvalid`.

**Status.** Toda operação que pode falhar devolve, ou põe em `*status`, um
`WMDocumentStatus`. O ponteiro `status` pode ser NULL.
`WMDocumentStatusString` dá a mensagem em inglês; mostre `_()` dela, como de todo texto do motor (as traduções estão no catálogo da libwings).

| Status | Quando |
|---|---|
| `WMDocumentOK` | deu certo |
| `WMDocumentErrorOpen` | o arquivo não abre ou não pode ser lido |
| `WMDocumentErrorFormat` | nenhum formato da biblioteca o reconhece |
| `WMDocumentErrorCorrupt` | é do formato, mas está danificado |
| `WMDocumentErrorUnsupported` | usa algo que a biblioteca ainda não lê (uma página WebP, por exemplo) |
| `WMDocumentErrorNotAllowed` | o formato não faz isso |
| `WMDocumentErrorInvalid` | argumento fora do intervalo |
| `WMDocumentErrorNoMemory` | falta memória |
| `WMDocumentErrorWrite` | não foi possível gravar |

**Propriedade da memória.** `RImage` devolvidas são novas (`RReleaseImage`).
Strings de metadados e descrições pertencem ao documento ou à biblioteca e
valem até a próxima mudança. Buffers de `WArchive.h` e `WCompress.h` são do
chamador (`free`).

## 13.3 Referência: `WDocument.h`

### Formatos

| Declaração | Faz |
|---|---|
| `int WMDocumentFormatCount(void)` | quantos formatos a biblioteca conhece |
| `const WMDocumentFormat *WMDocumentFormatAt(int index)` | o formato de índice `index`, NULL fora do intervalo |
| `const WMDocumentFormat *WMFindDocumentFormat(const char *name)` | pelo nome, sem diferenciar maiúsculas |
| `const WMDocumentFormat *WMDocumentFormatForFileName(const char *fileName)` | pela extensão do nome |
| `const WMDocumentFormat *WMDocumentFormatForMimeType(const char *mimeType)` | pelo tipo MIME |
| `const char *WMDocumentFormatName(const WMDocumentFormat *)` | `"CBZ"` |
| `const char *WMDocumentFormatDescription(const WMDocumentFormat *)` | `"Comic book (ZIP)"`, em inglês (mostre `_()` dela) |
| `const char *WMDocumentFormatMimeType(const WMDocumentFormat *)` | `"application/vnd.comicbook+zip"` |
| `const char *const *WMDocumentFormatExtensions(const WMDocumentFormat *)` | sem ponto, terminada em NULL; a primeira é a dos arquivos novos |
| `unsigned WMDocumentFormatCapabilities(const WMDocumentFormat *)` | `WMDocumentCan…` combinadas com OU |
| `int WMDocumentFormatHasField(const WMDocumentFormat *, WMDocumentField)` | o formato guarda esse metadado |

### Documentos

| Declaração | Faz |
|---|---|
| `WMDocument *WMOpenDocument(const char *path, const SXPlatform *, WMDocumentStatus *status)` | abre, com o formato detectado pelo conteúdo |
| `WMDocument *WMCreateDocument(const WMDocumentFormat *, const SXPlatform *, WMDocumentStatus *)` | documento novo e vazio de um formato gravável |
| `void WMCloseDocument(WMDocument *)` | fecha e libera, salvo ou não |
| `const WMDocumentFormat *WMGetDocumentFormat(WMDocument *)` | o formato |
| `const char *WMGetDocumentPath(WMDocument *)` | o arquivo; NULL se nunca foi salvo |
| `int WMIsDocumentModified(WMDocument *)` | mudou desde que foi aberto ou salvo |

### Páginas

| Declaração | Faz |
|---|---|
| `int WMDocumentPageCount(WMDocument *)` | número de páginas |
| `WMDocumentStatus WMGetDocumentPageSize(WMDocument *, int page, WMDocumentSize *)` | tamanho em pontos |
| `RImage *WMRenderDocumentPage(WMDocument *, int page, double pixelsPerPoint, WMDocumentStatus *)` | a página desenhada sobre papel branco |
| `RImage *WMRenderDocumentPageToFit(WMDocument *, int page, int maxW, int maxH, WMDocumentStatus *)` | a maior que cabe em `maxW × maxH`, para miniaturas |

As miniaturas de arquivos (`thumbnails.c` na libwings, o Thumbnail
Managing Standard do freedesktop.org, usadas pelo painel de arquivos e
pelo wmfiles) desenham com ele um documento que o motor lê, num
programa que chama `WMReadDocumentThumbnails()` uma vez: a primeira
página, a capa de um livro, feita em segundo plano sem rodar programa.
Nos outros, e para o que o motor ainda não lê, os programas
`.thumbnailer` instalados as fazem.

### Texto e links

O texto de uma página vem em ordem de leitura, com a caixa de cada
caractere (um `WMDocumentRect`, pontos, y para baixo), para busca,
seleção e cópia. Os caracteres são contados em code points. Glifos numa
mesma linha de base formam uma linha, com um espaço posto onde a
distância entre eles é a de um; linhas próximas formam um bloco. Cada
linha termina com `"\n"`, cada bloco menos o último com mais um. As
distâncias são em ems dos glifos, então valem em qualquer tamanho e para
texto girado. Uma página de figuras não tem texto.

| Declaração | Faz |
|---|---|
| `WMDocumentText *WMGetDocumentPageText(WMDocument *, int page, WMDocumentStatus *)` | o texto da página; `WMFreeDocumentText` |
| `const char *WMDocumentTextString(WMDocumentText *)` | em UTF-8 |
| `int WMDocumentTextLength(WMDocumentText *)` | os seus caracteres |
| `WMDocumentRect WMDocumentTextCharBox(WMDocumentText *, int index)` | a caixa de um caractere (um espaço posto cobre a sua distância) |
| `size_t WMDocumentTextCharOffset(WMDocumentText *, int index)` | onde ele começa na string, em bytes |
| `int WMFindDocumentText(WMDocumentText *, const char *needle, int from, unsigned options, int *length)` | a próxima ocorrência (`WMDocumentFindIgnoreCase`, `…Backwards`, `…WholeWords`); espaço casa com fim de linha |
| `int WMDocumentTextCharAt(WMDocumentText *, double x, double y)` | o caractere num ponto, ou o mais próximo |
| `void WMDocumentTextSelect(WMDocumentText *, x0, y0, x1, y1, int *first, int *count)` | o que um arrasto seleciona |
| `int WMDocumentTextRangeBoxes(WMDocumentText *, int first, int count, WMDocumentRect *boxes, int max)` | um retângulo por linha, para realçar |
| `char *WMCopyDocumentText(WMDocumentText *, int first, int count)` | os caracteres como string nova |
| `WMDocumentLinks *WMGetDocumentPageLinks(WMDocument *, int page, WMDocumentStatus *)` | os links da página; `WMFreeDocumentLinks` |
| `const WMDocumentLink *WMDocumentLinkAtPoint(WMDocumentLinks *, double x, double y)` | o link sob um ponto: a sua `area`, e uma `uri` ou uma `page` e ponto |

```c
WMDocumentText *text = WMGetDocumentPageText(doc, 0, NULL);
int length, at = WMFindDocumentText(text, "capítulo", 0, WMDocumentFindIgnoreCase, &length);

if (at >= 0) {
	WMDocumentRect boxes[8];
	int n = WMDocumentTextRangeBoxes(text, at, length, boxes, 8);
	/* desenhar as n caixas sobre a página */
}
WMFreeDocumentText(text);
```

### Índice

O sumário do documento, quando o formato guarda um (num quadrinho, as
páginas a que o ComicInfo dá um `Bookmark`):

```c
WMDocumentOutlineItem item;

for (int i = 0; WMGetDocumentOutlineItem(doc, i, &item); i++)
	printf("%*s%s: página %d\n", 2 * item.level, "", item.title, item.page + 1);
```

`WMDocumentOutlineCount` dá quantas entradas há; o `x` e o `y` de uma
entrada são o ponto da sua página em pontos, negativos para o topo.

### O widget: `WDocumentView.h`

`WMDocumentView` mostra um documento numa janela: as páginas uma sob a
outra, roladas como uma só, num zoom ou ajustadas à largura, cada uma
desenhada quando aparece e guardada desenhada por um tempo. O texto é
selecionado arrastando (uma palavra com clique duplo) e oferecido como
seleção primária; Ctrl+C o copia. Um clique num link para uma página do
documento vai até ela; num link para um endereço chama a ação de links.
A busca realça a ocorrência e a traz à vista. A view é dona do
documento: quando o arquivo muda no disco (um evento da pasta do
arquivo, sem polling) ela o reabre no lugar, mantendo página e zoom, a
menos que o documento tenha alterações próprias; então avisa o programa
(`WMDocumentViewFileChanged`) e não o reabre.

```c
WMDocumentView *view = WMCreateDocumentView(box);

WMSetDocumentViewAction(view, viewChanged, NULL);     /* página, zoom, seleção, reaberto, arquivo mudou */
WMSetDocumentViewLinkAction(view, openLink, NULL);    /* WMOpenURI(scr, win, uri) o abre como o desktop */
WMSetDocumentViewDocument(view, WMOpenDocument(path, WMSextantPlatform(), NULL));
WMFindInDocumentView(view, "capítulo", WMDocumentFindIgnoreCase);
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

### Edição

| Declaração | Faz |
|---|---|
| `WMDocumentStatus WMInsertDocumentImage(WMDocument *, int at, const void *data, size_t size)` | página feita dos bytes de uma imagem, mantidos como estão |
| `WMDocumentStatus WMInsertDocumentImageFile(WMDocument *, int at, const char *path)` | o mesmo, a partir de um arquivo |
| `WMDocumentStatus WMInsertDocumentRImage(WMDocument *, int at, RImage *)` | a partir de uma `RImage`, guardada como PNG |
| `WMDocumentStatus WMRemoveDocumentPage(WMDocument *, int page)` | remove |
| `WMDocumentStatus WMMoveDocumentPage(WMDocument *, int from, int to)` | a página `from` passa a ser a `to` |
| `WMDocumentStatus WMRotateDocument(WMDocument *, int quarterTurns)` | todas as páginas giradas no sentido horário (negativo: anti-horário), uma só edição: as páginas continuam lidas uma após a outra |
| `WMDocumentStatus WMRotateDocumentPage(WMDocument *, int page, int quarterTurns)` | uma página girada |
| `WMUndoDocument`, `WMRedoDocument`, `WMCanUndoDocument`, `WMCanRedoDocument` | cada edição desfeita e refeita, a última primeiro |
| `const char *WMDocumentUndoName(WMDocument *)`, `WMDocumentRedoName` | o que fariam, em inglês ("Remove Page"; mostre `_()` dele), para um menu |
| `const char *WMGetDocumentMetadata(WMDocument *, WMDocumentField)` | o valor, ou NULL |
| `WMDocumentStatus WMSetDocumentMetadata(WMDocument *, WMDocumentField, const char *value)` | define; NULL ou `""` remove |

`at` vai de 0 a `WMDocumentPageCount`: este último insere no fim.

Cada edição (páginas inseridas, removidas, movidas, giradas; metadados)
é guardada, até as últimas 100: uma página removida é guardada inteira,
com seus metadados, para voltar como era. Uma edição feita depois de um
desfazer descarta o que podia ser refeito. `WMIsDocumentModified` diz se
o documento difere do que foi salvo ou aberto por último, então desfazer
até esse ponto o deixa não modificado. Uma página girada é salva girada:
um JPEG codificado de novo como JPEG, qualquer outra imagem como PNG.

Os campos de metadados (`WMDocumentField`) são `WMDocumentTitle`,
`WMDocumentAuthor`, `WMDocumentSubject`, `WMDocumentKeywords` (separadas
por vírgula), `WMDocumentPublisher`, `WMDocumentLanguage` (BCP 47:
`"pt-BR"`), `WMDocumentDate` (ISO 8601: `"2026"`, `"2026-12"`,
`"2026-12-07"`) e `WMDocumentCreator`. `WMDocumentFieldLabel` dá o rótulo
em inglês para formulários (mostre `_()` dele).

### Gravação e conversão

| Declaração | Faz |
|---|---|
| `void WMDefaultDocumentSaveOptions(WMDocumentSaveOptions *)` | compressão padrão, 300 dpi para páginas viradas imagem |
| `WMDocumentStatus WMSaveDocument(WMDocument *, const char *path, const WMDocumentFormat *)` | grava em `path` no formato dado (NULL: o próprio) |
| `WMDocumentStatus WMSaveDocumentWithOptions(…, const WMDocumentSaveOptions *)` | o mesmo, com opções |

Qualquer formato legível pode ser gravado em qualquer formato gravável. O
que o destino não comporta é convertido (para quadrinhos, as páginas viram
imagens na resolução de `rasterPixelsPerInch`) ou deixado de fora. A
gravação é atômica: o arquivo antigo só é substituído quando o novo está
completo, então salvar por cima do arquivo aberto é seguro.

Gravado no próprio formato, o documento passa a pertencer a `path` e deixa
de estar alterado. Gravado em outro formato, ele continua o mesmo, com as
alterações pendentes: é um "Exportar". O docview reabre o arquivo novo
quando o formato muda.

```c
/* CBZ para CBT */
WMDocument *doc = WMOpenDocument("livro.cbz", WMSextantPlatform(), NULL);
WMSaveDocument(doc, "livro.cbt", WMDocumentFormatForFileName("livro.cbt"));
WMCloseDocument(doc);
```

### Um livro novo

```c
WMDocument *doc = WMCreateDocument(WMFindDocumentFormat("CBZ"), WMSextantPlatform(), NULL);

WMInsertDocumentImageFile(doc, 0, "capa.jpg");     /* o JPEG entra sem ser recomprimido */
WMInsertDocumentImageFile(doc, 1, "pagina1.png");
WMSetDocumentMetadata(doc, WMDocumentTitle, "Meu Gibi");
WMSetDocumentMetadata(doc, WMDocumentDate, "2026-12-07");
WMSaveDocument(doc, "gibi.cbz", NULL);
WMCloseDocument(doc);
```

## 13.4 Quadrinhos: CBZ, CBT e CB7

- **Páginas** são as entradas que são imagens, reconhecidas pelo conteúdo e
  não pelo nome, em **ordem natural** dos nomes (`p2` antes de `p10`), como
  os leitores de quadrinhos fazem. Pastas dentro do arquivo valem.
- **`ComicInfo.xml`** (esquema ComicInfo 2.0) guarda os metadados: Title,
  Writer, Summary, Tags, Publisher, LanguageISO e Year/Month/Day. Elementos
  novos vão para o lugar que a sequência do esquema manda. Elementos que o
  motor não conhece ficam intactos.
- **`<Pages>`** descreve páginas pela posição (`Image="3"`). Ao mover ou
  remover páginas, cada `<Page>` acompanha a sua página e é renumerada.
  `PageCount` é atualizado.
- **Nomes ao salvar**: se os nomes antigos, em ordem natural, ainda dão a
  ordem das páginas, ficam. Senão, as páginas são renomeadas `01.jpg`,
  `02.png`… com tantos dígitos quanto o número de páginas pede.
- **Outras entradas** (um `leiame.txt`) são preservadas.
- Imagens já comprimidas (JPEG, PNG, JPEG XL, WebP…) são **armazenadas**,
  sem gastar tempo recomprimindo. As outras são comprimidas com deflate.
- Imagens lidas da memória hoje: PNG, JPEG e SVG. Uma página de outro
  formato abre, mas desenhá-la dá `WMDocumentErrorUnsupported` (fase 1
  do plano).

## 13.5 Arquivos compactados: `WArchive.h`

Leitura e escrita de **ZIP** (stored e deflate, ZIP64, nomes UTF-8 e CP437,
horário estendido, arquivos com dados antes deles) e **tar** (ustar, pax,
nomes longos GNU, tamanhos base-256) e **7z** (abaixo). O RAR vem a seguir
(fase 1 do plano).

```c
WMArchiveStatus status;
WMArchive *a = WMOpenArchive("pacote.zip", WMSextantPlatform(), &status);   /* mapeado com mmap */

for (int i = 0; a && i < WMArchiveEntryCount(a); i++) {
	const WMArchiveEntry *e = WMGetArchiveEntry(a, i);
	size_t size;
	unsigned char *bytes;

	if (e->kind != WMArchiveEntryFile)
		continue;
	bytes = WMReadArchiveEntry(a, i, &size, &status);   /* conferido pelo CRC-32 */
	...
	free(bytes);
}
WMCloseArchive(a);
```

| Declaração | Faz |
|---|---|
| `WMArchive *WMOpenArchive(const char *path, const SXPlatform *, WMArchiveStatus *)` | abre e lista |
| `WMArchive *WMOpenArchiveData(const void *data, size_t size, const SXPlatform *, WMArchiveStatus *)` | o mesmo, da memória (os dados continuam do chamador) |
| `int WMDetectArchiveData(const void *, size_t, WMArchiveFormat *)` | é um arquivo compactado, e de qual formato |
| `int WMArchiveEntryCount(WMArchive *)`, `const WMArchiveEntry *WMGetArchiveEntry(WMArchive *, int)` | as entradas: nome, tipo, tamanhos, data, permissões, se é cifrada |
| `int WMFindArchiveEntry(WMArchive *, const char *name)` | o índice de um nome exato, ou -1 |
| `unsigned char *WMReadArchiveEntry(WMArchive *, int, size_t *, WMArchiveStatus *)` | os bytes, descomprimidos e conferidos |
| `unsigned char *WMReadArchiveEntryPrefix(WMArchive *, int, size_t count, …)` | só os primeiros `count` bytes, para descobrir o tipo |
| `WMArchiveWriter *WMCreateArchiveWriter(const char *path, WMArchiveFormat, const SXPlatform *, WMArchiveStatus *)` | um arquivo novo, gravado ao lado do destino |
| `WMArchiveStatus WMAddArchiveFile(w, name, data, size, method, modified)` | uma entrada; `WMArchiveStore` ou `WMArchiveCompress` |
| `WMArchiveStatus WMAddArchiveDirectory(w, name, modified)` | uma pasta |
| `void WMSetArchiveWriterLevel(w, SXCompressLevel)` | quanto comprimir |
| `WMArchiveStatus WMFinishArchiveWriter(w)` | conclui e põe no lugar do destino |
| `void WMCancelArchiveWriter(w)` | desiste: o destino fica intacto |

**7z.** Leitura: os codificadores cópia, LZMA, LZMA2 e deflate, os filtros
delta e BCJ x86 em qualquer cadeia deles, pastas sólidas (vários arquivos
comprimidos como um só stream), cabeçalhos comprimidos, arquivos e pastas
vazios, nomes UTF-16, datas e permissões POSIX. A última pasta
decodificada fica guardada, então ler todos os arquivos de uma pasta
sólida a decodifica uma vez. Entradas de pasta cifrada (AES) aparecem com
`encrypted`. BCJ2 e PPMd dão `WMArchiveErrorUnsupported` nas entradas que
os usam; as outras entradas do arquivo continuam legíveis. Escrita: uma
pasta por arquivo, LZMA quando isso o diminui (`WMArchiveCompress`), cópia
nos outros casos, cada um com seu CRC; o 7-Zip, o `bsdtar` e os leitores
do formato abrem o resultado.

**Segurança.** Os nomes vêm do arquivo e podem conter `..` ou começar com
`/`. Quem extrai para o disco deve validá-los. O tamanho declarado de cada
entrada limita a descompressão: uma entrada não pode render mais do que
declara, então uma bomba de compressão falha em vez de encher a memória.

`WMArchiveCompress` só usa deflate quando o resultado fica menor. EPUB e ODT
exigem a entrada `mimetype` sem compressão: use `WMArchiveStore`.

## 13.6 Compressão: `WCompress.h` e LZMA

| Declaração | Faz |
|---|---|
| `uint32_t WMCrc32(uint32_t crc, const void *, size_t)` | CRC-32 (ZIP, PNG, gzip); comece com `WMCrc32Initial` |
| `uint32_t WMAdler32(uint32_t adler, const void *, size_t)` | Adler-32 (zlib); comece com `WMAdler32Initial` |
| `unsigned char *WMDeflate(data, size, WMCompressLevel, size_t *outSize)` | deflate cru (RFC 1951) |
| `unsigned char *WMInflate(data, size, maxOut, size_t *outSize, size_t *consumed)` | inflate cru, com limite de saída |
| `unsigned char *WMInflatePrefix(data, size, count, size_t *outSize)` | só os primeiros `count` bytes |
| `unsigned char *WMZlibCompress(…)`, `WMZlibDecompress(…)` | streams zlib (RFC 1950), com verificação do Adler-32 |
| `unsigned char *WMLzmaDecode(properties, data, size, outSize)` | um stream LZMA decodificado em exatamente `outSize` bytes (o 7z guarda o tamanho ao lado) |
| `unsigned char *WMLzma2Decode(dictionaryProperty, data, size, outSize)` | um stream LZMA2 (pedaços LZMA e armazenados) |
| `unsigned char *WMLzmaEncode(data, size, SXCompressLevel, properties, size_t *outSize)` | LZMA sem marcador de fim; `properties` recebe os `WMLzmaPropertiesSize` bytes que o decodificador precisa |

Os níveis são `WMCompressFastest`, `WMCompressDefault` (o tamanho e a
velocidade do nível 6 do zlib) e `WMCompressSmallest`. Cada bloco é gravado
no mais barato dos três tipos (armazenado, códigos fixos ou dinâmicos).
Dados incompressíveis crescem no máximo 5 bytes a cada 64 KiB. O gravador
de PNG da wraster usa este deflate e escolhe o filtro de cada linha.

As funções LZMA são da libwdoc, declaradas em `WArchive.h`. Os decodificadores LZMA conferem cada distância contra os bytes já escritos e nunca escrevem além de `outSize`: um stream danificado ou hostil dá NULL.

## 13.7 Por dentro: a arquitetura

```
WDocument.h (público)          document.c: confere argumentos e capacidades, detecta o formato
        │                                   │
        ▼                                   ▼
struct WMDocumentFormat  ←── um handler por formato (doccomic.c: CBZ, CBT, CB7; outros pelo plano)
        │ desenha por                        │ lê e grava por
        ▼                                    ▼
SXDevice (docraster.c: pixels)      WArchive.h (archive.c, archivezip.c, archivetar.c, archive7z.c)
                                             │
                                             ▼
                                       SXPlatform (deflate, CRC-32: o WCompress.h da libwings) · lzma.c
```

`document.c` confere tudo antes de chamar um handler: o documento, o
número da página, o campo e a capacidade do formato. Um handler só recebe
pedidos válidos e não precisa repetir essas verificações.

### O handler (`src/documentP.h`)

Um formato é uma `struct WMDocumentFormat`: a descrição pública mais a
tabela de operações.

| Campo | Contrato |
|---|---|
| `name`, `description`, `mimeType`, `extensions` | a descrição; `description` marcada com `N_()` |
| `capabilities`, `fields` | o que faz; `W_DOC_FIELD_BIT(campo)` de cada metadado guardado |
| `probe(W_DocProbe *)` | quão certo está de que o arquivo é seu: `W_DocNoMatch`, `W_DocMatchName`, `W_DocMatchContainer`, `W_DocMatchSignature` |
| `open(W_DocProbe *, void **state)` | o estado do documento a partir do arquivo |
| `create(void **state)` | um documento novo (se `WMDocumentCanWrite`) |
| `close(void *state)` | libera tudo |
| `pageCount`, `pageSize`, `renderPage` | as páginas; `renderPage` desenha pelo `SXDevice` recebido |
| `pageImage` | opcional: os bytes da imagem que a página é, para quem grava sem recodificar |
| `insertImage`, `removePage`, `movePage` | edição (se `WMDocumentCanEditPages`) |
| `metadata`, `setMetadata` | metadados; `value` NULL remove |
| `write(WMDocument *source, path, options)` | grava qualquer documento neste formato, lendo a origem pela API pública |

O `W_DocProbe` traz o caminho, os primeiros `W_DOC_PROBE_HEAD` bytes e o
arquivo já aberto como arquivo compactado (`W_DocProbeArchive`, aberto uma
vez para todos os probes). Um `open` que fica com o arquivo compactado o
toma para si com `W_DocProbeTakeArchive`.

### O dispositivo (`SXDevice`, `libsextant/include/Sextant/SXGraphics.h`)

Um handler não sabe para onde desenha. Ele chama as operações do
dispositivo, as do modelo de imagem do PDF, por `SXFillPath`,
`SXDrawImage`, `SXFillGlyph`, `SXAddLink` e as outras, que pulam
o que um dispositivo deixa NULL: o raster não guarda links, o de texto
(`doctext.c`) só glifos, o de caixas (`doclinks.c`) só links. As
coordenadas são pontos da página, y para baixo; cada operação recebe a
matriz do seu próprio espaço para a página (`ctm`, um `SXMatrix`). O
dispositivo fica em `libsextant/include/Sextant/SXGraphics.h`, que não sabe nada de documentos
(o layout do CSS pinta por ele também) e fala o seu próprio vocabulário,
feito em `libsextant/graphics/graphics.c`: `SXMatrix`, `SXPath` (verbos e pontos como
ditos, nunca achatados ali), `SXFillRule`, `SXStrokeStyle`,
`SXColor`, `SXGradient`, `SXImage`. O dispositivo raster
(`src/rasterdeviceP.h`, `docraster.c`) os traduz para os da libwings
(`WPath.h`) ao desenhar; o núcleo do motor web nunca vê `WPath.h`
(`make check-layers`).

| Operação | Desenha |
|---|---|
| `fillPath(device, path, ctm, rule, paint)` | um `SXPath` preenchido, nonzero ou even-odd |
| `strokePath(device, path, ctm, style, paint)` | o seu traço; as medidas do `SXStrokeStyle` no espaço do usuário, largura 0 é uma linha de um pixel |
| `drawImage(device, image, placement, alpha, blend)` | uma `SXImage` (os bytes de uma imagem, que o dispositivo decodifica, ou pixels RGBA) no quadrado unitário que `placement` leva à página, como o PDF posiciona imagens; o dispositivo raster guarda na imagem o que decodificou e desenha um SVG no tamanho em que ele é desenhado |
| `pushClip(device, path, ctm, rule)` / `popClip(device)` | o que vem depois recortado também pelo caminho, até o pop correspondente |
| `beginGroup(device, alpha, blend)` / `endGroup(device)` | o que vem depois composto como um grupo isolado |
| `fillGlyph(device, font, glyph, glyphToPage, paint, text)` | um glifo de uma `SXFont`; `text` é o que ele representa, para os dispositivos que guardam texto |
| `addLink(device, link)` | um `SXLink`: a sua área e um `uri`, ou com `uri` NULL uma `page` do mesmo documento e o seu ponto |

Um `SXPaint` é uma cor sólida, um `SXGradient` (linear ou radial,
pad, reflect ou repeat) ou um ladrilho de padrão repetido pelo plano, que
ocupa o quadrado unitário do seu espaço: uma `SXImage`, ou um
gradiente visto pelo ladrilho (`gradientToTile`), que o dispositivo
amostra em cada pixel, e assim o motor nunca gera pixels próprios, posicionado por `paintToPage`, com um `alpha` constante e
um `SXBlendMode`: normal, os modos separáveis (multiply, screen,
overlay, darken, lighten, color dodge e burn, hard e soft light,
difference, exclusion) e os não separáveis (hue, saturation, color,
luminosity). `SXSolidPaint(r, g, b)` faz o caso comum.

O contexto só pergunta a uma fonte por meio de `SXFont` (`SXGraphics.h`):
o glifo de um caractere, o contorno e o avanço de um glifo em ems, e as
suas `SXFontMetrics` (ascendente, descendente, entrelinha, alturas de x
e de maiúscula, sublinhado, tachado, sub e sobrescrito, em ems). Quem
faz uma fonte preenche as suas operações: as fontes instaladas vêm da
plataforma do motor web, já como `SXFont`.

Um `W_DocFont` (`docfont.c`, `src/docfontP.h`) é um arquivo de fonte
como uma dessas fontes (`W_DocFontHandle`): uma que o documento embute,
`W_DocOpenFont(data, size, faceIndex)`: TrueType, OpenType, CFF puro ou
Type 1 (PFA ou PFB, `type1.c`), ou uma instalada no lugar dela,
`W_DocOpenFontFile`. `W_DocFontGlyph`
dá o contorno de um glifo em ems, y para cima, a caneta na origem, e o
seu avanço; `glyphToPage` devolve o tamanho e a inversão para y para
baixo. Os códigos viram glifos pelo arquivo da fonte (`W_DocFontFile`,
`WFontFile.h`): `W_FontFileCmapGlyph` para qualquer subtabela (plataforma,
codificação), `W_FontFileGlyphByName`, `W_FontFileBuiltinEncoding` e
`W_FontFileGlyphForCID`. Texto traçado ou usado como recorte passa por
`strokePath` e `pushClip` com o contorno do glifo.

O dispositivo raster (`docraster.c`) compõe como manda a ISO 32000-2,
11.3.6, em floats. Imagens em pé são escaladas com média de área; as
outras são amostradas bilinearmente. Recortes são máscaras e grupos são
camadas do tamanho do alvo. `W_FinishRasterDevice` fecha o que a página
deixou aberto e diz se faltou memória (`WMRenderDocumentPage` devolve
então `WMDocumentErrorNoMemory`). Os dispositivos de texto, de caixas,
de PDF e de PostScript implementam a mesma tabela.

### Um formato novo, passo a passo

1. Crie `src/doc<formato>.c`. Escreva o estado (`typedef struct { … }
   MeuDoc;`) e as funções do handler. Use `doccomic.c` como modelo.
2. Constantes da especificação ganham nome e citação:
   `#define PDF_HEADER "%PDF-" /* ISO 32000-2, 7.5.2 */`. Nada de números
   soltos.
3. Defina o handler:

   ```c
   static const char *const extensions[] = { "pdf", NULL };

   const WMDocumentFormat W_PDFFormat = {
   	"PDF", N_("PDF document"), "application/pdf", extensions,
   	WMDocumentCanRead | WMDocumentCanWrite | …, campos,
   	pdfProbe, pdfOpen, pdfCreate, pdfClose,
   	pdfPageCount, pdfPageSize, pdfRenderPage, NULL,
   	…, pdfWrite
   };
   ```

4. Declare-o em `src/documentP.h` (`extern const WMDocumentFormat W_PDFFormat;`)
   e acrescente-o à tabela `formats[]` de `src/document.c`.
5. Acrescente o `.o` a `DOCUMENT_OBJS` no `Makefile`.
6. Escreva os testes em `tests/test_document.c` (ou num `tests/test_<formato>.c`):
   abrir arquivos gerados por outros programas, editar, salvar, reabrir e
   converter de e para outro formato.
7. Rode `make check` e a variante com sanitizers. Atualize a tabela da
   seção 13.1.

### Um formato de arquivo compactado novo (RAR)

Crie `src/archive<formato>.c` com um `W_ArchiveBackend` (`detect`, `list`,
`read`, `add`, `finish`, `freeState`, e `closeArchive` quando guarda
estado por arquivo aberto, como o 7z guarda suas pastas). Acrescente o valor a
`WMArchiveFormat`, o backend à tabela `backends[]` de `src/archive.c` e o
`.o` a `RASTER_OBJS`. `list` chama `W_ArchiveAppend` para cada entrada.
`read` confere os limites com `W_ArchiveHasRange` antes de tocar nos bytes.

## 13.8 Convenções do motor

- **Sem números mágicos.** Valores de especificação têm nome e citação.
  Parâmetros de ajuste ficam numa tabela com campos nomeados e o porquê num
  comentário (veja `searchOfLevel` em `flate.c`).
- **Sem casos especiais por nome.** Nenhum `if (strcmp(format, "CBZ"))` fora
  do handler do CBZ. O que varia entre formatos é um campo do handler.
- **Conteúdo antes do nome.** Formatos e imagens são reconhecidos pelos
  bytes.
- **Tudo conferido.** Todo tamanho e deslocamento lido de um arquivo é
  conferido contra o buffer antes do uso. A descompressão tem limite de
  saída.
- **Gravação atômica** (`WMCreateArchiveWriter` e os escritores dos
  formatos): arquivo temporário ao lado do destino, `fsync`, `rename`. As
  permissões do arquivo substituído são mantidas.
- **Preservar o que não se entende.** Ao regravar um arquivo do mesmo
  formato, elementos e entradas desconhecidos ficam como estavam.
- **O motor web só pergunta à sua plataforma.** A cascata e o layout
  recebem uma `SXPlatform` (`libsextant/include/Sextant/SXPlatform.h`) nas suas opções e
  nada solto: os bytes de folhas de estilo e imagens (`load`, só URLs
  absolutas; as `data:` o motor lê sozinho), as fontes instaladas como
  `SXFont`, os tamanhos naturais das imagens, as cores de sistema (a
  plataforma da libwings: as da sua paleta, `WidgetColors` ou as do
  WINGs, com ou sem tela). Os
  testes dão a sua própria plataforma (uma fonte para toda família,
  folhas e imagens da memória).
- **O motor web tem a sua própria base.** O núcleo (codificações, URLs,
  HTML, XML, DOM, CSS, layout) aloca com `SX_Alloc`, `SX_Realloc`,
  `SX_Free`, `SX_Strdup`, `SX_Strndup`, decodifica UTF-8 com
  `SX_Utf8Decode` e indexa por strings com `SX_StringTable`
  (`libsextant/base/webbaseP.h`), nunca com a WUtil, para poder sair da libwings. A
  memória é a da biblioteca C dos dois lados: o que ele entrega se libera
  com `free()` (ou `wfree`), e os bytes que o `load` de uma plataforma
  devolve são de `malloc`. O motor mora na sua própria árvore,
  `libsextant/` (Makefile próprio, `libsextant.a` e `libsextant.so`, os
  seus testes e dados, os geradores das suas tabelas), e compila só com
  a biblioteca C: o `make check-layers` dele falha se algum arquivo seu
  incluir um cabeçalho da libwings ou não compilar sem caminho de
  inclusão além dos seus. O `make check-layers` da libwings falha se a
  `libwings.so` incluir o motor: só os arquivos que ligam os dois (a
  plataforma, o dispositivo raster, os documentos) o fazem.
- **De fora, o motor web só pela API pública.** `libsextant/include/Sextant/`:
  `Sextant.h` (versão; inclui os outros), `SXDOM.h` (HTML e XML lidos em
  árvore, a árvore percorrida e construída, seletores, gravada de volta em XML com `SXSerializeXML`), `SXUnicode.h` (UTF-8 lido e escrito), `SXStyle.h` (a
  cascata, o meio, o estilo computado de uma propriedade como texto),
  `SXLayout.h` (layout, caixas, linhas, marcadores, cores usadas,
  paginação, pintura), `SXGraphics.h` (o contexto gráfico),
  `SXPlatform.h` (a plataforma). Os tipos são opacos (`SXNode`,
  `SXCascade`, `SXStyle`, `SXLayout`); as funções, finas, ficam em
  `libsextant/api/`. Um cabeçalho público só inclui outros públicos e a
  libc; a libwings compila só com `-I../libsextant/include` e o `make
  check-layers` dela recusa um cabeçalho privado do motor; o
  `tests/test_api.c` do Sextant usa só a API, sobre a plataforma de teste
  (`tests/testplatform.h`: classes bidi e uma fonte sintética de
  métricas fixas para toda família). O `make check-version` confere que a
  versão de `Sextant.h` é a do Makefile.
- **O motor de documentos se apoia na biblioteca C e no Sextant.** Os
  arquivos dele (`document.c`, `doccomic.c`, `doctext.c`, `doclinks.c`,
  os arquivos compactados e o LZMA, ainda na libwdoc até irem para
  `libquill/`) alocam com `QL_Alloc`, `QL_Free`, `QL_Strdup`,
  `QL_Strdupf`... de `src/quillbaseP.h`, nunca com a WUtil; UTF-8 por
  `SXUtf8Decode` e `SXUtf8Encode`, o ComicInfo.xml lido com
  `SXParseXML` e gravado com `SXSerializeXML` (indentado pelo formato
  de quadrinhos, um elemento por linha). Os textos para pessoas
  (estados, rótulos dos campos, descrições dos formatos, nomes de
  desfazer) são em inglês, marcados `N_()` para o catálogo: quem os
  mostra traduz (`_()`). O `make check-layers` da libwings falha se um
  desses arquivos incluir a WUtil, o WINGs, o WXML, o WCompress ou um
  cabeçalho privado da libwings. A compressão vem da plataforma dada ao
  documento ou ao arquivo compactado (`SXPlatform`: `inflate`,
  `inflatePrefix`, `deflate`, `crc32`), e também as figuras dos
  livros: o formato (`imageFormat`, "PNG", "JPEG"...) e o tamanho
  (`imageSize`) lidos dos bytes, uma página girada decodificada, girada
  e codificada de novo (`turnImage`; na da libwings: um JPEG continua
  JPEG, qualquer outra vira PNG). Sem elas nenhum arquivo compactado
  abre como livro, nenhuma figura vira página e nenhuma página gira
  (`WMDocumentErrorUnsupported`). O `WMInsertDocumentRImage` é da
  libwings (`src/docpictures.c`): a `RImage` codificada em PNG e
  inserida como qualquer arquivo de imagem. Falta: o desenho das páginas
  pela plataforma (as páginas de outro formato gravadas num livro são
  desenhadas pelo dispositivo raster da libwings e codificadas pela
  wraster, como o `WMRenderDocumentPage`).
- **Testes** com arquivos gerados por outros programas (zip, tar, bsdtar,
  7-Zip e Python durante o desenvolvimento), amostras deles nos testes,
  sanitizers limpos, e arquivos danificados: o leitor de 7z passou por
  milhares de arquivos com bytes trocados ao acaso, sob os sanitizers.
