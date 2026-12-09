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

/* an outside marker's text, "" when there is none */
static const char *markerOf(Page *page, const char *id, W_CSSRect *rect)
{
	static char text[256];
	W_CSSRect r;
	const W_DomNode *e = byId(page->document, id);

	text[0] = 0;
	if (e == NULL || !W_CSSLayoutMarker(page->layout, e, rect ? rect : &r, text, sizeof(text)))
		text[0] = 0;
	return text;
}

static const char *lineText(Page *page, const char *id, int line)
{
	static char text[256];
	const W_DomNode *e = byId(page->document, id);

	text[0] = 0;
	if (e == NULL || !W_CSSLayoutLineText(page->layout, e, line, text, sizeof(text)))
		strcpy(text, "(no line)");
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
	W_CSSRect m, li, line;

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
	RImage *image = RCreateImage(VIEWPORT_WIDTH / 4, VIEWPORT_HEIGHT / 10, 0);
	W_RasterDevice raster;

	rgb[0] = rgb[1] = rgb[2] = -1;
	if (image == NULL)
		return;
	W_InitRasterDevice(&raster, image, 1);
	W_CSSPaintLayout(page->layout, &raster.device, W_IdentityMatrix);
	if (W_FinishRasterDevice(&raster)) {
		int channels = image->format == RRGBAFormat ? 4 : 3;

		for (int c = 0; c < 3; c++)
			rgb[c] = image->data[(y * (int)image->width + x) * channels + c];
	}
	RReleaseImage(image);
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
	W_CSSRect r;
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
	W_CSSLayoutSize(page->layout, &width, &height);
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
	W_CSSRect r;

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
	W_CSSRect r, a, b;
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
	W_CSSLayoutSize(page->layout, &width, &height);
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
		W_CSSLayoutSize(page->layout, &width, &height);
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
		W_CSSLayoutSize(page->layout, &width, &height);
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
		W_CSSLayoutSize(page->layout, &width, &height);
		CHECK(height >= SIBLINGS / 50);
		closePage(page);
		wfree(doc);
	}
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
	RUN(testLists);
	RUN(testCounters);
	RUN(testPositioning);
	RUN(testFloats);
	RUN(testTables);
	RUN(testHostileTables);
	RUN(testHostile);
	W_DocCloseFont(mono);
	return testsDone();
}
