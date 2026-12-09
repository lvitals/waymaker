/*
 * csscolorP.h -- the <color> of CSS (private; csscolor.c)
 *
 * CSS Color Module Level 4 (the editor's draft), which holds the colors
 * of CSS1, CSS 2.1 and Color 3, and the parts of Color 5 that are values
 * of their own: a <color> read from the component values of csssyntax.c
 * (hexadecimal colors, the named colors, transparent, currentcolor, the
 * system colors, rgb(), hsl(), hwb(), lab(), lch(), oklab(), oklch(),
 * color() in the predefined spaces and in an @color-profile's,
 * device-cmyk(), light-dark()), written back as Color 4 serializes it
 * (15), and turned into the sRGB a device draws with (the conversions of
 * 18, the gamut mapping of 13.2).
 *
 * Colors of the legacy syntaxes (hexadecimal, named, rgb(), hsl(), hwb())
 * are kept as sRGB, as they are written back; the others keep their
 * space and their components as given, "none" included. Values out of a
 * space's range are kept as given too: only drawing maps them into sRGB.
 *
 * Memory is the engine's (webbaseP.h): the C library's, freed with free();
 * running out of it aborts.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_CSSCOLORP_H
#define WINGS_CSSCOLORP_H

#include "cssP.h"

/* the components a color can have: an ICC profile has at most 15 colorants (ICC.1, 7.2.6), and color(--profile)
 * names one */
#define W_CSS_MAX_COLOR_COMPONENTS 15

typedef enum {
	W_CSSColorRGB,			/* the legacy syntaxes: sRGB, components 0 to 255 */
	W_CSSColorLab,
	W_CSSColorLCH,
	W_CSSColorOklab,
	W_CSSColorOklch,
	W_CSSColorPredefined,		/* color() in a predefined space */
	W_CSSColorProfile,		/* color(--name ...): an @color-profile's space */
	W_CSSColorDeviceCMYK,		/* device-cmyk(): c, m, y, k from 0 to 1 */
	W_CSSColorCurrent,		/* currentcolor */
	W_CSSColorSystem,		/* Canvas, ButtonText... */
	W_CSSColorLightDark		/* light-dark(a, b) */
} W_CSSColorType;

/* the predefined spaces of color() (10) */
typedef enum {
	W_CSSSpaceSRGB,
	W_CSSSpaceSRGBLinear,
	W_CSSSpaceDisplayP3,
	W_CSSSpaceA98RGB,
	W_CSSSpaceProPhotoRGB,
	W_CSSSpaceRec2020,
	W_CSSSpaceXYZD50,
	W_CSSSpaceXYZD65,
	W_CSSSpaceCount
} W_CSSColorSpace;

/* the system colors (6.2), what the deprecated ones stand for (appendix A) after them */
typedef enum {
	W_CSSAccentColor, W_CSSAccentColorText, W_CSSActiveText, W_CSSButtonBorder, W_CSSButtonFace,
	W_CSSButtonText, W_CSSCanvas, W_CSSCanvasText, W_CSSField, W_CSSFieldText, W_CSSGrayText, W_CSSHighlight,
	W_CSSHighlightText, W_CSSLinkText, W_CSSMark, W_CSSMarkText, W_CSSSelectedItem, W_CSSSelectedItemText,
	W_CSSVisitedText,
	W_CSSSystemColorCount
} W_CSSSystemColor;

typedef struct W_CSSColor {
	W_CSSColorType type;
	W_CSSColorSpace space;		/* W_CSSColorPredefined */
	char *profile;			/* W_CSSColorProfile: the dashed ident */
	double components[W_CSS_MAX_COLOR_COMPONENTS];
	unsigned none;			/* bit i: component i is "none" */
	int count;
	double alpha;			/* 0 to 1 */
	int alphaNone;
	int system;			/* W_CSSColorSystem: the keyword's index (deprecated ones too) */
	struct W_CSSColor *light, *dark;	/* W_CSSColorLightDark */
} W_CSSColor;

/* values (whitespace around allowed) read as one <color>: 0 when they are not one */
int W_ParseCSSColor(const W_CSSValueList *values, W_CSSColor *color);
/* one component value read as a <color> */
int W_ParseCSSColorValue(const W_CSSValue *value, W_CSSColor *color);
/* a color's text read as a <color> */
int W_ParseCSSColorText(const char *text, W_CSSColor *color);
void W_FreeCSSColor(W_CSSColor *color);
void W_CopyCSSColor(W_CSSColor *to, const W_CSSColor *from);

/* one of the named colors (6.1), ASCII case-insensitively: 0 when it is not one (system colors are not) */
int W_CSSNamedColor(const char *name, unsigned char rgb[3]);

/* the color written back (15), a new string (SX_Free) */
char *W_CSSColorText(const W_CSSColor *color);

/* what a system color stands for (W_CSSSystemColor), and its keyword */
W_CSSSystemColor W_CSSSystemColorOf(const W_CSSColor *color);
const char *W_CSSSystemColorName(int system);

/* what turning a color into sRGB needs besides the color */
typedef struct {
	double currentColor[4];		/* currentcolor: red, green, blue (0 to 1) and alpha */
	int dark;			/* light-dark() takes its second color */
	/* a system color in sRGB, from the desktop's theme: 0 when there is none */
	int (*systemColor)(void *data, W_CSSSystemColor which, double rgba[4]);
	void *data;
} W_CSSColorContext;

/*
 * The color in sRGB, red, green, blue and alpha from 0 to 1: converted
 * (18), "none" as zero, a color sRGB cannot show mapped into its gamut
 * (13.2). 0 when it cannot be: an @color-profile's space, a system color
 * the context does not give.
 */
int W_CSSColorToSRGB(const W_CSSColor *color, const W_CSSColorContext *context, double rgba[4]);

#endif
