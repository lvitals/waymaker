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
#include "csslayoutP.h"
#include "htmlP.h"

#include <WINGs/WUtil.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FONT_FILE "data/fonts/WaymakerMono-Regular.ttf"
#define VIEWPORT_WIDTH 800
#define VIEWPORT_HEIGHT 600
#define FONT_SIZE 16		/* medium */
#define NEAR(a, b) (fabs((a) - (b)) < 1e-6)

static W_DocFont *mono;
static double advance;		/* of every glyph, px at 16px */
static double ascent, descent;	/* ems */

static W_DocFont *testFont(void *data, const W_CSSStyle *style, unsigned cp, unsigned *glyph)
{
	(void)data;
	(void)style;
	*glyph = W_FontFileGlyphIndex(W_DocFontFile(mono), cp);
	return mono;
}

static int testMetrics(void *data, const W_CSSStyle *style, double metrics[5])
{
	(void)data;
	(void)style;
	memset(metrics, 0, sizeof(double) * 5);
	return 0;
}

typedef struct {
	W_DomNode *document;
	W_CSSCascade *cascade;
	W_CSSLayout *layout;
} Page;

static Page *open(const char *html)
{
	Page *page = wmalloc(sizeof(Page));
	W_CSSCascadeOptions options;
	W_CSSLayoutOptions layout;

	memset(&options, 0, sizeof(options));
	options.media.type = "screen";
	options.media.width = VIEWPORT_WIDTH;
	options.media.height = VIEWPORT_HEIGHT;
	options.fontMetrics = testMetrics;
	page->document = W_ParseHTML(html, strlen(html), 1);
	page->cascade = W_NewCSSCascade(&options);
	W_CSSCascadeAddHTMLStyle(page->cascade, page->document);
	W_CSSCascadeAddDocument(page->cascade, page->document, NULL);
	memset(&layout, 0, sizeof(layout));
	layout.font = testFont;
	layout.viewportWidth = VIEWPORT_WIDTH;
	layout.viewportHeight = VIEWPORT_HEIGHT;
	page->layout = W_CSSLayoutDocument(page->cascade, page->document, &layout);
	return page;
}

static void closePage(Page *page)
{
	W_FreeCSSLayout(page->layout);
	W_FreeCSSCascade(page->cascade);
	W_FreeDomNode(page->document);
	wfree(page);
}

static const W_DomNode *byId(const W_DomNode *node, const char *id)
{
	for (const W_DomNode *n = node; n; n = n->next) {
		const char *value = n->type == W_DomElement ? W_DomAttributeValue(n, "id") : NULL;
		const W_DomNode *found;

		if (value && strcmp(value, id) == 0)
			return n;
		if ((found = byId(n->first, id)) != NULL)
			return found;
	}
	return NULL;
}

static W_CSSRect boxOf(Page *page, const char *id)
{
	W_CSSRect r = { -1, -1, -1, -1 };
	const W_DomNode *e = byId(page->document, id);

	if (e == NULL || !W_CSSLayoutBorderBox(page->layout, e, &r))
		fprintf(stderr, "  no box for #%s\n", id);
	return r;
}

static int linesOf(Page *page, const char *id)
{
	const W_DomNode *e = byId(page->document, id);

	return e ? W_CSSLayoutLineCount(page->layout, e) : -1;
}

static W_CSSRect lineOf(Page *page, const char *id, int line)
{
	W_CSSRect r = { -1, -1, -1, -1 };
	const W_DomNode *e = byId(page->document, id);

	if (e)
		W_CSSLayoutLine(page->layout, e, line, &r);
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
	W_CSSRect r;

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
	W_CSSRect a = boxOf(page, "a"), b = boxOf(page, "b"), c = boxOf(page, "c"), d = boxOf(page, "d");
	W_CSSRect f = boxOf(page, "f"), g = boxOf(page, "g"), h = boxOf(page, "h");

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
	W_CSSRect r;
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
	W_CSSRect r;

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
	W_CSSRect r;

	CHECK(!W_CSSLayoutBorderBox(page->layout, byId(page->document, "a"), &r));
	CHECK(!W_CSSLayoutBorderBox(page->layout, byId(page->document, "b"), &r));
	CHECK(W_CSSLayoutBorderBox(page->layout, byId(page->document, "c"), &r));
	CHECK_INT(linesOf(page, "d"), 1);
	r = lineOf(page, "d", 0);
	CHECK_NEAR(r.width, advance * 3);	/* ::before and ::after */
	closePage(page);
}

/* the page painted: its background, a border and text */
static void testPaint(void)
{
	Page *page = open("<body style='margin:0; background:rgb(0, 0, 255)'>"
			  "<div style='margin:10px; border:4px solid rgb(255, 0, 0); height:20px; "
			  "background:rgb(0, 255, 0); color:black; font-size:20px'>ab</div>");
	RImage *image = RCreateImage(VIEWPORT_WIDTH / 4, VIEWPORT_HEIGHT / 10, 0);
	W_RasterDevice raster;
	int dark = 0;

	CHECK(image != NULL);
	if (image == NULL) {
		closePage(page);
		return;
	}
	W_InitRasterDevice(&raster, image, 1);
	/* CSS px as points: one each */
	W_CSSPaintLayout(page->layout, &raster.device, W_IdentityMatrix);
	CHECK(W_FinishRasterDevice(&raster));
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
	W_CSSLayoutSize(page->layout, &width, &height);
	CHECK(height >= VIEWPORT_HEIGHT);
	closePage(page);

	s = html;
	s += sprintf(s, "<p>");
	for (int i = 0; i < WORDS && (size_t)(s - html) + 8 < size; i++)
		s += sprintf(s, "word ");
	page = open(html);
	W_CSSLayoutSize(page->layout, &width, &height);
	CHECK(height > VIEWPORT_HEIGHT);
	closePage(page);
	wfree(html);
}

int main(void)
{
	unsigned glyph;

	mono = W_DocOpenFontFile(FONT_FILE, 0);
	if (mono == NULL) {
		fprintf(stderr, "  cannot open %s\n", FONT_FILE);
		return 1;
	}
	glyph = W_FontFileGlyphIndex(W_DocFontFile(mono), 'a');
	W_DocFontGlyph(mono, glyph, &advance);
	advance *= FONT_SIZE;
	W_DocFontMetrics(mono, &ascent, &descent);
	RUN(testBlockWidths);
	RUN(testMarginCollapsing);
	RUN(testLines);
	RUN(testInlineBoxes);
	RUN(testDisplay);
	RUN(testPaint);
	RUN(testHostile);
	W_DocCloseFont(mono);
	return testsDone();
}
