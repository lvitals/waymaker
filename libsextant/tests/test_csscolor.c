/*
 * test_csscolor.c -- the <color> of CSS (csscolor.c) against the color
 * files of css-parsing-tests, and the conversions to sRGB
 *
 * tests/data/css-parsing-tests holds the color_*.json files of
 * css-parsing-tests (Simon Sapin; CC0: tests/data/css-parsing-tests/
 * LICENSE): each is a JSON array of colors' texts, each followed by null
 * when it is not a <color>, or by the color written back as Color 4 does
 * (15). In color_functions_5.json a light-dark() is followed by its two
 * colors, written back, a color of the legacy syntaxes as color(srgb ...)
 * (its sRGB from 0 to 1): what each of them is once computed. The
 * suite's numbers are rounded up by a ten-millionth before their sixth
 * decimal is taken: they are compared to the last decimal. The suite
 * writes device-cmyk() back as color(device-cmyk ...), as a draft of
 * Color 5 did; it is device-cmyk(...) now (13.3), and read so.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "json.h"
#include "csscolorP.h"

#include <stdlib.h>
#include <string.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TESTS_DIRECTORY "tests/data/css-parsing-tests"
#define SHOWN_FAILURES 10

static const char colorFiles[][32] = {
	"color_hexadecimal_3.json", "color_hexadecimal_4.json", "color_keywords_3.json", "color_keywords_4.json",
	"color_hsl_3.json", "color_hsl_4.json", "color_hwb_4.json", "color_lab_4.json", "color_lch_4.json",
	"color_oklab_4.json", "color_oklch_4.json", "color_function_4.json", "color_functions_5.json",
};

/* a color of light-dark() written back computed: the legacy syntaxes as color(srgb ...) */
static char *computedText(const W_CSSColor *c)
{
	W_CSSColor srgb;
	char *text;

	if (c->type != W_CSSColorRGB)
		return W_CSSColorText(c);
	W_CopyCSSColor(&srgb, c);
	srgb.type = W_CSSColorPredefined;
	srgb.space = W_CSSSpaceSRGB;
	for (int i = 0; i < 3; i++)
		srgb.components[i] /= 255;
	text = W_CSSColorText(&srgb);
	W_FreeCSSColor(&srgb);
	return text;
}

/* the expected text and the one written back the same, their numbers equal to the last decimal: the suite rounds
 * v + 0.0000001 to six decimals (its generate_color_json.py), the module v itself */
#define LAST_DECIMAL 1.5e-6

/* device-cmyk() as the suite writes it back, and as Color 5 does now (13.3) */
#define CMYK_BEFORE "color(device-cmyk "
#define CMYK_NOW "device-cmyk("

static int sameText(const Json *expected, const char *got)
{
	const char *e;

	if (expected->type == JSON_NULL)
		return got == NULL;
	if (got == NULL || expected->type != JSON_STRING)
		return 0;
	e = expected->string;
	if (strncmp(e, CMYK_BEFORE, strlen(CMYK_BEFORE)) == 0) {
		if (strncmp(got, CMYK_NOW, strlen(CMYK_NOW)))
			return 0;
		e += strlen(CMYK_BEFORE);
		got += strlen(CMYK_NOW);
	}
	while (*e && *got) {
		if ((*e == '-' || (*e >= '0' && *e <= '9')) && (*got == '-' || (*got >= '0' && *got <= '9'))) {
			char *ee, *ge;
			double a = strtod(e, &ee), b = strtod(got, &ge);

			if (ee != e && ge != got) {
				if (fabs(a - b) > LAST_DECIMAL)
					return 0;
				e = ee;
				got = ge;
				continue;
			}
		}
		if (*e++ != *got++)
			return 0;
	}
	return *e == *got;
}

static void runFile(const char *file, int *cases, int *failed)
{
	char path[1024];
	FILE *f;
	long size;
	char *text;
	Json *root;

	snprintf(path, sizeof(path), "%s/%s", TESTS_DIRECTORY, file);
	f = fopen(path, "rb");
	CHECK(f != NULL);
	if (f == NULL)
		return;
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	text = malloc((size_t)size + 1);
	text[fread(text, 1, (size_t)size, f)] = 0;
	fclose(f);
	root = jsonParse(text);
	CHECK(root->type == JSON_ARRAY && root->count % 2 == 0);
	for (int i = 0; i + 1 < root->count; i += 2) {
		const Json *input = root->items[i], *expected = root->items[i + 1];
		W_CSSColor color;
		char *got[2] = { NULL, NULL };
		int ok = W_ParseCSSColorText(input->string, &color), pass;

		if (expected->type == JSON_ARRAY) {
			/* light-dark(): each color, null when the whole is not a color */
			if (ok && color.type == W_CSSColorLightDark) {
				got[0] = computedText(color.light);
				got[1] = computedText(color.dark);
			}
			pass = expected->count == 2 && sameText(expected->items[0], got[0]) &&
			       sameText(expected->items[1], got[1]);
		} else {
			if (ok)
				got[0] = W_CSSColorText(&color);
			pass = sameText(expected, got[0]);
		}
		(*cases)++;
		if (!pass && (*failed)++ < SHOWN_FAILURES)
			fprintf(stderr, "  %s: \"%s\" gave %s / %s\n", file, input->string, got[0] ? got[0] : "null",
				got[1] ? got[1] : "-");
		free(got[0]);
		free(got[1]);
		if (ok)
			W_FreeCSSColor(&color);
	}
	jsonFree(root);
	free(text);
}

static void testSuite(void)
{
	int cases = 0, failed = 0;

	for (size_t i = 0; i < sizeof(colorFiles) / sizeof(colorFiles[0]); i++)
		runFile(colorFiles[i], &cases, &failed);
	printf("  css-parsing-tests colors: %d/%d\n", cases - failed, cases);
	CHECK_INT(failed, 0);
	CHECK(cases > 7000);
}

/* ------------------------------------------------------------------ */
/* Cases of our own                                                   */
/* ------------------------------------------------------------------ */

static void checkText(const char *in, const char *out)
{
	W_CSSColor c;
	char *text = NULL;

	if (W_ParseCSSColorText(in, &c)) {
		text = W_CSSColorText(&c);
		W_FreeCSSColor(&c);
	}
	CHECK_STR(text, out);
	if ((text == NULL) != (out == NULL) || (text && strcmp(text, out)))
		fprintf(stderr, "    for \"%s\"\n", in);
	free(text);
}

static void testSyntax(void)
{
	checkText("RGB(1 2 3 / 50%)", "rgba(1, 2, 3, 0.5)");
	checkText("rgba(1 2 3)", "rgb(1, 2, 3)");
	checkText("rgb(none 2 3)", "rgb(0, 2, 3)");
	checkText("rgb(10% 20 30)", "rgb(25.5, 20, 30)");	/* modern: numbers and percentages mixed */
	checkText("rgb(10%, 20, 30)", NULL);			/* legacy: not mixed */
	checkText("rgb(1, 2, 3, )", NULL);
	checkText("rgb(1 2 3 / )", NULL);
	checkText("rgb(1 2 3 / 4 / 5)", NULL);
	checkText("rgb(1, 2, none)", NULL);
	checkText("rgb(300 -2 3)", "rgb(255, 0, 3)");
	checkText("hsl(120deg 100% 50%)", "rgb(0, 255, 0)");
	checkText("hsl(0.5turn 100% 50%)", "rgb(0, 255, 255)");
	checkText("hsl(200grad 100% 50%)", "rgb(0, 255, 255)");
	checkText("hsl(1px 100% 50%)", NULL);
	checkText("hwb(0, 0%, 0%)", NULL);			/* hwb() has no legacy syntax */
	checkText("lab(50 none 10 / none)", "lab(50 none 10 / none)");
	checkText("oklch(0.5 0.1 -90)", "oklch(0.5 0.1 270)");
	checkText("color(XYZ 0.1 0.2 0.3)", "color(xyz-d65 0.1 0.2 0.3)");
	checkText("color(srgb 1 2)", NULL);
	checkText("color(--p 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15)",
		  "color(--p 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15)");
	checkText("color(--p 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16)", NULL);
	checkText("CurrentColor", "currentcolor");
	checkText("ButtonFace", "buttonface");
	checkText("ThreeDFace", "threedface");
	checkText("light-dark(red, light-dark(blue, #0f0))", "light-dark(rgb(255, 0, 0), light-dark(rgb(0, 0, 255), "
								"rgb(0, 255, 0)))");
	checkText("light-dark(red)", NULL);
	checkText("light-dark(red, blue, green)", NULL);
	checkText(" #ABC ", "rgb(170, 187, 204)");
	checkText("#abcd #abc", NULL);
	checkText("#ggg", NULL);
	checkText("rgb(1e400 0 0)", "rgb(255, 0, 0)");
}

static int near(const double *a, double r, double g, double b, double alpha)
{
	const double tolerance = 0.002;

	return fabs(a[0] - r) < tolerance && fabs(a[1] - g) < tolerance && fabs(a[2] - b) < tolerance &&
	       fabs(a[3] - alpha) < tolerance;
}

static int systemColor(void *data, W_CSSSystemColor which, double rgba[4])
{
	(void)data;
	if (which != W_CSSCanvas)
		return 0;
	rgba[0] = rgba[1] = rgba[2] = rgba[3] = 1;
	return 1;
}

static int toSRGB(const char *text, const W_CSSColorContext *context, double rgba[4])
{
	W_CSSColor c;
	int ok;

	if (!W_ParseCSSColorText(text, &c))
		return 0;
	ok = W_CSSColorToSRGB(&c, context, rgba);
	W_FreeCSSColor(&c);
	return ok;
}

static void testConversions(void)
{
	W_CSSColorContext context = { { 0.1, 0.2, 0.3, 0.4 }, 0, systemColor, NULL };
	double c[4];

	/* each space's white and a color in sRGB's gamut come back as they are */
	CHECK(toSRGB("#ff8000", &context, c) && near(c, 1, 128 / 255.0, 0, 1));
	CHECK(toSRGB("color(srgb-linear 1 1 1)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("color(display-p3 1 1 1 / 0.5)", &context, c) && near(c, 1, 1, 1, 0.5));
	CHECK(toSRGB("color(a98-rgb 1 1 1)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("color(prophoto-rgb 1 1 1)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("color(rec2020 1 1 1)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("color(xyz-d65 0.9505 1 1.089)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("color(xyz-d50 0.9642 1 0.8251)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("lab(100 0 0)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("oklab(1 0 0)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("oklch(0 0 0)", &context, c) && near(c, 0, 0, 0, 1));
	/* sRGB red in the other spaces (Color 4's examples) */
	CHECK(toSRGB("lab(54.29 80.82 69.88)", &context, c) && near(c, 1, 0, 0, 1));
	CHECK(toSRGB("lch(54.29 106.84 40.85)", &context, c) && near(c, 1, 0, 0, 1));
	CHECK(toSRGB("oklab(0.62796 0.22486 0.12585)", &context, c) && near(c, 1, 0, 0, 1));
	CHECK(toSRGB("oklch(0.62796 0.25768 29.23)", &context, c) && near(c, 1, 0, 0, 1));
	CHECK(toSRGB("color(display-p3 0.9175 0.2003 0.1386)", &context, c) && near(c, 1, 0, 0, 1));
	/* out of gamut: mapped, not clipped (the hue kept) */
	CHECK(toSRGB("color(display-p3 1 0 0)", &context, c));
	CHECK(c[0] > 0.99 && c[1] < 0.2 && c[2] < 0.2);
	CHECK(toSRGB("oklch(0.7 0.4 145)", &context, c));
	CHECK(c[1] > c[0] && c[1] > c[2] && c[0] >= 0 && c[2] >= 0 && c[1] <= 1);
	CHECK(toSRGB("lab(150 0 0)", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("lab(-10 0 0)", &context, c) && near(c, 0, 0, 0, 1));
	/* none as zero */
	CHECK(toSRGB("color(srgb none 1 none / none)", &context, c) && near(c, 0, 1, 0, 0));
	/* what the context gives */
	CHECK(toSRGB("currentcolor", &context, c) && near(c, 0.1, 0.2, 0.3, 0.4));
	CHECK(toSRGB("Canvas", &context, c) && near(c, 1, 1, 1, 1));
	CHECK(toSRGB("Window", &context, c) && near(c, 1, 1, 1, 1));	/* deprecated: Canvas */
	CHECK(!toSRGB("ButtonText", &context, c));
	CHECK(toSRGB("light-dark(white, black)", &context, c) && near(c, 1, 1, 1, 1));
	context.dark = 1;
	CHECK(toSRGB("light-dark(white, black)", &context, c) && near(c, 0, 0, 0, 1));
	CHECK(!toSRGB("color(--p 1 2 3)", &context, c));
	CHECK(toSRGB("device-cmyk(0 1 1 0)", &context, c) && near(c, 1, 0, 0, 1));
	/* huge values stay finite */
	CHECK(toSRGB("lab(1e300 1e300 -1e300)", &context, c));
	CHECK(isfinite(c[0]) && isfinite(c[1]) && isfinite(c[2]));
	CHECK(toSRGB("color(rec2020 -1e300 1e300 0)", &context, c));
	CHECK(isfinite(c[0]) && isfinite(c[1]) && isfinite(c[2]));
}

static void testCopy(void)
{
	W_CSSColor a, b;
	char *ta, *tb;

	CHECK(W_ParseCSSColorText("light-dark(color(--x 1 2), lab(1 2 3))", &a));
	W_CopyCSSColor(&b, &a);
	W_FreeCSSColor(&a);
	tb = W_CSSColorText(&b);
	CHECK_STR(tb, "light-dark(color(--x 1 2), lab(1 2 3))");
	CHECK(W_ParseCSSColorText(tb, &a));
	ta = W_CSSColorText(&a);
	CHECK_STR(ta, tb);
	free(ta);
	free(tb);
	W_FreeCSSColor(&a);
	W_FreeCSSColor(&b);
}

int main(void)
{
	RUN(testSuite);
	RUN(testSyntax);
	RUN(testConversions);
	RUN(testCopy);
	return testsDone();
}
