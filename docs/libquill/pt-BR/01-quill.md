# Quill, o motor de documentos

O Quill lê, edita e cria documentos e livros com uma só interface,
`<Quill/Quill.h>`. Por baixo dela há os arquivos compactados
(`<Quill/QLArchive.h>`), que também podem ser usados sozinhos. Tudo é
código do próprio projeto, em C99, sem nada linkado além da biblioteca
C e do Sextant, o motor web (`libsextant`), por cujo contexto gráfico as
páginas são desenhadas e por cujo leitor e gravador de XML passam os
metadados. O que depende do sistema (compressão, CRC-32, as figuras dos
livros) o Quill pede a uma **plataforma**, o `SXPlatform` do Sextant,
dada a cada documento e arquivo compactado.

O Quill é uma biblioteca à parte, a `libquill` (`libquill.a`,
`libquill.so`, `pkg-config libquill`), na árvore `libquill/`, e não
conhece toolkit nenhum, nem a libwings o conhece. Um programa da
libwings linka o Quill ao lado da libwings (`-lwings -lquill -lsextant`)
e lhe dá uma plataforma feita da API da libwings: o guia da libwings,
[capítulo 13](../../libwings/pt-BR/13-motores.md).

O plano, com cada formato e a fase que o traz, está em
[`docs/06-documents.md`](../../06-documents.md) (em inglês).

| Formato | Ler | Editar | Criar | Desde |
|---|---|---|---|---|
| CBZ (quadrinhos em ZIP) | ✓ | ✓ | ✓ | fase 1 |
| CBT (quadrinhos em tar) | ✓ | ✓ | ✓ | fase 1 |
| CB7 (quadrinhos em 7z) | ✓ | ✓ | ✓ | fase 1 |
| CBR, HTML5, EPUB, FB2, MOBI, Markdown, ODT, PDF, XPS, PS, DVI, DjVu, fax, CHM, Plucker | — | — | — | ver o plano, seção 3 |

Um programa escrito com `Quill.h` passa a ler cada formato novo sem
mudança: `QLDocumentFormatCount` e `QLDocumentFormatAt` listam o que a
biblioteca sabe fazer no momento.

## 1 Primeiros passos

```c
#include <Quill/Quill.h>

QLDocumentStatus status;
QLDocument *doc = QLOpenDocument("livro.cbz", platform, &status);

if (doc == NULL) {
	fprintf(stderr, "%s\n", QLDocumentStatusString(status));
	return 1;
}
printf("%s, %d páginas\n", QLDocumentFormatName(QLGetDocumentFormat(doc)), QLDocumentPageCount(doc));

/* a primeira página desenhada por um dispositivo: pixels, texto, links, uma gravação... */
QLDrawDocumentPage(doc, 0, device);

QLSetDocumentMetadata(doc, QLDocumentTitle, "Um título");
QLSaveDocument(doc, "livro.cbz", NULL);            /* no próprio formato */
QLCloseDocument(doc);
```

`platform` é o `SXPlatform` do programa. Uma página vira pixels RGBA com
`QLRenderDocumentPage(doc, pagina, pixelsPorPonto, &largura, &altura,
&status)` ou `QLRenderDocumentPageToFit`, pelo dispositivo raster do
Sextant; a miniatura de um arquivo com o `QLDocumentThumbnail` de
`Quill/QLThumbnail.h`. Compile com
`cc -std=c99 programa.c $(pkg-config --cflags --libs libquill)`.

O exemplo completo é `libwings/examples/docview/` (`make examples`): um
visualizador e editor de qualquer formato registrado, com rolagem contínua,
zoom, propriedades, inserção, remoção e reordenação de páginas, Salvar como
em qualquer formato gravável, e modos sem tela (`-info`, `-convert`,
`-snapshot`).

## 2 Conceitos

**Documento.** Um `QLDocument` é um arquivo aberto (`QLOpenDocument`) ou um
documento novo (`QLCreateDocument`). Ele sabe seu formato, seu caminho
(`QLGetDocumentPath`, NULL se nunca foi salvo) e se foi alterado
(`QLIsDocumentModified`).

**Plataforma.** Um documento e um arquivo compactado recebem, ao abrir ou
criar, o `SXPlatform` a que vão pedir o que depende do sistema: CRC-32,
inflate e deflate. Um programa da libwings passa uma feita do `WCompress.h`;
um teste passa a sua (`libquill/tests/testplatform.h`). NULL (ou uma plataforma sem uma operação) dá
o que não precisa de nenhuma: o tar abre e é gravado; ZIP e 7z dão
`QLArchiveErrorUnsupported`, assim como uma entrada deflate sem
inflate; um ZIP gravado sem deflate guarda as entradas sem comprimir. Os
níveis de compressão são o `SXCompressLevel` da plataforma
(`SXCompressFastest`, `SXCompressDefault`, `SXCompressSmallest`), em
`QLDocumentSaveOptions` e `QLSetArchiveWriterLevel`.

**Formato.** Um `QLDocumentFormat` descreve um formato: nome (`"CBZ"`),
descrição (em inglês), tipo MIME, extensões e **capacidades**. É da
biblioteca: nunca é liberado.

| Capacidade | Significa |
|---|---|
| `QLDocumentCanRead` | abre arquivos do formato |
| `QLDocumentCanWrite` | grava: documentos novos e conversões |
| `QLDocumentCanEditPages` | insere, remove e move páginas |
| `QLDocumentCanEditMetadata` | muda os metadados |
| `QLDocumentReflowable` | o texto segue a largura dada (livros, páginas web) |

Uma operação que o formato não tem devolve `QLDocumentErrorNotAllowed`.
Consulte as capacidades para habilitar a interface, como o docview faz.

**Detecção pelo conteúdo.** `QLOpenDocument` descobre o formato pelos
bytes, não pelo nome. Um `.cbz` que na verdade é tar abre como CBT. A
extensão só desempata entre formatos igualmente prováveis.

**Geometria.** Páginas medem em **pontos** (1/72 polegada), com origem no
canto superior esquerdo e y para baixo. Uma página que é uma imagem sem
resolução própria mede um pixel CSS (1/96 polegada) por pixel. As constantes
são `QLDocumentPointsPerInch` e `QLDocumentCSSPixelsPerInch`. Para mostrar a
100% numa tela, desenhe a `96.0 / 72.0` pixels do dispositivo por ponto,
vezes o zoom, vezes a escala da tela.

**Páginas** são numeradas de 0. Um número fora do intervalo devolve
`QLDocumentErrorInvalid`.

**Status.** Toda operação que pode falhar devolve, ou põe em `*status`, um
`QLDocumentStatus`. O ponteiro `status` pode ser NULL.
`QLDocumentStatusString` dá a mensagem em inglês; o programa mostra a
tradução dela, como de todo texto do motor (eles vêm marcados `N_()`; o
`make pot` da libwings os lê para o catálogo dela).

| Status | Quando |
|---|---|
| `QLDocumentOK` | deu certo |
| `QLDocumentErrorOpen` | o arquivo não abre ou não pode ser lido |
| `QLDocumentErrorFormat` | nenhum formato da biblioteca o reconhece |
| `QLDocumentErrorCorrupt` | é do formato, mas está danificado |
| `QLDocumentErrorUnsupported` | usa algo que a biblioteca ainda não lê (uma página WebP, por exemplo) |
| `QLDocumentErrorNotAllowed` | o formato não faz isso |
| `QLDocumentErrorInvalid` | argumento fora do intervalo |
| `QLDocumentErrorNoMemory` | falta memória |
| `QLDocumentErrorWrite` | não foi possível gravar |

**Propriedade da memória.** Strings de metadados e descrições pertencem ao documento ou à biblioteca e
valem até a próxima mudança. Buffers de `QLArchive.h` são do chamador (`free`).

## 3 Referência: `Quill.h`

### Formatos

| Declaração | Faz |
|---|---|
| `int QLDocumentFormatCount(void)` | quantos formatos a biblioteca conhece |
| `const QLDocumentFormat *QLDocumentFormatAt(int index)` | o formato de índice `index`, NULL fora do intervalo |
| `const QLDocumentFormat *QLFindDocumentFormat(const char *name)` | pelo nome, sem diferenciar maiúsculas |
| `const QLDocumentFormat *QLDocumentFormatForFileName(const char *fileName)` | pela extensão do nome |
| `const QLDocumentFormat *QLDocumentFormatForMimeType(const char *mimeType)` | pelo tipo MIME |
| `const char *QLDocumentFormatName(const QLDocumentFormat *)` | `"CBZ"` |
| `const char *QLDocumentFormatDescription(const QLDocumentFormat *)` | `"Comic book (ZIP)"`, em inglês (mostre `_()` dela) |
| `const char *QLDocumentFormatMimeType(const QLDocumentFormat *)` | `"application/vnd.comicbook+zip"` |
| `const char *const *QLDocumentFormatExtensions(const QLDocumentFormat *)` | sem ponto, terminada em NULL; a primeira é a dos arquivos novos |
| `unsigned QLDocumentFormatCapabilities(const QLDocumentFormat *)` | `QLDocumentCan…` combinadas com OU |
| `int QLDocumentFormatHasField(const QLDocumentFormat *, QLDocumentField)` | o formato guarda esse metadado |

### Documentos

| Declaração | Faz |
|---|---|
| `QLDocument *QLOpenDocument(const char *path, const SXPlatform *, QLDocumentStatus *status)` | abre, com o formato detectado pelo conteúdo |
| `QLDocument *QLCreateDocument(const QLDocumentFormat *, const SXPlatform *, QLDocumentStatus *)` | documento novo e vazio de um formato gravável |
| `void QLCloseDocument(QLDocument *)` | fecha e libera, salvo ou não |
| `const QLDocumentFormat *QLGetDocumentFormat(QLDocument *)` | o formato |
| `const char *QLGetDocumentPath(QLDocument *)` | o arquivo; NULL se nunca foi salvo |
| `int QLIsDocumentModified(QLDocument *)` | mudou desde que foi aberto ou salvo |

### Páginas

| Declaração | Faz |
|---|---|
| `int QLDocumentPageCount(QLDocument *)` | número de páginas |
| `QLDocumentStatus QLGetDocumentPageSize(QLDocument *, int page, QLDocumentSize *)` | tamanho em pontos |
| `QLDocumentStatus QLDrawDocumentPage(QLDocument *, int page, SXDevice *device)` | a página desenhada por um dispositivo do contexto gráfico do Sextant (`SXGraphics.h`), em pontos, y para baixo; o dispositivo decide o que sai dela |

O dispositivo é do programa: pixels (o dispositivo raster do Sextant,
`SXRaster.h`, por trás do `QLRenderDocumentPage`), o texto e os links da página (os
dispositivos de texto e de links do Sextant, `SXText.h`, que o
`QLGetDocumentPageText` e o `QLGetDocumentPageLinks` usam), uma lista do
que foi desenhado num teste.

### Texto e links

O texto de uma página vem em ordem de leitura, com a caixa de cada
caractere (um `SXBox`, pontos, y para baixo), para busca,
seleção e cópia. Os caracteres são contados em code points. Glifos numa
mesma linha de base formam uma linha, com um espaço posto onde a
distância entre eles é a de um; linhas próximas formam um bloco. Cada
linha termina com `"\n"`, cada bloco menos o último com mais um. As
distâncias são em ems dos glifos, então valem em qualquer tamanho e para
texto girado. Uma página de figuras não tem texto.

| Declaração | Faz |
|---|---|
| `SXText *QLGetDocumentPageText(QLDocument *, int page, QLDocumentStatus *)` | o texto da página; `SXFreeText` |
| `const char *SXTextString(SXText *)` | em UTF-8 |
| `int SXTextLength(SXText *)` | os seus caracteres |
| `SXBox SXTextCharBox(SXText *, int index)` | a caixa de um caractere (um espaço posto cobre a sua distância) |
| `size_t SXTextCharOffset(SXText *, int index)` | onde ele começa na string, em bytes |
| `int SXFindText(SXText *, const char *needle, int from, unsigned options, int *length)` | a próxima ocorrência (`SXFindIgnoreCase`, `…Backwards`, `…WholeWords`); espaço casa com fim de linha |
| `int SXTextCharAt(SXText *, double x, double y)` | o caractere num ponto, ou o mais próximo |
| `void SXTextSelect(SXText *, x0, y0, x1, y1, int *first, int *count)` | o que um arrasto seleciona |
| `int SXTextRangeBoxes(SXText *, int first, int count, SXBox *boxes, int max)` | um retângulo por linha, para realçar |
| `char *SXCopyText(SXText *, int first, int count)` | os caracteres como string nova |
| `SXLinks *QLGetDocumentPageLinks(QLDocument *, int page, QLDocumentStatus *)` | os links da página; `SXFreeLinks` |
| `const SXLink *SXLinkAtPoint(SXLinks *, double x, double y)` | o link sob um ponto: a sua caixa (`x0`, `y0`, `x1`, `y1`) e uma `uri`, ou com `uri` NULL uma `page` do documento e o ponto dela |

```c
SXText *text = QLGetDocumentPageText(doc, 0, NULL);
int length, at = SXFindText(text, "capítulo", 0, SXFindIgnoreCase, &length);

if (at >= 0) {
	SXBox boxes[8];
	int n = SXTextRangeBoxes(text, at, length, boxes, 8);
	/* desenhar as n caixas sobre a página */
}
SXFreeText(text);
```

### Índice

O sumário do documento, quando o formato guarda um (num quadrinho, as
páginas a que o ComicInfo dá um `Bookmark`):

```c
QLDocumentOutlineItem item;

for (int i = 0; QLGetDocumentOutlineItem(doc, i, &item); i++)
	printf("%*s%s: página %d\n", 2 * item.level, "", item.title, item.page + 1);
```

`QLDocumentOutlineCount` dá quantas entradas há; o `x` e o `y` de uma
entrada são o ponto da sua página em pontos, negativos para o topo.

### Mostrar um documento

O widget do docview (`libwings/examples/docview/documentview.c`, feito
com a API pública de widgets da libwings) mostra um documento numa janela: as páginas roladas como uma só, zoom,
seleção, busca, links, o arquivo aberto de novo quando muda no disco.
Veja o guia da libwings, [capítulo 13](../../libwings/pt-BR/13-motores.md).

### Edição

| Declaração | Faz |
|---|---|
| `QLDocumentStatus QLInsertDocumentImage(QLDocument *, int at, const void *data, size_t size)` | página feita dos bytes de uma imagem, mantidos como estão |
| `QLDocumentStatus QLInsertDocumentImageFile(QLDocument *, int at, const char *path)` | o mesmo, a partir de um arquivo |
| `QLDocumentStatus QLRemoveDocumentPage(QLDocument *, int page)` | remove |
| `QLDocumentStatus QLMoveDocumentPage(QLDocument *, int from, int to)` | a página `from` passa a ser a `to` |
| `QLDocumentStatus QLRotateDocument(QLDocument *, int quarterTurns)` | todas as páginas giradas no sentido horário (negativo: anti-horário), uma só edição: as páginas continuam lidas uma após a outra |
| `QLDocumentStatus QLRotateDocumentPage(QLDocument *, int page, int quarterTurns)` | uma página girada |
| `QLUndoDocument`, `QLRedoDocument`, `QLCanUndoDocument`, `QLCanRedoDocument` | cada edição desfeita e refeita, a última primeiro |
| `const char *QLDocumentUndoName(QLDocument *)`, `QLDocumentRedoName` | o que fariam, em inglês ("Remove Page"; mostre `_()` dele), para um menu |
| `const char *QLGetDocumentMetadata(QLDocument *, QLDocumentField)` | o valor, ou NULL |
| `QLDocumentStatus QLSetDocumentMetadata(QLDocument *, QLDocumentField, const char *value)` | define; NULL ou `""` remove |

`at` vai de 0 a `QLDocumentPageCount`: este último insere no fim.

Cada edição (páginas inseridas, removidas, movidas, giradas; metadados)
é guardada, até as últimas 100: uma página removida é guardada inteira,
com seus metadados, para voltar como era. Uma edição feita depois de um
desfazer descarta o que podia ser refeito. `QLIsDocumentModified` diz se
o documento difere do que foi salvo ou aberto por último, então desfazer
até esse ponto o deixa não modificado. Uma página girada é salva girada:
um JPEG codificado de novo como JPEG, qualquer outra imagem como PNG.

Os campos de metadados (`QLDocumentField`) são `QLDocumentTitle`,
`QLDocumentAuthor`, `QLDocumentSubject`, `QLDocumentKeywords` (separadas
por vírgula), `QLDocumentPublisher`, `QLDocumentLanguage` (BCP 47:
`"pt-BR"`), `QLDocumentDate` (ISO 8601: `"2026"`, `"2026-12"`,
`"2026-12-07"`) e `QLDocumentCreator`. `QLDocumentFieldLabel` dá o rótulo
em inglês para formulários (mostre `_()` dele).

### Gravação e conversão

| Declaração | Faz |
|---|---|
| `void QLDefaultDocumentSaveOptions(QLDocumentSaveOptions *)` | compressão padrão, 300 dpi para páginas viradas imagem |
| `QLDocumentStatus QLSaveDocument(QLDocument *, const char *path, const QLDocumentFormat *)` | grava em `path` no formato dado (NULL: o próprio) |
| `QLDocumentStatus QLSaveDocumentWithOptions(…, const QLDocumentSaveOptions *)` | o mesmo, com opções |

Qualquer formato legível pode ser gravado em qualquer formato gravável. O
que o destino não comporta é convertido (para quadrinhos, as páginas viram
imagens na resolução de `rasterPixelsPerInch`, desenhadas pelo
dispositivo raster do Sextant e codificadas pelo `encodeImage` da
plataforma) ou deixado de fora. A
gravação é atômica: o arquivo antigo só é substituído quando o novo está
completo, então salvar por cima do arquivo aberto é seguro.

Gravado no próprio formato, o documento passa a pertencer a `path` e deixa
de estar alterado. Gravado em outro formato, ele continua o mesmo, com as
alterações pendentes: é um "Exportar". O docview reabre o arquivo novo
quando o formato muda.

```c
/* CBZ para CBT */
QLDocument *doc = QLOpenDocument("livro.cbz", platform, NULL);
QLSaveDocument(doc, "livro.cbt", QLDocumentFormatForFileName("livro.cbt"));
QLCloseDocument(doc);
```

### Um livro novo

```c
QLDocument *doc = QLCreateDocument(QLFindDocumentFormat("CBZ"), platform, NULL);

QLInsertDocumentImageFile(doc, 0, "capa.jpg");     /* o JPEG entra sem ser recomprimido */
QLInsertDocumentImageFile(doc, 1, "pagina1.png");
QLSetDocumentMetadata(doc, QLDocumentTitle, "Meu Gibi");
QLSetDocumentMetadata(doc, QLDocumentDate, "2026-12-07");
QLSaveDocument(doc, "gibi.cbz", NULL);
QLCloseDocument(doc);
```

## 4 Quadrinhos: CBZ, CBT e CB7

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
- As figuras são da plataforma: o formato (`imageFormat`) e o tamanho
  (`imageSize`) lidos dos bytes, uma página girada pelo `turnImage`.
  Sem essas operações nenhum arquivo compactado abre como livro.

## 5 Arquivos compactados: `QLArchive.h`

Leitura e escrita de **ZIP** (stored e deflate, ZIP64, nomes UTF-8 e CP437,
horário estendido, arquivos com dados antes deles) e **tar** (ustar, pax,
nomes longos GNU, tamanhos base-256) e **7z** (abaixo). O RAR vem a seguir
(fase 1 do plano).

```c
QLArchiveStatus status;
QLArchive *a = QLOpenArchive("pacote.zip", platform, &status);   /* mapeado com mmap */

for (int i = 0; a && i < QLArchiveEntryCount(a); i++) {
	const QLArchiveEntry *e = QLGetArchiveEntry(a, i);
	size_t size;
	unsigned char *bytes;

	if (e->kind != QLArchiveEntryFile)
		continue;
	bytes = QLReadArchiveEntry(a, i, &size, &status);   /* conferido pelo CRC-32 */
	...
	free(bytes);
}
QLCloseArchive(a);
```

| Declaração | Faz |
|---|---|
| `QLArchive *QLOpenArchive(const char *path, const SXPlatform *, QLArchiveStatus *)` | abre e lista |
| `QLArchive *QLOpenArchiveData(const void *data, size_t size, const SXPlatform *, QLArchiveStatus *)` | o mesmo, da memória (os dados continuam do chamador) |
| `int QLDetectArchiveData(const void *, size_t, QLArchiveFormat *)` | é um arquivo compactado, e de qual formato |
| `int QLArchiveEntryCount(QLArchive *)`, `const QLArchiveEntry *QLGetArchiveEntry(QLArchive *, int)` | as entradas: nome, tipo, tamanhos, data, permissões, se é cifrada |
| `int QLFindArchiveEntry(QLArchive *, const char *name)` | o índice de um nome exato, ou -1 |
| `unsigned char *QLReadArchiveEntry(QLArchive *, int, size_t *, QLArchiveStatus *)` | os bytes, descomprimidos e conferidos |
| `unsigned char *QLReadArchiveEntryPrefix(QLArchive *, int, size_t count, …)` | só os primeiros `count` bytes, para descobrir o tipo |
| `QLArchiveWriter *QLCreateArchiveWriter(const char *path, QLArchiveFormat, const SXPlatform *, QLArchiveStatus *)` | um arquivo novo, gravado ao lado do destino |
| `QLArchiveStatus QLAddArchiveFile(w, name, data, size, method, modified)` | uma entrada; `QLArchiveStore` ou `QLArchiveCompress` |
| `QLArchiveStatus QLAddArchiveDirectory(w, name, modified)` | uma pasta |
| `void QLSetArchiveWriterLevel(w, SXCompressLevel)` | quanto comprimir |
| `QLArchiveStatus QLFinishArchiveWriter(w)` | conclui e põe no lugar do destino |
| `void QLCancelArchiveWriter(w)` | desiste: o destino fica intacto |

**7z.** Leitura: os codificadores cópia, LZMA, LZMA2 e deflate, os filtros
delta e BCJ x86 em qualquer cadeia deles, pastas sólidas (vários arquivos
comprimidos como um só stream), cabeçalhos comprimidos, arquivos e pastas
vazios, nomes UTF-16, datas e permissões POSIX. A última pasta
decodificada fica guardada, então ler todos os arquivos de uma pasta
sólida a decodifica uma vez. Entradas de pasta cifrada (AES) aparecem com
`encrypted`. BCJ2 e PPMd dão `QLArchiveErrorUnsupported` nas entradas que
os usam; as outras entradas do arquivo continuam legíveis. Escrita: uma
pasta por arquivo, LZMA quando isso o diminui (`QLArchiveCompress`), cópia
nos outros casos, cada um com seu CRC; o 7-Zip, o `bsdtar` e os leitores
do formato abrem o resultado.

**Segurança.** Os nomes vêm do arquivo e podem conter `..` ou começar com
`/`. Quem extrai para o disco deve validá-los. O tamanho declarado de cada
entrada limita a descompressão: uma entrada não pode render mais do que
declara, então uma bomba de compressão falha em vez de encher a memória.

`QLArchiveCompress` só usa deflate quando o resultado fica menor. EPUB e ODT
exigem a entrada `mimetype` sem compressão: use `QLArchiveStore`.

## 6 Compressão e LZMA

Deflate e CRC-32 são da plataforma (`SXPlatform.h`: `inflate`,
`inflatePrefix`, `deflate`, `crc32`; a da libwings dá os do
`WCompress.h` dela). ZIP e 7z precisam do CRC-32 (sem ele:
`QLArchiveErrorUnsupported`); uma entrada deflate precisa do `inflate`;
um ZIP gravado sem `deflate` guarda as entradas sem comprimir; o tar não
precisa de nada. Os níveis são `SXCompressFastest`, `SXCompressDefault`
e `SXCompressSmallest`.

O LZMA é do próprio Quill (`src/archive/lzma.c`):

| Declaração | Faz |
|---|---|
| `unsigned char *QLLzmaDecode(properties, data, size, outSize)` | um fluxo LZMA decodificado em exatamente `outSize` bytes (o 7z guarda o tamanho ao lado) |
| `unsigned char *QLLzma2Decode(dictionaryProperty, data, size, outSize)` | um fluxo LZMA2 (pedaços LZMA e armazenados) |
| `unsigned char *QLLzmaEncode(data, size, SXCompressLevel, properties, size_t *outSize)` | LZMA sem marcador de fim; `properties` recebe os `QLLzmaPropertiesSize` bytes de que o decodificador precisa |

Os decodificadores de LZMA conferem cada distância contra os bytes já
escritos e nunca escrevem além de `outSize`: um fluxo danificado ou
hostil dá NULL.

## 7 Por dentro: a arquitetura

```
Quill.h (público)              src/document.c: confere argumentos e capacidades, detecta o formato
        │                                   │
        ▼                                   ▼
struct QLDocumentFormat  ←── um handler por formato (src/formats/comic.c: CBZ, CBT, CB7; outros pelo plano)
        │ desenha por                        │ lê e grava por
        ▼                                    ▼
SXDevice (o do programa)        QLArchive.h (src/archive/: archive.c, zip.c, tar.c, 7z.c)
                                             │
                                             ▼
                                SXPlatform (deflate, CRC-32, figuras) · lzma.c
```

A árvore: `include/Quill/` (os cabeçalhos públicos), `base/` (alocação
e strings do próprio Quill, `quillbaseP.h`), `src/` (o modelo),
`src/formats/` (os handlers), `src/archive/` (os arquivos compactados e
o LZMA), `tests/` (sobre uma plataforma de teste própria, sem a
libwings).

`document.c` confere tudo antes de chamar um handler: o documento, o
número da página, o campo e a capacidade do formato. Um handler só recebe
pedidos válidos e não precisa repetir essas verificações.

### O handler (`libquill/src/documentP.h`)

Um formato é uma `struct QLDocumentFormat`: a descrição pública mais a
tabela de operações.

| Campo | Contrato |
|---|---|
| `name`, `description`, `mimeType`, `extensions` | a descrição; `description` marcada com `N_()` |
| `capabilities`, `fields` | o que faz; `QL_DOC_FIELD_BIT(campo)` de cada metadado guardado |
| `probe(QL_DocProbe *)` | quão certo está de que o arquivo é seu: `QL_DocNoMatch`, `QL_DocMatchName`, `QL_DocMatchContainer`, `QL_DocMatchSignature` |
| `open(QL_DocProbe *, void **state)` | o estado do documento a partir do arquivo |
| `create(const SXPlatform *, void **state)` | um documento novo (se `QLDocumentCanWrite`) |
| `close(void *state)` | libera tudo |
| `pageCount`, `pageSize`, `renderPage` | as páginas; `renderPage` desenha pelo `SXDevice` recebido |
| `pageImage` | opcional: os bytes da imagem que a página é, para quem grava sem recodificar |
| `insertImage`, `removePage`, `movePage` | edição (se `QLDocumentCanEditPages`) |
| `metadata`, `setMetadata` | metadados; `value` NULL remove |
| `write(QLDocument *source, path, options)` | grava qualquer documento neste formato, lendo a origem pela API pública |

O `QL_DocProbe` traz o caminho, os primeiros `QL_DOC_PROBE_HEAD` bytes e o
arquivo já aberto como arquivo compactado (`QL_DocProbeArchive`, aberto uma
vez para todos os probes). Um `open` que fica com o arquivo compactado o
toma para si com `QL_DocProbeTakeArchive`.

### O dispositivo (`SXDevice`)

Um handler não sabe onde desenha. Ele chama as operações do
dispositivo, as do modelo de imagem do PDF, por `SXFillPath`,
`SXDrawImage`, `SXFillGlyph`, `SXAddLink` e as outras do `SXGraphics.h`
do Sextant, em pontos da página, y para baixo. As operações, as
pinturas e as fontes estão no guia do Sextant,
[seção 5](../../libsextant/pt-BR/01-sextant.md#5-o-contexto-gráfico).
Uma figura que a plataforma precisa desenhar (uma página de outro
formato gravada num livro) é desenhada pelo dispositivo raster do
Sextant e codificada pelo `platform->encodeImage`.

### Um formato novo, passo a passo

1. Crie `src/formats/<formato>.c`. Escreva o estado (`typedef struct { … }
   MeuDoc;`) e as funções do handler. Use `comic.c` como modelo.
2. Constantes da especificação ganham nome e citação:
   `#define PDF_HEADER "%PDF-" /* ISO 32000-2, 7.5.2 */`. Nada de números
   soltos.
3. Defina o handler:

   ```c
   static const char *const extensions[] = { "pdf", NULL };

   const QLDocumentFormat QL_PDFFormat = {
   	"PDF", N_("PDF document"), "application/pdf", extensions,
   	QLDocumentCanRead | QLDocumentCanWrite | …, campos,
   	pdfProbe, pdfOpen, pdfCreate, pdfClose,
   	pdfPageCount, pdfPageSize, pdfRenderPage, NULL,
   	…, pdfWrite
   };
   ```

4. Declare-o em `src/documentP.h` (`extern const QLDocumentFormat QL_PDFFormat;`)
   e acrescente-o à tabela `formats[]` de `src/document.c`.
5. Acrescente o `.o` a `DOCUMENT_OBJS` no `libquill/Makefile`.
6. Escreva os testes em `tests/test_quill.c` (ou num `tests/test_<formato>.c`):
   abrir arquivos gerados por outros programas, editar, salvar, reabrir e
   converter de e para outro formato.
7. Rode `make check` e a variante com sanitizers. Atualize a tabela do
   começo deste guia.

### Um formato de arquivo compactado novo (RAR)

Crie `src/archive/<formato>.c` com um `QL_ArchiveBackend` (`detect`, `list`,
`read`, `add`, `finish`, `freeState`, e `closeArchive` quando guarda
estado por arquivo aberto, como o 7z guarda suas pastas). Acrescente o valor a
`QLArchiveFormat`, o backend à tabela `backends[]` de
`src/archive/archive.c` e o `.o` a `ARCHIVE_OBJS`. `list` chama `QL_ArchiveAppend` para cada entrada.
`read` confere os limites com `QL_ArchiveHasRange` antes de tocar nos bytes.

## 8 Convenções do motor

- **Sem números mágicos.** Valores de especificação têm nome e citação.
  Parâmetros de ajuste ficam numa tabela com campos nomeados e o porquê num
  comentário.
- **Sem casos especiais por nome.** Nenhum `if (strcmp(format, "CBZ"))` fora
  do handler do CBZ. O que varia entre formatos é um campo do handler.
- **Conteúdo antes do nome.** Formatos e imagens são reconhecidos pelos
  bytes.
- **Tudo conferido.** Todo tamanho e deslocamento lido de um arquivo é
  conferido contra o buffer antes do uso. A descompressão tem limite de
  saída.
- **Gravação atômica** (`QLCreateArchiveWriter` e os escritores dos
  formatos): arquivo temporário ao lado do destino, `fsync`, `rename`. As
  permissões do arquivo substituído são mantidas.
- **Preservar o que não se entende.** Ao regravar um arquivo do mesmo
  formato, elementos e entradas desconhecidos ficam como estavam.
- **O Quill se apoia só na biblioteca C e no Sextant.** Os arquivos
  dele alocam com `QL_Alloc`, `QL_Free`, `QL_Strdup`, `QL_Strdupf`... de
  `base/quillbaseP.h`; UTF-8 por `SXUtf8Decode` e `SXUtf8Encode`; o
  ComicInfo.xml lido com `SXParseXML` e gravado com `SXSerializeXML`. Os
  textos para pessoas (estados, rótulos dos campos, descrições dos
  formatos, nomes de desfazer) são em inglês, marcados `N_()`: quem os
  mostra traduz. O `make check-layers` falha se um arquivo incluir algo
  da libwings ou não compilar só com os caminhos de inclusão do Quill e
  do Sextant; o `make check-exports`, se a `libquill.so` exportar algo
  além dos nomes `QL` (ela é compilada com `-fvisibility=hidden`; os
  cabeçalhos públicos exportam o que declaram).
- **Tudo do sistema pela plataforma** dada ao documento ou ao arquivo
  compactado: a compressão (`inflate`, `inflatePrefix`, `deflate`,
  `crc32`), as figuras (`imageFormat`, `imageSize`, `turnImage`,
  `decodeImage`) e uma página codificada como figura (`encodeImage`). Sem elas, o que precisa
  delas dá `QLDocumentErrorUnsupported`.
- **Testes** com arquivos gerados por outros programas (zip, tar, bsdtar,
  7-Zip e Python durante o desenvolvimento), amostras deles nos testes,
  sanitizers limpos, e arquivos danificados: o leitor de 7z passou por
  milhares de arquivos com bytes trocados ao acaso, sob os sanitizers.
