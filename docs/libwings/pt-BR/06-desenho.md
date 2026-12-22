# 6. Desenho, fontes, cores e imagens

## O painter

Widgets desenham por um `WMPainter`, nunca direto nos pixels. Um painter
trabalha nas **coordenadas lógicas da view sendo pintada** (0,0 é o canto
superior esquerdo dela), recorta a área sendo repintada e renderiza na
resolução do dispositivo (escala da saída × zoom), então linhas, texto e
imagens ficam nítidos em qualquer escala.

| Função | Desenha |
|---|---|
| `WMPaintFillRect(p, cor, x, y, w, h)` | um retângulo preenchido |
| `WMPaintRect` | o contorno de um retângulo |
| `WMPaintLine`, `WMPaintPoint` | uma linha de 1 pixel, um ponto |
| `WMPaintCapsule(p, cor, x0, y0, x1, y1, raio)` | um segmento grosso com anti-aliasing e pontas redondas (um disco quando as pontas coincidem) |
| `WMPaintTriangle` | um triângulo preenchido com anti-aliasing |
| `WMPaintRelief(p, x, y, w, h, relevo)` | os chanfros: `WRRaised`, `WRSunken`, `WRGroove`, `WRRidge`, `WRSimple`, `WRPushed` |
| `WMPaintReliefWithColors` | o mesmo com tons próprios |
| `WMPaintStipple` | o pontilhado clássico |
| `WMPaintColorSwatch` | uma cor sobre um quadriculado (cores translúcidas) |
| `WMPaintString(p, fonte, cor, x, y, texto, tam)` | texto; `y` é o topo da linha |
| `WMPaintImageString` | texto sobre uma cor de fundo |
| `WMPaintText(p, fonte, cor, x, y, largura, alinhamento, quebra, texto, tam)` | texto alinhado, opcionalmente com quebra |
| `WMPaintPixmap`, `WMPaintPixmapArea` | um pixmap (ou parte dele) |
| `WMPaintRImage` | uma `RImage` |
| `WMPaintARGB(p, pixels, w, h, stride, x, y)` | pixels ARGB32 pré-multiplicados, escalados para o dispositivo |
| `WMPaintDeviceARGB` | pixels já na resolução do dispositivo, um para um |
| `WMPainterDeviceScale(p)` | pixels do dispositivo por pixel lógico |
| `WMPainterPushClip`, `WMPainterPopClip`, `WMPainterGetClip` | recorte |
| `WMPainterSetOpacity`, `WMPainterGetOpacity` | tudo a seguir misturado numa opacidade (esmaecimentos) |
| `WMGetTextHeight(fonte, texto, largura, quebra)` | a altura de um texto numa largura |
| `WMPainterScreen` | a tela do painter |

Um painter sobre pixels do próprio programa (um compositor, uma imagem a
salvar): `WMCreateImagePainter(scr, pixels, w, h, stride, escala)` e
`WMDestroyPainter`.

## Widgets próprios

O widget próprio mais simples é uma **área de desenho**: um widget vazio que
as caixas posicionam, pintado por uma função do programa.

```c
static void paint(WMView *view, WMPainter *p, void *data)
{
	WMSize s = WMGetViewSize(view);
	WMColor *base = WMBaseColor(WMPainterScreen(p));

	WMPaintFillRect(p, base, 0, 0, s.width, s.height);
	WMPaintRelief(p, 0, 0, s.width, s.height, WRSunken);
	WMReleaseColor(base);
}

WMWidget *area = WMCreateDrawingArea(content);
WMSetWidgetPreferredSize(area, 160, 160);
WMSetViewPaintProc(WMWidgetView(area), paint, app);
WMSetViewAcceptsFocus(WMWidgetView(area), True);      /* it takes keys */
WMCreateEventHandler(WMWidgetView(area), ButtonPressMask | KeyPressMask, input, app);
WMAddBoxWidget(content, area, True, True);
```

Quando o estado muda, peça uma repintura: `WMRedisplayWidget(area)` (tudo)
ou `WMRedisplayViewRect(view, x, y, w, h)` (uma parte). A função de pintura
roda na próxima volta do laço, uma vez, não importa quantas vezes foi pedida.
[`examples/dial.c`](../examples/dial.c) é um exemplo completo.

Views próprias dentro de qualquer widget: `WMCreateView(viewPai, dono)`,
depois `WMSetViewPaintProc`, `WMMoveView`, `WMResizeView`, `WMMapView`.
Outras funções de view:

| Função | Para quê |
|---|---|
| `WMSetViewOpacity` | a view e tudo o que ela contém numa opacidade (transições) |
| `WMSetViewTransparent` | sem preencher o fundo: o que está embaixo aparece |
| `WMSetViewHandlesTab`, `WMSetViewHandlesZoomKeys`, `WMSetViewHandlesWheel` | teclas e roda do mouse ficam com a view |
| `WMSetViewExpandsToParent` | acompanhar o tamanho do pai com margens |
| `WMSetViewAlignsInParent` | ficar num lado, num canto ou no meio do pai, no seu próprio tamanho (uma marca sobre uma imagem) |
| `WMGetViewSize`, `WMGetViewPosition`, `WMGetViewScreenPosition` | geometria |
| `WMGetViewParent`, `WMGetViewTopLevel`, `WMViewAtPoint` | navegação |
| `W_RegisterUserWidget()` | um id de classe para um tipo de widget do programa |

## Cores

Cores são objetos `WMColor` com contagem de referências. **Use as cores do
tema** para tudo que não é conteúdo próprio, para que o programa siga temas
claros e escuros:

| Função | Significado |
|---|---|
| `WMTextColor`, `WMDisabledTextColor`, `WMSecondaryTextColor` | texto, texto esmaecido, legendas |
| `WMBaseColor` | o fundo de campos de texto e listas |
| `WMSelectedColor`, `WMSelectedTextColor` | linhas escolhidas e o texto delas |
| `WMAccentColor` | a cor de destaque (foco, um progresso, um realce) |
| `WMGrayColor`, `WMDarkGrayColor` | a face dos widgets e a borda escura |
| `WMLightEdgeColor`, `WMShadowColor` | as bordas dos relevos no tema |
| `WMSeparatorColor` | linhas finas entre partes |
| `WMSidebarColor` | uma coluna lateral (locais, páginas) |
| `WMWhiteColor`, `WMBlackColor` | branco e preto, seja qual for o tema |

Cada uma devolve uma referência a liberar. Cores próprias:

```c
WMColor *red = WMCreateRGBColor(scr, 0xffff, 0x2000, 0x2000, True);  /* 16 bit components */
WMColor *glass = WMCreateRGBAColor(scr, 0, 0, 0, 0x8000, True);
WMColor *named = WMCreateNamedColor(scr, "#3584e4", True);           /* or a color name */
...
WMReleaseColor(red);
```

Também: `WMCreateColorWithRColor`, `WMGetRColorFromColor`, `WMSetColorAlpha`,
`WMRedComponentOfColor`, `WMGreenComponentOfColor`,
`WMBlueComponentOfColor`, `WMGetColorAlpha`, `WMGetColorRGBDescription`
(*nova*, `"#rrggbb"`), `WMColorPixel`, `WMIsColorEqualToColor`,
`WMRetainColor`, `WMReleaseColor`. `WMCreateNamedColor` devolve `NULL`
quando não reconhece o nome.

### Mudanças de tema

A pessoa pode mudar o tema, as fontes ou o idioma com o programa aberto (o
WPrefs grava o `WMGLOBAL`; programas Wayland o leem de novo quando ele muda,
avisados pelo sistema). A libwings repinta seus widgets sozinha; o programa precisa
atualizar o que ele criou a partir dos valores antigos:

| Notificação | Faça |
|---|---|
| `WMPaletteDidChangeNotification` | recrie cores e pixmaps desenhados nas cores antigas |
| `WMSystemFontsDidChangeNotification` | recrie fontes próprias (o layout acompanha sozinho) |
| `WMLanguageDidChangeNotification` | defina os textos de novo (`_()`; o layout acompanha sozinho) |

`WMReloadWidgetPalette(scr)` lê o `WMGLOBAL` de novo na hora;
`WMReloadWidgetTheme(scr)` só cores e fontes.

## Fontes

```c
WMFont *f = WMCreateFont(scr, "Sans:bold:pixelsize=14");
WMFont *mono = WMMonospaceFontOfSize(scr, 13);
WMFont *sys = WMSystemFontOfSize(scr, 12);         /* the system font at a size */
WMFont *bold = WMBoldSystemFontOfSize(scr, 24);
...
WMReleaseFont(f);
```

Os nomes usam a sintaxe de padrões do fontconfig: uma família, depois
`:bold`, `:italic`, `:pixelsize=N` ou `:size=N`. `"Sans"`, `"Mono"` (e `""`,
`sans-serif`, `monospace`) são as **famílias do sistema** escolhidas no WPrefs
(`SystemFont`, `MonospaceFont`); qualquer família TrueType ou OpenType
instalada pode ser usada pelo nome (`"Noto Serif:size=11"`). Um caractere que
falta numa fonte é buscado em outra; o texto é UTF-8.

| Função | Para quê |
|---|---|
| `WMDefaultSystemFont`, `WMDefaultBoldSystemFont` | as fontes dos widgets |
| `WMDefaultLargeSystemFont` | a fonte do sistema maior, a do texto do painel de arquivos: nomes e listas lidos de relance |
| `WMCopyFontWithStyle(scr, f, WFBold)`, `WMCopyFontWithSize` | a mesma família em outro estilo ou tamanho |
| `WMGetFontFamily`, `WMGetFontName`, `WMFontPixelSize`, `WMGetFontStyle` | o que ela é |
| `WMFontHeight`, `WMFontAscent` | altura da linha, linha de base |
| `WMWidthOfString(fonte, texto, tam)` | a largura de um texto |
| `WMLettersWidth(fonte, n)` | a largura de `n` letras (medida de layout) |
| `WMFontHasGlyph(fonte, codepoint)` | se um caractere pode ser mostrado |
| `WMGetAvailableFontFamilies`, `WMGetAvailableFontSizes` | para um seletor de fontes |
| `WMSetWidgetDefaultFont`, `WMSetWidgetDefaultBoldFont` | as fontes dos widgets do programa |
| `WMSetStrongQuotes(scr, quais)` | as aspas duplas desenhadas legíveis (fontes monoespaçadas por padrão) |
| `WMGetScaleBaseFromSystemFont` | a base de escala da fonte do sistema |
| `WMIsAntialiasingEnabled` | sempre verdadeiro |

`WINGS_FONTS=builtin` mantém todos os nomes genéricos nas fontes embutidas
(para imagens que não podem depender da máquina).

## Pixmaps e ícones

`WMPixmap` é uma imagem pronta para pintar. Os ícones vêm do **tema de
ícones**, pelos nomes freedesktop:

```c
WMPixmap *icon = WMCreatePixmapFromIconName(scr, "folder", 32);
WMSetLabelImage(label, icon);           /* the label retains it */
WMReleasePixmap(icon);
```

| Função | Dá |
|---|---|
| `WMCreatePixmapFromIconName(scr, nome, tamanho)` | um ícone do tema (SVG incluído); o dos ícones do Waymaker quando falta no tema |
| `WMCreatePixmapFromIconNameInColors` | o mesmo com as cores de tinta e fundo dadas |
| `WMCreateScalableIconPixmap` | um ícone renderizado de novo na resolução do dispositivo onde é pintado (nítido em qualquer zoom) |
| `WMCreateSymbolicIconPixmap` | um ícone simbólico na cor do texto, acompanhando temas claros/escuros e o estado desabilitado |
| `WMCreatePixmapFromFile`, `WMCreatePixmapFromXPMData` | de um arquivo, de dados XPM |
| `WMCreatePixmapFromRImage(scr, imagem, limiar)` | de uma `RImage` |
| `WMCreatePixmapWithRenderer(scr, imagem, render, data, freeData)` | uma imagem refeita no tamanho que ocupa no dispositivo |
| `WMCreateBlendedPixmapFromFile`, `WMCreateScaledBlendedPixmapFromFile`, `WMCreateBlendedPixmapFromRImage` | achatados sobre uma cor |
| `WMCreatePixmap(scr, w, h, profundidade, máscara)` | um vazio |
| `WMGetSystemPixmap(scr, WSIReturnArrow ...)` | as imagens de sistema (setas, marcas, caixas de seleção) |
| `WMCreatePixmapForApplication(scr, entrada, tamanho)`, `WMCreatePixmapForAppId(scr, appId, tamanho)` | o ícone de um programa |
| `WMGetPixmapSize`, `WMGetPixmapRImage` | leitura |
| `WMSetPixmapOutlined(pixmap, flag)` | o contorno sobre algo claro (abaixo) |
| `WMRetainPixmap`, `WMReleasePixmap` | referências |

Achar o arquivo de um ícone (sem carregá-lo): `WMFindIconFile(nome,
tamanho, escala)` em `WDesktop.h` ([capítulo 9](09-desktop-e-sistema.md)).

### O contorno dos ícones

`WMPaintPixmap` desenha uma linha escura e leve em volta de um ícone pintado
sobre algo claro, para que um ícone pálido apareça num tema claro; sobre algo
escuro (ou uma seleção escura) não desenha nada. Ele olha os pixels já
pintados ali: rótulos, botões, botões pop-up, listas com procedimento de
desenho e visões próprias já o têm, e **uma janela nova não precisa fazer
nada** — só pintar o fundo antes do ícone e deixar um pixel em volta dele
dentro do recorte.

- Ligado: o que vem de `WMCreatePixmapFromIconName`, `...InColors`,
  `WMCreateScalableIconPixmap`, `WMCreatePixmapForApplication` e
  `WMCreatePixmapForAppId`, e o ícone do aplicativo.
- Desligado: ícones simbólicos (têm a cor do texto) e imagens
  (`WMCreatePixmapFromRImage`, `FromFile`, `WithRenderer`...).
- `WMSetPixmapOutlined(pixmap, flag)` muda isso: `True` para um ícone que você
  fez de uma `RImage` ou com um renderizador.
- A linha é feita na resolução do dispositivo e guardada pelo pixmap.
  `WMPaintPixmapArea` e `WMPaintRImage` nunca a desenham; os azulejos das docks
  têm a sua (`WMTileOutline`). `IconOutline = NO` desliga todas.

## Imagens — `RImage` (`wraster.h`)

`RImage` é uma imagem em memória: bytes RGB ou RGBA, linha após linha.

```c
RImage *img = RLoadImage("photo.jpg", 0);              /* PNG, JPEG, WebP, GIF, BMP, TIFF, XPM, PPM/PGM/PBM/PAM, SVG */
RImage *icon = RLoadImageAtSize("logo.svg", 64, 64);    /* SVG rendered at that size */
RImage *small = RSmoothScaleImage(img, 320, 240);
RSaveImage(small, "thumb.png", "PNG");
RReleaseImage(small);
RReleaseImage(img);
```

| Grupo | Funções |
|---|---|
| criar | `RCreateImage(w, h, alpha)`, `RCreateImageFromData` (copia), `RCreateImageWithData` (adota os pixels, sem cópia), `RCloneImage`, `RGetSubImage`, `RCreateImageFromXPMData`, `RCreateImageFromPNGData` |
| carregar | `RLoadImage`, `RLoadImageAtSize`, `RLoadSVG`, `RRenderSVG`, `RLoadSVGWithColors`, `RRenderSVGWithColors`, `RLoadIconAtSize`, `RSupportedFileFormats`, `RGetImageFileFormat` |
| gravar | `RSaveImage(img, arquivo, "PNG")`, `RSavePNGToMemory`, `RSavePNGWithText`, `RPNGText`, `RSaveJPEG`, `RSaveJPEGToMemory` |
| pixels | `RGetPixel`, `RPutPixel`, `ROperatePixel`, `RPutPixels`, `ROperatePixels` |
| desenho | `RDrawLine`, `ROperateLine`, `RDrawLines`, `RDrawSegments`, `RFillRectangle`, `ROperateRectangle`, `RClearImage`, `RFillImage` |
| composição | `RCombineImages`, `RCombineImagesWithOpaqueness`, `RCombineArea`, `RCombineAreaWithOpaqueness`, `RCopyArea`, `RCombineImageWithColor` |
| efeitos | `RBevelImage`, `RLightImage`, `RDimImage` |
| geometria | `RScaleImage`, `RSmoothScaleImage`, `RSetSmoothScaleFilter`, `RRotateImage`, `RFlipImage`, `RMakeTiledImage`, `RMakeCenteredImage` |
| degradês | `RRenderGradient`, `RRenderMultiGradient`, `RRenderInterwovenGradient` |
| cores | `RParseColor`, `RRGBtoHSV`, `RHSVtoRGB` |
| referências | `RRetainImage`, `RReleaseImage`, `RReleaseImageTakingData` (liberada, os pixels guardados: sem cópia quando nada mais a segura); erros: `RMessageForError` |

`RIconColors` dá a um ícone SVG do tipo do KDE (classes com `currentColor`)
as cores do lugar onde é desenhado.

## Texturas

As texturas dos temas (sólidas, degradês, degradês múltiplos e
entrelaçados, imagens lado a lado e escaladas), como property lists:

```c
WMPropList *tex = WMCreatePropListFromDescription("(vgradient, \"#4a90d9\", \"#1c3f66\")");
RImage *back = WMRenderTexture(tex, 300, 40);
```

`WMRenderDefaultsTexture(chave, w, h)` renderiza uma textura das
configurações do programa (uma chave de estilo como `FTitleBack`);
`WMCreateDefaultsColor`, `WMCreateDefaultsTextureColor` leem uma cor;
`WMTextureImageName`, `WMFindTextureImage` acham a imagem de uma textura.

## Imagens para compositores e programas de status

| Função | Desenha |
|---|---|
| `WMPaintBalloon`, `WMBalloonSizeForText` | um balão apontando para algo |
| `WMPaintOSD`, `WMOSDSize` | a cápsula de volume/brilho (`WMOSDVolume`, `WMOSDMicrophone`, `WMOSDBrightness`, `WMOSDKeyboardLight`) |
| `WMPaintOSDCountdown`, `WMOSDCountdownSize` | uma cápsula com contagem regressiva |
| `WMPaintDecorationTitle`, `WMPaintDecorationResizeBar` | barras de título e de redimensionar (`WBackend.h`) |
| `WMPaintDockTile`, `WMPaintClipTile` | ladrilhos da Dock ([capítulo 10](10-dockapps.md)) |
