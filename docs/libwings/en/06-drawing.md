# 6. Drawing, fonts, colors and images

## The painter

Widgets draw through a `WMPainter`, never into pixels directly. A painter
works in the **logical coordinates of the view being painted** (0,0 is its
top left corner), clips to the area being repainted, and renders at the
device's resolution (output scale × zoom), so lines, text and images are
sharp at any scale.

| Function | Draws |
|---|---|
| `WMPaintFillRect(p, color, x, y, w, h)` | a filled rectangle |
| `WMPaintRect` | a rectangle outline |
| `WMPaintLine`, `WMPaintPoint` | a 1 pixel line, a point |
| `WMPaintCapsule(p, color, x0, y0, x1, y1, radius)` | an anti-aliased thick segment with round ends (a disc when both ends meet) |
| `WMPaintTriangle` | an anti-aliased filled triangle |
| `WMPaintRelief(p, x, y, w, h, relief)` | the bevels: `WRRaised`, `WRSunken`, `WRGroove`, `WRRidge`, `WRSimple`, `WRPushed` |
| `WMPaintReliefWithColors` | the same with tones of one's own |
| `WMPaintStipple` | the classic stipple |
| `WMPaintColorSwatch` | a color over a checkerboard (translucent colors) |
| `WMPaintString(p, font, color, x, y, text, len)` | text; `y` is the top of the line |
| `WMPaintImageString` | text over a background color |
| `WMPaintText(p, font, color, x, y, width, alignment, wrap, text, len)` | aligned, optionally wrapped text |
| `WMPaintPixmap`, `WMPaintPixmapArea` | a pixmap (or part of it) |
| `WMPaintRImage` | an `RImage` |
| `WMPaintARGB(p, pixels, w, h, stride, x, y)` | premultiplied ARGB32 pixels, scaled to the device |
| `WMPaintDeviceARGB` | pixels already at device resolution, one to one |
| `WMPainterDeviceScale(p)` | device pixels per logical pixel |
| `WMPainterPushClip`, `WMPainterPopClip`, `WMPainterGetClip` | clipping |
| `WMPainterSetOpacity`, `WMPainterGetOpacity` | everything next blended at an opacity (fades) |
| `WMGetTextHeight(font, text, width, wrap)` | height of a text at a width |
| `WMPainterScreen` | the painter's screen |

A painter on the program's own pixels (a compositor, an image to save):
`WMCreateImagePainter(scr, pixels, w, h, stride, scale)` and
`WMDestroyPainter`.

## Custom widgets

The simplest custom widget is a **drawing area**: an empty widget the boxes
lay out, painted by a function of the program.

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

When the state changes, ask for a repaint: `WMRedisplayWidget(area)` (all
of it) or `WMRedisplayViewRect(view, x, y, w, h)` (a part). The paint
function runs at the next turn of the loop, once, however many times it was
asked. [`examples/dial.c`](../examples/dial.c) is a complete one.

Views of one's own inside any widget: `WMCreateView(parentView, owner)`,
then `WMSetViewPaintProc`, `WMMoveView`, `WMResizeView`, `WMMapView`. Other
view functions:

| Function | Purpose |
|---|---|
| `WMSetViewOpacity` | the view and all it holds at an opacity (cross-fades) |
| `WMSetViewTransparent` | no background fill: what is under shows |
| `WMSetViewHandlesTab`, `WMSetViewHandlesZoomKeys`, `WMSetViewHandlesWheel` | keys and wheel kept by the view |
| `WMSetViewExpandsToParent` | follow the parent's size with margins |
| `WMSetViewAlignsInParent` | stay at a side, a corner or the middle of the parent, at its own size (a mark over a picture) |
| `WMGetViewSize`, `WMGetViewPosition`, `WMGetViewScreenPosition` | geometry |
| `WMGetViewParent`, `WMGetViewTopLevel`, `WMViewAtPoint` | navigation |
| `W_RegisterUserWidget()` | a widget class id for a widget type of the program |

## Colors

Colors are reference counted `WMColor` objects. **Use the theme's colors**
for everything that is not content of one's own, so the program follows
light and dark themes:

| Function | Meaning |
|---|---|
| `WMTextColor`, `WMDisabledTextColor`, `WMSecondaryTextColor` | text, dimmed text, captions |
| `WMBaseColor` | the background of text fields and lists |
| `WMSelectedColor`, `WMSelectedTextColor` | chosen rows and their text |
| `WMAccentColor` | the accent (focus, a progress, a highlight) |
| `WMGrayColor`, `WMDarkGrayColor` | the face of widgets and its dark edge |
| `WMLightEdgeColor`, `WMShadowColor` | the edges of reliefs in the theme |
| `WMSeparatorColor` | thin lines between parts |
| `WMSidebarColor` | a side column (places, pages) |
| `WMWhiteColor`, `WMBlackColor` | white and black, whatever the theme |

Each returns a reference to release. Colors of one's own:

```c
WMColor *red = WMCreateRGBColor(scr, 0xffff, 0x2000, 0x2000, True);  /* 16 bit components */
WMColor *glass = WMCreateRGBAColor(scr, 0, 0, 0, 0x8000, True);
WMColor *named = WMCreateNamedColor(scr, "#3584e4", True);           /* or a color name */
...
WMReleaseColor(red);
```

Also: `WMCreateColorWithRColor`, `WMGetRColorFromColor`, `WMSetColorAlpha`,
`WMRedComponentOfColor`, `WMGreenComponentOfColor`,
`WMBlueComponentOfColor`, `WMGetColorAlpha`, `WMGetColorRGBDescription`
(*new* `"#rrggbb"`), `WMColorPixel`, `WMIsColorEqualToColor`,
`WMRetainColor`, `WMReleaseColor`. `WMCreateNamedColor` returns `NULL` when it does not know the name.

### Theme changes

The person can change the theme, the fonts or the language while the program
runs (WPrefs writes `WMGLOBAL`; Wayland programs read it again when it
changes, told by the system). libwings repaints its widgets by itself; the
program must update what it made from the old values:

| Notification | Do |
|---|---|
| `WMPaletteDidChangeNotification` | make again colors and pixmaps drawn in the old colors |
| `WMSystemFontsDidChangeNotification` | make again fonts of one's own (the layout follows by itself) |
| `WMLanguageDidChangeNotification` | set the texts again (`_()`; the layout follows by itself) |

`WMReloadWidgetPalette(scr)` reads `WMGLOBAL` again at once;
`WMReloadWidgetTheme(scr)` only colors and fonts.

## Fonts

```c
WMFont *f = WMCreateFont(scr, "Sans:bold:pixelsize=14");
WMFont *mono = WMMonospaceFontOfSize(scr, 13);
WMFont *sys = WMSystemFontOfSize(scr, 12);         /* the system font at a size */
WMFont *bold = WMBoldSystemFontOfSize(scr, 24);
...
WMReleaseFont(f);
```

Names use the fontconfig pattern syntax: a family, then `:bold`,
`:italic`, `:pixelsize=N` or `:size=N`. `"Sans"`, `"Mono"` (and `""`,
`sans-serif`, `monospace`) are the **system's families** chosen in WPrefs
(`SystemFont`, `MonospaceFont`); any installed TrueType or OpenType family
can be named (`"Noto Serif:size=11"`). A glyph missing in a font is taken
from another; text is UTF-8.

| Function | Purpose |
|---|---|
| `WMDefaultSystemFont`, `WMDefaultBoldSystemFont` | the widgets' fonts |
| `WMDefaultLargeSystemFont` | the system font larger, the file panel's text: names and lists read at a glance |
| `WMCopyFontWithStyle(scr, f, WFBold)`, `WMCopyFontWithSize` | the same family in another style or size |
| `WMGetFontFamily`, `WMGetFontName`, `WMFontPixelSize`, `WMGetFontStyle` | what it is |
| `WMFontHeight`, `WMFontAscent` | line height, baseline |
| `WMWidthOfString(font, text, len)` | width of a text |
| `WMLettersWidth(font, n)` | width of `n` letters (layout measure) |
| `WMFontHasGlyph(font, codepoint)` | whether a character can be shown |
| `WMGetAvailableFontFamilies`, `WMGetAvailableFontSizes` | for a font chooser |
| `WMSetWidgetDefaultFont`, `WMSetWidgetDefaultBoldFont` | the program's widget fonts |
| `WMSetStrongQuotes(scr, which)` | the double quote drawn readable (monospace fonts by default) |
| `WMGetScaleBaseFromSystemFont` | the scale base of the system font |
| `WMIsAntialiasingEnabled` | always true |

`WINGS_FONTS=builtin` keeps every generic name on the built-in faces (for
pictures that must not depend on the machine).

## Pixmaps and icons

`WMPixmap` is an image ready to paint. Icons come from the **icon theme** by
their freedesktop names:

```c
WMPixmap *icon = WMCreatePixmapFromIconName(scr, "folder", 32);
WMSetLabelImage(label, icon);           /* the label retains it */
WMReleasePixmap(icon);
```

| Function | Gives |
|---|---|
| `WMCreatePixmapFromIconName(scr, name, size)` | a theme icon (SVG included); the Waymaker icons' when the theme lacks one of its names |
| `WMCreatePixmapFromIconNameInColors` | the same with the ink and back colors given |
| `WMCreateScalableIconPixmap` | an icon rendered again at the device's resolution where it is painted (sharp at any zoom) |
| `WMCreateSymbolicIconPixmap` | a symbolic icon in the ink of the text, following light/dark themes and disabled state |
| `WMCreatePixmapFromFile`, `WMCreatePixmapFromXPMData` | from a file, from XPM data |
| `WMCreatePixmapFromRImage(scr, image, threshold)` | from an `RImage` |
| `WMCreatePixmapWithRenderer(scr, image, render, data, freeData)` | a picture made again at the size it takes on the device |
| `WMCreateBlendedPixmapFromFile`, `WMCreateScaledBlendedPixmapFromFile`, `WMCreateBlendedPixmapFromRImage` | flattened over a color |
| `WMCreatePixmap(scr, w, h, depth, masked)` | an empty one |
| `WMGetSystemPixmap(scr, WSIReturnArrow ...)` | the system images (arrows, check marks, switches) |
| `WMCreatePixmapForApplication(scr, entry, size)`, `WMCreatePixmapForAppId(scr, appId, size)` | a program's icon |
| `WMGetPixmapSize`, `WMGetPixmapRImage` | reading |
| `WMSetPixmapOutlined(pixmap, flag)` | the outline over something light (below) |
| `WMRetainPixmap`, `WMReleasePixmap` | references |

Finding the file of an icon (without loading it): `WMFindIconFile(name,
size, scale)` in `WDesktop.h` ([chapter 9](09-desktop-and-system.md)).

### The outline of the icons

`WMPaintPixmap` draws a faint dark line around an icon painted over something
light, so that a pale icon shows on a light theme; over something dark (or a
dark selection) it draws none. It looks at the pixels already painted there:
labels, buttons, pop-up buttons, lists with a draw procedure and views of
your own all have it, and **a new window has nothing to do** — only paint the
background before the icon, and leave one pixel around it inside the clip.

- On: whatever comes from `WMCreatePixmapFromIconName`, `...InColors`,
  `WMCreateScalableIconPixmap`, `WMCreatePixmapForApplication` and
  `WMCreatePixmapForAppId`, and the application's icon.
- Off: symbolic icons (they are in the ink of the text) and pictures
  (`WMCreatePixmapFromRImage`, `FromFile`, `WithRenderer`...).
- `WMSetPixmapOutlined(pixmap, flag)` changes it: `True` for an icon you made
  from an `RImage` or with a renderer.
- The line is made at the device's resolution and kept by the pixmap.
  `WMPaintPixmapArea` and `WMPaintRImage` never draw it; the docks' tiles have
  their own (`WMTileOutline`). `IconOutline = NO` turns all of them off.

## Images — `RImage` (`wraster.h`)

`RImage` is an image in memory: RGB or RGBA bytes, row after row.

```c
RImage *img = RLoadImage("photo.jpg", 0);              /* PNG, JPEG, WebP, GIF, BMP, TIFF, XPM, PPM/PGM/PBM/PAM, SVG */
RImage *icon = RLoadImageAtSize("logo.svg", 64, 64);    /* SVG rendered at that size */
RImage *small = RSmoothScaleImage(img, 320, 240);
RSaveImage(small, "thumb.png", "PNG");
RReleaseImage(small);
RReleaseImage(img);
```

| Group | Functions |
|---|---|
| creating | `RCreateImage(w, h, alpha)`, `RCreateImageFromData` (copies), `RCreateImageWithData` (takes the pixels, no copy), `RCloneImage`, `RGetSubImage`, `RCreateImageFromXPMData`, `RCreateImageFromPNGData` |
| loading | `RLoadImage`, `RLoadImageAtSize`, `RLoadSVG`, `RRenderSVG`, `RLoadSVGWithColors`, `RRenderSVGWithColors`, `RLoadIconAtSize`, `RSupportedFileFormats`, `RGetImageFileFormat` |
| saving | `RSaveImage(img, file, "PNG")`, `RSavePNGToMemory`, `RSavePNGWithText`, `RPNGText`, `RSaveJPEG`, `RSaveJPEGToMemory` |
| pixels | `RGetPixel`, `RPutPixel`, `ROperatePixel`, `RPutPixels`, `ROperatePixels` |
| drawing | `RDrawLine`, `ROperateLine`, `RDrawLines`, `RDrawSegments`, `RFillRectangle`, `ROperateRectangle`, `RClearImage`, `RFillImage` |
| composing | `RCombineImages`, `RCombineImagesWithOpaqueness`, `RCombineArea`, `RCombineAreaWithOpaqueness`, `RCopyArea`, `RCombineImageWithColor` |
| effects | `RBevelImage`, `RLightImage`, `RDimImage` |
| geometry | `RScaleImage`, `RSmoothScaleImage`, `RSetSmoothScaleFilter`, `RRotateImage`, `RFlipImage`, `RMakeTiledImage`, `RMakeCenteredImage` |
| gradients | `RRenderGradient`, `RRenderMultiGradient`, `RRenderInterwovenGradient` |
| colors | `RParseColor`, `RRGBtoHSV`, `RHSVtoRGB` |
| references | `RRetainImage`, `RReleaseImage`, `RReleaseImageTakingData` (released, its pixels kept: no copy when nothing else holds it); errors: `RMessageForError` |

`RIconColors` gives an SVG icon of the KDE kind (`currentColor` classes) the
colors of where it is drawn.

## Textures

The textures of the themes (solid, gradients, multi and interwoven gradients,
tiled and scaled images), as property lists:

```c
WMPropList *tex = WMCreatePropListFromDescription("(vgradient, \"#4a90d9\", \"#1c3f66\")");
RImage *back = WMRenderTexture(tex, 300, 40);
```

`WMRenderDefaultsTexture(key, w, h)` renders a texture of the program's
defaults (a style key such as `FTitleBack`); `WMCreateDefaultsColor`,
`WMCreateDefaultsTextureColor` read a color; `WMTextureImageName`,
`WMFindTextureImage` find the image of a texture.

## Pictures for compositors and status programs

| Function | Draws |
|---|---|
| `WMPaintBalloon`, `WMBalloonSizeForText` | a balloon pointing at something |
| `WMPaintOSD`, `WMOSDSize` | the volume/brightness capsule (`WMOSDVolume`, `WMOSDMicrophone`, `WMOSDBrightness`, `WMOSDKeyboardLight`) |
| `WMPaintOSDCountdown`, `WMOSDCountdownSize` | a capsule with a countdown |
| `WMPaintDecorationTitle`, `WMPaintDecorationResizeBar` | the title and resize bars (`WBackend.h`) |
| `WMPaintDockTile`, `WMPaintClipTile` | dock tiles ([chapter 10](10-dockapps.md)) |
