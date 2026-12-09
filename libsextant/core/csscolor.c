/*
 * csscolor.c -- the <color> of CSS: read, written back, turned into sRGB
 *
 * CSS Color Level 4 (and the values of Color 5: color(--profile),
 * device-cmyk(), light-dark()). The conversions are the sample code of
 * Color 4, 18, and its gamut mapping, 13.2.2; the matrices are the
 * draft's.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "csscolorP.h"

#include "webbaseP.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ */
/* Names                                                              */
/* ------------------------------------------------------------------ */

static int lowerASCII(int c)
{
	return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

static int equalCase(const char *a, const char *b)
{
	for (; *a && *b; a++, b++)
		if (lowerASCII((unsigned char)*a) != lowerASCII((unsigned char)*b))
			return 0;
	return *a == *b;
}

static int compareCase(const char *a, const char *b)
{
	for (; *a && *b; a++, b++) {
		int d = lowerASCII((unsigned char)*a) - lowerASCII((unsigned char)*b);

		if (d)
			return d;
	}
	return lowerASCII((unsigned char)*a) - lowerASCII((unsigned char)*b);
}

/* the named colors (6.1), sorted; names in arrays, not pointers: no relocations */
static const struct {
	char name[24];
	unsigned char rgb[3];
} namedColors[] = {
	{ "aliceblue", { 240, 248, 255 } }, { "antiquewhite", { 250, 235, 215 } }, { "aqua", { 0, 255, 255 } },
	{ "aquamarine", { 127, 255, 212 } }, { "azure", { 240, 255, 255 } }, { "beige", { 245, 245, 220 } },
	{ "bisque", { 255, 228, 196 } }, { "black", { 0, 0, 0 } }, { "blanchedalmond", { 255, 235, 205 } },
	{ "blue", { 0, 0, 255 } }, { "blueviolet", { 138, 43, 226 } }, { "brown", { 165, 42, 42 } },
	{ "burlywood", { 222, 184, 135 } }, { "cadetblue", { 95, 158, 160 } }, { "chartreuse", { 127, 255, 0 } },
	{ "chocolate", { 210, 105, 30 } }, { "coral", { 255, 127, 80 } }, { "cornflowerblue", { 100, 149, 237 } },
	{ "cornsilk", { 255, 248, 220 } }, { "crimson", { 220, 20, 60 } }, { "cyan", { 0, 255, 255 } },
	{ "darkblue", { 0, 0, 139 } }, { "darkcyan", { 0, 139, 139 } }, { "darkgoldenrod", { 184, 134, 11 } },
	{ "darkgray", { 169, 169, 169 } }, { "darkgreen", { 0, 100, 0 } }, { "darkgrey", { 169, 169, 169 } },
	{ "darkkhaki", { 189, 183, 107 } }, { "darkmagenta", { 139, 0, 139 } }, { "darkolivegreen", { 85, 107, 47 } },
	{ "darkorange", { 255, 140, 0 } }, { "darkorchid", { 153, 50, 204 } }, { "darkred", { 139, 0, 0 } },
	{ "darksalmon", { 233, 150, 122 } }, { "darkseagreen", { 143, 188, 143 } },
	{ "darkslateblue", { 72, 61, 139 } }, { "darkslategray", { 47, 79, 79 } }, { "darkslategrey", { 47, 79, 79 } },
	{ "darkturquoise", { 0, 206, 209 } }, { "darkviolet", { 148, 0, 211 } }, { "deeppink", { 255, 20, 147 } },
	{ "deepskyblue", { 0, 191, 255 } }, { "dimgray", { 105, 105, 105 } }, { "dimgrey", { 105, 105, 105 } },
	{ "dodgerblue", { 30, 144, 255 } }, { "firebrick", { 178, 34, 34 } }, { "floralwhite", { 255, 250, 240 } },
	{ "forestgreen", { 34, 139, 34 } }, { "fuchsia", { 255, 0, 255 } }, { "gainsboro", { 220, 220, 220 } },
	{ "ghostwhite", { 248, 248, 255 } }, { "gold", { 255, 215, 0 } }, { "goldenrod", { 218, 165, 32 } },
	{ "gray", { 128, 128, 128 } }, { "green", { 0, 128, 0 } }, { "greenyellow", { 173, 255, 47 } },
	{ "grey", { 128, 128, 128 } }, { "honeydew", { 240, 255, 240 } }, { "hotpink", { 255, 105, 180 } },
	{ "indianred", { 205, 92, 92 } }, { "indigo", { 75, 0, 130 } }, { "ivory", { 255, 255, 240 } },
	{ "khaki", { 240, 230, 140 } }, { "lavender", { 230, 230, 250 } }, { "lavenderblush", { 255, 240, 245 } },
	{ "lawngreen", { 124, 252, 0 } }, { "lemonchiffon", { 255, 250, 205 } }, { "lightblue", { 173, 216, 230 } },
	{ "lightcoral", { 240, 128, 128 } }, { "lightcyan", { 224, 255, 255 } },
	{ "lightgoldenrodyellow", { 250, 250, 210 } }, { "lightgray", { 211, 211, 211 } },
	{ "lightgreen", { 144, 238, 144 } }, { "lightgrey", { 211, 211, 211 } }, { "lightpink", { 255, 182, 193 } },
	{ "lightsalmon", { 255, 160, 122 } }, { "lightseagreen", { 32, 178, 170 } },
	{ "lightskyblue", { 135, 206, 250 } }, { "lightslategray", { 119, 136, 153 } },
	{ "lightslategrey", { 119, 136, 153 } }, { "lightsteelblue", { 176, 196, 222 } },
	{ "lightyellow", { 255, 255, 224 } }, { "lime", { 0, 255, 0 } }, { "limegreen", { 50, 205, 50 } },
	{ "linen", { 250, 240, 230 } }, { "magenta", { 255, 0, 255 } }, { "maroon", { 128, 0, 0 } },
	{ "mediumaquamarine", { 102, 205, 170 } }, { "mediumblue", { 0, 0, 205 } },
	{ "mediumorchid", { 186, 85, 211 } }, { "mediumpurple", { 147, 112, 219 } },
	{ "mediumseagreen", { 60, 179, 113 } }, { "mediumslateblue", { 123, 104, 238 } },
	{ "mediumspringgreen", { 0, 250, 154 } }, { "mediumturquoise", { 72, 209, 204 } },
	{ "mediumvioletred", { 199, 21, 133 } }, { "midnightblue", { 25, 25, 112 } },
	{ "mintcream", { 245, 255, 250 } }, { "mistyrose", { 255, 228, 225 } }, { "moccasin", { 255, 228, 181 } },
	{ "navajowhite", { 255, 222, 173 } }, { "navy", { 0, 0, 128 } }, { "oldlace", { 253, 245, 230 } },
	{ "olive", { 128, 128, 0 } }, { "olivedrab", { 107, 142, 35 } }, { "orange", { 255, 165, 0 } },
	{ "orangered", { 255, 69, 0 } }, { "orchid", { 218, 112, 214 } }, { "palegoldenrod", { 238, 232, 170 } },
	{ "palegreen", { 152, 251, 152 } }, { "paleturquoise", { 175, 238, 238 } },
	{ "palevioletred", { 219, 112, 147 } }, { "papayawhip", { 255, 239, 213 } }, { "peachpuff", { 255, 218, 185 } },
	{ "peru", { 205, 133, 63 } }, { "pink", { 255, 192, 203 } }, { "plum", { 221, 160, 221 } },
	{ "powderblue", { 176, 224, 230 } }, { "purple", { 128, 0, 128 } }, { "rebeccapurple", { 102, 51, 153 } },
	{ "red", { 255, 0, 0 } }, { "rosybrown", { 188, 143, 143 } }, { "royalblue", { 65, 105, 225 } },
	{ "saddlebrown", { 139, 69, 19 } }, { "salmon", { 250, 128, 114 } }, { "sandybrown", { 244, 164, 96 } },
	{ "seagreen", { 46, 139, 87 } }, { "seashell", { 255, 245, 238 } }, { "sienna", { 160, 82, 45 } },
	{ "silver", { 192, 192, 192 } }, { "skyblue", { 135, 206, 235 } }, { "slateblue", { 106, 90, 205 } },
	{ "slategray", { 112, 128, 144 } }, { "slategrey", { 112, 128, 144 } }, { "snow", { 255, 250, 250 } },
	{ "springgreen", { 0, 255, 127 } }, { "steelblue", { 70, 130, 180 } }, { "tan", { 210, 180, 140 } },
	{ "teal", { 0, 128, 128 } }, { "thistle", { 216, 191, 216 } }, { "tomato", { 255, 99, 71 } },
	{ "turquoise", { 64, 224, 208 } }, { "violet", { 238, 130, 238 } }, { "wheat", { 245, 222, 179 } },
	{ "white", { 255, 255, 255 } }, { "whitesmoke", { 245, 245, 245 } }, { "yellow", { 255, 255, 0 } },
	{ "yellowgreen", { 154, 205, 50 } },
};

static int compareNamed(const void *key, const void *entry)
{
	return compareCase(key, entry);
}

/* the system colors (6.2), then the deprecated ones (appendix A) with what each stands for */
static const struct {
	char name[24];
	unsigned char means;	/* SXSystemColor */
} systemColors[] = {
	{ "AccentColor", SXSystemAccentColor }, { "AccentColorText", SXSystemAccentColorText },
	{ "ActiveText", SXSystemActiveText }, { "ButtonBorder", SXSystemButtonBorder }, { "ButtonFace", SXSystemButtonFace },
	{ "ButtonText", SXSystemButtonText }, { "Canvas", SXSystemCanvas }, { "CanvasText", SXSystemCanvasText },
	{ "Field", SXSystemField }, { "FieldText", SXSystemFieldText }, { "GrayText", SXSystemGrayText },
	{ "Highlight", SXSystemHighlight }, { "HighlightText", SXSystemHighlightText }, { "LinkText", SXSystemLinkText },
	{ "Mark", SXSystemMark }, { "MarkText", SXSystemMarkText }, { "SelectedItem", SXSystemSelectedItem },
	{ "SelectedItemText", SXSystemSelectedItemText }, { "VisitedText", SXSystemVisitedText },
	{ "ActiveBorder", SXSystemButtonBorder }, { "ActiveCaption", SXSystemCanvas }, { "AppWorkspace", SXSystemCanvas },
	{ "Background", SXSystemCanvas }, { "ButtonHighlight", SXSystemButtonFace }, { "ButtonShadow", SXSystemButtonFace },
	{ "CaptionText", SXSystemCanvasText }, { "InactiveBorder", SXSystemButtonBorder },
	{ "InactiveCaption", SXSystemCanvas }, { "InactiveCaptionText", SXSystemGrayText },
	{ "InfoBackground", SXSystemCanvas }, { "InfoText", SXSystemCanvasText }, { "Menu", SXSystemCanvas },
	{ "MenuText", SXSystemCanvasText }, { "Scrollbar", SXSystemCanvas }, { "ThreeDDarkShadow", SXSystemButtonBorder },
	{ "ThreeDFace", SXSystemButtonFace }, { "ThreeDHighlight", SXSystemButtonBorder },
	{ "ThreeDLightShadow", SXSystemButtonBorder }, { "ThreeDShadow", SXSystemButtonBorder },
	{ "Window", SXSystemCanvas }, { "WindowFrame", SXSystemButtonBorder }, { "WindowText", SXSystemCanvasText },
};

#define SYSTEM_COLOR_NAMES ((int)(sizeof(systemColors) / sizeof(systemColors[0])))

/* the predefined spaces of color(), by W_CSSColorSpace */
static const char spaceNames[W_CSSSpaceCount][16] = {
	"srgb", "srgb-linear", "display-p3", "a98-rgb", "prophoto-rgb", "rec2020", "xyz-d50", "xyz-d65",
};

SXSystemColor W_CSSSystemColorOf(const W_CSSColor *color)
{
	return (SXSystemColor)systemColors[color->system].means;
}

const char *W_CSSSystemColorName(int system)
{
	return system >= 0 && system < SYSTEM_COLOR_NAMES ? systemColors[system].name : NULL;
}

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

/* a number read: a value out of the doubles' range held to it */
static double finite(double v)
{
	if (isnan(v))
		return 0;
	return v > DBL_MAX ? DBL_MAX : v < -DBL_MAX ? -DBL_MAX : v;
}

static double clamp(double v, double low, double high)
{
	return v < low ? low : v > high ? high : v;
}

static int isNone(const W_CSSValue *v)
{
	return v->type == W_CSSIdent && equalCase(v->text, "none");
}

/* how a component may be written */
enum {
	AllowNumber = 1,
	AllowPercentage = 2,
	AllowAngle = 4,		/* a hue: an angle, or a number of degrees */
	AllowNone = 8
};

/* a component: *out its value (a percentage scaled so that 100% is hundred), *none when it is "none" */
static int readComponent(const W_CSSValue *v, int allowed, double hundred, double *out, int *none)
{
	static const struct {
		char unit[5];
		double degrees;
	} angles[] = { { "deg", 1 }, { "grad", 0.9 }, { "rad", 180 / M_PI }, { "turn", 360 } };

	*none = 0;
	*out = 0;
	if ((allowed & AllowNone) && isNone(v)) {
		*none = 1;
		return 1;
	}
	if (v->type == W_CSSNumber && (allowed & (AllowNumber | AllowAngle))) {
		*out = finite(v->number);
		return 1;
	}
	if (v->type == W_CSSPercentage && (allowed & AllowPercentage)) {
		*out = finite(v->number / 100 * hundred);
		return 1;
	}
	if (v->type == W_CSSDimension && (allowed & AllowAngle)) {
		for (size_t i = 0; i < sizeof(angles) / sizeof(angles[0]); i++) {
			if (equalCase(v->text, angles[i].unit)) {
				*out = finite(v->number * angles[i].degrees);
				return 1;
			}
		}
	}
	return 0;
}

/* <alpha-value>: a number or a percentage, held to 0 to 1 */
static int readAlpha(const W_CSSValue *v, int allowNone, W_CSSColor *color)
{
	double a;
	int none;

	if (!readComponent(v, AllowNumber | AllowPercentage | (allowNone ? AllowNone : 0), 1, &a, &none))
		return 0;
	color->alpha = none ? 0 : clamp(a, 0, 1);
	color->alphaNone = none;
	return 1;
}

/* a function's arguments, cut up: the legacy syntax's items between commas, or the modern syntax's components
 * and the alpha after "/" */
typedef struct {
	const W_CSSValue *items[W_CSS_MAX_COLOR_COMPONENTS + 2];
	int count;
	const W_CSSValue *alpha;
	int legacy;		/* separated by commas */
} Arguments;

static int splitArguments(const W_CSSValueList *args, Arguments *a)
{
	int commas = 0, slash = 0, expectItem = 1;

	memset(a, 0, sizeof(*a));
	for (int i = 0; i < args->count; i++)
		if (args->items[i].type == W_CSSComma)
			commas = 1;
	a->legacy = commas;
	for (int i = 0; i < args->count; i++) {
		const W_CSSValue *v = &args->items[i];

		if (v->type == W_CSSWhitespace)
			continue;
		if (commas) {
			if (v->type == W_CSSComma) {
				if (expectItem)
					return 0;
				expectItem = 1;
				continue;
			}
			if (!expectItem || a->count == W_CSS_MAX_COLOR_COMPONENTS + 2)
				return 0;
			a->items[a->count++] = v;
			expectItem = 0;
			continue;
		}
		if (v->type == W_CSSDelim && v->delim == '/') {
			if (slash)
				return 0;
			slash = 1;
			continue;
		}
		if (slash) {
			if (a->alpha)
				return 0;
			a->alpha = v;
			continue;
		}
		if (a->count == W_CSS_MAX_COLOR_COMPONENTS + 2)
			return 0;
		a->items[a->count++] = v;
	}
	if (commas && expectItem)
		return 0;	/* a comma at the end */
	return !slash || a->alpha;
}

static void setRGB(W_CSSColor *color, double r, double g, double b)
{
	color->type = W_CSSColorRGB;
	color->count = 3;
	color->components[0] = r;
	color->components[1] = g;
	color->components[2] = b;
}

/* hslToRgb() of 7.1 (hue in degrees, saturation and lightness 0 to 100), giving 0 to 1 */
static void hslToRGB(double hue, double saturation, double lightness, double rgb[3])
{
	static const int n[3] = { 0, 8, 4 };

	saturation /= 100;
	lightness /= 100;
	for (int i = 0; i < 3; i++) {
		double k = fmod(n[i] + hue / 30, 12), a = saturation * fmin(lightness, 1 - lightness);

		rgb[i] = lightness - a * fmax(-1, fmin(fmin(k - 3, 9 - k), 1));
	}
}

static double normalizeHue(double hue)
{
	hue = fmod(hue, 360);
	return hue < 0 ? hue + 360 : hue;
}

static int parseRGB(const Arguments *a, W_CSSColor *color)
{
	double c[3];
	int none[3];

	if (a->count != 3 && !(a->legacy && a->count == 4))
		return 0;
	if (a->legacy) {
		/* all numbers or all percentages */
		W_CSSValueType kind = a->items[0]->type;

		if (kind != W_CSSNumber && kind != W_CSSPercentage)
			return 0;
		for (int i = 0; i < 3; i++)
			if (a->items[i]->type != kind || !readComponent(a->items[i], AllowNumber | AllowPercentage, 255,
									    &c[i], &none[i]))
				return 0;
		color->alpha = 1;
		if (a->count == 4 && !readAlpha(a->items[3], 0, color))
			return 0;
	} else {
		for (int i = 0; i < 3; i++)
			if (!readComponent(a->items[i], AllowNumber | AllowPercentage | AllowNone, 255, &c[i], &none[i]))
				return 0;
		color->alpha = 1;
		if (a->alpha && !readAlpha(a->alpha, 1, color))
			return 0;
	}
	setRGB(color, clamp(c[0], 0, 255), clamp(c[1], 0, 255), clamp(c[2], 0, 255));
	return 1;
}

/* hsl() and hwb(): converted to sRGB as they are read (7, 8), "none" as zero */
static int parseHueFunction(const Arguments *a, int hwb, W_CSSColor *color)
{
	double c[3], rgb[3];
	int none[3];

	if (a->count != 3 && !(a->legacy && a->count == 4))
		return 0;
	if (a->legacy && hwb)
		return 0;
	if (!readComponent(a->items[0], AllowAngle | (a->legacy ? 0 : AllowNone), 0, &c[0], &none[0]))
		return 0;
	for (int i = 1; i < 3; i++)
		if (!readComponent(a->items[i], a->legacy ? AllowPercentage : AllowNumber | AllowPercentage | AllowNone, 100,
				   &c[i], &none[i]))
			return 0;
	color->alpha = 1;
	if (a->legacy ? a->count == 4 && !readAlpha(a->items[3], 0, color) : a->alpha && !readAlpha(a->alpha, 1, color))
		return 0;
	c[0] = normalizeHue(c[0]);
	if (hwb) {
		double white = c[1] / 100, black = c[2] / 100;

		if (white + black >= 1) {
			double gray = white / (white + black);

			rgb[0] = rgb[1] = rgb[2] = gray;
		} else {
			hslToRGB(c[0], 100, 50, rgb);
			for (int i = 0; i < 3; i++)
				rgb[i] = rgb[i] * (1 - white - black) + white;
		}
	} else {
		hslToRGB(c[0], fmax(c[1], 0), c[2], rgb);
	}
	/* in rgb()'s range, as an rgb() would be (a lightness past 0 or 100 goes past it) */
	setRGB(color, clamp(rgb[0] * 255, 0, 255), clamp(rgb[1] * 255, 0, 255), clamp(rgb[2] * 255, 0, 255));
	return 1;
}

/* the modern syntax's components, each allowed as given, with a percentage's hundred */
static int readModern(const Arguments *a, int first, int count, const int *allowed, const double *hundred,
		      W_CSSColor *color)
{
	if (a->legacy || a->count - first != count)
		return 0;
	color->count = count;
	for (int i = 0; i < count; i++) {
		int none;

		if (!readComponent(a->items[first + i], allowed[i] | AllowNone, hundred[i], &color->components[i], &none))
			return 0;
		if (none)
			color->none |= 1u << i;
	}
	color->alpha = 1;
	return !a->alpha || readAlpha(a->alpha, 1, color);
}

/* lab(), lch(), oklab(), oklch() (9): the reference ranges percentages refer to */
static int parseLabLike(const Arguments *a, W_CSSColorType type, W_CSSColor *color)
{
	static const int rectangular[3] = { AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
					    AllowNumber | AllowPercentage };
	static const int polar[3] = { AllowNumber | AllowPercentage, AllowNumber | AllowPercentage, AllowAngle };
	static const double lab[3] = { 100, 125, 125 }, lch[3] = { 100, 150, 0 }, oklab[3] = { 1, 0.4, 0.4 },
			    oklch[3] = { 1, 0.4, 0 };
	int isPolar = type == W_CSSColorLCH || type == W_CSSColorOklch;
	const double *hundred = type == W_CSSColorLab ? lab : type == W_CSSColorLCH ? lch
				: type == W_CSSColorOklab ? oklab : oklch;

	color->type = type;
	if (!readModern(a, 0, 3, isPolar ? polar : rectangular, hundred, color))
		return 0;
	if (isPolar && !(color->none & 4))
		color->components[2] = normalizeHue(color->components[2]);
	return 1;
}

/* color(): a predefined space, or an @color-profile's (Color 5) */
static int parseColorFunction(const Arguments *a, W_CSSColor *color)
{
	static const int any[W_CSS_MAX_COLOR_COMPONENTS] = {
		AllowNumber | AllowPercentage, AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
		AllowNumber | AllowPercentage, AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
		AllowNumber | AllowPercentage, AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
		AllowNumber | AllowPercentage, AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
		AllowNumber | AllowPercentage, AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
	};
	static const double one[W_CSS_MAX_COLOR_COMPONENTS] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
	const W_CSSValue *space = a->count ? a->items[0] : NULL;

	if (a->legacy || space == NULL || space->type != W_CSSIdent)
		return 0;
	if (space->text[0] == '-' && space->text[1] == '-') {
		if (a->count < 2 || a->count - 1 > W_CSS_MAX_COLOR_COMPONENTS)
			return 0;
		color->type = W_CSSColorProfile;
		color->profile = SX_Strdup(space->text);
		return readModern(a, 1, a->count - 1, any, one, color);
	}
	color->type = W_CSSColorPredefined;
	if (equalCase(space->text, "xyz")) {
		color->space = W_CSSSpaceXYZD65;	/* "xyz" is xyz-d65 */
	} else {
		int i;

		for (i = 0; i < W_CSSSpaceCount; i++)
			if (equalCase(space->text, spaceNames[i]))
				break;
		if (i == W_CSSSpaceCount)
			return 0;
		color->space = (W_CSSColorSpace)i;
	}
	return readModern(a, 1, 3, any, one, color);
}

/* device-cmyk() (Color 5, 13): components held to 0 to 1 */
static int parseDeviceCMYK(const Arguments *a, W_CSSColor *color)
{
	static const int allowed[4] = { AllowNumber | AllowPercentage, AllowNumber | AllowPercentage,
					AllowNumber | AllowPercentage, AllowNumber | AllowPercentage };
	static const double one[4] = { 1, 1, 1, 1 };

	color->type = W_CSSColorDeviceCMYK;
	if (a->legacy) {
		/* four numbers, nothing else */
		if (a->count != 4)
			return 0;
		color->count = 4;
		color->alpha = 1;
		for (int i = 0; i < 4; i++) {
			if (a->items[i]->type != W_CSSNumber)
				return 0;
			color->components[i] = finite(a->items[i]->number);
		}
	} else if (!readModern(a, 0, 4, allowed, one, color)) {
		return 0;
	}
	for (int i = 0; i < 4; i++)
		color->components[i] = clamp(color->components[i], 0, 1);
	return 1;
}

/* light-dark(): two colors separated by a comma */
static int parseLightDark(const W_CSSValueList *args, W_CSSColor *color)
{
	int comma = -1;
	W_CSSValueList first, second;

	for (int i = 0; i < args->count; i++) {
		if (args->items[i].type == W_CSSComma) {
			if (comma >= 0)
				return 0;
			comma = i;
		}
	}
	if (comma < 0)
		return 0;
	first = (W_CSSValueList){ args->items, comma, comma };
	second = (W_CSSValueList){ args->items + comma + 1, args->count - comma - 1, args->count - comma - 1 };
	color->type = W_CSSColorLightDark;
	color->light = SX_Alloc(sizeof(W_CSSColor));
	color->dark = SX_Alloc(sizeof(W_CSSColor));
	return W_ParseCSSColor(&first, color->light) && W_ParseCSSColor(&second, color->dark);
}

static int hexDigit(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	c = lowerASCII(c);
	return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* #rgb, #rgba, #rrggbb, #rrggbbaa (5.2) */
static int parseHex(const char *text, W_CSSColor *color)
{
	size_t n = strlen(text);
	int digits[8], wide = n > 4;
	double c[4] = { 0, 0, 0, 255 };

	if (n != 3 && n != 4 && n != 6 && n != 8)
		return 0;
	for (size_t i = 0; i < n; i++)
		if ((digits[i] = hexDigit((unsigned char)text[i])) < 0)
			return 0;
	for (size_t i = 0; i < n / (wide ? 2 : 1); i++)
		c[i] = wide ? digits[2 * i] * 16 + digits[2 * i + 1] : digits[i] * 17;
	setRGB(color, c[0], c[1], c[2]);
	color->alpha = c[3] / 255;
	return 1;
}

int W_CSSNamedColor(const char *name, unsigned char rgb[3])
{
	const void *found = bsearch(name, namedColors, sizeof(namedColors) / sizeof(namedColors[0]),
				    sizeof(namedColors[0]), compareNamed);

	if (found == NULL)
		return 0;
	memcpy(rgb, namedColors[(const char (*)[sizeof(namedColors[0])])found
				- (const char (*)[sizeof(namedColors[0])])namedColors].rgb, 3);
	return 1;
}

static int parseKeyword(const char *name, W_CSSColor *color)
{
	const void *found;

	color->alpha = 1;
	if (equalCase(name, "transparent")) {
		setRGB(color, 0, 0, 0);
		color->alpha = 0;
		return 1;
	}
	if (equalCase(name, "currentcolor")) {
		color->type = W_CSSColorCurrent;
		return 1;
	}
	found = bsearch(name, namedColors, sizeof(namedColors) / sizeof(namedColors[0]), sizeof(namedColors[0]),
			compareNamed);
	if (found) {
		const unsigned char *rgb = namedColors[(const char (*)[sizeof(namedColors[0])])found -
						      (const char (*)[sizeof(namedColors[0])])namedColors].rgb;

		setRGB(color, rgb[0], rgb[1], rgb[2]);
		return 1;
	}
	for (int i = 0; i < SYSTEM_COLOR_NAMES; i++) {
		if (equalCase(name, systemColors[i].name)) {
			color->type = W_CSSColorSystem;
			color->system = i;
			return 1;
		}
	}
	return 0;
}

int W_ParseCSSColorValue(const W_CSSValue *v, W_CSSColor *color)
{
	Arguments a;
	int ok = 0;

	memset(color, 0, sizeof(*color));
	if (v->type == W_CSSIdent)
		ok = parseKeyword(v->text, color);
	else if (v->type == W_CSSHash)
		ok = parseHex(v->text, color);
	else if (v->type == W_CSSFunction) {
		const char *name = v->text;

		if (equalCase(name, "light-dark"))
			ok = parseLightDark(&v->values, color);
		else if (!splitArguments(&v->values, &a))
			ok = 0;
		else if (equalCase(name, "rgb") || equalCase(name, "rgba"))
			ok = parseRGB(&a, color);
		else if (equalCase(name, "hsl") || equalCase(name, "hsla"))
			ok = parseHueFunction(&a, 0, color);
		else if (equalCase(name, "hwb"))
			ok = parseHueFunction(&a, 1, color);
		else if (equalCase(name, "lab"))
			ok = parseLabLike(&a, W_CSSColorLab, color);
		else if (equalCase(name, "lch"))
			ok = parseLabLike(&a, W_CSSColorLCH, color);
		else if (equalCase(name, "oklab"))
			ok = parseLabLike(&a, W_CSSColorOklab, color);
		else if (equalCase(name, "oklch"))
			ok = parseLabLike(&a, W_CSSColorOklch, color);
		else if (equalCase(name, "color"))
			ok = parseColorFunction(&a, color);
		else if (equalCase(name, "device-cmyk"))
			ok = parseDeviceCMYK(&a, color);
	}
	if (!ok) {
		W_FreeCSSColor(color);
		return 0;
	}
	return 1;
}

int W_ParseCSSColor(const W_CSSValueList *values, W_CSSColor *color)
{
	const W_CSSValue *one = NULL;

	memset(color, 0, sizeof(*color));
	for (int i = 0; i < values->count; i++) {
		if (values->items[i].type == W_CSSWhitespace)
			continue;
		if (one)
			return 0;
		one = &values->items[i];
	}
	return one && W_ParseCSSColorValue(one, color);
}

int W_ParseCSSColorText(const char *text, W_CSSColor *color)
{
	W_CSSSource *source = W_NewCSSSource(text, strlen(text));
	W_CSSValueList values = { 0 };
	int ok;

	W_ParseCSSComponentValues(source, &values);
	ok = W_ParseCSSColor(&values, color);
	W_FreeCSSValues(&values);
	W_FreeCSSSource(source);
	return ok;
}

void W_FreeCSSColor(W_CSSColor *color)
{
	SX_Free(color->profile);
	if (color->light) {
		W_FreeCSSColor(color->light);
		SX_Free(color->light);
	}
	if (color->dark) {
		W_FreeCSSColor(color->dark);
		SX_Free(color->dark);
	}
	memset(color, 0, sizeof(*color));
}

void W_CopyCSSColor(W_CSSColor *to, const W_CSSColor *from)
{
	*to = *from;
	to->profile = from->profile ? SX_Strdup(from->profile) : NULL;
	if (from->light) {
		to->light = SX_Alloc(sizeof(W_CSSColor));
		W_CopyCSSColor(to->light, from->light);
	}
	if (from->dark) {
		to->dark = SX_Alloc(sizeof(W_CSSColor));
		W_CopyCSSColor(to->dark, from->dark);
	}
}

/* ------------------------------------------------------------------ */
/* Writing back (15)                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
	char *s;
	size_t length, capacity;
} Text;

static void add(Text *t, const char *s)
{
	size_t n = strlen(s);

	if (t->length + n + 1 > t->capacity) {
		t->capacity = t->capacity ? t->capacity : 64;
		while (t->length + n + 1 > t->capacity)
			t->capacity *= 2;
		t->s = SX_Realloc(t->s, t->capacity);
	}
	memcpy(t->s + t->length, s, n + 1);
	t->length += n;
}

/* the decimals a number is written with: six, as browsers do (15 asks for at least that precision) */
#define NUMBER_SCALE 1e6

/* a number: rounded to six decimals, halves away from zero, without the zeros after its last digit */
static void addNumber(Text *t, double v)
{
	char number[DBL_MAX_10_EXP + 16];
	char *end;
	double scaled = v * NUMBER_SCALE;

	/* rounded in the scaled value, where a half written in decimals is one (printf's would see 42.49893749999...) */
	if (fabs(scaled) < 1 / DBL_EPSILON)
		v = round(scaled) / NUMBER_SCALE;
	snprintf(number, sizeof(number), "%.6f", v);
	end = number + strlen(number) - 1;
	while (*end == '0')
		*end-- = 0;
	if (*end == '.')
		*end = 0;
	add(t, strcmp(number, "-0") == 0 ? "0" : number);
}

static void addComponent(Text *t, const W_CSSColor *color, int i)
{
	if (color->none & (1u << i))
		add(t, "none");
	else
		addNumber(t, color->components[i]);
}

static void writeColor(Text *t, const W_CSSColor *color);

/* the modern syntax: the function's opening (and a space's name), the components separated by spaces, the alpha
 * after "/" when it is not 1 */
static void writeModern(Text *t, const char *opening, const char *space, const W_CSSColor *color)
{
	add(t, opening);
	if (space)
		add(t, space);
	for (int i = 0; i < color->count; i++) {
		if (space || i)
			add(t, " ");
		addComponent(t, color, i);
	}
	if (color->alphaNone)
		add(t, " / none");
	else if (color->alpha != 1) {
		add(t, " / ");
		addNumber(t, color->alpha);
	}
	add(t, ")");
}

static void writeColor(Text *t, const W_CSSColor *color)
{
	static const char labNames[][8] = { "lab(", "lch(", "oklab(", "oklch(" };
	char lower[24];

	switch (color->type) {
	case W_CSSColorRGB:
		add(t, color->alpha == 1 ? "rgb(" : "rgba(");
		for (int i = 0; i < 3; i++) {
			if (i)
				add(t, ", ");
			addNumber(t, color->components[i]);
		}
		if (color->alpha != 1) {
			add(t, ", ");
			addNumber(t, color->alpha);
		}
		add(t, ")");
		break;
	case W_CSSColorLab:
	case W_CSSColorLCH:
	case W_CSSColorOklab:
	case W_CSSColorOklch:
		writeModern(t, labNames[color->type - W_CSSColorLab], NULL, color);
		break;
	case W_CSSColorPredefined:
		writeModern(t, "color(", spaceNames[color->space], color);
		break;
	case W_CSSColorProfile:
		writeModern(t, "color(", color->profile, color);
		break;
	case W_CSSColorDeviceCMYK:
		writeModern(t, "device-cmyk(", NULL, color);	/* Color 5, 13.3 */
		break;
	case W_CSSColorCurrent:
		add(t, "currentcolor");
		break;
	case W_CSSColorSystem:
		snprintf(lower, sizeof(lower), "%s", systemColors[color->system].name);
		for (char *c = lower; *c; c++)
			*c = (char)lowerASCII((unsigned char)*c);
		add(t, lower);
		break;
	case W_CSSColorLightDark:
		add(t, "light-dark(");
		writeColor(t, color->light);
		add(t, ", ");
		writeColor(t, color->dark);
		add(t, ")");
		break;
	}
}

char *W_CSSColorText(const W_CSSColor *color)
{
	Text t = { 0 };

	add(&t, "");
	writeColor(&t, color);
	return t.s;
}

/* ------------------------------------------------------------------ */
/* To sRGB (18, 13.2)                                                 */
/* ------------------------------------------------------------------ */

typedef double Matrix[3][3];

static void multiply(const Matrix m, const double in[3], double out[3])
{
	double r[3];

	for (int i = 0; i < 3; i++)
		r[i] = m[i][0] * in[0] + m[i][1] * in[1] + m[i][2] * in[2];
	memcpy(out, r, sizeof(r));
}

/* the white points (18): D50 and D65 by their chromaticities */
#define D50_X (0.3457 / 0.3585)
#define D50_Z ((1.0 - 0.3457 - 0.3585) / 0.3585)

/* the linear-light spaces to XYZ, and back (18) */
static const Matrix linearSRGBToXYZ = {
	{ 506752.0 / 1228815, 87881.0 / 245763, 12673.0 / 70218 },
	{ 87098.0 / 409605, 175762.0 / 245763, 12673.0 / 175545 },
	{ 7918.0 / 409605, 87881.0 / 737289, 1001167.0 / 1053270 },
};

static const Matrix xyzToLinearSRGB = {
	{ 12831.0 / 3959, -329.0 / 214, -1974.0 / 3959 },
	{ -851781.0 / 878810, 1648619.0 / 878810, 36519.0 / 878810 },
	{ 705.0 / 12673, -2585.0 / 12673, 705.0 / 667 },
};

static const Matrix linearP3ToXYZ = {
	{ 608311.0 / 1250200, 189793.0 / 714400, 198249.0 / 1000160 },
	{ 35783.0 / 156275, 247089.0 / 357200, 198249.0 / 2500400 },
	{ 0, 32229.0 / 714400, 5220557.0 / 5000800 },
};

static const Matrix linearProPhotoToXYZ = {	/* to D50 */
	{ 0.79776664490064230, 0.13518129740053308, 0.03134773412839220 },
	{ 0.28807482881940130, 0.71183523424187300, 0.00008993693872564 },
	{ 0.00000000000000000, 0.00000000000000000, 0.82510460251046020 },
};

static const Matrix linearA98ToXYZ = {
	{ 573536.0 / 994567, 263643.0 / 1420810, 187206.0 / 994567 },
	{ 591459.0 / 1989134, 6239551.0 / 9945670, 374412.0 / 4972835 },
	{ 53769.0 / 1989134, 351524.0 / 4972835, 4929758.0 / 4972835 },
};

static const Matrix linearRec2020ToXYZ = {
	{ 63426534.0 / 99577255, 20160776.0 / 139408157, 47086771.0 / 278816314 },
	{ 26158966.0 / 99577255, 472592308.0 / 697040785, 8267143.0 / 139408157 },
	{ 0, 19567812.0 / 697040785, 295819943.0 / 278816314 },
};

/* Bradford chromatic adaptation, D50 to D65 */
static const Matrix d50ToD65 = {
	{ 0.955473421488075, -0.02309845494876471, 0.06325924320057072 },
	{ -0.0283697093338637, 1.0099953980813041, 0.021041441191917323 },
	{ 0.012314014864481998, -0.020507649298898964, 1.330365926242124 },
};

/* OKLab (9.2): XYZ (D65) to LMS, LMS to OKLab, and back */
static const Matrix xyzToLMS = {
	{ 0.8190224379967030, 0.3619062600528904, -0.1288737815209879 },
	{ 0.0329836539323885, 0.9292868615863434, 0.0361446663506424 },
	{ 0.0481771893596242, 0.2642395317527308, 0.6335478284694309 },
};

static const Matrix lmsToOklab = {
	{ 0.2104542683093140, 0.7936177747023054, -0.0040720430116193 },
	{ 1.9779985324311684, -2.4285922420485799, 0.4505937096174110 },
	{ 0.0259040424655478, 0.7827717124575296, -0.8086757549230774 },
};

static const Matrix lmsToXYZ = {
	{ 1.2268798758459243, -0.5578149944602171, 0.2813910456659647 },
	{ -0.0405757452148008, 1.1122868032803170, -0.0717110580655164 },
	{ -0.0763729366746601, -0.4214933324022432, 1.5869240198367816 },
};

static const Matrix oklabToLMS = {
	{ 1.0000000000000000, 0.3963377773761749, 0.2158037573099136 },
	{ 1.0000000000000000, -0.1055613458156586, -0.0638541728258133 },
	{ 1.0000000000000000, -0.0894841775298119, -1.2914855480194092 },
};

/* the transfer functions, applied to the sign and the magnitude */
static double sRGBToLinear(double v)
{
	double a = fabs(v);

	return a <= 0.04045 ? v / 12.92 : copysign(pow((a + 0.055) / 1.055, 2.4), v);
}

static double linearToSRGB(double v)
{
	double a = fabs(v);

	return a > 0.0031308 ? copysign(1.055 * pow(a, 1 / 2.4) - 0.055, v) : 12.92 * v;
}

static double proPhotoToLinear(double v)
{
	double a = fabs(v);

	return a <= 16.0 / 512 ? v / 16 : copysign(pow(a, 1.8), v);
}

static double a98ToLinear(double v)
{
	return copysign(pow(fabs(v), 563.0 / 256), v);
}

static double rec2020ToLinear(double v)
{
	return copysign(pow(fabs(v), 2.4), v);
}

static void labToXYZ(const double lab[3], double xyz[3])
{
	const double kappa = 24389.0 / 27, epsilon = 216.0 / 24389;
	double f1 = (lab[0] + 16) / 116, f0 = f1 + lab[1] / 500, f2 = f1 - lab[2] / 200;

	xyz[0] = (f0 * f0 * f0 > epsilon ? f0 * f0 * f0 : (116 * f0 - 16) / kappa) * D50_X;
	xyz[1] = lab[0] > kappa * epsilon ? f1 * f1 * f1 : lab[0] / kappa;
	xyz[2] = (f2 * f2 * f2 > epsilon ? f2 * f2 * f2 : (116 * f2 - 16) / kappa) * D50_Z;
}

static void oklabToXYZ(const double lab[3], double xyz[3])
{
	double lms[3];

	multiply(oklabToLMS, lab, lms);
	for (int i = 0; i < 3; i++)
		lms[i] = lms[i] * lms[i] * lms[i];
	multiply(lmsToXYZ, lms, xyz);
}

static void xyzToOklab(const double xyz[3], double lab[3])
{
	double lms[3];

	multiply(xyzToLMS, xyz, lms);
	for (int i = 0; i < 3; i++)
		lms[i] = cbrt(lms[i]);
	multiply(lmsToOklab, lms, lab);
}

static void polarToRectangular(const double lch[3], double lab[3])
{
	double h = lch[2] * M_PI / 180;

	lab[0] = lch[0];
	lab[1] = lch[1] * cos(h);
	lab[2] = lch[1] * sin(h);
}

/* the color's components ("none" as zero) in XYZ with the D65 white; 0 for a color of no space */
static int toXYZ(const W_CSSColor *color, double xyz[3])
{
	double c[3], lab[3];

	for (int i = 0; i < 3; i++)
		c[i] = color->none & (1u << i) ? 0 : color->components[i];
	switch (color->type) {
	case W_CSSColorRGB:
		for (int i = 0; i < 3; i++)
			c[i] = sRGBToLinear(c[i] / 255);
		multiply(linearSRGBToXYZ, c, xyz);
		return 1;
	case W_CSSColorLab:
	case W_CSSColorLCH:
		if (color->type == W_CSSColorLCH)
			polarToRectangular(c, lab);
		else
			memcpy(lab, c, sizeof(lab));
		labToXYZ(lab, xyz);
		multiply(d50ToD65, xyz, xyz);
		return 1;
	case W_CSSColorOklab:
	case W_CSSColorOklch:
		if (color->type == W_CSSColorOklch)
			polarToRectangular(c, lab);
		else
			memcpy(lab, c, sizeof(lab));
		oklabToXYZ(lab, xyz);
		return 1;
	case W_CSSColorPredefined:
		switch (color->space) {
		case W_CSSSpaceSRGB:
		case W_CSSSpaceDisplayP3:
			for (int i = 0; i < 3; i++)
				c[i] = sRGBToLinear(c[i]);	/* display-p3 has sRGB's transfer function */
			break;
		case W_CSSSpaceProPhotoRGB:
			for (int i = 0; i < 3; i++)
				c[i] = proPhotoToLinear(c[i]);
			break;
		case W_CSSSpaceA98RGB:
			for (int i = 0; i < 3; i++)
				c[i] = a98ToLinear(c[i]);
			break;
		case W_CSSSpaceRec2020:
			for (int i = 0; i < 3; i++)
				c[i] = rec2020ToLinear(c[i]);
			break;
		default:
			break;
		}
		switch (color->space) {
		case W_CSSSpaceSRGB:
		case W_CSSSpaceSRGBLinear: multiply(linearSRGBToXYZ, c, xyz); break;
		case W_CSSSpaceDisplayP3: multiply(linearP3ToXYZ, c, xyz); break;
		case W_CSSSpaceA98RGB: multiply(linearA98ToXYZ, c, xyz); break;
		case W_CSSSpaceRec2020: multiply(linearRec2020ToXYZ, c, xyz); break;
		case W_CSSSpaceProPhotoRGB:
			multiply(linearProPhotoToXYZ, c, xyz);
			multiply(d50ToD65, xyz, xyz);
			break;
		case W_CSSSpaceXYZD50: multiply(d50ToD65, c, xyz); break;
		default: memcpy(xyz, c, sizeof(c)); break;
		}
		return 1;
	default:
		return 0;
	}
}

static void xyzToSRGB(const double xyz[3], double rgb[3])
{
	multiply(xyzToLinearSRGB, xyz, rgb);
	for (int i = 0; i < 3; i++)
		rgb[i] = linearToSRGB(rgb[i]);
}

static void oklchToSRGB(const double lch[3], double rgb[3])
{
	double lab[3], xyz[3];

	polarToRectangular(lch, lab);
	oklabToXYZ(lab, xyz);
	xyzToSRGB(xyz, rgb);
}

static int inGamut(const double rgb[3])
{
	/* a rounding error's worth past the edges is in it */
	const double tolerance = 1e-6;

	for (int i = 0; i < 3; i++)
		if (!(rgb[i] >= -tolerance && rgb[i] <= 1 + tolerance))
			return 0;
	return 1;
}

static void clip(const double in[3], double out[3])
{
	for (int i = 0; i < 3; i++)
		out[i] = isnan(in[i]) ? 0 : clamp(in[i], 0, 1);
}

/* deltaEOK (13.2.1): the distance of two sRGB colors in OKLab */
static double deltaEOK(const double rgb[3], const double lch[3])
{
	double lin[3], xyz[3], a[3], b[3], d = 0;

	for (int i = 0; i < 3; i++)
		lin[i] = sRGBToLinear(rgb[i]);
	multiply(linearSRGBToXYZ, lin, xyz);
	xyzToOklab(xyz, a);
	polarToRectangular(lch, b);
	for (int i = 0; i < 3; i++)
		d += (a[i] - b[i]) * (a[i] - b[i]);
	return sqrt(d);
}

/*
 * CSS gamut mapping to an RGB destination (13.2.2): the chroma of the
 * color in OKLCh lowered, by bisection, until clipping it changes it by
 * less than a just noticeable difference.
 */
#define GAMUT_JND 0.02
#define GAMUT_EPSILON 0.0001

static void gamutMap(const double xyz[3], double rgb[3])
{
	double lab[3], lch[3], current[3], clipped[3], low = 0, high;
	int lowInGamut = 1;

	xyzToSRGB(xyz, rgb);
	if (inGamut(rgb)) {
		clip(rgb, rgb);
		return;
	}
	xyzToOklab(xyz, lab);
	lch[0] = lab[0];
	lch[1] = sqrt(lab[1] * lab[1] + lab[2] * lab[2]);
	lch[2] = atan2(lab[2], lab[1]) * 180 / M_PI;
	if (!(lch[0] < 1)) {
		rgb[0] = rgb[1] = rgb[2] = 1;
		return;
	}
	if (!(lch[0] > 0)) {
		rgb[0] = rgb[1] = rgb[2] = 0;
		return;
	}
	memcpy(current, lch, sizeof(current));
	oklchToSRGB(current, rgb);
	clip(rgb, clipped);
	if (deltaEOK(clipped, current) < GAMUT_JND) {
		memcpy(rgb, clipped, sizeof(clipped));
		return;
	}
	high = lch[1];
	while (high - low > GAMUT_EPSILON) {
		double e;

		current[1] = (low + high) / 2;
		oklchToSRGB(current, rgb);
		if (lowInGamut && inGamut(rgb)) {
			low = current[1];
			continue;
		}
		clip(rgb, clipped);
		e = deltaEOK(clipped, current);
		if (e < GAMUT_JND) {
			if (GAMUT_JND - e < GAMUT_EPSILON)
				break;
			lowInGamut = 0;
			low = current[1];
		} else {
			high = current[1];
		}
	}
	oklchToSRGB(current, rgb);
	clip(rgb, rgb);
}

int W_CSSColorToSRGB(const W_CSSColor *color, const W_CSSColorContext *context, double rgba[4])
{
	double xyz[3];

	switch (color->type) {
	case W_CSSColorCurrent:
		memcpy(rgba, context->currentColor, sizeof(double) * 4);
		return 1;
	case W_CSSColorSystem:
		return context->systemColor && context->systemColor(context->data, W_CSSSystemColorOf(color), rgba);
	case W_CSSColorLightDark:
		return W_CSSColorToSRGB(context->dark ? color->dark : color->light, context, rgba);
	case W_CSSColorProfile:
		return 0;	/* @color-profile is not read: its space is unknown */
	case W_CSSColorDeviceCMYK:
		/* without a profile, the naive conversion (Color 5, 13.1) */
		for (int i = 0; i < 3; i++) {
			double c = color->none & (1u << i) ? 0 : color->components[i];
			double k = color->none & 8 ? 0 : color->components[3];

			rgba[i] = 1 - fmin(1, c * (1 - k) + k);
		}
		break;
	default:
		if (!toXYZ(color, xyz))
			return 0;
		gamutMap(xyz, rgba);
		break;
	}
	rgba[3] = color->alphaNone ? 0 : color->alpha;
	return 1;
}
