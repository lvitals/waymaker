/*
 * test_csslayout.c -- the box tree, block and inline layout and painting
 * (csslayout.c, cssinline.c, csspaint.c)
 *
 * Documents styled by the user agent style sheet of HTML and their own,
 * laid out in a viewport of 800 by 600 px with Waymaker Mono
 * (data/fonts), whose glyphs all have one advance: every width here is
 * a number of characters.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "docfont.h"
#include "platform.h"

#include <Sextant/Sextant.h>

#include <WINGs/WCompress.h>
#include <WINGs/WUtil.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* libwings's fonts and test data, from its tree (the Makefile says where) */
#define FONT_FILE WINGS_DIR "/data/fonts/WaymakerMono-Regular.ttf"
#define VIEWPORT_WIDTH 800
#define VIEWPORT_HEIGHT 600
#define FONT_SIZE 16		/* medium */
#define NEAR(a, b) (fabs((a) - (b)) < 1e-6)

static DocFont *mono;
static double advance;		/* of every glyph, px at 16px */
static double ascent, descent;	/* ems */

/* the machine of these tests: one font installed, every family it */
static SXFont *onlyFont(void *data, const char *family, int style, int *isMono)
{
	(void)data;
	(void)family;
	(void)style;
	*isMono = 1;
	return DocFontHandle(mono);
}

static const char *onlyFamily(void *data, int isMono)
{
	(void)data;
	(void)isMono;
	return "Waymaker Mono";
}

typedef struct {
	SXNode *document;
	SXCascade *cascade;
	SXLayout *layout;
} Page;

/* the images the pages load, by absolute URL (base http://t/): a red PNG 4 by 2 px, a blue one 2 by 2 */
static unsigned char *redPNG, *bluePNG;
static size_t redSize, blueSize;

static unsigned char *colorPNG(int width, int height, int r, int g, int b, size_t *size)
{
	RImage *image = RCreateImage(width, height, 0);
	unsigned char *png;

	for (int i = 0; i < width * height; i++) {
		image->data[i * 3] = r;
		image->data[i * 3 + 1] = g;
		image->data[i * 3 + 2] = b;
	}
	png = RSavePNGToMemory(image, size);
	RReleaseImage(image);
	return png;
}

/* the fonts the pages bring (@font-face): Waymaker Sans as TrueType, WOFF and WOFF 2; the URLs asked for, in order */
#define SANS_FILE WINGS_DIR "/data/fonts/WaymakerSans-Regular.ttf"
#define SANS_WOFF2_FILE WINGS_DIR "/tests/data/woff2/WaymakerSans-Regular.woff2"
static unsigned char *sansTTF, *sansWOFF, *sansWOFF2;
/* an SVG sprite: a symbol a <use> of another document shows */
#define SPRITE "<svg xmlns='http://www.w3.org/2000/svg'><symbol id='s' viewBox='0 0 10 10' " \
	"fill='rgb(0, 0, 255)'><rect width='10' height='10'/></symbol></svg>"
static size_t sansTTFSize, sansWOFFSize, sansWOFF2Size;
static char asked[1024];

static unsigned char *testLoad(void *data, const char *url, size_t *size)
{
	const unsigned char *bytes = NULL;

	(void)data;
	strncat(asked, url, sizeof(asked) - strlen(asked) - 2);
	strcat(asked, " ");
	if (strcmp(url, "http://t/red.png") == 0)
		bytes = redPNG, *size = redSize;
	else if (strcmp(url, "http://t/blue.png") == 0)
		bytes = bluePNG, *size = blueSize;
	else if (strcmp(url, "http://t/sans.ttf") == 0)
		bytes = sansTTF, *size = sansTTFSize;
	else if (strcmp(url, "http://t/sans.woff") == 0)
		bytes = sansWOFF, *size = sansWOFFSize;
	else if (strcmp(url, "http://t/sans.woff2") == 0)
		bytes = sansWOFF2, *size = sansWOFF2Size;
	else if (strcmp(url, "http://t/sprite.svg") == 0)
		bytes = (const unsigned char *)SPRITE, *size = strlen(SPRITE);
	if (bytes == NULL)
		return NULL;
	{
		unsigned char *copy = wmalloc(*size);

		memcpy(copy, bytes, *size);
		return copy;
	}
}

/* images read as the platform of libwings reads them */
static int testImageSize(void *data, const unsigned char *bytes, size_t size, double *width, double *height,
			 double *ratio)
{
	const SXPlatform *wings = WingsPlatform(NULL);

	(void)data;
	return wings->imageSize(wings->data, bytes, size, width, height, ratio);
}

/* the pictures these tests decode: PNG alone */
static int testDecodesType(void *data, const char *mimeType)
{
	(void)data;
	return strcasecmp(mimeType, "image/png") == 0;
}

/* the fonts of a page, opened from their bytes; WOFF tables inflated */
static SXFont *testOpenFont(void *data, const unsigned char *bytes, size_t size)
{
	DocFont *font = DocOpenFont(bytes, size, 0);

	(void)data;
	return font ? DocFontHandle(font) : NULL;
}

static void testCloseFont(void *data, SXFont *font)
{
	(void)data;
	DocCloseFont(DocFontOfHandle(font));
}

static unsigned char *testInflate(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize,
				  size_t *consumed)
{
	(void)data;
	return WMInflate(bytes, size, maxOut, outSize, consumed);
}

static unsigned char *testBrotli(void *data, const void *bytes, size_t size, size_t maxOut, size_t *outSize)
{
	(void)data;
	return WMBrotliDecode(bytes, size, maxOut, outSize);
}

static const SXPlatform testPlatform = { .findFont = onlyFont, .genericFamily = onlyFamily, .load = testLoad,
					    .imageSize = testImageSize, .decodesImageType = testDecodesType,
					    .openFont = testOpenFont, .closeFont = testCloseFont, .inflate = testInflate,
					    .brotliDecode = testBrotli };

static const SXPlatform *platform = &testPlatform;	/* the layout's */
static const char *prefers;	/* prefers-color-scheme: NULL unknown */

static const char *feature(void *data, const char *name)
{
	(void)data;
	return strcmp(name, "prefers-color-scheme") == 0 ? prefers : NULL;
}

static Page *open(const char *html)
{
	Page *page = wmalloc(sizeof(Page));
	SXCascadeOptions options;
	SXLayoutOptions layout;

	memset(&options, 0, sizeof(options));
	options.media.type = "screen";
	options.media.width = VIEWPORT_WIDTH;
	options.media.height = VIEWPORT_HEIGHT;
	options.media.feature = feature;
	page->document = SXParseHTML(html, strlen(html), 1);
	page->cascade = SXNewCascade(&options);
	SXCascadeAddHTMLStyle(page->cascade, page->document);
	SXCascadeAddDocumentStyle(page->cascade, page->document, "http://t/");
	memset(&layout, 0, sizeof(layout));
	layout.viewportWidth = VIEWPORT_WIDTH;
	layout.viewportHeight = VIEWPORT_HEIGHT;
	layout.platform = platform;
	layout.base = "http://t/";
	page->layout = SXLayoutDocument(page->cascade, page->document, &layout);
	return page;
}

static void closePage(Page *page)
{
	SXFreeLayout(page->layout);
	SXFreeCascade(page->cascade);
	SXFreeNode(page->document);
	wfree(page);
}

static const SXNode *byId(const SXNode *document, const char *id)
{
	return SXGetElementById(document, id);
}

static SXRect boxOf(Page *page, const char *id)
{
	SXRect r = { -1, -1, -1, -1 };
	const SXNode *e = byId(page->document, id);

	if (e == NULL || !SXLayoutBorderBox(page->layout, e, &r))
		fprintf(stderr, "  no box for #%s\n", id);
	return r;
}

static int linesOf(Page *page, const char *id)
{
	const SXNode *e = byId(page->document, id);

	return e ? SXLayoutLineCount(page->layout, e) : -1;
}

static SXRect lineOf(Page *page, const char *id, int line)
{
	SXRect r = { -1, -1, -1, -1 };
	const SXNode *e = byId(page->document, id);

	if (e)
		SXLayoutLine(page->layout, e, line, &r);
	return r;
}

#define CHECK_NEAR(a, b) \
	do { \
		double va_ = (a), vb_ = (b); \
		if (!NEAR(va_, vb_)) { \
			fprintf(stderr, "  %s:%d: %s: %s == %g, expected %g\n", __FILE__, __LINE__, currentTest, #a, \
				va_, vb_); \
			checksFailed++; \
			currentFailed = 1; \
		} \
	} while (0)

static void testBlockWidths(void)
{
	Page *page = open("<body style='margin:0'>"
			  "<div id=a style='width:100px; margin:0 auto'></div>"
			  "<div id=b style='width:100px; margin-left:auto; height:1px'></div>"
			  "<div id=c style='padding:10px; border:5px solid; margin:0 20px; height:1px'></div>"
			  "<div id=d style='width:50%; box-sizing:border-box; padding:0 10px; height:1px'></div>"
			  "<div id=e style='max-width:200px; min-width:300px; height:1px'></div>"
			  "<div id=f style='width:1000px; margin:0 auto; height:1px'></div>");
	SXRect r;

	r = boxOf(page, "a");
	CHECK_NEAR(r.x, 350);
	CHECK_NEAR(r.width, 100);
	r = boxOf(page, "b");
	CHECK_NEAR(r.x, 700);
	r = boxOf(page, "c");
	CHECK_NEAR(r.x, 20);
	CHECK_NEAR(r.width, 760);	/* the border box: 800 less the margins */
	CHECK_NEAR(r.height, 31);
	r = boxOf(page, "d");
	CHECK_NEAR(r.width, 400);
	r = boxOf(page, "e");
	CHECK_NEAR(r.width, 300);	/* min-width wins over max-width */
	r = boxOf(page, "f");
	CHECK_NEAR(r.x, 0);		/* too wide: the auto margins are 0 */
	CHECK_NEAR(r.width, 1000);
	closePage(page);
}

static void testMarginCollapsing(void)
{
	Page *page = open("<body style='margin:0'>"
			  "<div id=a style='margin:20px 0; height:10px'></div>"
			  "<div id=b style='margin:30px 0; height:10px'></div>"
			  "<div id=c style='margin-top:10px'><div id=d style='margin-top:25px; height:5px'></div></div>"
			  "<div id=e style='margin:10px 0'></div>"
			  "<div id=f style='margin-top:-5px; height:1px'></div>"
			  "<div id=g style='padding-top:1px; margin-top:0'><div id=h style='margin-top:7px; height:1px'>"
			  "</div></div>");
	SXRect a = boxOf(page, "a"), b = boxOf(page, "b"), c = boxOf(page, "c"), d = boxOf(page, "d");
	SXRect f = boxOf(page, "f"), g = boxOf(page, "g"), h = boxOf(page, "h");

	/* the root's margins do not collapse with the body's: the body's first child's 20px top margin goes above the body */
	CHECK_NEAR(a.y, 20);
	CHECK_NEAR(b.y, a.y + 10 + 30);		/* siblings: the larger margin */
	CHECK_NEAR(c.y, b.y + 10 + 30);		/* 30 and the child's 25: 30 */
	CHECK_NEAR(d.y, c.y);			/* the child's margin went above its parent */
	CHECK_NEAR(c.height, 5);
	/* the empty #e: its margins, #d's bottom (0) and #f's -5 collapse: 10 - 5 */
	CHECK_NEAR(f.y, c.y + 5 + 5);
	CHECK_NEAR(h.y, g.y + 1 + 7);		/* padding keeps the child's margin inside */
	closePage(page);
}

static void testLines(void)
{
	char html[2048];
	Page *page;
	SXRect r;
	double width = advance * 7;

	snprintf(html, sizeof(html),
		 "<body style='margin:0; line-height:20px'>"
		 "<p id=a style='width:%gpx; margin:0'>aaa bbb ccc</p>"
		 "<p id=b style='width:%gpx; margin:0; text-align:center'>aa bb</p>"
		 "<p id=c style='width:%gpx; margin:0; text-align:right'>aa</p>"
		 "<p id=d style='margin:0'>a<br>b<br><br>c</p>"
		 "<p id=e style='width:%gpx; margin:0; white-space:nowrap'>aaa bbb ccc</p>"
		 "<p id=f style='width:%gpx; margin:0; white-space:pre'>a  b\nc</p>"
		 "<p id=g style='width:%gpx; margin:0'>aaaaaaaaaaaa</p>"
		 "<p id=h style='width:%gpx; margin:0; overflow-wrap:anywhere'>aaaaaaaaaaaa</p>"
		 "<p id=i style='margin:0'>   </p>",
		 width, width, width, width, width, width, width);
	page = open(html);
	CHECK_INT(linesOf(page, "a"), 2);	/* "aaa bbb" "ccc" */
	r = lineOf(page, "a", 0);
	CHECK_NEAR(r.width, advance * 7);
	CHECK_NEAR(r.height, 20);
	r = lineOf(page, "a", 1);
	CHECK_NEAR(r.y, 20);
	CHECK_NEAR(r.width, advance * 3);	/* the space before "ccc" went */
	r = lineOf(page, "b", 0);
	CHECK_NEAR(r.x, (width - advance * 5) / 2);
	r = lineOf(page, "c", 0);
	CHECK_NEAR(r.x, width - advance * 2);
	CHECK_INT(linesOf(page, "d"), 4);	/* an empty line between the two <br> */
	CHECK_INT(linesOf(page, "e"), 1);
	CHECK_INT(linesOf(page, "f"), 2);
	r = lineOf(page, "f", 0);
	CHECK_NEAR(r.width, advance * 4);	/* the two spaces kept */
	CHECK_INT(linesOf(page, "g"), 1);	/* too long, nowhere to break: it overflows */
	CHECK_INT(linesOf(page, "h"), 2);	/* cut where it must be */
	CHECK_INT(linesOf(page, "i"), 0);	/* only spaces: no line */
	r = boxOf(page, "i");
	CHECK_NEAR(r.height, 0);
	closePage(page);
}

static void testInlineBoxes(void)
{
	char html[2048];
	Page *page;
	SXRect r;

	snprintf(html, sizeof(html),
		 "<body style='margin:0'>"
		 "<p id=a style='margin:0; line-height:20px'>a<span style='padding:0 10px; margin-left:5px'>b</span>c</p>"
		 "<p id=b style='margin:0; line-height:20px'>a<span style='line-height:50px'>b</span></p>"
		 "<p id=c style='margin:0; line-height:20px'>a<span id=s style='display:inline-block; "
		 "height:40px'>bb cc</span></p>"
		 "<div id=d style='margin:0'><span>a<div id=e style='height:10px'></div>b</span></div>");
	page = open(html);
	r = lineOf(page, "a", 0);
	CHECK_NEAR(r.width, advance * 3 + 25);
	r = lineOf(page, "b", 0);
	CHECK_NEAR(r.height, 50);		/* the taller inline box makes the line taller */
	r = boxOf(page, "s");
	CHECK_NEAR(r.width, advance * 5);	/* shrink-to-fit: as wide as its text on one line */
	CHECK_NEAR(r.height, 40);
	r = lineOf(page, "c", 0);
	CHECK(r.height >= 40);
	/* a block inside an inline: an anonymous block before and after it */
	r = boxOf(page, "e");
	CHECK(r.y > 0);
	r = boxOf(page, "d");
	CHECK(r.height > 10);
	closePage(page);
}

static void testDisplay(void)
{
	Page *page = open("<body style='margin:0'><div id=a style='display:none'>x</div>"
			  "<div id=b style='display:contents'><p id=c style='margin:0'>x</p></div>"
			  "<p id=d style='margin:0'></p><style>p::before { content: 'ab' } #d::after { content: 'c' }</style>"
			  "<svg><text>not text of the page</text></svg>");
	SXRect r;

	CHECK(!SXLayoutBorderBox(page->layout, byId(page->document, "a"), &r));
	CHECK(!SXLayoutBorderBox(page->layout, byId(page->document, "b"), &r));
	CHECK(SXLayoutBorderBox(page->layout, byId(page->document, "c"), &r));
	CHECK_INT(linesOf(page, "d"), 1);
	r = lineOf(page, "d", 0);
	CHECK_NEAR(r.width, advance * 3);	/* ::before and ::after */
	closePage(page);
}

/* the page as the viewport shows it scrolled to y: device pixels the viewport's, the color of one of them */
static void paintScrolled(Page *page, RImage *image, double y)
{
	SXDevice *raster = SXNewRasterDevice(image->data, (int)image->width, (int)image->height, 1, WingsPlatform(NULL));

	SXPaintLayoutScrolled(page->layout, raster, (SXMatrix){ 1, 0, 0, 1, 0, -y }, 0, y);
	CHECK(SXFinishRasterDevice(raster));
}

static int colorAt(const RImage *image, int x, int y, int r, int g, int b)
{
	int channels = image->format == RRGBAFormat ? 4 : 3;
	const unsigned char *px = image->data + ((size_t)y * (size_t)image->width + (size_t)x) * (size_t)channels;

	return px[0] == r && px[1] == g && px[2] == b;
}

/* scrolled (Positioned Layout 3): a fixed box stays in the viewport, a sticky one sticks to its inset edge inside
 * its containing block, and goes with it when that leaves */
static void testScrolledPositions(void)
{
	Page *page = open("<body style='margin:0; height:3000px; background:rgb(0, 0, 255)'>"
			  "<div style='position:fixed; top:0; left:0; width:100px; height:50px; "
			  "background:rgb(255, 0, 0)'></div>"
			  "<div style='height:1000px; margin-top:100px'><div style='height:200px'></div>"
			  "<div style='position:sticky; top:60px; height:30px; width:100px; margin-left:200px; "
			  "background:rgb(0, 255, 0)'></div></div>");
	RImage *image = RCreateImage(VIEWPORT_WIDTH, VIEWPORT_HEIGHT, True);

	CHECK(image != NULL);
	if (image == NULL) {
		closePage(page);
		return;
	}
	/* not scrolled: each where the flow and its offsets put it */
	paintScrolled(page, image, 0);
	CHECK(colorAt(image, 50, 25, 255, 0, 0));
	CHECK(colorAt(image, 250, 315, 0, 255, 0));
	CHECK(colorAt(image, 250, 75, 0, 0, 255));
	/* 500 down: the fixed box still at the top; the sticky one 60px under it, its insets' edge */
	paintScrolled(page, image, 500);
	CHECK(colorAt(image, 50, 25, 255, 0, 0));
	CHECK(colorAt(image, 250, 75, 0, 255, 0));
	CHECK(colorAt(image, 250, 95, 0, 0, 255));
	/* 1050 down: the sticky box at the end of its containing block (1070 to 1100), carried up with it */
	paintScrolled(page, image, 1050);
	CHECK(colorAt(image, 50, 25, 255, 0, 0));
	CHECK(colorAt(image, 250, 35, 0, 255, 0));
	CHECK(colorAt(image, 250, 75, 0, 0, 255));
	RReleaseImage(image);
	closePage(page);
}

/* transformed (Transforms 1 and 2): moved, scaled and turned about its origin, the flow left where it was */
static void testTransforms(void)
{
	Page *page = open("<body style='margin:0; background:rgb(0, 0, 255)'>"
			  "<div style='width:100px; height:50px; background:rgb(255, 0, 0); "
			  "transform:translate(200px, 10px) scale(2)'></div>"
			  "<div style='width:100px; height:20px; background:rgb(0, 255, 0); "
			  "transform:rotate(90deg); transform-origin:0 0; translate:100px'></div>"
			  "<div style='width:10px; height:10px; margin-left:400px; background:rgb(255, 255, 0); "
			  "transform:frobnicate(2)'></div>");
	RImage *image = RCreateImage(VIEWPORT_WIDTH, VIEWPORT_HEIGHT, True);

	CHECK(image != NULL);
	if (image == NULL) {
		closePage(page);
		return;
	}
	paintScrolled(page, image, 0);
	/* scaled about its center (250, 35): 150 to 350 across, -15 to 85 down */
	CHECK(colorAt(image, 160, 5, 255, 0, 0));
	CHECK(colorAt(image, 340, 80, 255, 0, 0));
	CHECK(colorAt(image, 50, 25, 0, 0, 255));
	/* moved 100 right, then turned a quarter about its top left corner (0, 50): 80 to 100 across, 50 to 150 down */
	CHECK(colorAt(image, 90, 140, 0, 255, 0));
	CHECK(colorAt(image, 50, 60, 0, 0, 255));
	/* a transform that is no transform list: none */
	CHECK(colorAt(image, 405, 75, 255, 255, 0));
	RReleaseImage(image);
	closePage(page);
}

/* a float after a block's bottom margin (CSS 2.1, 8.3.1 and 9.5.1): below the margin, whether it comes alone, in
 * an empty anonymous block (white space around it) or holding a margin of its own */
static void testFloatAfterMargin(void)
{
	static const char *const cases[] = {
		"<body style='margin:0'><p id=p style='margin:0 0 16px'>a</p>\n"
		"<div id=f style='float:right; width:30px; height:10px'></div>\n</body>",
		"<body style='margin:0'><p id=p style='margin:0 0 16px'>a</p>"
		"<div id=f style='float:right; width:30px; height:10px'></div></body>",
		"<body style='margin:0'><p id=p style='margin:0 0 16px'>a</p>\n"
		"<div id=f style='float:right; width:30px'><p style='margin:16px 0'>x</p></div>\n</body>",
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		Page *page = open(cases[i]);
		SXRect p = boxOf(page, "p"), f = boxOf(page, "f");

		CHECK_NEAR(f.y, p.y + p.height + 16);
		closePage(page);
	}
}

/* painted as a group: filtered (Filter Effects 1), clipped to a basic shape (Masking 1), its corners rounded
 * (Backgrounds 3, 5) */
static void testEffects(void)
{
	Page *page = open("<body style='margin:0; background:rgb(0, 0, 255)'>"
			  "<div style='width:100px; height:50px; background:rgb(255, 0, 0); filter:invert(1)'></div>"
			  "<div style='width:100px; height:50px; background:rgb(255, 0, 0); filter:grayscale(1)'></div>"
			  "<div style='width:100px; height:100px; background:rgb(255, 0, 0); clip-path:circle(50%)'></div>"
			  "<div style='width:100px; height:100px; background:rgb(0, 255, 0); border-radius:50px'></div>"
			  "<div style='width:100px; height:50px; box-shadow:20px 10px rgb(255, 255, 0)'></div>");
	RImage *image = RCreateImage(VIEWPORT_WIDTH, VIEWPORT_HEIGHT, True);

	CHECK(image != NULL);
	if (image == NULL) {
		closePage(page);
		return;
	}
	paintScrolled(page, image, 0);
	/* red inverted: cyan */
	CHECK(colorAt(image, 50, 25, 0, 255, 255));
	/* red in gray: its luminance (0.2126) */
	CHECK(colorAt(image, 50, 75, 54, 54, 54));
	/* clipped to the circle: its middle red, its corner the body's blue */
	CHECK(colorAt(image, 50, 150, 255, 0, 0));
	CHECK(colorAt(image, 3, 103, 0, 0, 255));
	/* round: the same */
	CHECK(colorAt(image, 50, 250, 0, 255, 0));
	CHECK(colorAt(image, 3, 203, 0, 0, 255));
	/* the shadow: moved 20 right and 10 down, under the box (which has no background), not inside it */
	CHECK(colorAt(image, 110, 330, 255, 255, 0));
	CHECK(colorAt(image, 50, 325, 0, 0, 255));
	RReleaseImage(image);
	closePage(page);
}

/* the widgets' text (HTML, 15.5): a field its value or placeholder, a drop-down box its selected option alone */
static void testWidgetText(void)
{
	Page *page = open("<body style='margin:0; font-size:20px; line-height:20px'>"
			  "<div><input id=a value='hello'></div><div><input id=b placeholder='name'></div>"
			  "<div><input id=c type=checkbox></div>"
			  "<div><select id=d><option>one<option selected>two<option>three</select></div>"
			  "<div><select id=e multiple><option>one<option>two</select></div>");

	CHECK_INT(linesOf(page, "a"), 1);
	CHECK_INT(linesOf(page, "b"), 1);
	CHECK_INT(linesOf(page, "c"), 0);
	/* one line, of the selected option */
	CHECK_INT(linesOf(page, "d"), 1);
	CHECK(boxOf(page, "d").height < 40);
	/* a list box shows its options */
	CHECK(boxOf(page, "e").height >= 40);
	closePage(page);
}

/*
 * The widgets' look and sizes (HTML, 15.5.15, 15.5.16): a field 20
 * characters wide or its size, a line high even empty, sunk in a 2px
 * border; a textarea its rows; a button raised; the author's rules first
 */
static void testWidgetLook(void)
{
	Page *page = open("<!DOCTYPE html><style>input, textarea { line-height:20px }</style>"
			  "<body style='margin:0; font-size:20px; line-height:20px'><div id=ch style='width:1ch'></div><span id=ok style='display:inline-block'>ok</span>"
			  "<div><input id=a></div><div><input id=b size=10 value=x></div>"
			  "<div><input id=c style='border:none; padding:0; width:100px'></div>"
			  "<div><textarea id=d rows=3 cols=5 style='font-family:inherit'></textarea></div>"
			  "<div><input id=e type=submit value=ok></div>"
			  "<div id=f>ab <input id=g style='padding:0; border:0'> cd</div>"
			  "<div><input id=h type=hidden></div>");
	double ch = boxOf(page, "ch").width;
	SXRect r;

	/* 2px of border and 1px of padding above and below a line; 2px of each beside 20 characters */
	r = boxOf(page, "a");
	CHECK_NEAR(r.height, 20 + 2 * 3);
	CHECK_NEAR(r.width, 20 * ch + 2 * 4);
	CHECK_INT(linesOf(page, "a"), 1);
	r = boxOf(page, "b");
	CHECK_NEAR(r.width, 10 * ch + 2 * 4);
	r = boxOf(page, "c");
	CHECK_NEAR(r.width, 100);
	CHECK_NEAR(r.height, 20);
	/* 3 lines, 5 characters, inside 1px of border and 2px of padding */
	r = boxOf(page, "d");
	CHECK_NEAR(r.height, 3 * 20 + 2 * 3);
	CHECK_NEAR(r.width, 5 * ch + 2 * 3);
	/* 2px of border, 1px of padding above and below, 6px beside */
	r = boxOf(page, "e");
	CHECK_NEAR(r.height, 20 + 2 * 3);
	CHECK_NEAR(r.width, boxOf(page, "ok").width + 2 * 8);
	/* a field among text sits on its line: one line high, as the text */
	CHECK_NEAR(boxOf(page, "f").height, 20);
	CHECK_NEAR(boxOf(page, "g").y, boxOf(page, "f").y);
	CHECK_INT(linesOf(page, "h"), 0);
	closePage(page);
}

/*
 * HTML's alignment of descendants (15.2, 15.3.3, 15.3.8): a block
 * narrower than its line under center or an align attribute moved to
 * that side, the nearest one winning; not one with an align of its own,
 * nor one whose margins are auto
 */
static void testAlignDescendants(void)
{
	Page *page = open("<!DOCTYPE html><body style='margin:0'><center>"
			  "<table id=a cellspacing=0 cellpadding=0><tr><td style='width:100px'>x</td></tr></table>"
			  "<div id=b style='width:200px'>b</div>"
			  "<div align=right><p id=c style='width:100px; margin:0'>c</p></div>"
			  "<table id=d align=left><tr><td>d</td></tr></table>"
			  "<div id=e style='width:100px; margin-left:auto; margin-right:0'>e</div></center>"
			  "<div id=f style='width:100px'>f</div>");

	CHECK_NEAR(boxOf(page, "a").x, (VIEWPORT_WIDTH - 100) / 2.0);
	CHECK_NEAR(boxOf(page, "b").x, (VIEWPORT_WIDTH - 200) / 2.0);
	CHECK_NEAR(boxOf(page, "c").x, VIEWPORT_WIDTH - 100);
	CHECK_NEAR(boxOf(page, "d").x, 0);
	CHECK_NEAR(boxOf(page, "e").x, VIEWPORT_WIDTH - 100);
	CHECK_NEAR(boxOf(page, "f").x, 0);
	closePage(page);
}

/* floats side by side in a float as wide as they are, their widths not exact in binary: none pushed below */
static void testFloatsFit(void)
{
	Page *page = open("<!DOCTYPE html><body style='margin:0'><div style='float:left; width:50px; height:5px'></div>"
			  "<nav style='float:left'><a id=a style='float:left; width:100px; height:5px'></a>"
			  "<a id=b style='float:left; width:100.2px; height:5px'></a></nav>");

	CHECK_NEAR(boxOf(page, "b").y, boxOf(page, "a").y);
	CHECK_NEAR(boxOf(page, "b").x, 150);
	closePage(page);
}

/* grid-template and grid with areas (Grid 2, 7.4, 7.8): the strings the areas, the sizes after them the rows, what
 * follows the slash the columns */
static void testGridTemplateAreas(void)
{
	Page *page = open("<!DOCTYPE html><body style='margin:0'>"
			  "<div style='display:grid; height:200px; grid-template:\"s h\" 30px [mid] \"s m\" 1fr / 100px 1fr'>"
			  "<div id=s style='grid-area:s'></div><div id=h style='grid-area:h'></div>"
			  "<div id=m style='grid-area:m'></div></div>"
			  "<div style='display:grid; grid:\"x y\" 40px \"z z\" / 1fr 3fr; width:400px'>"
			  "<div id=x style='grid-area:x'></div><div id=y style='grid-area:y'></div>"
			  "<div id=z style='grid-area:z; height:10px'></div></div>");
	SXRect s = boxOf(page, "s"), h = boxOf(page, "h"), m = boxOf(page, "m");

	CHECK_NEAR(s.x, 0);
	CHECK_NEAR(s.width, 100);
	CHECK_NEAR(s.height, 200);
	CHECK_NEAR(h.x, 100);
	CHECK_NEAR(h.height, 30);
	CHECK_NEAR(m.y, 30);
	CHECK_NEAR(m.height, 170);
	CHECK_NEAR(boxOf(page, "y").x, 100);
	CHECK_NEAR(boxOf(page, "y").width, 300);
	CHECK_NEAR(boxOf(page, "z").y - boxOf(page, "x").y, 40);
	CHECK_NEAR(boxOf(page, "z").width, 400);
	closePage(page);
}

/* text alone in a flex or grid container: an anonymous item, as high as its line */
static void testFlexText(void)
{
	Page *page = open("<!DOCTYPE html><body style='margin:0; line-height:20px'><div id=a>Text</div>"
			  "<div id=b style='display:flex; padding:5px; overflow:hidden'>Text</div>"
			  "<div id=c style='display:grid'>Text</div><div><span id=d style='display:inline-flex'>Text</span></div>");

	CHECK_NEAR(boxOf(page, "b").height, 30);
	CHECK_NEAR(boxOf(page, "c").height, 20);
	CHECK(boxOf(page, "d").width > 0);
	CHECK_NEAR(boxOf(page, "d").height, 20);
	closePage(page);
}

/* a flex item stretched across its line: that height definite for its own items, aligned in it (Flexbox 1, 9.8) */
static void testStretchedFlexItem(void)
{
	Page *page = open("<!DOCTYPE html><body style='margin:0; line-height:1; font-size:14px'>"
			  "<div style='display:flex; height:48px; box-sizing:border-box; padding:4px'>"
			  "<span style='flex:1; display:flex; align-items:center'><i id=a>Inner</i></span></div>");

	CHECK_NEAR(boxOf(page, "a").y, 17);
	closePage(page);
}

/* a button's content and a text field's line in the middle of a height more than they take */
static void testWidgetContentCentered(void)
{
	Page *page = open("<!DOCTYPE html><body style='margin:0; line-height:20px'>"
			  "<button id=a style='display:block; height:60px; padding:0; border:0'>"
			  "<span id=b style='display:inline-block; height:20px'>x</span></button>"
			  "<button id=c style='display:flex; height:60px; padding:0; border:0'>"
			  "<span id=d style='height:20px'>x</span></button>");

	CHECK_NEAR(boxOf(page, "b").y - boxOf(page, "a").y, 20);
	/* a flex button: its own alignment, at the top */
	CHECK_NEAR(boxOf(page, "d").y - boxOf(page, "c").y, 0);
	closePage(page);
}

/* how many pixels of a part of the viewport are of a color */
static int countColor(const RImage *image, int x0, int y0, int x1, int y1, int r, int g, int b)
{
	int n = 0;

	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			n += colorAt(image, x, y, r, g, b);
	return n;
}

/*
 * Painted: a field's placeholder in its ::placeholder style; a background
 * clipped to the text (Backgrounds 4) only inside the glyphs; a symbol of
 * another file a <use> shows, its viewBox fitted to the use's size and its
 * own fill; an svg's fill of the page's style sheets
 */
static void testPaintedText(void)
{
	Page *page = open("<!DOCTYPE html><style>::placeholder { color: rgb(0, 255, 0) }</style>"
			  "<body style='margin:0; background:rgb(255, 255, 255); font-size:20px'>"
			  "<input placeholder='MMMM' style='display:block; height:40px; width:200px; border:0; "
			  "padding:0; background:rgb(255, 255, 255); color:rgb(0, 0, 0)'>"
			  "<div style='height:40px; width:200px; background:rgb(255, 0, 0); "
			  "background-clip:text; color:transparent'>MMMM</div>"
			  "<svg width=40 height=40 style='display:block'><use href='http://t/sprite.svg#s'/></svg>"
			  "<div style='fill:rgb(255, 0, 255)'><svg width=20 height=20 style='display:block'>"
			  "<rect width=20 height=20 /></svg></div>");
	RImage *image = RCreateImage(VIEWPORT_WIDTH, 140, True);

	CHECK(image != NULL);
	if (image == NULL) {
		closePage(page);
		return;
	}
	paintScrolled(page, image, 0);
	/* the placeholder green, none black */
	CHECK(countColor(image, 0, 0, 200, 40, 0, 255, 0) > 20);
	CHECK_INT(countColor(image, 0, 0, 200, 40, 0, 0, 0), 0);
	/* the red in the letters only: some, and the rest of the box white */
	CHECK(countColor(image, 0, 40, 200, 80, 255, 0, 0) > 20);
	CHECK(colorAt(image, 190, 75, 255, 255, 255));
	/* the symbol's 10 by 10 square, its own blue, scaled to the 40 px of the use */
	CHECK(colorAt(image, 2, 82, 0, 0, 255));
	CHECK(colorAt(image, 37, 117, 0, 0, 255));
	/* the fill the page gives the svg, inherited (SVG 2, 13.2: a color as <paint>) */
	CHECK(colorAt(image, 10, 130, 255, 0, 255));
	RReleaseImage(image);
	closePage(page);
}

/* the page painted: its background, a border and text */
static void testPaint(void)
{
	Page *page = open("<body style='margin:0; background:rgb(0, 0, 255)'>"
			  "<div style='margin:10px; border:4px solid rgb(255, 0, 0); height:20px; "
			  "background:rgb(0, 255, 0); color:black; font-size:20px'>ab</div>");
	RImage *image = RCreateImage(VIEWPORT_WIDTH / 4, VIEWPORT_HEIGHT / 10, True);
	SXDevice *raster;
	int dark = 0;

	CHECK(image != NULL);
	if (image == NULL) {
		closePage(page);
		return;
	}
	raster = SXNewRasterDevice(image->data, (int)image->width, (int)image->height, 1, WingsPlatform(NULL));
	/* CSS px as points: one each */
	SXPaintLayout(page->layout, raster, SXIdentityMatrix);
	CHECK(SXFinishRasterDevice(raster));
	{
		unsigned char *px = image->data;
		int w = (int)image->width, channels = image->format == RRGBAFormat ? 4 : 3;
#define PIXEL(x, y, c) px[((y) * w + (x)) * channels + (c)]

		/* the canvas: the body's blue */
		CHECK_INT(PIXEL(2, 2, 2), 255);
		CHECK_INT(PIXEL(2, 2, 0), 0);
		/* the border */
		CHECK_INT(PIXEL(20, 12, 0), 255);
		CHECK_INT(PIXEL(20, 12, 1), 0);
		/* the background inside it */
		CHECK_INT(PIXEL(100, 20, 1), 255);
		CHECK_INT(PIXEL(100, 20, 0), 0);
		/* some of the text */
		for (int y = 14; y < 34; y++)
			for (int x = 14; x < 14 + (int)(advance * 2 * 20 / FONT_SIZE); x++)
				dark += PIXEL(x, y, 1) < 128;
		CHECK(dark > 10);
#undef PIXEL
	}
	RReleaseImage(image);
	closePage(page);
}

/* an outside marker's text, "" when there is none */
static const char *markerOf(Page *page, const char *id, SXRect *rect)
{
	static char text[256];
	SXRect r;
	const SXNode *e = byId(page->document, id);
	char *marker = e ? SXLayoutMarker(page->layout, e, rect ? rect : &r) : NULL;

	snprintf(text, sizeof(text), "%s", marker ? marker : "");
	free(marker);
	return text;
}

static const char *lineText(Page *page, const char *id, int line)
{
	static char text[256];
	const SXNode *e = byId(page->document, id);
	char *chars = e ? SXLayoutLineText(page->layout, e, line) : NULL;

	snprintf(text, sizeof(text), "%s", chars ? chars : "(no line)");
	free(chars);
	return text;
}

static void testLists(void)
{
	Page *page = open("<ol><li id=a>one<li id=b>two<li id=c value=10>ten<li id=d>eleven<li id=e style='list-style: none'>"
			  "none<li id=empty></ol>"
			  "<ol reversed><li id=r3>x<li id=r2>x<li id=r1>x</ol>"
			  "<ol reversed start=5><li id=s5>x<li id=s4>x</ol>"
			  "<ol type=i start=4><li id=iv>x</ol>"
			  "<ul><li id=disc>x<ul><li id=circle>x<ul><li id=square>x</ul></ul></ul>"
			  "<ul style='list-style-position: inside'><li id=inside>x</ul>"
			  "<ul style=\"list-style-type: '-> '\"><li id=string>x</ul>"
			  "<ul style='direction: rtl'><li id=rtl>x</ul>"
			  "<details><summary id=summary>more</summary></details>");
	SXRect m, li, line;

	CHECK_STR(markerOf(page, "a", &m), "1. ");
	li = boxOf(page, "a");
	line = lineOf(page, "a", 0);
	/* beside the item, its end against the item's border box, on its first line */
	CHECK_NEAR(m.width, 3 * advance);
	CHECK_NEAR(m.x + m.width, li.x);
	CHECK_NEAR(li.x, 8 + 40);
	CHECK_NEAR(m.y, line.y);
	CHECK_STR(markerOf(page, "b", NULL), "2. ");
	CHECK_STR(markerOf(page, "c", NULL), "10. ");
	CHECK_STR(markerOf(page, "d", NULL), "11. ");
	CHECK_STR(markerOf(page, "e", NULL), "");
	/* an item with no line: the marker at its top */
	CHECK_STR(markerOf(page, "empty", &m), "13. ");
	CHECK_NEAR(m.y, boxOf(page, "empty").y);
	/* reversed: from the number of items down (Lists 3, 4.4.2), or from start */
	CHECK_STR(markerOf(page, "r3", NULL), "3. ");
	CHECK_STR(markerOf(page, "r2", NULL), "2. ");
	CHECK_STR(markerOf(page, "r1", NULL), "1. ");
	CHECK_STR(markerOf(page, "s5", NULL), "5. ");
	CHECK_STR(markerOf(page, "s4", NULL), "4. ");
	CHECK_STR(markerOf(page, "iv", NULL), "iv. ");
	CHECK_STR(markerOf(page, "disc", NULL), "\xE2\x80\xA2 ");
	CHECK_STR(markerOf(page, "circle", NULL), "\xE2\x97\xA6 ");
	CHECK_STR(markerOf(page, "square", NULL), "\xE2\x96\xAA ");
	/* inside: on the line, before the content */
	CHECK_STR(markerOf(page, "inside", NULL), "");
	CHECK_STR(lineText(page, "inside", 0), "\xE2\x80\xA2 x");
	CHECK_STR(markerOf(page, "string", NULL), "-> ");
	/* right to left: on the right */
	li = boxOf(page, "rtl");
	markerOf(page, "rtl", &m);
	CHECK_NEAR(m.x, li.x + li.width);
	CHECK_STR(lineText(page, "summary", 0), "\xE2\x96\xB8 more");
	closePage(page);

	/* ::marker's content */
	page = open("<style>li::marker { content: '(' counter(list-item) ') ' }</style><ol><li>a<li id=b>b</ol>");
	CHECK_STR(markerOf(page, "b", NULL), "(2) ");
	closePage(page);
}

static void testCounters(void)
{
	Page *page = open("<style>body { counter-reset: section } h2 { counter-increment: section }"
			  "h2::before { content: counter(section, upper-roman) '. ' }"
			  "ol { list-style: none } li::before { content: counters(list-item, '.') ' ' }"
			  "p { counter-increment: down -1 } p::before { content: counter(down) }"
			  "#baz::before { content: counter(example) }</style>"
			  "<h2 id=h1>A</h2><h2 style='display: none'>hidden</h2><h2 id=h2>B</h2>"
			  "<ol><li id=l1>a<ol><li id=l11>b<li id=l12>c</ol><li id=l2>d</ol><ol><li id=l3>e</ol>"
			  "<div style='counter-reset: reversed(down)'><p id=p3>x<p id=p2>x<p id=p1>x</div>"
			  /* Lists 3, 4.4.1: the value comes from the element before in tree order */
			  "<ul style='counter-reset: example 0; list-style: none'>"
			  "<li style='counter-increment: example'>foo<div style='counter-increment: example'>bar</div>"
			  "<li id=baz>baz</ul>");

	CHECK_STR(lineText(page, "h1", 0), "I. A");
	/* an element that makes no box changes no counter (4.5) */
	CHECK_STR(lineText(page, "h2", 0), "II. B");
	CHECK_STR(lineText(page, "l3", 0), "1 e");
	CHECK_STR(lineText(page, "l11", 0), "1.1 b");
	CHECK_STR(lineText(page, "l12", 0), "1.2 c");
	CHECK_STR(lineText(page, "l2", 0), "2 d");
	CHECK_STR(lineText(page, "p3", 0), "3x");
	CHECK_STR(lineText(page, "p1", 0), "1x");
	CHECK_STR(lineText(page, "baz", 0), "2baz");
	closePage(page);

	/* a reversed counter's start (4.4.2): increments up make it negative; a set ends the count */
	page = open("<style>i { counter-increment: up } i::before { content: counter(up) }"
		    "b { counter-increment: s -1 } b::before { content: counter(s) }</style>"
		    "<div id=up style='counter-reset: reversed(up)'><i>x</i><i>x</i><i>x</i></div>"
		    "<div id=set style='counter-reset: reversed(s)'><b>x</b><b style='counter-set: s 10'>x</b><b>x</b></div>");
	CHECK_STR(lineText(page, "up", 0), "-3x-2x-1x");
	CHECK_STR(lineText(page, "set", 0), "11x10x9x");
	closePage(page);
}

/* the red, green and blue of a pixel of a painted page */
static void pixelOf(Page *page, int x, int y, int rgb[3])
{
	RImage *image = RCreateImage(VIEWPORT_WIDTH / 4, VIEWPORT_HEIGHT / 10, True);
	SXDevice *raster;

	rgb[0] = rgb[1] = rgb[2] = -1;
	if (image == NULL)
		return;
	raster = SXNewRasterDevice(image->data, (int)image->width, (int)image->height, 1, WingsPlatform(NULL));
	SXPaintLayout(page->layout, raster, SXIdentityMatrix);
	if (SXFinishRasterDevice(raster)) {
		int channels = image->format == RRGBAFormat ? 4 : 3;

		for (int c = 0; c < 3; c++)
			rgb[c] = image->data[(y * (int)image->width + x) * channels + c];
	}
	RReleaseImage(image);
}

/* overflow: hidden clips what overflows the padding box, a positioned box in it too; clip only its own axis */
static void testOverflowClip(void)
{
	Page *page = open("<body style='margin:0; overflow:hidden'>"
			  "<div style='overflow:hidden; width:50px; height:20px'>"
			  "<div style='width:100px; height:40px; background:rgb(255, 0, 0)'></div></div>"
			  "<div style='position:relative; overflow:hidden; width:50px; height:10px; margin-left:100px'>"
			  "<div style='position:absolute; left:0; top:0; width:100px; height:30px; background:rgb(0, 255, 0)'>"
			  "</div></div>"
			  "<div style='overflow-x:clip; width:20px; height:5px'>"
			  "<div style='width:60px; height:25px; background:rgb(0, 0, 255)'></div></div>");
	int rgb[3];

	/* red, green, blue: that colour; else the white canvas */
#define IS(r, g, b) (rgb[0] == (r) && rgb[1] == (g) && rgb[2] == (b))
	pixelOf(page, 25, 10, rgb);
	CHECK(IS(255, 0, 0));
	pixelOf(page, 75, 10, rgb);
	CHECK(IS(255, 255, 255));
	pixelOf(page, 25, 25, rgb);
	CHECK(IS(255, 255, 255));
	/* the absolutely positioned box, clipped by its containing block */
	pixelOf(page, 120, 25, rgb);
	CHECK(IS(0, 255, 0));
	pixelOf(page, 170, 25, rgb);
	CHECK(IS(255, 255, 255));
	pixelOf(page, 120, 35, rgb);
	CHECK(IS(255, 255, 255));
	/* clip along x only: below its box the content still shows, beside it not */
	pixelOf(page, 10, 50, rgb);
	CHECK(IS(0, 0, 255));
	pixelOf(page, 40, 40, rgb);
	CHECK(IS(255, 255, 255));
#undef IS
	closePage(page);
}

static void testPositioning(void)
{
	Page *page = open("<body style='margin:0'>"
			  "<div id=cb style='position:relative; margin:10px; width:200px; height:100px; border:5px solid;"
			  " padding:5px'>"
			  "<p id=p style='margin:0; height:7px'></p>"
			  "<div id=a style='position:absolute; top:3px; left:4px; width:20px; height:10px'></div>"
			  "<div id=b style='position:absolute; right:0; bottom:0; width:20px; height:10px; margin:2px'></div>"
			  "<div id=c style='position:absolute; left:10px; right:10px; top:0; height:5px'></div>"
			  "<div id=d style='position:absolute; top:0; right:0; bottom:0; left:0; width:50px; height:20px;"
			  " margin:auto'></div>"
			  "<div id=e style='position:absolute; left:0; top:0'>ab</div>"
			  "<div id=f style='position:absolute; left:0; right:0; top:0; max-width:30px'></div>"
			  "<div id=g style='position:absolute; top:10%; height:50%; left:0'></div>"
			  "<div id=s style='position:absolute'>x</div>"
			  "<div id=r style='position:relative; left:7px; top:-3px; height:4px'></div>"
			  "<div id=r2 style='position:relative; right:5px; bottom:2px; height:4px'></div>"
			  "<div id=fx style='position:fixed; right:0; top:0; width:10px; height:10px'></div>"
			  "</div>"
			  "<div id=icb style='margin:30px'><div id=i style='position:absolute; top:0; left:0'>x</div>"
			  "<p id=ip style='margin:0'>ab<span id=is style='position:absolute'>c</span>d</p></div>"
			  "<div id=far style='position:absolute; top:5000px; height:10px'></div>");
	SXRect r;
	double width, height;

	r = boxOf(page, "a");
	CHECK_NEAR(r.x, 19);
	CHECK_NEAR(r.y, 18);
	/* the containing block is the padding box: 15 to 225, 15 to 125 */
	r = boxOf(page, "b");
	CHECK_NEAR(r.x, 203);
	CHECK_NEAR(r.y, 113);
	r = boxOf(page, "c");
	CHECK_NEAR(r.x, 25);
	CHECK_NEAR(r.width, 190);
	/* margin: auto centers between the offsets */
	r = boxOf(page, "d");
	CHECK_NEAR(r.x, 95);
	CHECK_NEAR(r.y, 60);
	/* shrink-to-fit */
	r = boxOf(page, "e");
	CHECK_NEAR(r.width, 2 * advance);
	/* max-width: left stays, right gives way */
	r = boxOf(page, "f");
	CHECK_NEAR(r.x, 15);
	CHECK_NEAR(r.width, 30);
	/* percentages of the padding box's height */
	r = boxOf(page, "g");
	CHECK_NEAR(r.y, 15 + 11);
	CHECK_NEAR(r.height, 55);
	/* the static position: where the flow would have put it, after the paragraph (the content box: 20) */
	r = boxOf(page, "s");
	CHECK_NEAR(r.x, 20);
	CHECK_NEAR(r.y, 27);
	/* relative: moved from its place, the flow as if it had not */
	r = boxOf(page, "r");
	CHECK_NEAR(r.x, 27);
	CHECK_NEAR(r.y, 24);
	r = boxOf(page, "r2");
	CHECK_NEAR(r.x, 15);
	CHECK_NEAR(r.y, 29);
	/* fixed: the viewport, whatever is positioned around */
	r = boxOf(page, "fx");
	CHECK_NEAR(r.x, VIEWPORT_WIDTH - 10);
	CHECK_NEAR(r.y, 0);
	/* nothing positioned around: the initial containing block */
	r = boxOf(page, "i");
	CHECK_NEAR(r.x, 0);
	CHECK_NEAR(r.y, 0);
	/* in a line: after the characters before it; the line goes on as if it were not there */
	r = boxOf(page, "is");
	CHECK_NEAR(r.x, lineOf(page, "ip", 0).x + 2 * advance);
	CHECK_NEAR(r.y, lineOf(page, "ip", 0).y);
	CHECK_STR(lineText(page, "ip", 0), "abd");
	SXLayoutSize(page->layout, &width, &height);
	CHECK(height >= 5010);
	closePage(page);

	/* right to left: the static position from the right; over-constrained, left gives way */
	page = open("<body style='margin:0'><div dir=rtl style='position:relative; width:100px; height:50px'>"
		    "<div id=rs style='position:absolute; width:20px; height:5px'></div>"
		    "<div id=ro style='position:absolute; left:0; right:0; width:20px; height:5px'></div></div>");
	CHECK_NEAR(boxOf(page, "rs").x, 80);
	CHECK_NEAR(boxOf(page, "ro").x, 80);
	closePage(page);

	/* the stacking order (CSS 2.1, appendix E) */
	{
		int rgb[3];

		/* a higher z-index over, whatever the tree order */
		page = open("<body style='margin:0'>"
			    "<div style='position:absolute; z-index:2; width:50px; height:50px; background:rgb(255, 0, 0)'></div>"
			    "<div style='position:absolute; z-index:1; width:50px; height:50px; background:rgb(0, 0, 255)'></div>");
		pixelOf(page, 10, 10, rgb);
		CHECK_INT(rgb[0], 255);
		closePage(page);
		/* a negative z-index under the flow's blocks */
		page = open("<body style='margin:0'>"
			    "<div style='position:absolute; z-index:-1; width:50px; height:50px; background:rgb(255, 0, 0)'></div>"
			    "<div style='height:50px; background:rgb(0, 255, 0)'></div>");
		pixelOf(page, 10, 10, rgb);
		CHECK_INT(rgb[1], 255);
		CHECK_INT(rgb[0], 0);
		/* positioned over the flow after it in tree order; z-index inside a stacking context stays in it */
		closePage(page);
		page = open("<body style='margin:0'>"
			    "<div style='position:relative; z-index:1'>"
			    "<div style='position:absolute; z-index:100; width:50px; height:50px; background:rgb(255, 0, 0)'></div></div>"
			    "<div style='position:relative; z-index:2; width:50px; height:50px; background:rgb(0, 0, 255)'></div>"
			    "<div style='position:relative; top:-100px; height:50px; background:rgb(0, 255, 0)'></div>");
		pixelOf(page, 10, 10, rgb);
		CHECK_INT(rgb[2], 255);
		closePage(page);
		/* z-index auto: a positioned box after the flow's blocks, in tree order */
		page = open("<body style='margin:0'>"
			    "<div style='position:relative; height:50px; background:rgb(255, 0, 0)'></div>"
			    "<div style='margin-top:-50px; height:50px; background:rgb(0, 0, 255)'></div>");
		pixelOf(page, 10, 10, rgb);
		CHECK_INT(rgb[0], 255);
		closePage(page);
	}
}

/* a whole file, malloc'ed; NULL when it cannot be read */
static unsigned char *readWhole(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	unsigned char *bytes = NULL;
	long n;

	if (f && fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0
	    && (bytes = malloc((size_t)n)) != NULL && fread(bytes, 1, (size_t)n, f) == (size_t)n)
		*size = (size_t)n;
	else if (bytes) {
		free(bytes);
		bytes = NULL;
	}
	if (f)
		fclose(f);
	return bytes;
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24), p[1] = (unsigned char)(v >> 16), p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static unsigned long get32(const unsigned char *p)
{
	return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}

/* an sfnt wrapped as WOFF 1.0: each table zlib compressed when that is shorter */
#define WOFF_HEADER 44
#define WOFF_ENTRY 20
static unsigned char *makeWOFF(const unsigned char *sfnt, size_t size, size_t *outSize)
{
	unsigned tables = (unsigned)sfnt[4] << 8 | sfnt[5];
	size_t at = WOFF_HEADER + (size_t)tables * WOFF_ENTRY, total = 12 + (size_t)tables * 16;
	unsigned char *out = calloc(1, at + size * 2);

	for (unsigned i = 0; i < tables; i++) {
		const unsigned char *record = sfnt + 12 + (size_t)i * 16;
		unsigned long offset = get32(record + 8), length = get32(record + 12);
		unsigned char *entry = out + WOFF_HEADER + (size_t)i * WOFF_ENTRY;
		size_t packed = 0;
		unsigned char *z = WMZlibCompress(sfnt + offset, length, WMCompressDefault, &packed);

		memcpy(entry, record, 4);
		put32(entry + 4, at);
		if (z && packed < length) {
			memcpy(out + at, z, packed);
		} else {
			memcpy(out + at, sfnt + offset, length);
			packed = length;
		}
		free(z);
		put32(entry + 8, packed);
		put32(entry + 12, length);
		put32(entry + 16, get32(record + 4));
		at += (packed + 3) / 4 * 4;
		total += (length + 3) / 4 * 4;
	}
	memcpy(out, "wOFF", 4);
	memcpy(out + 4, sfnt, 4);
	put32(out + 8, at);
	out[12] = (unsigned char)(tables >> 8), out[13] = (unsigned char)tables;
	put32(out + 16, total);
	*outSize = at;
	return out;
}

/*
 * @font-face (Fonts 4, 4): a family of the page's own, TrueType, WOFF or
 * WOFF 2 (its glyf, loca and hmtx rebuilt), by unicode-range; WOFF 2
 * passed over by a platform that decodes no Brotli
 */
static void testFontFace(void)
{
	static const char faces[] =
		"<style>"
		"@font-face { font-family: Page; src: url(x.woff2) format('woff2'), url(sans.ttf) format('truetype') }"
		"@font-face { font-family: Packed; src: url(sans.woff) format('woff') }"
		"@font-face { font-family: Brotli; src: url(sans.woff2) format('woff2') }"
		"@font-face { font-family: Capitals; src: url(sans.ttf); unicode-range: U+0041-005A }"
		"@font-face { font-family: Bold; src: url(sans.ttf); font-weight: 700 }"
		"</style><body style='margin:0; width:4000px'>"
		"<p id=m>iiii</p><p id=t style='font-family: Page'>iiii</p><p id=w style='font-family: Packed'>iiii</p>"
		"<p id=z style='font-family: Brotli'>iiii</p>"
		"<p id=u style='font-family: Capitals'>iiii</p><p id=b style='font-family: Bold'>iiii</p>";
	SXPlatform noBrotli = testPlatform;
	Page *page;
	double mono = advance * 4;

	asked[0] = 0;
	page = open(faces);
	/* Waymaker Sans' i is narrower than the monospace one */
	CHECK_NEAR(lineOf(page, "m", 0).width, mono);
	CHECK(lineOf(page, "t", 0).width < mono * 3 / 4);
	/* the same font from WOFF and from WOFF 2 */
	CHECK_NEAR(lineOf(page, "w", 0).width, lineOf(page, "t", 0).width);
	CHECK_NEAR(lineOf(page, "z", 0).width, lineOf(page, "t", 0).width);
	/* only the capitals are the face's: the small letters the installed font's */
	CHECK_NEAR(lineOf(page, "u", 0).width, mono);
	/* the only face of its family, whatever its weight */
	CHECK_NEAR(lineOf(page, "b", 0).width, lineOf(page, "t", 0).width);
	/* a WOFF 2 that does not come: the next source */
	CHECK(strstr(asked, "http://t/x.woff2") != NULL);
	CHECK(strstr(asked, "http://t/sans.ttf") != NULL);
	closePage(page);

	/* no Brotli: the WOFF 2 sources never asked for, their family the installed font's */
	noBrotli.brotliDecode = NULL;
	platform = &noBrotli;
	asked[0] = 0;
	page = open(faces);
	CHECK(strstr(asked, "woff2") == NULL);
	CHECK_NEAR(lineOf(page, "z", 0).width, mono);
	CHECK(lineOf(page, "t", 0).width < mono * 3 / 4);
	closePage(page);
	platform = &testPlatform;
}

/* text-transform (Text 3, 2.1): Unicode's case mappings, full ones too; words capitalized; full-width */
static void testTextTransform(void)
{
	Page *page = open("<body style='margin:0; width:4000px'>"
			  "<p id=u style='text-transform:uppercase'>stra\xc3\x9f" "e \xef\xac\x81x \xc3\xa9t\xc3\xa9</p>"
			  "<p id=l style='text-transform:lowercase'>\xc3\x89T\xc3\x89 ABC</p>"
			  "<p id=c style='text-transform:capitalize'>hello wORLD don't (x) "
			  "<b>sp</b>lit</p>"
			  "<p id=f style='text-transform:full-width'>a1</p>"
			  "<p id=n>Ok</p>");

	CHECK_STR(lineText(page, "u", 0), "STRASSE FIX \xc3\x89T\xc3\x89");
	CHECK_STR(lineText(page, "l", 0), "\xc3\xa9t\xc3\xa9 abc");
	/* each word's first letter, not after an apostrophe in a word nor across an element in one */
	CHECK_STR(lineText(page, "c", 0), "Hello WORLD Don't (X) Split");
	CHECK_STR(lineText(page, "f", 0), "\xef\xbd\x81\xef\xbc\x91");
	CHECK_STR(lineText(page, "n", 0), "Ok");
	closePage(page);
}

/* a row: items side by side at their content's width, stretched to the tallest; growing, shrinking, justified */
static void testFlexRow(void)
{
	Page *page = open("<body style='margin:0'>"
			  "<div id=row style='display:flex'>"
			  "<div id=a style='width:100px'></div><div id=b style='width:100px; height:50px'></div>"
			  "<div id=c style='width:100px; align-self:flex-start'></div></div>"
			  "<div id=grow style='display:flex'><div id=g1 style='flex:1'></div><div id=g2 style='flex:2'></div>"
			  "<div id=g3 style='width:200px'></div></div>"
			  "<div id=shrink style='display:flex'><div id=s1 style='width:400px'></div>"
			  "<div id=s2 style='width:400px'></div><div id=s3 style='width:400px; min-width:300px'></div></div>"
			  "<div id=between style='display:flex; justify-content:space-between'><i id=j1 style='width:100px'>"
			  "</i><i id=j2 style='width:100px'></i><i id=j3 style='width:100px'></i></div>"
			  "<div id=center style='display:flex; justify-content:center; align-items:center; height:100px'>"
			  "<i id=k1 style='width:100px; height:20px'></i></div>"
			  "<div style='display:flex'><i id=m1 style='width:100px'></i><i id=m2 style='width:100px; "
			  "margin-left:auto'></i></div>"
			  "<div style='display:flex; flex-direction:row-reverse'><i id=r1 style='width:100px'></i>"
			  "<i id=r2 style='width:100px'></i></div>"
			  "<div style='display:flex; gap:10px'><i id=o1 style='width:100px; order:2'></i>"
			  "<i id=o2 style='width:100px'></i></div>");
	SXRect r, row = boxOf(page, "row");

	/* side by side, the auto heights stretched to the line's, flex-start keeping its own */
	CHECK_NEAR(boxOf(page, "a").x, 0);
	CHECK_NEAR(boxOf(page, "b").x, 100);
	CHECK_NEAR(boxOf(page, "c").x, 200);
	CHECK_NEAR(row.height, 50);
	CHECK_NEAR(boxOf(page, "a").height, 50);
	CHECK_NEAR(boxOf(page, "c").height, 0);
	/* the 600px left grown into 1 and 2 parts */
	CHECK_NEAR(boxOf(page, "g1").width, 200);
	CHECK_NEAR(boxOf(page, "g2").width, 400);
	CHECK_NEAR(boxOf(page, "g3").x, 600);
	/* 1200px shrunk into 800: the third held at its min-width, the others share the rest */
	CHECK_NEAR(boxOf(page, "s3").width, 300);
	CHECK_NEAR(boxOf(page, "s1").width, 250);
	CHECK_NEAR(boxOf(page, "s2").x, 250);
	/* justified */
	CHECK_NEAR(boxOf(page, "j2").x, 350);
	CHECK_NEAR(boxOf(page, "j3").x, 700);
	r = boxOf(page, "k1");
	CHECK_NEAR(r.x, 350);
	CHECK_NEAR(r.y - boxOf(page, "center").y, 40);
	/* an auto margin takes the free space */
	CHECK_NEAR(boxOf(page, "m2").x, 700);
	/* reversed: from the right */
	CHECK_NEAR(boxOf(page, "r1").x, 700);
	CHECK_NEAR(boxOf(page, "r2").x, 600);
	/* order, and the gap between */
	CHECK_NEAR(boxOf(page, "o2").x, 0);
	CHECK_NEAR(boxOf(page, "o1").x, 110);
	closePage(page);
}

/* lines wrapped, columns, inline content made items */
static void testFlexLinesAndColumns(void)
{
	char html[2048];
	Page *page;

	snprintf(html, sizeof(html),
		 "<body style='margin:0; line-height:20px'>"
		 "<div id=wrap style='display:flex; flex-wrap:wrap'><i id=w1 style='width:300px; height:10px'></i>"
		 "<i id=w2 style='width:300px; height:30px'></i><i id=w3 style='width:300px; height:5px'></i></div>"
		 "<div id=column style='display:flex; flex-direction:column; height:300px; justify-content:flex-end'>"
		 "<i id=c1 style='height:50px'></i><i id=c2 style='height:50px; align-self:center; width:100px'></i>"
		 "</div>"
		 "<div id=fill style='display:flex; flex-direction:column; height:200px'><i id=f1 style='flex:1'></i>"
		 "<i id=f2 style='height:50px'></i></div>"
		 "<div id=text style='display:flex'><a id=t1>xx</a> <span id=t2>yyy</span>z</div>"
		 "<span id=inline style='display:inline-flex'><b id=i1>aa</b><b id=i2>b</b></span>");
	page = open(html);
	{
		SXRect wrap = boxOf(page, "wrap"), column = boxOf(page, "column"), fill = boxOf(page, "fill");

		/* two on the first line, as tall as the taller; the third below */
		CHECK_NEAR(boxOf(page, "w2").x, 300);
		CHECK_NEAR(boxOf(page, "w3").x, 0);
		CHECK_NEAR(boxOf(page, "w3").y - wrap.y, 30);
		CHECK_NEAR(wrap.height, 35);
		/* a column: at its end, stretched across, or centered */
		CHECK_NEAR(boxOf(page, "c1").y - column.y, 200);
		CHECK_NEAR(boxOf(page, "c1").width, 800);
		CHECK_NEAR(boxOf(page, "c2").y - column.y, 250);
		CHECK_NEAR(boxOf(page, "c2").x, 350);
		/* growing down into the height left */
		CHECK_NEAR(boxOf(page, "f1").height, 150);
		CHECK_NEAR(boxOf(page, "f2").y - fill.y, 150);
		/* inline elements are items, side by side; the text between is an item too, white space none */
		CHECK_NEAR(boxOf(page, "t1").x, 0);
		CHECK_NEAR(boxOf(page, "t1").width, advance * 2);
		CHECK_NEAR(boxOf(page, "t2").x, advance * 2);
		CHECK_NEAR(boxOf(page, "t2").y, boxOf(page, "t1").y);
		/* inline-flex: on a line, its items side by side */
		CHECK_NEAR(boxOf(page, "i2").x - boxOf(page, "i1").x, advance * 2);
		CHECK_NEAR(boxOf(page, "inline").width, advance * 3);
	}
	closePage(page);
}

/* grid: tracks of every kind, areas, lines, spans, auto-placement, rows from content, alignment */
static void testGrid(void)
{
	char html[4096];
	Page *page;

	snprintf(html, sizeof(html),
		 "<body style='margin:0; line-height:20px'>"
		 "<div id=fr style='display:grid; grid-template-columns:100px 1fr 2fr; column-gap:10px'>"
		 "<i id=f1></i><i id=f2></i><i id=f3></i></div>"
		 "<div id=areas style='display:grid; grid-template-columns:200px 1fr; grid-template-areas:\"a b\" \"c c\"'>"
		 "<i id=ab style='grid-area:b; height:10px'></i><i id=ac style='grid-area:c; height:10px'></i>"
		 "<i id=aa style='grid-area:a; height:30px'></i></div>"
		 "<div style='display:grid; grid-template-columns:repeat(3, 100px)'><i id=s1 style='grid-column:span 2'></i>"
		 "<i id=s2></i><i id=s3></i><i id=s4 style='grid-column:1 / -1'></i></div>"
		 "<div style='display:grid; grid-template-columns:repeat(auto-fill, 100px)'>"
		 "<i></i><i></i><i></i><i></i><i></i><i></i><i></i><i></i><i id=r9 style='height:5px'></i></div>"
		 "<div id=rows style='display:grid; grid-template-columns:1fr 1fr'><i id=t1 style='height:30px'></i>"
		 "<i id=t2 style='height:50px'></i><i id=t3>x</i></div>"
		 "<div style='display:grid; grid-template-columns:200px; justify-items:center'><b id=c1>aa</b></div>"
		 "<div style='display:grid; grid-template-columns:repeat(auto-fit, 100px); justify-content:center'>"
		 "<i id=k1></i><i id=k2></i></div>"
		 "<span id=inline style='display:inline-grid; grid-template-columns:auto auto'><b>aa</b><b>b</b></span>"
		 "<div style='display:grid; grid-auto-flow:column; grid-template-rows:20px 20px'><i id=o1></i><i id=o2></i>"
		 "<i id=o3></i></div>");
	page = open(html);
	{
		SXRect areas = boxOf(page, "areas"), rows = boxOf(page, "rows");

		/* 680 shared 1:2 after the fixed track and the gaps */
		CHECK_NEAR(boxOf(page, "f2").x, 110);
		CHECK_NEAR(boxOf(page, "f2").width, 680.0 / 3);
		CHECK_NEAR(boxOf(page, "f3").x, 120 + 680.0 / 3);
		/* areas: the row as tall as its tallest, c across both columns */
		CHECK_NEAR(boxOf(page, "ab").x, 200);
		CHECK_NEAR(boxOf(page, "ab").y, areas.y);
		CHECK_NEAR(boxOf(page, "ac").y - areas.y, 30);
		CHECK_NEAR(boxOf(page, "ac").width, 800);
		/* spans and lines: s2 beside s1, s3 on the next row, s4 from the first line to the last */
		CHECK_NEAR(boxOf(page, "s1").width, 200);
		CHECK_NEAR(boxOf(page, "s2").x, 200);
		CHECK_NEAR(boxOf(page, "s3").x, 0);
		CHECK_NEAR(boxOf(page, "s4").width, 300);
		/* as many 100px columns as fit in 800: the ninth on the second row */
		CHECK_NEAR(boxOf(page, "r9").x, 0);
		/* rows from their content, auto items stretched to their row */
		CHECK_NEAR(boxOf(page, "t1").height, 30);
		CHECK_NEAR(boxOf(page, "t3").y - rows.y, 50);
		CHECK_NEAR(boxOf(page, "t3").height, 20);
		CHECK_NEAR(rows.height, 70);
		/* justify-items: center, at its content's width */
		CHECK_NEAR(boxOf(page, "c1").width, advance * 2);
		CHECK_NEAR(boxOf(page, "c1").x, 100 - advance);
		/* auto-fit: the empty tracks collapse, the two left centered */
		CHECK_NEAR(boxOf(page, "k1").x, 300);
		CHECK_NEAR(boxOf(page, "k2").x, 400);
		/* inline-grid: as wide as its columns' content */
		CHECK_NEAR(boxOf(page, "inline").width, advance * 3);
		/* by column: down the two rows, then the next column */
		CHECK_NEAR(boxOf(page, "o2").x, boxOf(page, "o1").x);
		CHECK_NEAR(boxOf(page, "o2").y - boxOf(page, "o1").y, 20);
		CHECK(boxOf(page, "o3").x > boxOf(page, "o1").x);
	}
	closePage(page);
}

static void testFloats(void)
{
	Page *page = open("<body style='margin:0'><div id=cb style='width:200px'>"
			  "<div id=f1 style='float:left; width:50px; height:20px'></div>"
			  "<div id=f2 style='float:left; width:60px; height:10px; margin-right:5px'></div>"
			  "<div id=f3 style='float:right; width:30px; height:40px'></div>"
			  "<div id=f4 style='float:left; width:100px; height:5px'></div>"
			  "<p id=p style='margin:0; height:12px'>a</p>"
			  "<div id=bfc style='overflow:hidden; height:5px'></div>"
			  "<div id=c style='clear:left; height:1px'></div>"
			  "<div id=c2 style='clear:both; height:1px'></div></div>");
	SXRect r;

	/* side by side as high as they go; a right one on the right; one that does not fit lower down */
	CHECK_NEAR(boxOf(page, "f1").x, 0);
	CHECK_NEAR(boxOf(page, "f2").x, 50);
	CHECK_NEAR(boxOf(page, "f3").x, 170);
	r = boxOf(page, "f4");
	CHECK_NEAR(r.y, 10);
	CHECK_NEAR(r.x, 50);
	/* the line beside the floats: between them */
	r = lineOf(page, "p", 0);
	CHECK_NEAR(r.x, 115);
	/* a block formatting context beside the floats, as wide as the room they leave */
	r = boxOf(page, "bfc");
	CHECK_NEAR(r.x, 150);
	CHECK_NEAR(r.width, 20);
	/* clearance: below the left floats; both: below the right one too */
	CHECK_NEAR(boxOf(page, "c").y, 20);
	CHECK_NEAR(boxOf(page, "c2").y, 40);
	closePage(page);

	/* in a line: at the line's start, the text after it; the text goes back under it when it ends */
	page = open("<body style='margin:0'><p id=p style='margin:0; width:100px'>ab<span id=f style='float:left;"
		    " width:20px; height:1px'></span>cd</p>"
		    "<div id=s style='float:left'>ab</div>"
		    "<div id=o style='overflow:hidden'><div style='float:left; width:5px; height:50px'></div></div>"
		    "<div id=n><div style='float:left; width:5px; height:50px'></div></div>"
		    "<div dir=rtl style='width:100px'><div id=is style='float:inline-start; width:10px; height:1px'></div></div>");
	r = boxOf(page, "f");
	CHECK_NEAR(r.x, 0);
	CHECK_NEAR(r.y, lineOf(page, "p", 0).y);
	CHECK_NEAR(lineOf(page, "p", 0).x, 20);
	CHECK_STR(lineText(page, "p", 0), "abcd");
	/* shrink-to-fit */
	CHECK_NEAR(boxOf(page, "s").width, 2 * advance);
	/* a block formatting context holds its floats; another box does not */
	CHECK_NEAR(boxOf(page, "o").height, 50);
	CHECK_NEAR(boxOf(page, "n").height, 0);
	/* inline-start in right to left */
	CHECK_NEAR(boxOf(page, "is").x, 90);
	closePage(page);

	/* a line too long beside a float goes below it */
	page = open("<body style='margin:0; width:100px'><div style='float:left; width:60px; height:30px'></div>"
		    "<p id=p style='margin:0; white-space:nowrap'>abcdefghijkl</p>");
	r = lineOf(page, "p", 0);
	CHECK_NEAR(r.x, 0);
	CHECK_NEAR(r.y, 30);
	closePage(page);

	/* painted over the blocks of the flow, under their lines */
	{
		int rgb[3];

		page = open("<body style='margin:0'>"
			    "<div style='float:left; width:50px; height:50px; background:rgb(255, 0, 0)'></div>"
			    "<div style='height:50px; background:rgb(0, 0, 255)'></div>");
		pixelOf(page, 10, 10, rgb);
		CHECK_INT(rgb[0], 255);
		CHECK_INT(rgb[2], 0);
		closePage(page);
	}
}

static void testTables(void)
{
	/* cells at no padding and no spacing: each column as wide as it asks */
	const char *plain = "style='border-spacing:0'";
	Page *page;
	SXRect r, a, b;
	double line;
	char html[2048];

	snprintf(html, sizeof(html), "<body style='margin:0'><style>td { padding: 0 }</style>"
		 "<table id=t %s><tr><td id=a>ab</td><td id=b>abcd</td></tr><tr><td id=c>a</td></tr></table>"
		 "<table id=s style='border-spacing:5px 3px'><tr><td id=s1>ab</td><td id=s2>a</td></tr></table>"
		 "<table %s><tr><td id=x colspan=2>abcdef</td></tr><tr><td id=y>a</td><td id=z>b</td></tr></table>"
		 "<table %s><tr><td id=rs rowspan=2>a</td><td id=r1>a</td></tr><tr><td id=r2>abc</td></tr></table>"
		 "<table style='border-spacing:0; width:100%%'><tr><td id=w1>ab</td><td id=w2>abcd</td></tr></table>",
		 plain, plain, plain);
	page = open(html);
	line = lineOf(page, "a", 0).height;
	a = boxOf(page, "a"), b = boxOf(page, "b");
	CHECK_NEAR(a.x, 0);
	CHECK_NEAR(a.width, 2 * advance);
	CHECK_NEAR(b.x, 2 * advance);
	CHECK_NEAR(b.width, 4 * advance);
	CHECK_NEAR(boxOf(page, "t").width, 6 * advance);
	CHECK_NEAR(boxOf(page, "t").height, 2 * line);
	CHECK_NEAR(boxOf(page, "c").y, a.y + line);
	/* border-spacing: around and between the cells */
	r = boxOf(page, "s");
	CHECK_NEAR(boxOf(page, "s1").x, 5);
	CHECK_NEAR(boxOf(page, "s1").y, r.y + 3);
	CHECK_NEAR(boxOf(page, "s2").x, 5 + 2 * advance + 5);
	CHECK_NEAR(r.width, 5 + 2 * advance + 5 + advance + 5);
	CHECK_NEAR(r.height, 3 + line + 3);
	/* a spanning cell's width over its columns; a spanning cell's height over its rows */
	CHECK_NEAR(boxOf(page, "x").width, 6 * advance);
	CHECK_NEAR(boxOf(page, "y").width, 3 * advance);
	CHECK_NEAR(boxOf(page, "z").x, 3 * advance);
	CHECK_NEAR(boxOf(page, "rs").height, 2 * line);
	CHECK_NEAR(boxOf(page, "r2").y, boxOf(page, "r1").y + line);
	CHECK_NEAR(boxOf(page, "r2").x, advance);
	/* a table wider than its columns ask: the rest in proportion to what they ask */
	CHECK_NEAR(boxOf(page, "w1").width, VIEWPORT_WIDTH / 3.0);
	CHECK_NEAR(boxOf(page, "w2").x, VIEWPORT_WIDTH / 3.0);
	closePage(page);

	/* the fixed layout: the first row's widths, the rest shared; percentages of the table's width */
	page = open("<body style='margin:0'><style>td { padding: 0 }</style>"
		    "<table style='border-spacing:0; table-layout:fixed; width:300px'><tr>"
		    "<td id=f1 style='width:100px'>abcdefghijklmnop</td>"
		    "<td id=f2></td><td id=f3></td></tr><tr><td id=f4 style='width:5px'>a</td></tr></table>"
		    "<table style='border-spacing:0; width:400px'><tr><td id=p1 style='width:25%'>a</td>"
		    "<td id=p2>a</td></tr></table>"
		    "<table style='border-spacing:0; width:50px'><tr><td id=m1>abcdefghij</td></tr></table>");
	CHECK_NEAR(boxOf(page, "f1").width, 100);
	CHECK_NEAR(boxOf(page, "f2").width, 100);
	CHECK_NEAR(boxOf(page, "f3").x, 200);
	CHECK_NEAR(boxOf(page, "f4").width, 100);
	CHECK_NEAR(boxOf(page, "p1").width, 100);
	CHECK_NEAR(boxOf(page, "p2").width, 300);
	/* never narrower than its content's minimum */
	CHECK_NEAR(boxOf(page, "m1").width, 10 * advance);
	closePage(page);

	/* vertical-align: top, middle, bottom, baseline; a height on the table spread over the rows */
	page = open("<body style='margin:0'><style>td { padding: 0 }</style>"
		    "<table style='border-spacing:0'><tr><td id=tall style='height:100px'>a</td>"
		    "<td id=top style='vertical-align:top'>a</td><td id=mid style='vertical-align:middle'>a</td>"
		    "<td id=bot style='vertical-align:bottom'>a</td><td id=base1 style='vertical-align:baseline;"
		    " padding-top:10px'>a</td><td id=base2 style='vertical-align:baseline'>a</td></tr></table>"
		    "<table id=h style='border-spacing:0; height:200px'><tr id=h1><td>a</td></tr><tr id=h2><td>a</td></tr>"
		    "</table>");
	line = lineOf(page, "top", 0).height;
	r = boxOf(page, "tall");
	CHECK_NEAR(r.height, 100);
	CHECK_NEAR(lineOf(page, "top", 0).y, r.y);
	CHECK_NEAR(lineOf(page, "mid", 0).y, r.y + (100 - line) / 2);
	CHECK_NEAR(lineOf(page, "bot", 0).y, r.y + 100 - line);
	CHECK_NEAR(lineOf(page, "base2", 0).y, lineOf(page, "base1", 0).y);
	CHECK_NEAR(lineOf(page, "base1", 0).y, r.y + 10);
	CHECK_NEAR(boxOf(page, "h").height, 200);
	CHECK_NEAR(boxOf(page, "h2").y - boxOf(page, "h1").y, 100);
	closePage(page);

	/* captions above and below; the header group first, the footer last; collapsed rows; right to left */
	page = open("<body style='margin:0'><style>td { padding: 0 }</style>"
		    "<table id=c style='border-spacing:0'><caption id=cap>abcdefgh</caption>"
		    "<caption id=below style='caption-side:bottom'>x</caption><tr><td id=c1>a</td></tr></table>"
		    "<table style='border-spacing:0'><tfoot><tr><td id=foot>a</td></tr></tfoot>"
		    "<tbody><tr><td id=body>a</td></tr><tr hidden><td>a</td></tr><tr><td id=after>a</td></tr></tbody>"
		    "<thead><tr><td id=head>a</td></tr></thead></table>"
		    "<table dir=rtl style='border-spacing:0'><tr><td id=rtl1>ab</td><td id=rtl2>c</td></tr></table>");
	line = lineOf(page, "c1", 0).height;
	r = boxOf(page, "c");
	/* the wrapper as wide as the widest caption, the table box centered by the caption's minimum too */
	CHECK_NEAR(r.width, 8 * advance);
	CHECK_NEAR(boxOf(page, "c1").y, r.y + line);
	CHECK_NEAR(boxOf(page, "below").y, r.y + 2 * line);
	CHECK_NEAR(r.height, 3 * line);
	CHECK(boxOf(page, "head").y < boxOf(page, "body").y);
	CHECK_NEAR(boxOf(page, "after").y, boxOf(page, "body").y + line);
	CHECK(boxOf(page, "after").y < boxOf(page, "foot").y);
	CHECK_NEAR(boxOf(page, "rtl1").x, advance);
	CHECK_NEAR(boxOf(page, "rtl2").x, 0);
	closePage(page);

	/* anonymous table boxes: cells among blocks get a table, a row and a row group; content in a row a cell */
	page = open("<body style='margin:0'><div><span id=m style='display:table-cell'>ab</span>"
		    " <span id=n style='display:table-cell'>c</span></div>"
		    "<div id=d style='display:table'><span id=e>ab</span><div id=f style='display:table-row'>"
		    "<span id=g>cd</span> <span id=k style='display:table-cell'>e</span></div></div>"
		    "<p id=p>x<span style='display:inline-table'><span style='display:table-cell'>y</span></span>z</p>");
	a = boxOf(page, "m"), b = boxOf(page, "n");
	CHECK_NEAR(b.x, a.x + a.width);
	CHECK_NEAR(b.y, a.y);
	line = lineOf(page, "m", 0).height;
	CHECK_NEAR(boxOf(page, "k").x, boxOf(page, "d").x + 2 * advance);
	CHECK_NEAR(boxOf(page, "f").y, boxOf(page, "d").y + line);
	CHECK_INT(linesOf(page, "p"), 1);
	closePage(page);

	/* collapsing borders: the wider wins, each cell and the table taking half */
	page = open("<body style='margin:0'><table id=t style='border-collapse:collapse'><tr>"
		    "<td id=c1 style='border:4px solid rgb(255, 0, 0); padding:0'>a</td>"
		    "<td id=c2 style='border:2px solid rgb(0, 0, 255); padding:0'>b</td></tr></table>");
	r = boxOf(page, "t");
	a = boxOf(page, "c1"), b = boxOf(page, "c2");
	CHECK_NEAR(a.x, 2);
	CHECK_NEAR(a.width, 4 + advance);
	CHECK_NEAR(b.x, 2 + advance + 4);
	CHECK_NEAR(b.width, 3 + advance);
	CHECK_NEAR(r.width, 2 + advance + 4 + advance + 3 + 1);
	{
		int rgb[3];

		/* the shared border is the red one */
		pixelOf(page, (int)(b.x), (int)(b.y + b.height / 2), rgb);
		CHECK_INT(rgb[0], 255);
		CHECK_INT(rgb[2], 0);
		/* the right one the blue */
		pixelOf(page, (int)(r.x + r.width - 1), (int)(b.y + b.height / 2), rgb);
		CHECK_INT(rgb[2], 255);
	}
	closePage(page);

	/* painting: a row's background in its cells, not in the spacing; empty-cells: hide */
	{
		int rgb[3];

		page = open("<body style='margin:0'><table style='border-spacing:10px'><tr style='background:rgb(255, 0, 0)'>"
			    "<td style='width:20px; height:20px; padding:0'></td>"
			    "<td style='width:20px; height:20px; padding:0; empty-cells:hide; background:rgb(0, 0, 255)'></td>"
			    "</tr></table>");
		pixelOf(page, 15, 15, rgb);
		CHECK_INT(rgb[0], 255);
		pixelOf(page, 5, 5, rgb);
		/* the spacing: the canvas, white, through it */
		CHECK_INT(rgb[1], 255);
		pixelOf(page, 45, 15, rgb);
		CHECK_INT(rgb[2], 0);
		CHECK_INT(rgb[0], 255);
		closePage(page);
	}
}

/* hostile tables: wide spans, spans to the end, many rows, nested deeper than boxes are made */
static void testHostileTables(void)
{
	enum { ROWS = 4000, WIDE = 50, CUT = 150, NESTED = 100 };
	size_t room = ROWS * 64 + (WIDE + CUT) * 64 + NESTED * 64 + 256;
	char *doc = wmalloc(room), *d = doc;
	Page *page;
	double width, height;

	d += sprintf(d, "<table style='border-collapse:collapse'><tr>");
	for (int i = 0; i < WIDE; i++)
		d += sprintf(d, "<td colspan=1000 rowspan=0 style='border:%dpx solid'>x</td>", i % 5);
	for (int i = 0; i < ROWS; i++)
		d += sprintf(d, "<tr><td rowspan=%d>%d<td colspan=%d>y", i % 7, i, i % 3 + 1);
	d += sprintf(d, "</table>");
	/* past the columns a table may have: those cells take no slot */
	d += sprintf(d, "<table><tr>");
	for (int i = 0; i < CUT; i++)
		d += sprintf(d, "<td colspan=1000>z</td>");
	d += sprintf(d, "</table>");
	for (int i = 0; i < NESTED; i++)
		d += sprintf(d, "<table><tr><td>");
	strcpy(d, "deep");
	page = open(doc);
	SXLayoutSize(page->layout, &width, &height);
	CHECK(height >= ROWS);
	{
		int rgb[3];

		pixelOf(page, 0, 0, rgb);
	}
	closePage(page);
	wfree(doc);
}
/* hostile documents: very deep, very long */
static void testHostile(void)
{
	enum { DEPTH = 100000, WORDS = 20000 };
	size_t size = DEPTH * 12 + 64;
	char *html = wmalloc(size), *s = html;
	Page *page;
	double width, height;

	s += sprintf(s, "<body>");
	for (int i = 0; i < DEPTH; i++)
		s += sprintf(s, i % 2 ? "<span>" : "<div>");
	strcpy(s, "deep");
	page = open(html);
	SXLayoutSize(page->layout, &width, &height);
	CHECK(height >= VIEWPORT_HEIGHT);
	closePage(page);

	s = html;
	s += sprintf(s, "<p>");
	for (int i = 0; i < WORDS && (size_t)(s - html) + 8 < size; i++)
		s += sprintf(s, "word ");
	page = open(html);
	SXLayoutSize(page->layout, &width, &height);
	CHECK(height > VIEWPORT_HEIGHT);
	closePage(page);

	/* counters: siblings each making a reversed counter of its own name, lists nested deeper than boxes are made */
	{
		enum { SIBLINGS = 20000, NESTED = 2000 };
		size_t room = SIBLINGS * 80 + NESTED * 96 + 64;
		char *doc = wmalloc(room), *d = doc;

		for (int i = 0; i < SIBLINGS; i++)
			d += sprintf(d, "<i style='counter-reset: reversed(c%d)'></i>", i);
		for (int i = 0; i < NESTED; i++)
			d += sprintf(d, "<ol reversed><li>");
		strcpy(d, "x");
		page = open(doc);
		SXLayoutSize(page->layout, &width, &height);
		CHECK(height >= VIEWPORT_HEIGHT);
		closePage(page);

		/* positioned boxes: siblings each of a z-index of its own, nested ones deeper than boxes are made */
		d = doc;
		for (int i = 0; i < SIBLINGS; i++)
			d += sprintf(d, "<i style='position:absolute; z-index:%d; top:%dpx'>x</i>", i % 7 - 3, i);
		for (int i = 0; i < NESTED * 2; i++)
			d += sprintf(d, i % 3 ? "<b style='position:absolute; left:1px'>" : "<b style='position:relative'>");
		strcpy(d, "x");
		page = open(doc);
		SXLayoutSize(page->layout, &width, &height);
		CHECK(height >= SIBLINGS);
		{
			int rgb[3];

			pixelOf(page, 0, 0, rgb);
		}
		closePage(page);

		/* floats: a column of them, and as many in one line of text */
		d = doc;
		for (int i = 0; i < SIBLINGS; i++)
			d += sprintf(d, "<i style='float:%s; width:%dpx; height:1px'></i>", i % 2 ? "left" : "right", i % 50);
		d += sprintf(d, "<p>");
		for (int i = 0; i < SIBLINGS / 4; i++)
			d += sprintf(d, "w <b style='float:left; width:1px; height:1px'></b>");
		strcpy(d, "x");
		page = open(doc);
		SXLayoutSize(page->layout, &width, &height);
		CHECK(height >= SIBLINGS / 50);
		closePage(page);
		wfree(doc);
	}
	wfree(html);
}

#define CHECK_SIZE(page, id, w, h) \
	do { \
		SXRect r_ = boxOf(page, id); \
		CHECK_NEAR(r_.width, w); \
		CHECK_NEAR(r_.height, h); \
	} while (0)

/* an SVG image of a data: URL, its text as it is (a valid URL's characters, no '#') */
#define SVG_DATA(attributes, content) \
	"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' " attributes ">" content "</svg>"

/* the source an img shows (HTML, 4.8.4.3): a picture's source of a type decoded, srcset by density and by sizes */
static void testImageSources(void)
{
	/* red.png is 4 by 2 px, blue.png 2 by 2 */
	Page *page = open("<body style='margin:0'>"
			  "<picture><source srcset='blue.png' type='image/webp'><source srcset='red.png' media='print'>"
			  "<source srcset='red.png 2x, blue.png' type='image/png'><img id=p src='blue.webp'></picture>"
			  "<img id=x srcset='red.png 2x' src='blue.png'>"
			  "<img id=w srcset='blue.png 100w, red.png 200w' sizes='(max-width: 10px) 5000px, 50px'>"
			  "<img id=s src='red.png'>");
	SXRect r;

	/* the webp and the print sources passed over: the PNG one, its 1x candidate */
	r = boxOf(page, "p");
	CHECK_NEAR(r.width, 2);
	/* src is the 1x candidate: chosen over the 2x */
	r = boxOf(page, "x");
	CHECK_NEAR(r.width, 2);
	/* 50px wide by sizes: 100w is 2x, 200w 4x; the nearest above 1x, shown at half its pixels */
	r = boxOf(page, "w");
	CHECK_NEAR(r.width, 1);
	CHECK_NEAR(r.height, 1);
	r = boxOf(page, "s");
	CHECK_NEAR(r.width, 4);
	closePage(page);
}

/* the replaced elements' sizes (CSS 2.1, 10.3.2, 10.6.2, 10.4; Sizing 4, aspect-ratio) */
static void testReplacedSizes(void)
{
	Page *page = open("<p id=p><img id=n src=red.png>"
			  "<img id=w src=red.png style='width:40px'>"
			  "<img id=h src=red.png style='height:10px'>"
			  "<img id=b src=red.png style='width:30px; height:7px; padding:1px; border:2px solid'>"
			  "<img id=max src=red.png style='max-width:2px'>"
			  "<img id=min src=red.png style='min-height:10px'>"
			  "<img id=both src=red.png style='max-width:2px; min-height:10px'>"
			  "<img id=gone src=none.png alt='no image'>"
			  "<svg id=s width=30 height=20></svg>"
			  "<svg id=v viewBox='0 0 4 1' style='width:100px'></svg>"
			  "<svg id=d></svg>"
			  "<svg id=a style='aspect-ratio:3/1; width:60px'></svg>"
			  "<img id=ar src=red.png style='aspect-ratio:1; width:10px'>"
			  "<img id=ara src=red.png style='aspect-ratio:auto 1; width:10px'>"
			  "</p>"
			  "<img id=block style='display:block' src=\"" SVG_DATA("viewBox='0 0 2 1'", "") "\">"
			  "<div style='position:relative; width:100px; height:100px'>"
			  "<img id=abs src=red.png style='position:absolute; left:0; top:0; height:6px'></div>"
			  "<div><img id=f src=red.png style='float:left; width:8px'></div>"
			  "<table><tr><td id=c><img src=red.png style='width:30px'></td></tr></table>");

	CHECK_SIZE(page, "n", 4, 2);
	CHECK_SIZE(page, "w", 40, 20);
	CHECK_SIZE(page, "h", 20, 10);
	CHECK_SIZE(page, "b", 36, 13);
	/* min and max with the ratio kept */
	CHECK_SIZE(page, "max", 2, 1);
	CHECK_SIZE(page, "min", 20, 10);
	/* both: the ratio given up, max-width wins (10.4's table) */
	CHECK_SIZE(page, "both", 2, 10);
	/* not loaded: its alt text instead */
	CHECK(strstr(lineText(page, "p", 0), "no image") != NULL);
	/* inline SVG: its width and height attributes, its viewBox's ratio, the default object size */
	CHECK_SIZE(page, "s", 30, 20);
	CHECK_SIZE(page, "v", 100, 25);
	CHECK_SIZE(page, "d", 300, 150);
	CHECK_SIZE(page, "a", 60, 20);
	/* aspect-ratio over the natural ratio, auto && <ratio> under it */
	CHECK_SIZE(page, "ar", 10, 10);
	CHECK_SIZE(page, "ara", 10, 5);
	/* a ratio and no size: the containing block's width */
	CHECK_SIZE(page, "block", VIEWPORT_WIDTH - 16, (VIEWPORT_WIDTH - 16) / 2.0);
	CHECK_SIZE(page, "abs", 12, 6);
	CHECK_NEAR(boxOf(page, "abs").x, 8);
	CHECK_SIZE(page, "f", 8, 4);
	CHECK(boxOf(page, "c").width >= 30);
	closePage(page);
}

#define CHECK_RGB(page, x, y, r, g, b) \
	do { \
		int rgb_[3]; \
		pixelOf(page, x, y, rgb_); \
		CHECK_INT(rgb_[0], r); \
		CHECK_INT(rgb_[1], g); \
		CHECK_INT(rgb_[2], b); \
	} while (0)

/* replaced content painted: object-fit, object-position, inline SVG */
static void testReplacedPaint(void)
{
	Page *page = open("<body style='margin:0'>"
			  "<img src=red.png style='display:block; width:40px; height:20px'>"
			  "<img src=red.png style='display:block; width:40px; height:20px; object-fit:contain; "
			  "background:lime'>"
			  "<img src=red.png style='position:absolute; left:100px; top:0; width:40px; height:40px; "
			  "object-fit:none; object-position:right 2px top 0px; background:lime'>"
			  "<svg width=20 height=10 style='position:absolute; left:160px; top:0'>"
			  "<rect width='20' height='10' fill='blue'/></svg>");

	CHECK_RGB(page, 5, 5, 255, 0, 0);
	CHECK_RGB(page, 39, 19, 255, 0, 0);
	/* contain: 40 by 20 in 40 by 20, then 40 by 20 centered in the second */
	CHECK_RGB(page, 20, 30, 255, 0, 0);
	/* none: 4 by 2 at the right less 2px, the top */
	CHECK_RGB(page, 135, 1, 255, 0, 0);
	CHECK_RGB(page, 139, 1, 0, 255, 0);
	CHECK_RGB(page, 130, 1, 0, 255, 0);
	CHECK_RGB(page, 135, 5, 0, 255, 0);
	CHECK_RGB(page, 165, 5, 0, 0, 255);
	closePage(page);
}

/* background images: layers, position, repeat, size, origin, the canvas */
static void testBackgroundImages(void)
{
	Page *page = open("<body style='margin:0'>"
			  "<div style='width:40px; height:20px; background:url(red.png) no-repeat 10px 5px, blue'></div>"
			  "<div style='width:40px; height:20px; background:url(red.png) repeat-x 0 5px, lime'></div>"
			  "<div style='position:absolute; left:50px; top:0; width:40px; height:40px; "
			  "background:url(blue.png) no-repeat right bottom, url(red.png) 0 0 / cover'></div>"
			  "<div style='position:absolute; left:100px; top:0; width:20px; height:20px; padding:5px; "
			  "background:url(red.png) no-repeat content-box, lime'></div>"
			  "<div style=\"position:absolute; left:140px; top:0; width:20px; height:20px; "
			  "background-image:url(&quot;" SVG_DATA("width='10' height='10'",
							      "<rect width='10' height='10' fill='blue'/>") "&quot;)\"></div>"
			  "<div style='position:absolute; left:170px; top:0; width:10px; height:2px; "
			  "background:url(red.png) space, lime'></div>");

	/* no-repeat at 10px 5px over blue */
	CHECK_RGB(page, 11, 6, 255, 0, 0);
	CHECK_RGB(page, 2, 2, 0, 0, 255);
	CHECK_RGB(page, 15, 6, 0, 0, 255);
	/* repeat-x: a band at y 5 to 7 */
	CHECK_RGB(page, 30, 26, 255, 0, 0);
	CHECK_RGB(page, 30, 30, 0, 255, 0);
	/* cover: the red all over, the blue one on top at the bottom right */
	CHECK_RGB(page, 51, 1, 255, 0, 0);
	CHECK_RGB(page, 89, 39, 0, 0, 255);
	CHECK_RGB(page, 86, 39, 255, 0, 0);
	/* origin: the content box (5px in) */
	CHECK_RGB(page, 106, 6, 255, 0, 0);
	CHECK_RGB(page, 102, 2, 0, 255, 0);
	/* SVG, repeated */
	CHECK_RGB(page, 145, 15, 0, 0, 255);
	/* space: 2 tiles of 4 in 10, a gap of 2 between them; once down (one fits) */
	CHECK_RGB(page, 171, 1, 255, 0, 0);
	CHECK_RGB(page, 175, 1, 0, 255, 0);
	CHECK_RGB(page, 178, 1, 255, 0, 0);
	closePage(page);

	page = open("<html style='background:url(red.png) no-repeat 0 0 / 10px 5px'><body style='margin:0'>");
	CHECK_RGB(page, 2, 2, 255, 0, 0);
	CHECK_RGB(page, 50, 50, 255, 255, 255);
	closePage(page);
}

#define CHECK_RGB_NEAR(page, x, y, r, g, b) \
	do { \
		int rgb_[3]; \
		pixelOf(page, x, y, rgb_); \
		CHECK(abs(rgb_[0] - (r)) <= 8 && abs(rgb_[1] - (g)) <= 8 && abs(rgb_[2] - (b)) <= 8); \
	} while (0)

/* gradients as background images (Images 3, 3) */
static void testGradients(void)
{
	Page *page = open("<body style='margin:0'><div style='position:relative'>"
			  "<p style='position:absolute; margin:0; left:0; top:0; width:10px; height:40px; "
			  "background:linear-gradient(red, blue)'></p>"
			  "<p style='position:absolute; margin:0; left:20px; top:0; width:40px; height:10px; "
			  "background:linear-gradient(to right, red 50%, blue 50%)'></p>"
			  "<p style='position:absolute; margin:0; left:20px; top:10px; width:40px; height:10px; "
			  "background:linear-gradient(90deg, red 10px, blue 10px)'></p>"
			  "<p style='position:absolute; margin:0; left:20px; top:20px; width:40px; height:20px; "
			  "background:linear-gradient(to bottom right, red 50%, blue 50%)'></p>"
			  "<p style='position:absolute; margin:0; left:70px; top:0; width:40px; height:10px; "
			  "background:repeating-linear-gradient(to right, red 0 5px, blue 5px 10px)'></p>"
			  "<p style='position:absolute; margin:0; left:70px; top:10px; width:40px; height:10px; "
			  "background:linear-gradient(to right, red 50%, blue 50%) 0 0 / 10px 10px'></p>"
			  "<p style='position:absolute; margin:0; left:120px; top:0; width:40px; height:40px; "
			  "background:radial-gradient(circle 10px at 20px 20px, red 50%, blue 50%)'></p>"
			  "<p style='position:absolute; margin:0; left:160px; top:0; width:40px; height:40px; "
			  "background:radial-gradient(ellipse 20px 5px, red 50%, blue 50%)'></p>"
			  "<p style='position:absolute; margin:0; left:70px; top:30px; width:20px; height:10px; "
			  "background:repeating-radial-gradient(circle at 0 0, red 3px 5px, blue 5px 7px)'></p>"
			  "</div>");

	/* top to bottom: red to blue, half way between */
	CHECK_RGB_NEAR(page, 5, 0, 252, 0, 3);
	CHECK_RGB_NEAR(page, 5, 39, 3, 0, 252);
	CHECK_RGB_NEAR(page, 5, 20, 124, 0, 131);
	/* hard stops, as percentages and as lengths */
	CHECK_RGB(page, 30, 5, 255, 0, 0);
	CHECK_RGB(page, 50, 5, 0, 0, 255);
	CHECK_RGB(page, 25, 15, 255, 0, 0);
	CHECK_RGB(page, 35, 15, 0, 0, 255);
	/* to a corner: the line from it to the other corners the boundary */
	CHECK_RGB(page, 25, 22, 255, 0, 0);
	CHECK_RGB(page, 55, 38, 0, 0, 255);
	CHECK_RGB(page, 30, 32, 255, 0, 0);
	/* repeating */
	CHECK_RGB(page, 72, 5, 255, 0, 0);
	CHECK_RGB(page, 77, 5, 0, 0, 255);
	CHECK_RGB(page, 82, 5, 255, 0, 0);
	CHECK_RGB(page, 107, 5, 0, 0, 255);
	/* tiles of a size */
	CHECK_RGB(page, 72, 15, 255, 0, 0);
	CHECK_RGB(page, 77, 15, 0, 0, 255);
	CHECK_RGB(page, 82, 15, 255, 0, 0);
	/* radial: a circle, an ellipse */
	CHECK_RGB(page, 141, 20, 255, 0, 0);
	CHECK_RGB(page, 147, 20, 0, 0, 255);
	CHECK_RGB(page, 188, 20, 255, 0, 0);
	CHECK_RGB(page, 180, 23, 0, 0, 255);
	/* repeating from 3px: what lies inside its first stop the end of a period */
	CHECK_RGB(page, 72, 30, 0, 0, 255);
	CHECK_RGB(page, 74, 30, 255, 0, 0);
	CHECK_RGB(page, 76, 30, 0, 0, 255);
	CHECK_RGB(page, 78, 30, 255, 0, 0);
	closePage(page);
}

/* the pages of a document cut at a height: their count, each one's top and bottom in tops and bottoms */
static int pagesOf(Page *page, double height, SXPage **pages)
{
	return SXPaginate(page->layout, height, pages);
}

#define CHECK_PAGE(pages, i, t, b) \
	do { \
		CHECK_NEAR((pages)[i].top, t); \
		CHECK_NEAR((pages)[i].bottom, b); \
	} while (0)

#define BLOCK(style) "<div style='height:40px; " style "'></div>"

/* pagination (Fragmentation 3, 4; Paged Media 3) */
static void testPagination(void)
{
	SXPage *pages;
	Page *page;
	int n;

	/* class A breaks: as many blocks as fit, the margins at a break truncated */
	page = open("<body style='margin:0'>" BLOCK("") BLOCK("") BLOCK("margin-top:10px") BLOCK("") BLOCK(""));
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 3);
	if (n == 3) {
		CHECK_PAGE(pages, 0, 0, 80);
		CHECK_PAGE(pages, 1, 90, 170);
		CHECK_PAGE(pages, 2, 170, 210);
		CHECK_INT(pages[0].pseudos, SXPageFirst | SXPageRight);
		CHECK_INT(pages[1].pseudos, SXPageLeft);
	}
	wfree(pages);
	closePage(page);

	/* forced breaks, on the block or carried from its first child; one at the start ignored */
	page = open("<body style='margin:0'>" BLOCK("break-before:page") BLOCK("")
		    "<div><div style='height:10px; page-break-before:always'></div></div>" BLOCK(""));
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 2);
	if (n == 2) {
		CHECK_PAGE(pages, 0, 0, 80);
		CHECK_PAGE(pages, 1, 80, 130);
	}
	wfree(pages);
	closePage(page);

	/* right: the second page is a left one, so a blank page before it */
	page = open("<body style='margin:0'>" BLOCK("") BLOCK("break-before:right") BLOCK("break-before:left"));
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 4);
	if (n == 4) {
		CHECK_INT(pages[1].pseudos, SXPageLeft | SXPageBlank);
		CHECK_PAGE(pages, 2, 40, 80);
		CHECK_INT(pages[2].pseudos, SXPageRight);
		CHECK_PAGE(pages, 3, 80, 120);
	}
	wfree(pages);
	closePage(page);

	/* avoid: inside a block, after one; dropped when nothing else fits */
	page = open("<body style='margin:0'>" BLOCK("") "<div style='height:50px; break-inside:avoid'>"
		    "<div style='height:25px'></div><div style='height:25px'></div></div>" BLOCK("break-after:avoid")
		    BLOCK("") "<div style='break-inside:avoid'>" BLOCK("") BLOCK("") BLOCK("") "</div>");
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 4);
	if (n == 4) {
		CHECK_PAGE(pages, 0, 0, 90);
		CHECK_PAGE(pages, 1, 90, 170);
		CHECK_PAGE(pages, 2, 170, 250);
		CHECK_PAGE(pages, 3, 250, 290);
	}
	wfree(pages);
	closePage(page);

	/* class C breaks between lines, orphans and widows kept */
	page = open("<body style='margin:0; line-height:20px'><p style='margin:0'>1<br>2<br>3<br>4<br>5<br>6</p>"
		    "<p style='margin:0; orphans:3; widows:1'>1<br>2<br>3<br>4<br>5<br>6<br>7</p>");
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 3);
	if (n == 3) {
		/* six lines: five would leave one, two are kept */
		CHECK_PAGE(pages, 0, 0, 80);
		/* lines 5 and 6, then three of the next: the other four on the last page */
		CHECK_PAGE(pages, 1, 80, 180);
		CHECK_PAGE(pages, 2, 180, 260);
	}
	wfree(pages);
	closePage(page);

	/* a block too tall for a page sliced; a named page on pages of its own */
	page = open("<body style='margin:0'><div style='height:250px'></div>" BLOCK("page:wide") BLOCK("page:wide")
		    BLOCK(""));
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 5);
	if (n == 5) {
		CHECK_PAGE(pages, 0, 0, 100);
		CHECK_PAGE(pages, 2, 200, 250);
		CHECK_PAGE(pages, 3, 250, 330);
		CHECK(pages[3].name && strcmp(pages[3].name, "wide") == 0);
		CHECK(pages[2].name == NULL && pages[4].name == NULL);
	}
	wfree(pages);
	closePage(page);

	/* a page painted: its slice at its top, nothing of the others */
	page = open("<body style='margin:0'>" BLOCK("background:rgb(255,0,0)") BLOCK("background:rgb(0,0,255)")
		    BLOCK("background:rgb(0,255,0)"));
	n = pagesOf(page, 100, &pages);
	CHECK_INT(n, 2);
	if (n == 2) {
		RImage *image = RCreateImage(50, 100, True);
		SXDevice *raster;

		raster = SXNewRasterDevice(image->data, (int)image->width, (int)image->height, 1, WingsPlatform(NULL));
		SXPaintPage(page->layout, &pages[1], raster, SXIdentityMatrix);
		CHECK(SXFinishRasterDevice(raster));
		CHECK_INT(image->data[(5 * 50 + 5) * 4 + 1], 255);
		CHECK_INT(image->data[(5 * 50 + 5) * 4 + 0], 0);
		CHECK_INT(image->data[(60 * 50 + 5) * 4 + 0], 255);
		CHECK_INT(image->data[(60 * 50 + 5) * 4 + 2], 255);
		RReleaseImage(image);
	}
	wfree(pages);
	closePage(page);
}

/* the page box of @page (Paged Media 3, 7, 8) */
static void testPageBox(void)
{
	Page *page = open("<style>@page { size: A5 landscape; margin: 1in 10% } @page :first { size: 300px }"
			  " @page wide { size: letter } @page :left { margin-left: 5% } @page x { size: 9px nonsense }"
			  "</style>");
	SXPageBox box;

	SXPageGeometry(page->cascade, NULL, NULL, SXPageRight, 500, 600, &box);
	CHECK_NEAR(box.width, 210 * 96 / 25.4);
	CHECK_NEAR(box.height, 148 * 96 / 25.4);
	CHECK_NEAR(box.margin[SXTop], 96);
	CHECK_NEAR(box.margin[SXLeft], box.width / 10);
	SXPageGeometry(page->cascade, NULL, NULL, SXPageFirst | SXPageLeft, 500, 600, &box);
	CHECK_NEAR(box.width, 300);
	CHECK_NEAR(box.height, 300);
	CHECK_NEAR(box.margin[SXLeft], 15);
	SXPageGeometry(page->cascade, NULL, "wide", SXPageRight, 500, 600, &box);
	CHECK_NEAR(box.width, 8.5 * 96);
	CHECK_NEAR(box.height, 11 * 96);
	/* an invalid size declaration dropped: the other rule's */
	SXPageGeometry(page->cascade, NULL, "x", SXPageRight, 500, 600, &box);
	CHECK_NEAR(box.width, 210 * 96 / 25.4);
	closePage(page);
	/* none: the caller's */
	page = open("<p>");
	SXPageGeometry(page->cascade, NULL, NULL, SXPageRight, 500, 600, &box);
	CHECK_NEAR(box.width, 500);
	CHECK_NEAR(box.height, 600);
	CHECK_NEAR(box.margin[SXTop], 0);
	closePage(page);
}


/* ---- the platform: what is installed is the platform's to say ---- */

#define TEST_FAMILY "Waymaker Mono"

typedef struct {
	int asked, fallbacks;	/* the families asked for, the fallbacks asked for 'a' */
	char last[64];		/* the last family asked for */
} TestInstalled;

/* a system with one family installed */
static SXFont *testFindFont(void *data, const char *family, int style, int *isMono)
{
	TestInstalled *t = data;

	(void)style;
	t->asked++;
	snprintf(t->last, sizeof(t->last), "%s", family);
	*isMono = 1;
	return strcasecmp(family, TEST_FAMILY) == 0 ? DocFontHandle(mono) : NULL;
}

static SXFont *testFallbackFont(void *data, unsigned codepoint, int isMono, unsigned *glyph)
{
	TestInstalled *t = data;

	(void)isMono;
	t->fallbacks += codepoint == 'a';
	*glyph = 0;
	return NULL;
}

static const char *testGenericFamily(void *data, int isMono)
{
	(void)data;
	return isMono ? TEST_FAMILY : NULL;
}

/* a device that keeps the font and glyph of the first glyph painted */
typedef struct {
	SXDevice device;	/* first */
	SXFont *font;
	unsigned glyph;
} FirstGlyph;

static void keepFirstGlyph(SXDevice *d, SXFont *font, unsigned glyph, SXMatrix glyphToPage, const SXPaint *paint,
			   const char *text)
{
	FirstGlyph *first = (FirstGlyph *)d;

	(void)glyphToPage;
	(void)paint;
	(void)text;
	if (first->font == NULL) {
		first->font = font;
		first->glyph = glyph;
	}
}

static const SXDeviceOps firstGlyphOps = { .fillGlyph = keepFirstGlyph };

/* the font that sets 'a' in the body of a document styled by css, laid out on a platform and painted; NULL when
 * none is drawn (the platform's: it outlives the layout) */
static SXFont *fontOf(const char *css, const SXPlatform *on, unsigned *glyph)
{
	char html[256];
	Page *page;
	FirstGlyph first;

	/* black: the initial color, CanvasText, is a system color, which these platforms have none of */
	snprintf(html, sizeof(html), "<style>body { color: black; %s }</style><body>a", css);
	platform = on;
	page = open(html);
	platform = &testPlatform;
	memset(&first, 0, sizeof(first));
	first.device.ops = &firstGlyphOps;
	first.device.pageToDevice = SXIdentityMatrix;
	SXPaintLayout(page->layout, &first.device, SXIdentityMatrix);
	closePage(page);
	*glyph = first.glyph;
	return first.font;
}

static void testPlatformFonts(void)
{
	TestInstalled installed;
	SXPlatform platform = { .findFont = testFindFont, .fallbackFont = testFallbackFont,
				   .genericFamily = testGenericFamily, .data = &installed };
	unsigned glyph = 0;
	SXFont *font;

	/* a family by its name, any case */
	memset(&installed, 0, sizeof(installed));
	font = fontOf("font-family: 'waymaker mono'", &platform, &glyph);
	CHECK(font == DocFontHandle(mono));
	CHECK(glyph == SXFontGlyphIndex(DocFontHandle(mono), 'a') && glyph != 0);
	/* the first installed of a list; a generic family the platform's own */
	memset(&installed, 0, sizeof(installed));
	font = fontOf("font-family: Nowhere, monospace", &platform, &glyph);
	CHECK(font == DocFontHandle(mono));
	CHECK_STR(installed.last, TEST_FAMILY);
	CHECK(installed.asked == 2);
	/* none installed: the platform's fallback asked, nothing found */
	memset(&installed, 0, sizeof(installed));
	platform.genericFamily = NULL;
	font = fontOf("font-family: Nowhere", &platform, &glyph);
	CHECK(font == NULL && installed.fallbacks == 1);
	/* no platform: no font, nothing asked of the machine the tests run on */
	CHECK(fontOf("font-family: monospace", NULL, &glyph) == NULL);
}

/* the system colors of a theme with only Canvas: dark blue */
static int themeColor(void *data, SXSystemColor which, double rgba[4])
{
	(void)data;
	if (which != SXSystemCanvas)
		return 0;
	rgba[0] = rgba[1] = 0;
	rgba[2] = 0.5;
	rgba[3] = 1;
	return 1;
}

/* the color property of #e in a document whose body is styled by css: its red, green and blue as 0xrrggbb,
 * -1 when there is none */
static long colorOf(const char *css)
{
	char html[256];
	Page *page;
	double rgba[4];
	long rgb = -1;

	snprintf(html, sizeof(html), "<style>#e { %s }</style><body><p id=e>a", css);
	page = open(html);
	if (SXLayoutColor(page->layout, byId(page->document, "e"), "color", rgba))
		rgb = lround(rgba[0] * 255) << 16 | lround(rgba[1] * 255) << 8 | lround(rgba[2] * 255);
	closePage(page);
	return rgb;
}

/* light-dark() by the used color scheme (Color Adjust 1, 2.2), system colors by the platform */
static void testColorScheme(void)
{
	SXPlatform themed = testPlatform;

	CHECK(colorOf("color: light-dark(red, blue)") == 0xff0000);	/* normal: light */
	CHECK(colorOf("color-scheme: dark; color: light-dark(red, blue)") == 0x0000ff);
	CHECK(colorOf("color-scheme: light dark; color: light-dark(red, blue)") == 0xff0000);
	prefers = "dark";
	CHECK(colorOf("color-scheme: light dark; color: light-dark(red, blue)") == 0x0000ff);
	CHECK(colorOf("color-scheme: light; color: light-dark(red, blue)") == 0xff0000);
	CHECK(colorOf("color: light-dark(red, blue)") == 0xff0000);	/* the page did not say it can be dark */
	prefers = "light";
	CHECK(colorOf("color-scheme: dark light; color: light-dark(red, blue)") == 0xff0000);
	prefers = NULL;
	/* a system color: none without the platform's, the platform's with it */
	CHECK(colorOf("color: Canvas") == -1);
	themed.systemColor = themeColor;
	platform = &themed;
	CHECK(colorOf("color: Canvas") == 0x000080);
	platform = &testPlatform;
}

int main(void)
{
	unsigned glyph;

	mono = DocOpenFontFile(FONT_FILE, 0);
	if (mono == NULL) {
		fprintf(stderr, "  cannot open %s\n", FONT_FILE);
		return 1;
	}
	glyph = W_FontFileGlyphIndex(DocFontFile(mono), 'a');
	DocFontGlyph(mono, glyph, &advance);
	advance *= FONT_SIZE;
	DocFontMetrics(mono, &ascent, &descent);
	redPNG = colorPNG(4, 2, 255, 0, 0, &redSize);
	sansTTF = readWhole(SANS_FILE, &sansTTFSize);
	if (sansTTF)
		sansWOFF = makeWOFF(sansTTF, sansTTFSize, &sansWOFFSize);
	sansWOFF2 = readWhole(SANS_WOFF2_FILE, &sansWOFF2Size);
	bluePNG = colorPNG(2, 2, 0, 0, 255, &blueSize);
	RUN(testPlatformFonts);
	RUN(testColorScheme);
	RUN(testBlockWidths);
	RUN(testMarginCollapsing);
	RUN(testLines);
	RUN(testInlineBoxes);
	RUN(testDisplay);
	RUN(testPaint);
	RUN(testLists);
	RUN(testCounters);
	RUN(testOverflowClip);
	RUN(testPositioning);
	RUN(testTextTransform);
	RUN(testFontFace);
	RUN(testFlexRow);
	RUN(testFlexLinesAndColumns);
	RUN(testGrid);
	RUN(testFloats);
	RUN(testTables);
	RUN(testHostileTables);
	RUN(testImageSources);
	RUN(testReplacedSizes);
	RUN(testReplacedPaint);
	RUN(testBackgroundImages);
	RUN(testGradients);
	RUN(testScrolledPositions);
	RUN(testTransforms);
	RUN(testEffects);
	RUN(testWidgetText);
	RUN(testWidgetLook);
	RUN(testAlignDescendants);
	RUN(testFloatsFit);
	RUN(testGridTemplateAreas);
	RUN(testFlexText);
	RUN(testStretchedFlexItem);
	RUN(testWidgetContentCentered);
	RUN(testPaintedText);
	RUN(testFloatAfterMargin);
	RUN(testPagination);
	RUN(testPageBox);
	RUN(testHostile);
	free(redPNG);
	free(bluePNG);
	DocCloseFont(mono);
	return testsDone();
}
