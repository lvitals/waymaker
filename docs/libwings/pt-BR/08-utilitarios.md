# 8. Utilitários, configurações e traduções

Tudo aqui está em `WINGs/WUtil.h` e funciona sem tela (ferramentas de linha
de comando e testes o usam sozinho).

## Memória e strings

| Função | Para quê |
|---|---|
| `wmalloc(tamanho)` | memória zerada; aborta o programa se faltar (não precisa conferir) |
| `wrealloc`, `wfree` | redimensionar, liberar (`wfree(NULL)` é permitido) |
| `wretain`, `wrelease` | blocos com contagem de referências |
| `wstrdup`, `wstrndup` | cópias |
| `wstrprintf(fmt, ...)` | uma nova string formatada |
| `wstrconcat(a, b)` | uma nova string `a` + `b` |
| `wstrappend(destino, origem)` | acrescenta, realocando `destino` |
| `wstrlcpy`, `wstrlcat` | cópias com limite |
| `wtrimspace(s)` | uma nova string sem os espaços em volta |
| `wshellquote(s)` | uma nova string com aspas para o `/bin/sh` |
| `wtokensplit(cmd, &argv, &argc)`, `wtokenjoin`, `wtokenfree` | uma linha de comando dividida respeitando as aspas |

### UTF-8

Os textos são UTF-8 em todo lugar; comprimentos e posições são em bytes.

| Função | Para quê |
|---|---|
| `wutf8_decode(s, tam, &cp)` | o code point em `s`; devolve quantos bytes ele ocupa |
| `wutf8_encode(cp, saída)` | os bytes de um code point |
| `wutf8_next(s, tam)`, `wutf8_prev(s, pos)` | bytes do caractere depois/antes |
| `wutf8_length(s)` | quantidade de code points |

### Mensagens

`wmessage`, `wwarning`, `werror`, `wsyserror`, `wsyserrorwithcode`, `wfatal`
escrevem na saída de erro com o nome do programa; `wsetmessagehook(hook)` as
manda para outro lugar.

### Arquivos e caminhos

| Função | Para quê |
|---|---|
| `wgethomedir()` | a pasta pessoal |
| `wexpandpath(caminho)` | um novo caminho com `~` e `$VAR` expandidos |
| `wfindfile(caminhos, arquivo)`, `wfindfileinlist`, `wfindfileinarray` | um arquivo numa lista de pastas (separadas por `:`) |
| `wfileuri(caminho)`, `wpathfromfileuri(uri)` | URIs `file://` e de volta |
| `wmkdirhier(caminho)`, `wrmdirhier(caminho)` | criar ou remover uma árvore de pastas |
| `wgetmilliseconds()` | um relógio monotônico, para medir tempo |
| `wusleep(usec)` | dorme (nunca no laço principal de uma janela) |

### Pastas XDG

```c
char *conf = wxdguserdir(WXDGConfig, "myapp");          /* ~/.config/myapp, new */
char *found = wxdgfindfile(WXDGData, "myapp/data.txt"); /* first readable: user's, then system's */
WMArray *dirs = wxdgsearchpath(WXDGData, "icons");      /* user's first */
```

Tipos: `WXDGData`, `WXDGConfig`, `WXDGState`, `WXDGCache`. As pastas do
Waymaker: `wuserconfigpath()` (`~/.config/waymaker`), `wuserdatapath()`,
`wsystemconfigpath()`, `wdefaultspathfordomain(domínio)`,
`wglobaldefaultspathfordomain(domínio)`; `wsetconfigsubdir(nome)` troca a
parte `waymaker` (raramente). As pastas com nome do usuário (Imagens,
Downloads...): `WMUserDirectory("PICTURES", "Pictures")` em `WDesktop.h`.

## Coleções

### `WMArray` — um array de ponteiros que cresce

```c
WMArray *names = WMCreateArrayWithDestructor(8, wfree);   /* frees items it removes */
WMAddToArray(names, wstrdup("one"));
char *s;
WMArrayIterator i;
WM_ITERATE_ARRAY(names, s, i)
	puts(s);
WMFreeArray(names);
```

| Função | Para quê |
|---|---|
| `WMCreateArray`, `WMCreateArrayWithDestructor`, `WMCreateArrayWithArray`, `WMDuplicateArray` | criar |
| `WMAddToArray`, `WMInsertInArray`, `WMReplaceInArray`, `WMAppendArray` | adicionar |
| `WMGetFromArray(a, i)`, `WMGetArrayItemCount` | ler |
| `WMDeleteFromArray(a, i)` (chama o destrutor), `WMRemoveFromArray(a, item)`, `WMRemoveFromArrayMatching`, `WMPopFromArray` (sem destrutor), `WMEmptyArray` | remover |
| `WMFindInArray(a, comparar, dado)`, `WMGetFirstInArray`, `WMCountInArray` | buscar (`WM_NOTFOUND` quando não acha) |
| `WMSortArray(a, comparar)` | ordenação estável |
| `WMMapArray`, `WMGetSubarrayWithRange` | outras |
| `WM_ITERATE_ARRAY`, `WM_ETARETI_ARRAY`, `WMArrayFirst`, `WMArrayNext`, `WMArrayLast`, `WMArrayPrevious` | iteração (para frente, para trás) |
| `WMFreeArray` | libera o array (e os itens pelo destrutor) |

### `WMHashTable`

```c
WMHashTable *t = WMCreateHashTable(WMStringHashCallbacks);   /* copies string keys */
WMHashInsert(t, "key", value);
void *v = WMHashGet(t, "key");
WMHashEnumerator e = WMEnumerateHashTable(t);
void *item, *key;
while (WMNextHashEnumeratorItemAndKey(&e, &item, &key))
	use(key, item);
WMFreeHashTable(t);
```

Tipos de chave: `WMIntHashCallbacks`, `WMStringHashCallbacks`,
`WMStringPointerHashCallbacks` (chaves não copiadas), ou callbacks próprios.
Também `WMHashRemove`, `WMHashGetItemAndKey`, `WMCountHashTable`,
`WMResetHashTable`, `WMNextHashEnumeratorItem`, `WMNextHashEnumeratorKey`.

### `WMData` — um buffer de bytes

`WMCreateDataWithBytes`, `WMCreateDataWithLength`,
`WMCreateDataWithCapacity`, `WMCreateDataWithData`, `WMDataBytes`,
`WMGetDataBytesMutable`, `WMGetDataLength`, `WMSetDataLength`,
`WMAppendDataBytes`, `WMAppendData`, `WMReplaceDataBytesInRange`,
`WMResetDataBytesInRange`, `WMGetSubdataWithRange`, `WMGetDataBytes`...,
`WMIsDataEqualToData`, `WMSetDataFormat`, `WMRetainData`, `WMReleaseData`.
Usado por seleções, arrastar e soltar e property lists.

## Property lists

O formato de texto do Window Maker (e do OpenStep) para dados estruturados:
strings, dados, arrays e dicionários.

```
{
  Name = "My Server";
  Port = 22;
  Folders = ("/srv", "/home");
}
```

```c
WMPropList *pl = WMReadPropListFromFile(path);         /* NULL: none or malformed */
WMPropList *key = WMCreatePLString("Name");
WMPropList *value = WMGetFromPLDictionary(pl, key);
if (value && WMIsPLString(value))
	puts(WMGetFromPLString(value));                    /* not a copy */
WMReleasePropList(key);

key = WMCreatePLString("Port");
value = WMCreatePLString("2222");
WMPutInPLDictionary(pl, key, value);                   /* the dictionary retains both */
WMReleasePropList(key);
WMReleasePropList(value);
WMWritePropListToFile(pl, path);                       /* atomic */
WMReleasePropList(pl);
```

| Grupo | Funções |
|---|---|
| criar | `WMCreatePLString`, `WMCreatePLData`, `WMCreatePLDataWithBytes`, `WMCreatePLDataWithBytesNoCopy`, `WMCreatePLArray(e1, e2, ..., NULL)`, `WMCreatePLDictionary(k1, v1, ..., NULL)`, `WMCreatePropListFromDescription(texto)` |
| ler | `WMIsPLString`, `WMIsPLData`, `WMIsPLArray`, `WMIsPLDictionary`, `WMGetFromPLString`, `WMGetFromPLData`, `WMGetPLDataBytes`, `WMGetPLDataLength`, `WMGetFromPLArray`, `WMGetFromPLDictionary`, `WMGetPLDictionaryKeys`, `WMGetPropListItemCount`, `WMIsPropListEqualTo` |
| mudar | `WMAddToPLArray`, `WMInsertInPLArray`, `WMDeleteFromPLArray`, `WMRemoveFromPLArray`, `WMPutInPLDictionary`, `WMRemoveFromPLDictionary`, `WMMergePLDictionaries`, `WMSubtractPLDictionaries` |
| cópias | `WMShallowCopyPropList`, `WMDeepCopyPropList` |
| arquivos e texto | `WMReadPropListFromFile`, `WMReadPropListFromPipe`, `WMWritePropListToFile`, `WMGetPropListDescription` (*nova*) |
| referências | `WMRetainPropList`, `WMReleasePropList` |

Os contêineres retêm o que se coloca neles: libere a sua referência depois
de colocar.

## Configurações do usuário (user defaults)

As configurações do programa ficam em
`$XDG_CONFIG_HOME/waymaker/<NomeDaAplicação>` como um dicionário de property
list. A leitura recorre ao domínio global `WMGLOBAL` e à cópia do sistema
(`/etc/xdg/waymaker`).

```c
WMUserDefaults *ud = WMGetStandardUserDefaults();
int width = WMGetUDIntegerForKey(ud, "WindowWidth");      /* 0 when absent */
Bool hidden = WMGetUDBoolForKey(ud, "ShowHidden");
char *theme = WMGetUDStringForKey(ud, "Theme");           /* not a copy; NULL when absent */
WMSetUDBoolForKey(ud, True, "ShowHidden");
WMSaveUserDefaults(ud);                                   /* written now */
```

| Função | Para quê |
|---|---|
| `WMGetStandardUserDefaults()` | o domínio do programa (com o `WMGLOBAL` atrás) |
| `WMGetDefaultsFromPath(caminho)` | outro arquivo |
| `WMGetUDObjectForKey`, `WMSetUDObjectForKey`, `WMRemoveUDObjectForKey`, `WMGetUDKeys` | qualquer valor de property list |
| `WMGetUDStringForKey`, `WMGetUDIntegerForKey`, `WMGetUDFloatForKey`, `WMGetUDBoolForKey` e os `Set` | valores com tipo |
| `WMSaveUserDefaults`, `WMSynchronizeUserDefaults`, `WMEnableUDPeriodicSynchronization` | gravar e ler de novo |
| `WMGetUDSearchList`, `WMSetUDSearchList` | os domínios lidos, em ordem |
| `WMSetUDGlobalOverrides` | um dicionário lido sobre o `WMGLOBAL` (a prévia de um tema) |
| `WMReleaseUserDefaults` | para `WMGetDefaultsFromPath` |

`WMUserDefaultsDidChangeNotification` é publicada quando o arquivo mudou no
disco (outro programa o gravou).

Use `WMGetUDObjectForKey` para distinguir "ausente" de "0" ou "NO".

### Chaves do `WMGLOBAL` que o toolkit lê

| Chave | Significado |
|---|---|
| `SystemFont`, `BoldSystemFont`, `MonospaceFont`, `DefaultFontSize` | as fontes do sistema |
| `UIZoom` | o zoom com que as janelas novas começam |
| `WidgetColors` | `gtk`, `qt` ou `desktop`: cores do tema do desktop |
| `WidgetBackColor`, `WidgetTextColor`, `WidgetBaseColor`, `WidgetSelectedColor`, `WidgetSelectedTextColor`, `WidgetAccentColor` | cores do tema (o WPrefs as grava); sem `WidgetBackColor`, o cinza NeXT, cujas linhas escolhidas `WidgetSelectedColor` ainda colore |
| `ScrollerStyle` | `nextstep` (padrão) ou `macos` |
| `ScrollerPosition`, `ScrollerVisibility` | `right` (padrão) ou `left`; `automatic` (padrão: sobre o conteúdo, mostradas ao rolar) ou `always` (na própria coluna): toda lista, scroll view, texto e browser; um programa que posiciona as suas pergunta a `WMDefaultScrollersOnLeft`, `WMDefaultScrollersAlwaysShown` |
| `StrongQuotes` | `YES` (monoespaçadas), `All`, `NO` |
| `Language` | o idioma da sessão |
| `IconTheme` | o tema de ícones |
| `Terminal` | o terminal em que rodam os programas com `Terminal=true` |
| `FilePanelView`, `FilePanelColumns` | a visualização dos painéis de arquivo |
| `TitleBarStyle`, `TitleBarButtons`, `TitleBarFont`, `TitleBarFontSize`, `TitleBarHeight` | as barras de título que a libwings desenha |
| `TouchscreenNaturalScrolling` | a direção da rolagem com dois dedos |
| `MenuStyle`, `MenuTitleBack`, `MenuTitleFont`, `MenuTextFont`, `HighlightColor`... | o visual dos menus (o estilo da sessão) |

Um programa não grava essas chaves; ele as lê pelas funções do toolkit
(fontes, cores, zoom) e acompanha as mudanças pelas notificações do
[capítulo 6](06-desenho.md).

## Traduções

Os textos são escritos em inglês no código e marcados:

```c
WMSetButtonText(ok, _("Apply"));                   /* translated here */
static const char *const kinds[] = { N_("Small"), N_("Large") };   /* marked, kept English */
WMAddPopUpButtonItem(p, _(kinds[i]));              /* translated where shown */
```

`_()` é `WMLocalizedString`; `N_()` só marca um texto para extração.
Regras:

- Frases inteiras, com `%s` e `%d` para o que muda:
  `wstrprintf(_("Can not copy %s: %s"), name, why)`. Nunca junte pedaços de
  frases: a ordem das palavras muda entre idiomas.
- Nada de texto dentro de imagens.
- Tamanhos vindos do texto (caixas, `WMLettersWidth`), nunca larguras fixas
  para um texto: traduções costumam ser 30% mais longas.

### Catálogos

1. Extraia os textos: `po2c -x po/myapp.pot *.c` (o alvo `pot` do Makefile
   do [capítulo 1](01-introducao.md)).
2. Traduza em `po/<idioma>.po` (`pt_BR.po`, `de.po`...), o formato gettext
   de sempre.
3. Gere o catálogo: `po2c MyAppCatalogs catalog.c po/*.po` — um arquivo C
   com todos os idiomas, compilado dentro do programa (nada para instalar).
4. Registre-o na inicialização, depois de `WMInitializeApplication`:

```c
extern const WMCatalog MyAppCatalogs[];   /* from catalog.c */
...
WMAddCatalogs(MyAppCatalogs);
```

### O idioma

| Função | Para quê |
|---|---|
| `WMGetLanguage()` | `"pt_BR"`, `"ja"`..., `""` para inglês |
| `WMLanguageIsRightToLeft()` | hebraico, árabe...: layout a partir da direita |
| `WMSetLanguage(idioma)` | outro idioma daqui em diante (testes, uma tela de login) |
| `WMReloadLanguage()` | lê `Language` de novo (a tela faz isso) |

O idioma é o `Language` do `WMGLOBAL`, senão o do locale (`LC_ALL`,
`LC_MESSAGES`, `LANG`). Quando a pessoa o muda, a tela publica
`WMLanguageDidChangeNotification`: uma janela que vive muito tempo define os
textos de novo e chama `WMRelayoutWindow`.

```c
static void languageChanged(void *observer, WMNotification *n)
{
	App *app = observer;

	WMSetWindowTitle(app->win, _("Hello"));
	WMSetButtonText(app->ok, _("Say Hello"));
	WMRelayoutWindow(app->win);
}
WMAddNotificationObserver(languageChanged, app, WMLanguageDidChangeNotification, NULL);
```

## Interfaces para os motores

Os motores construídos sobre a libwings (Sextant, o motor web, e Quill,
o de documentos) chegam a ela só por cabeçalhos públicos: nada da
libwings é copiado para eles e nenhum cabeçalho privado dela é incluído.
Eles são instalados com os outros (`ENGINE_HEADERS` no Makefile);
qualquer programa pode usá-los também.

| Cabeçalho | Dá |
|---|---|
| `WCompress.h` | CRC-32, Adler-32, deflate e inflate, streams zlib, decodificação Brotli (`WMBrotliDecode`) |
| `WPath.h` | matrizes, caminhos, achatamento, traços, a cobertura do rasterizador, máscaras de recorte, gradientes |
| `WFontFile.h` | arquivos de fonte (TrueType, OpenType, CFF, Type 1) do disco ou da memória, glifos por código, nome ou CID, contornos e métricas |
| `WSystemFonts.h` | as fontes instaladas (`W_FindSystemFont`, `W_FallbackFont`, `W_SystemFamilyForGeneric`): dependem da máquina, por isso o núcleo do motor web pede à sua plataforma (`SXPlatform.h`, `webportwings.c`) e o `make check-layers` garante isso |
| `WBidi.h` | o Algoritmo Bidirecional do Unicode: classes, a direção de um parágrafo, a ordem visual de uma linha; o motor web recebe as classes da sua plataforma (`bidiClass` em `SXPlatform.h`), não daqui |
| `WXML.h` | o leitor e gravador pequeno de XML (SVG, menus, arquivos pequenos de forma conhecida) |
| `WCrypto.h` | hashes e cifras; hoje o MD5 |

```c
#include <WINGs/WCrypto.h>

unsigned char digest[WMMd5Size];
WMMd5 md5;

WMMd5Init(&md5);
WMMd5Update(&md5, header, headerSize);	/* quantos pedaços houver */
WMMd5Update(&md5, body, bodySize);
WMMd5Final(&md5, digest);
/* ou de uma vez: WMMd5Digest(data, size, digest) */
```
