/*
 * test_api.c -- Sextant used only through its public headers
 *
 * What an embedder sees (Sextant.h): the graphics context's vocabulary
 * and devices, the platform it fills in, documents read and built, their
 * style, their layout painted and cut into pages. Nothing
 * private is included here (make check-layers checks it), so what this
 * file builds on is what a program outside the engine builds on.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

#include "testplatform.h"

/* the files of the test site (testFolderPlatform), from the folder the tests run in */
#define SITE_FOLDER "tests/data/site"

#include <Sextant/Sextant.h>

#include <math.h>
#include <stdlib.h>

#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)

static void testMatrices(void)
{
	SXMatrix scale = { 2, 0, 0, 3, 0, 0 }, move = { 1, 0, 0, 1, 10, 20 }, both, inverse;
	double x, y;

	SXMatrixApply(SXIdentityMatrix, 4, 5, &x, &y);
	CHECK(NEAR(x, 4) && NEAR(y, 5));
	/* scaled, then moved */
	both = SXMatrixMultiply(move, scale);
	SXMatrixApply(both, 1, 1, &x, &y);
	CHECK(NEAR(x, 12) && NEAR(y, 23));
	CHECK(SXMatrixInverse(both, &inverse));
	SXMatrixApply(inverse, 12, 23, &x, &y);
	CHECK(NEAR(x, 1) && NEAR(y, 1));
	/* a matrix that flattens the plane has no inverse */
	CHECK(!SXMatrixInverse((SXMatrix){ 1, 2, 2, 4, 0, 0 }, &inverse));
}

static void testPaths(void)
{
	SXPath path;

	SXInitPath(&path);
	SXPathRectangle(&path, 1, 2, 3, 4);
	CHECK_INT(path.verbCount, 5);
	CHECK_INT(path.verbs[0], SXVerbMove);
	CHECK_INT(path.verbs[4], SXVerbClose);
	CHECK(NEAR(path.coordinates[0], 1) && NEAR(path.coordinates[1], 2));
	SXFreePath(&path);
	CHECK_INT(path.verbCount, 0);
	/* a line on an empty path begins a subpath where the pen is */
	SXInitPath(&path);
	SXPathLineTo(&path, 9, 9);
	CHECK_INT(path.verbCount, 2);
	CHECK_INT(path.verbs[0], SXVerbMove);
	CHECK_INT(path.verbs[1], SXVerbLine);
	SXFreePath(&path);
}

/* ---- a font of the embedder: one square glyph, for 'A' ---- */

typedef struct {
	SXFont font;		/* first: what the context is given */
	SXPath square;
} SquareFont;

static unsigned squareIndex(SXFont *font, unsigned codepoint)
{
	(void)font;
	return codepoint == 'A' ? 1 : 0;
}

static const SXPath *squareGlyph(SXFont *font, unsigned glyph, double *advance)
{
	if (glyph != 1)
		return NULL;
	*advance = 0.5;
	return &((SquareFont *)font)->square;
}

static void squareMetrics(SXFont *font, SXFontMetrics *metrics)
{
	(void)font;
	memset(metrics, 0, sizeof(*metrics));
	metrics->ascent = 0.8;
	metrics->descent = -0.2;
}

static const SXFontOps squareOps = { squareIndex, squareGlyph, squareMetrics, NULL };

/* ---- a device of the embedder: it counts what it is asked to draw ---- */

typedef struct {
	SXDevice device;	/* first */
	int fills, glyphs, links;
	double lastAlpha;
	char lastText[8];
} CountingDevice;

static void countFill(SXDevice *d, const SXPath *path, SXMatrix ctm, SXFillRule rule, const SXPaint *paint)
{
	(void)path;
	(void)ctm;
	(void)rule;
	((CountingDevice *)d)->fills++;
	((CountingDevice *)d)->lastAlpha = paint->alpha;
}

static void countGlyph(SXDevice *d, SXFont *font, unsigned glyph, SXMatrix glyphToPage, const SXPaint *paint,
		       const char *text)
{
	CountingDevice *c = (CountingDevice *)d;
	double advance = 0;

	(void)glyphToPage;
	(void)paint;
	c->glyphs += SXFontGlyph(font, glyph, &advance) != NULL && NEAR(advance, 0.5);
	snprintf(c->lastText, sizeof(c->lastText), "%s", text ? text : "");
}

static void countLink(SXDevice *d, const SXLink *link)
{
	((CountingDevice *)d)->links += link->uri != NULL;
}

/* only the operations it has a use for: the others are skipped */
static const SXDeviceOps countingOps = { .fillPath = countFill, .fillGlyph = countGlyph, .addLink = countLink };

static void testDevices(void)
{
	CountingDevice c;
	SquareFont f;
	SXPaint paint = SXSolidPaint(1, 0, 0);
	SXLink link = { 0, 0, 10, 10, "https://example.org/", 0, -1, -1, NULL };
	SXFontMetrics metrics;
	SXPath path;

	memset(&c, 0, sizeof(c));
	c.device.ops = &countingOps;
	c.device.pageToDevice = SXIdentityMatrix;
	f.font.ops = &squareOps;
	SXInitPath(&f.square);
	SXPathRectangle(&f.square, 0, 0, 0.5, 0.5);
	SXInitPath(&path);
	SXPathRectangle(&path, 0, 0, 1, 1);

	CHECK_INT(paint.kind, SXPaintSolid);
	CHECK(NEAR(paint.alpha, 1) && paint.blend == SXBlendNormal);
	SXFillPath(&c.device, &path, SXIdentityMatrix, SXFillNonZero, &paint);
	SXStrokePath(&c.device, &path, SXIdentityMatrix, NULL, &paint);	/* left NULL: skipped */
	SXPushClip(&c.device, &path, SXIdentityMatrix, SXFillEvenOdd);
	SXPopClip(&c.device);
	CHECK_INT(SXFontGlyphIndex(&f.font, 'A'), 1);
	CHECK_INT(SXFontGlyphIndex(&f.font, 'B'), 0);
	SXGetFontMetrics(&f.font, &metrics);
	CHECK(NEAR(metrics.ascent - metrics.descent, 1));
	SXFillGlyph(&c.device, &f.font, SXFontGlyphIndex(&f.font, 'A'), SXIdentityMatrix, &paint, "A");
	SXAddLink(&c.device, &link);
	CHECK_INT(c.fills, 1);
	CHECK(NEAR(c.lastAlpha, 1));
	CHECK_INT(c.glyphs, 1);
	CHECK_STR(c.lastText, "A");
	CHECK_INT(c.links, 1);
	SXFreePath(&path);
	SXFreePath(&f.square);
}

static void testImages(void)
{
	static const unsigned char bytes[] = { 0x89, 'P', 'N', 'G' };
	SXImage image;

	SXInitImage(&image, bytes, sizeof(bytes));
	CHECK(image.bytes == bytes && image.size == sizeof(bytes) && image.rgba == NULL);
	SXClearImage(&image);
	CHECK(SXSetImagePixels(&image, 2, 3));
	CHECK(image.rgba != NULL && image.width == 2 && image.height == 3);
	CHECK(image.rgba[0] == 0 && image.rgba[2 * 3 * 4 - 1] == 0);	/* transparent */
	SXClearImage(&image);
	CHECK(image.rgba == NULL);
}

/* ---- a platform: every operation may be left out ---- */

static int canvasColor(void *data, SXSystemColor which, double rgba[4])
{
	(void)data;
	if (which != SXSystemCanvas)
		return 0;
	rgba[0] = rgba[1] = rgba[2] = rgba[3] = 1;
	return 1;
}

static void testPlatform(void)
{
	SXPlatform platform = { .systemColor = canvasColor };
	double rgba[4];

	CHECK(platform.findFont == NULL && platform.load == NULL && platform.bidiClass == NULL);
	CHECK(platform.systemColor(platform.data, SXSystemCanvas, rgba) && NEAR(rgba[3], 1));
	CHECK(!platform.systemColor(platform.data, SXSystemCanvasText, rgba));
	CHECK(SXFontBold != SXFontItalic && (SXFontBold & SXFontItalic) == 0);
	CHECK(SXSystemColorCount > SXSystemVisitedText);
}

/* ---- documents (SXDOM.h) ---- */

static void testParseHTML(void)
{
	static const char html[] = "<!DOCTYPE html><title>T</title><p id=a class='x y'>Hi <b>there</b></p>"
	    "<template id=t><i>in</i></template><svg><rect/></svg>";
	SXNode *document = SXParseHTML(html, strlen(html), 1), *p, *b, *root, **all;
	const char *name, *value;
	char *text;
	int count;

	CHECK(document != NULL);
	CHECK_INT(SXGetNodeType(document), SXNodeDocument);
	CHECK(!SXDocumentIsXML(document) && !SXDocumentIsQuirks(document));
	CHECK_STR(SXDocumentEncoding(document), "UTF-8");
	CHECK_INT(SXGetNodeType(SXNodeFirstChild(document)), SXNodeDocumentType);
	root = SXDocumentElement(document);
	CHECK_STR(SXNodeName(root), "html");
	CHECK_STR(SXNodeNamespace(root), SX_HTML_NAMESPACE);
	CHECK(SXNodeOwnerDocument(root) == document && SXNodeParent(root) == document);

	p = SXGetElementById(document, "a");
	CHECK(p != NULL && SXElementIsHTML(p, "p"));
	CHECK_STR(SXElementAttribute(p, "class"), "x y");
	CHECK(SXElementAttribute(p, "title") == NULL);
	CHECK_INT(SXElementAttributeCount(p), 2);
	CHECK(SXElementAttributeAt(p, 1, &name, &value, NULL));
	CHECK_STR(name, "class");
	CHECK(!SXElementAttributeAt(p, 2, &name, &value, NULL));
	text = SXNodeTextContent(p);
	CHECK_STR(text, "Hi there");
	free(text);
	b = SXNodeLastChild(p);
	CHECK_STR(SXNodeName(b), "b");
	CHECK_STR(SXNodeData(SXNodeFirstChild(b), NULL), "there");
	CHECK(SXNodeData(b, NULL) == NULL);
	CHECK(SXNodeFollowing(b, p) == SXNodeFirstChild(b));
	CHECK(SXNodeFollowing(SXNodeFirstChild(b), p) == NULL);	/* the last under p */

	/* a template's contents are not its children */
	CHECK(SXNodeFirstChild(SXGetElementById(document, "t")) == NULL);
	CHECK_STR(SXNodeName(SXNodeFirstChild(SXTemplateContent(SXGetElementById(document, "t")))), "i");
	CHECK_STR(SXNodeNamespace(SXQuerySelector(document, "rect")), SX_SVG_NAMESPACE);

	CHECK(SXQuerySelector(document, "p.x > b") == b);
	CHECK(SXQuerySelector(document, "p.z") == NULL);
	CHECK(SXQuerySelector(document, "p[") == NULL);	/* does not parse */
	count = SXQuerySelectorAll(document, "title, b", &all);
	CHECK_INT(count, 2);
	CHECK(count == 2 && strcmp(SXNodeName(all[0]), "title") == 0 && all[1] == b);
	free(all);
	SXFreeNode(document);

	document = SXParseHTML("<p>quirks", strlen("<p>quirks"), 1);
	CHECK(SXDocumentIsQuirks(document));
	SXFreeNode(document);
}

static void testParseHTMLBytes(void)
{
	/* é in windows-1252, by the <meta> */
	static const unsigned char latin[] = "<meta charset=windows-1252><p id=a>caf\xe9";
	/* a byte order mark over the transport's label */
	static const unsigned char marked[] = "\xef\xbb\xbf<p id=a>caf\xc3\xa9";
	SXNode *document;
	char *text;

	document = SXParseHTMLBytes(latin, sizeof(latin) - 1, NULL, 1);
	CHECK_STR(SXDocumentEncoding(document), "windows-1252");
	text = SXNodeTextContent(SXGetElementById(document, "a"));
	CHECK_STR(text, "caf\xc3\xa9");
	free(text);
	SXFreeNode(document);

	document = SXParseHTMLBytes(marked, sizeof(marked) - 1, "iso-8859-2", 1);
	CHECK_STR(SXDocumentEncoding(document), "UTF-8");
	text = SXNodeTextContent(SXGetElementById(document, "a"));
	CHECK_STR(text, "caf\xc3\xa9");
	free(text);
	SXFreeNode(document);
}

static void testParseXML(void)
{
	static const unsigned char good[] = "<?xml version='1.0'?>\n<r xmlns='urn:x' xmlns:k='urn:k'><a k:v='1'/>t</r>";
	static const unsigned char bad[] = "<r>\n<a></r>";
	SXXMLError error;
	SXNode *document = SXParseXML(good, sizeof(good) - 1, "http://t/r.xml", NULL, &error), *a;
	const char *ns;

	CHECK(document != NULL && error.code == NULL);
	CHECK(SXDocumentIsXML(document));
	CHECK_STR(SXNodeNamespace(SXDocumentElement(document)), "urn:x");
	a = SXNodeFirstChild(SXDocumentElement(document));
	CHECK_STR(SXNodeName(a), "a");
	CHECK(SXElementAttributeAt(a, 0, NULL, NULL, &ns));
	CHECK_STR(ns, "urn:k");
	CHECK(SXElementAttribute(a, "v") == NULL);	/* it is in a namespace */
	SXFreeNode(document);

	CHECK(SXParseXML(bad, sizeof(bad) - 1, NULL, NULL, &error) == NULL);
	CHECK(error.code != NULL && error.line == 2);
}

static void testBuild(void)
{
	SXNode *document = SXNewDocument(0), *html = SXNewElement("html", SX_HTML_NAMESPACE);
	SXNode *p = SXNewElement("p", SX_HTML_NAMESPACE), *text = SXNewText("ab", 2), *copy;
	char *content;

	SXAppendChild(document, html);
	SXAppendChild(html, p);
	SXAppendChild(p, text);
	SXAppendData(text, "cd", 2);
	SXInsertBefore(html, SXNewComment("c", 1), p);
	SXSetAttribute(p, "id", "first");
	SXSetAttribute(p, "id", "p");
	CHECK_INT(SXElementAttributeCount(p), 1);
	CHECK(SXGetElementById(document, "p") == p);
	CHECK_INT(SXGetNodeType(SXNodeFirstChild(html)), SXNodeComment);
	CHECK(SXNodePreviousSibling(p) == SXNodeFirstChild(html));

	copy = SXCloneNode(p, 1);
	CHECK(SXNodeParent(copy) == NULL && SXNodeOwnerDocument(copy) == NULL);
	content = SXNodeTextContent(copy);
	CHECK_STR(content, "abcd");
	free(content);
	SXFreeNode(copy);

	SXRemoveNode(p);
	CHECK(SXGetElementById(document, "p") == NULL);
	SXAppendChild(SXNodeLastChild(document), p);
	CHECK(SXQuerySelector(document, "html > p#p") == p);
	SXFreeNode(document);
}

/* the XML a node writes, freed by the next call (NULL: only that) */
static const char *xmlOf(const SXNode *node)
{
	static char *last;
	size_t length;

	free(last);
	last = NULL;
	if (node == NULL)
		return "";
	last = SXSerializeXML(node, &length);
	return strlen(last) == length ? last : "(a NUL inside)";
}

static SXNode *readXML(const char *text)
{
	return SXParseXML((const unsigned char *)text, strlen(text), NULL, NULL, NULL);
}

static void testSerializeXML(void)
{
	static const char xmlns[] = "http://www.w3.org/2000/xmlns/";
	static const char xlink[] = "http://www.w3.org/1999/xlink";
	SXNode *document, *root, *e;

	/* as it was read, prefixes and declarations kept, text escaped */
	document = readXML("<?xml version='1.0'?><!-- c --><r xmlns='urn:x' xmlns:k='urn:k'>"
			   "<a k:v='1&amp;2'/>t&amp;&lt;<b>x</b><?pi data?></r>");
	CHECK_STR(xmlOf(document), "<!-- c --><r xmlns=\"urn:x\" xmlns:k=\"urn:k\"><a k:v=\"1&amp;2\"/>t&amp;&lt;"
		  "<b>x</b><?pi data?></r>");
	SXFreeNode(document);
	/* a declaration that says again what is in scope is left out */
	document = readXML("<r xmlns:k='urn:k'><k:c xmlns:k='urn:k'/></r>");
	CHECK_STR(xmlOf(document), "<r xmlns:k=\"urn:k\"><k:c/></r>");
	SXFreeNode(document);
	/* white space in an attribute kept through a reader's normalization */
	document = readXML("<r a='x&#10;y&#9;z'/>");
	CHECK_STR(xmlOf(document), "<r a=\"x&#10;y&#9;z\"/>");
	SXFreeNode(document);

	/* built: a namespace no declaration gives is declared where it begins */
	document = SXNewDocument(1);
	root = SXNewElement("ComicInfo", NULL);
	SXAppendChild(document, root);
	SXSetAttributeNS(root, xmlns, "xmlns:xsi", "http://www.w3.org/2001/XMLSchema-instance");
	e = SXNewElement("Title", NULL);
	SXAppendChild(root, e);
	SXAppendChild(e, SXNewText("A & \"B\"", 7));
	CHECK_STR(xmlOf(document), "<ComicInfo xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\">"
		  "<Title>A &amp; \"B\"</Title></ComicInfo>");
	e = SXNewElement("svg", SX_SVG_NAMESPACE);
	SXAppendChild(root, e);
	SXSetAttributeNS(e, xlink, "xlink:href", "#a");
	SXSetAttributeNS(e, xlink, "xlink:href", "#b");	/* replaced */
	CHECK_STR(xmlOf(e), "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:ns1=\"http://www.w3.org/1999/xlink\""
		  " ns1:href=\"#b\"/>");
	SXFreeNode(document);

	/* HTML as XML: its namespace declared, void elements closed as such */
	document = SXParseHTML("<p>a<br>", strlen("<p>a<br>"), 1);
	CHECK_STR(xmlOf(SXDocumentElement(document)), "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head></head>"
		  "<body><p>a<br /></p></body></html>");
	SXFreeNode(document);
	xmlOf(NULL);
}

/* ---- style (SXStyle.h) ---- */

static const char *darkScheme(void *data, const char *name)
{
	(void)data;
	return strcmp(name, "prefers-color-scheme") == 0 ? "dark" : NULL;
}

static void testStyle(void)
{
	static const char html[] = "<style>p { margin: 1px 2px } @media (min-width: 500px) { p { margin-top: 9px } }"
	    " @media (prefers-color-scheme: dark) { p { --scheme: dark } } p::before { content: 'x' }</style><p id=a>";
	SXCascadeOptions options = { .media = { .type = "screen", .width = 400, .height = 300,
						.feature = darkScheme } };
	SXNode *document = SXParseHTML(html, strlen(html), 1), *p = SXGetElementById(document, "a");
	SXCascade *cascade = SXNewCascade(&options);
	SXStyle *style, *before;
	char *text;

	SXCascadeAddHTMLStyle(cascade, document);
	SXCascadeAddDocumentStyle(cascade, document, NULL);
	SXCascadeAddStyleSheet(cascade, SXOriginUser, "p { padding-left: 3px !important }", NULL);
	style = SXComputeStyle(cascade, p, NULL, SXPseudoNone);
	text = SXStyleValueText(style, "margin-left");
	CHECK_STR(text, "2px");
	free(text);
	text = SXStyleValueText(style, "margin-top");	/* 400px wide: the @media does not apply */
	CHECK_STR(text, "1px");
	free(text);
	text = SXStyleValueText(style, "padding-left");
	CHECK_STR(text, "3px");
	free(text);
	text = SXStyleValueText(style, "--scheme");
	CHECK_STR(text, "dark");
	free(text);
	text = SXStyleValueText(style, "display");	/* the user agent's */
	CHECK_STR(text, "block");
	free(text);
	CHECK(SXStyleValueText(style, "no-such-property") == NULL);
	CHECK(SXStyleValueText(style, "--undefined") == NULL);

	before = SXComputeStyle(cascade, p, style, SXPseudoBefore);
	text = SXStyleValueText(before, "content");
	CHECK_STR(text, "\"x\"");
	free(text);
	SXFreeStyle(before);
	SXFreeStyle(style);
	SXFreeCascade(cascade);
	SXFreeNode(document);
}

/* ---- layout (SXLayout.h) ---- */

#define VIEW_WIDTH 400
#define VIEW_HEIGHT 300
#define FONT_PX 10		/* every text here: a character 5 px wide, a line 10 px high */

typedef struct {
	SXNode *document;
	SXCascade *cascade;
	SXLayout *layout;
} Laid;

static void layOut(Laid *l, const char *html, const char *medium, double width, double height)
{
	SXCascadeOptions options = { .media = { .type = medium, .width = width, .height = height },
				     .platform = &fontPlatform };
	SXLayoutOptions layout = { width, height, "http://t/", &fontPlatform, NULL };

	l->document = SXParseHTML(html, strlen(html), 1);
	l->cascade = SXNewCascade(&options);
	SXCascadeAddHTMLStyle(l->cascade, l->document);
	SXCascadeAddDocumentStyle(l->cascade, l->document, NULL);
	/* black: the initial color, CanvasText, is a system color, which this platform has none of */
	SXCascadeAddStyleSheet(l->cascade, SXOriginAuthor, "body { margin: 0; font: 10px/1 Test; color: black }", NULL);
	l->layout = SXLayoutDocument(l->cascade, l->document, &layout);
}

static void layDown(Laid *l)
{
	SXFreeLayout(l->layout);
	SXFreeCascade(l->cascade);
	SXFreeNode(l->document);
}

/* the boxes, lines, markers and generated text of a few elements, as one string in out */
static void describe(const Laid *l, char *out, size_t size)
{
	static const char *const ids[] = { "a", "b", "li", "c" };
	size_t used = 0;

	out[0] = 0;
	for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		SXNode *e = SXGetElementById(l->document, ids[i]);
		SXRect r = { 0, 0, 0, 0 }, m = { 0, 0, 0, 0 };
		char *line = e ? SXLayoutLineText(l->layout, e, 0) : NULL;
		char *marker = e ? SXLayoutMarker(l->layout, e, &m) : NULL;

		if (e)
			SXLayoutBorderBox(l->layout, e, &r);
		used += (size_t)snprintf(out + used, size - used, "%s %g %g %g %g %d [%s] [%s] %g;", ids[i], r.x, r.y,
					 r.width, r.height, e ? SXLayoutLineCount(l->layout, e) : -1, line ? line : "",
					 marker ? marker : "", m.x);
		free(line);
		free(marker);
		if (used >= size)
			return;
	}
}

/* a layout that takes over the previous one's styles is the same layout (SXLayoutOptions.previous) */
static void testLayoutPrevious(void)
{
	Laid l;
	SXLayoutOptions options = { VIEW_WIDTH, VIEW_HEIGHT, "http://t/", &fontPlatform, NULL };
	char first[1024], again[1024];

	layOut(&l, "<style>#a::before { content: counter(n) '. '; counter-increment: n } ol { counter-reset: n }"
	       "#b { width: 3em; padding: 1ex } #b::after { content: attr(id) }</style>"
	       "<ol><li id=li>x</ol><p id=a style='font-size: 20px'>A <span>B</span></p>"
	       "<div id=b>BB BB</div><p id=c style='color: red'>c", "screen", VIEW_WIDTH, VIEW_HEIGHT);
	describe(&l, first, sizeof(first));
	CHECK(strstr(first, "[1. A B]") != NULL);
	for (int i = 0; i < 3; i++) {
		options.previous = l.layout;
		l.layout = SXLayoutDocument(l.cascade, l.document, &options);
		describe(&l, again, sizeof(again));
		CHECK_STR(again, first);
	}
	layDown(&l);
}

static void testLayout(void)
{
	Laid l;
	SXRect r;
	double width, height, rgba[4];
	char *text;
	SXNode *p, *li;

	layOut(&l, "<p id=p style='width: 50px; margin: 5px 0'>AAAA BBBB CC</p>"
	       "<ul style='margin: 0; padding-left: 40px'><li id=li>x</ul><div id=gone style='display: none'></div>"
	       "<p id=c style='color: rgb(0 0 255); background-color: Canvas'>c", "screen", VIEW_WIDTH, VIEW_HEIGHT);
	p = SXGetElementById(l.document, "p");
	CHECK(SXLayoutBorderBox(l.layout, p, &r));
	CHECK(NEAR(r.x, 0) && NEAR(r.y, 5) && NEAR(r.width, 50));
	/* ten characters a line: "AAAA BBBB " fits, "CC" goes to the next */
	CHECK_INT(SXLayoutLineCount(l.layout, p), 2);
	CHECK(SXLayoutLine(l.layout, p, 1, &r) && NEAR(r.height, FONT_PX));
	CHECK(!SXLayoutLine(l.layout, p, 2, &r));
	text = SXLayoutLineText(l.layout, p, 1);
	CHECK_STR(text, "CC");
	free(text);
	CHECK(SXLayoutLineText(l.layout, p, 2) == NULL);
	CHECK(!SXLayoutBorderBox(l.layout, SXGetElementById(l.document, "gone"), &r));

	li = SXGetElementById(l.document, "li");
	text = SXLayoutMarker(l.layout, li, &r);
	CHECK(text != NULL && strlen(text) > 0 && r.x < 40);
	free(text);
	CHECK(SXLayoutMarker(l.layout, p, &r) == NULL);

	CHECK(SXLayoutColor(l.layout, SXGetElementById(l.document, "c"), "color", rgba));
	CHECK(NEAR(rgba[0], 0) && NEAR(rgba[2], 1) && NEAR(rgba[3], 1));
	/* no system color on this platform */
	CHECK(!SXLayoutColor(l.layout, SXGetElementById(l.document, "c"), "background-color", rgba));
	CHECK(!SXLayoutColor(l.layout, SXGetElementById(l.document, "c"), "border-color", rgba));	/* a shorthand */
	CHECK(!SXLayoutColor(l.layout, SXGetElementById(l.document, "gone"), "color", rgba));

	SXLayoutSize(l.layout, &width, &height);
	CHECK(NEAR(width, VIEW_WIDTH) && NEAR(height, VIEW_HEIGHT));
	layDown(&l);
}

/* ---- painting: a device that counts what it is given ---- */

typedef struct {
	SXDevice device;		/* first */
	int squares;			/* glyphs of the synthetic font's square drawn */
	double lowest;			/* the lowest baseline, in page coordinates */
} GlyphCounter;

static void countSquare(SXDevice *d, SXFont *font, unsigned glyph, SXMatrix glyphToPage, const SXPaint *paint,
			const char *text)
{
	GlyphCounter *c = (GlyphCounter *)d;

	(void)paint;
	(void)text;
	if (font == &testFont()->font && glyph == TestGlyphSquare) {
		c->squares++;
		if (glyphToPage.f > c->lowest)
			c->lowest = glyphToPage.f;
	}
}

static const SXDeviceOps glyphCounterOps = { .fillGlyph = countSquare };

static void initCounter(GlyphCounter *c)
{
	memset(c, 0, sizeof(*c));
	c->device.ops = &glyphCounterOps;
	c->device.pageToDevice = SXIdentityMatrix;
}

static void testPaint(void)
{
	Laid l;
	GlyphCounter c;

	layOut(&l, "<p>AB CD</p><p style='visibility: hidden'>EF", "screen", VIEW_WIDTH, VIEW_HEIGHT);
	initCounter(&c);
	SXPaintLayout(l.layout, &c.device, SXIdentityMatrix);
	CHECK_INT(c.squares, 4);
	initCounter(&c);
	SXPaintLayout(l.layout, &c.device, (SXMatrix){ 1, 0, 0, 1, 0, 1000 });
	CHECK_INT(c.squares, 4);
	CHECK(c.lowest > 1000);
	layDown(&l);
}

/* ---- the text and link devices ---- */

static void testTextDevice(void)
{
	Laid l;
	SXDevice *device;
	SXText *text;
	SXBox boxes[4], box;
	int length, first, count;
	char *copy;

	/* two paragraphs, a line apart: two blocks */
	layOut(&l, "<p style='margin: 0'>AB CD</p><p style='margin: 30px 0 0'>EF", "screen", VIEW_WIDTH, VIEW_HEIGHT);
	device = SXNewTextDevice();
	SXPaintLayout(l.layout, device, SXIdentityMatrix);
	text = SXFinishTextDevice(device);
	CHECK(text != NULL);
	if (text) {
		CHECK_STR(SXTextString(text), "AB CD\n\nEF\n");
		CHECK_INT(SXTextLength(text), 10);
		CHECK_INT((int)SXTextCharOffset(text, 3), 3);
		CHECK_INT((int)SXTextCharOffset(text, 10), 10);
		box = SXTextCharBox(text, 1);
		CHECK(box.x0 >= 4 && box.x1 <= 11 && box.y1 > box.y0);
		copy = SXCopyText(text, 3, 2);
		CHECK_STR(copy, "CD");
		free(copy);
		CHECK(SXCopyText(text, 9, 5) == NULL);
		CHECK_INT(SXFindText(text, "cd", 0, SXFindIgnoreCase, &length), 3);
		CHECK_INT(length, 2);
		CHECK_INT(SXFindText(text, "cd", 0, 0, &length), -1);
		CHECK_INT(SXFindText(text, "D EF", 0, 0, &length), 4);	/* across the blocks */
		CHECK_INT(SXFindText(text, "B", 10, SXFindBackwards, &length), 1);
		CHECK_INT(SXTextCharAt(text, 6, 5), 1);
		SXTextSelect(text, 1, 5, 6, 45, &first, &count);
		CHECK(first == 0 && count == 9);
		CHECK_INT(SXTextRangeBoxes(text, 0, 10, boxes, 4), 2);
		SXFreeText(text);
	}
	layDown(&l);
}

static void testLinkDevice(void)
{
	SXDevice *device = SXNewLinkDevice();
	char uri[] = "http://t/a";
	SXLink a = { 0, 0, 10, 10, uri, 0, 0, 0, NULL }, b = { 5, 5, 20, 20, NULL, 3, -1, -1, NULL };
	SXLinks *links;

	SXAddLink(device, &a);
	SXAddLink(device, &b);
	uri[0] = 'X';	/* copied */
	links = SXFinishLinkDevice(device);
	CHECK(links != NULL);
	if (links) {
		CHECK_INT(SXLinkCount(links), 2);
		CHECK_STR(SXLinkAt(links, 0)->uri, "http://t/a");
		CHECK(SXLinkAt(links, 2) == NULL);
		CHECK(SXLinkAtPoint(links, 7, 7) == SXLinkAt(links, 1));	/* the last given */
		CHECK(SXLinkAtPoint(links, 2, 2) == SXLinkAt(links, 0));
		CHECK(SXLinkAtPoint(links, 30, 30) == NULL);
		SXFreeLinks(links);
	}
}

/* the links a page paints: each a with an href, its address resolved */
static void testPaintLinks(void)
{
	Laid l;
	SXDevice *device;
	SXLinks *links;
	const SXLink *a;

	layOut(&l, "<p style='margin: 0'>xx <a href='b.html'>AB</a> C</p>"
	       "<a href='/d' style='display: block; height: 20px'>D</a><a>no href</a>", "screen", VIEW_WIDTH, VIEW_HEIGHT);
	device = SXNewLinkDevice();
	SXPaintLayout(l.layout, device, (SXMatrix){ 1, 0, 0, 1, 0, 100 });
	links = SXFinishLinkDevice(device);
	CHECK(links != NULL);
	if (links) {
		CHECK_INT(SXLinkCount(links), 2);
		a = SXLinkAtPoint(links, 17, 105);	/* on "AB": 15 px to 25 px, the line 100 to 110 */
		CHECK(a != NULL);
		CHECK_STR(a ? a->uri : NULL, "http://t/b.html");
		CHECK(a && NEAR(a->x0, 15) && NEAR(a->x1, 25) && a->y0 >= 100 && a->y1 <= 110);
		a = SXLinkAtPoint(links, 300, 115);	/* the block: the whole width */
		CHECK_STR(a ? a->uri : NULL, "http://t/d");
		CHECK(SXLinkAtPoint(links, 2, 105) == NULL);
		SXFreeLinks(links);
	}
	layDown(&l);
}

/* a page of the test site, its style sheets read from the folder: what it draws, in order */
static void testDrawListOfSite(void)
{
	SXPlatform platform = testFolderPlatform(SITE_FOLDER);
	const char *html = "<link rel=stylesheet href=style.css><body style='margin: 0; font: 10px/1 Test'>"
			   "<p>AB</p><a href='next.html'></a>";
	SXCascadeOptions options = { .media = { .type = "screen", .width = VIEW_WIDTH, .height = VIEW_HEIGHT },
				     .platform = &platform };
	SXLayoutOptions layoutOptions = { VIEW_WIDTH, VIEW_HEIGHT, TEST_SITE, &platform, NULL };
	SXNode *document = SXParseHTML(html, strlen(html), 1);
	SXCascade *cascade = SXNewCascade(&options);
	SXLayout *layout;
	TestDrawList list;
	size_t size = 0;
	unsigned char *bytes;

	/* the folder's files, and nothing else */
	bytes = platform.load(platform.data, TEST_SITE "more.css", &size);
	CHECK(bytes != NULL && size > 0);
	free(bytes);
	CHECK(platform.load(platform.data, TEST_SITE "../test_api.c", &size) == NULL);
	CHECK(platform.load(platform.data, "http://elsewhere/style.css", &size) == NULL);

	SXCascadeAddHTMLStyle(cascade, document);
	SXCascadeAddDocumentStyle(cascade, document, TEST_SITE);
	layout = SXLayoutDocument(cascade, document, &layoutOptions);
	testInitDrawList(&list);
	SXPaintLayout(layout, &list.device, SXIdentityMatrix);
	/*
	 * The blocks first (CSS 2.1, appendix E): the paragraph's background
	 * (more.css, by the @import of style.css), the link's block; then the
	 * paragraph's glyphs, red (style.css)
	 */
	CHECK_STR(testDrawListText(&list),
		  "fill 0 0 400 10 #0000FF\n"
		  "link 0 10 400 20 http://t/next.html\n"
		  "glyph A 0 8 #FF0000\n"
		  "glyph B 5 8 #FF0000\n");
	testFreeDrawList(&list);
	SXFreeLayout(layout);
	SXFreeCascade(cascade);
	SXFreeNode(document);
}

#define PAGE_HEIGHT 150

static void testPages(void)
{
	Laid l;
	SXPage *pages;
	SXPageBox box;
	GlyphCounter c;
	int count;

	layOut(&l, "<style>@page { margin: 10px } @page :first { margin-top: 20px } div { height: 100px }</style>"
	       "<div>A</div><div>B</div><div style='break-before: page'>C</div>", "print", VIEW_WIDTH, PAGE_HEIGHT);
	count = SXPaginate(l.layout, PAGE_HEIGHT, &pages);
	CHECK_INT(count, 3);
	CHECK(count == 3 && pages[0].pseudos == (SXPageFirst | SXPageRight) && pages[1].pseudos == SXPageLeft);
	CHECK(count == 3 && NEAR(pages[1].top, 100));
	initCounter(&c);
	if (count == 3)
		SXPaintPage(l.layout, &pages[2], &c.device, SXIdentityMatrix);
	CHECK_INT(c.squares, 1);
	free(pages);
	CHECK_INT(SXPaginate(l.layout, 0, &pages), 0);

	SXPageGeometry(l.cascade, NULL, NULL, SXPageFirst | SXPageRight, 500, 600, &box);
	CHECK(NEAR(box.width, 500) && NEAR(box.height, 600));
	CHECK(NEAR(box.margin[SXTop], 20) && NEAR(box.margin[SXLeft], 10));
	SXPageGeometry(l.cascade, NULL, NULL, SXPageLeft, 500, 600, &box);
	CHECK(NEAR(box.margin[SXTop], 10));
	layDown(&l);
}

/* ---- UTF-8 (SXUnicode.h) ---- */

/* text encoded as a form is submitted (Encoding Standard, html error mode) */
static void testEncodeText(void)
{
	size_t size;
	unsigned char *b;

	/* windows-1252: "ação €" in its bytes, the euro its 0x80; what it lacks a character reference */
	b = SXEncodeText("latin1", "a\xC3\xA7\xC3\xA3o \xE2\x82\xAC \xE6\x97\xA5", 14, &size);
	CHECK(b != NULL);
	CHECK_STR((char *)b, "a\xE7\xE3o \x80 &#26085;");
	CHECK_INT((int)size, 15);
	free(b);
	/* UTF-8 as it is; UTF-16's output encoding is UTF-8; an unknown label UTF-8 */
	b = SXEncodeText("utf-8", "\xE6\x97\xA5", 3, &size);
	CHECK_STR((char *)b, "\xE6\x97\xA5");
	free(b);
	b = SXEncodeText("utf-16le", "\xC3\xA7", 2, &size);
	CHECK_STR((char *)b, "\xC3\xA7");
	free(b);
	b = SXEncodeText("no such encoding", "x", 1, &size);
	CHECK_STR((char *)b, "x");
	CHECK_INT((int)size, 1);
	free(b);
}

static void testUtf8(void)
{
	static const unsigned points[] = { 0x41, 0xE9, 0x20AC, 0x1F600 };
	char out[SX_UTF8_MAX];
	unsigned c;

	for (size_t i = 0; i < sizeof(points) / sizeof(points[0]); i++) {
		int n = SXUtf8Encode(points[i], out);

		CHECK_INT(n, (int)i + 1);
		CHECK_INT(SXUtf8Decode(out, (size_t)n, &c), n);
		CHECK_INT(c, points[i]);
	}
	/* a surrogate is no character: written as U+FFFD */
	CHECK_INT(SXUtf8Encode(0xD800, out), 3);
	CHECK_INT(SXUtf8Decode(out, 3, &c), 3);
	CHECK_INT(c, SX_REPLACEMENT_CHARACTER);
	/* a stray continuation byte: U+FFFD, one byte */
	CHECK_INT(SXUtf8Decode("\x80" "A", 2, &c), 1);
	CHECK_INT(c, SX_REPLACEMENT_CHARACTER);
	CHECK_INT(SXUtf8Decode("", 0, &c), 0);
}

static void testVersion(void)
{
	CHECK_INT(SXVersion(), SX_VERSION_MAJOR * 1000 + SX_VERSION_MINOR);
}

/* references resolved as links and redirections are followed */
static void testResolveURL(void)
{
	static const char *const cases[][3] = {
		{ "http://example.org/a/b.html", "c.html", "http://example.org/a/c.html" },
		{ "http://example.org/a/b.html", "/x?y#z", "http://example.org/x?y#z" },
		{ "http://example.org/a/b.html", "//other.net/p", "http://other.net/p" },
		{ "http://example.org/a/b/", "../../c", "http://example.org/c" },
		{ "https://example.org/a", "http://plain.org/", "http://plain.org/" },
		{ NULL, "http://example.org/", "http://example.org/" },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char *url = SXResolveURL(cases[i][0], cases[i][1]);

		CHECK_STR(url, cases[i][2]);
		free(url);
	}
	CHECK(SXResolveURL("http://example.org/", NULL) == NULL);
}

/* a property's computed value of the element of an id, a new string */
static char *valueOf(SXCascade *c, const SXNode *document, const char *id, const char *property)
{
	SXStyle *style = SXComputeStyle(c, SXGetElementById(document, id), NULL, SXPseudoNone);
	char *text = SXStyleValueText(style, property);

	SXFreeStyle(style);
	return text;
}

/* the style cache (SXStyle.h): the same styles with it as without, for cascades of other media from one cache */
static void testStyleCache(void)
{
	static const char html[] = "<style>@media (min-width: 500px) { p { color: rgb(200 0 0) } }"
				   "body { padding: 3px } p { margin: 1px 2px; background: url(a.png) no-repeat; padding: inherit }"
				   "p { color: rgb(0 0 200) }"
				   "@media (min-width: 500px) { p { color: rgb(200 0 0) } }</style><p id=p>x</p>";
	static const char *const properties[] = { "color", "margin-left", "margin-top", "background-image", "padding-top",
		"background-repeat" };
	SXNode *document = SXParseHTML(html, strlen(html), 0);
	SXStyleCache *cache = SXNewStyleCache();
	const double widths[] = { 800, 300, 800 };

	CHECK(cache != NULL);
	for (size_t w = 0; w < sizeof(widths) / sizeof(widths[0]); w++) {
		SXCascadeOptions plain = { .media = { .type = "screen", .width = widths[w], .height = 600 } };
		SXCascadeOptions cached = plain;
		SXCascade *a, *b;

		cached.cache = cache;
		a = SXNewCascade(&plain);
		b = SXNewCascade(&cached);
		SXCascadeAddDocumentStyle(a, document, "http://t/dir/");
		SXCascadeAddDocumentStyle(b, document, "http://t/dir/");
		for (size_t p = 0; p < sizeof(properties) / sizeof(properties[0]); p++) {
			char *x = valueOf(a, document, "p", properties[p]), *y = valueOf(b, document, "p", properties[p]);

			CHECK_STR(y, x);
			free(x);
			free(y);
		}
		/* the medium of each cascade: red at 800px, blue at 300px */
		{
			char *color = valueOf(b, document, "p", "color");

			CHECK_STR(color, widths[w] > 500 ? "rgb(200, 0, 0)" : "rgb(0, 0, 200)");
			free(color);
		}
		SXFreeCascade(a);
		SXFreeCascade(b);
	}
	/* the URL resolved against the document's base, the shorthand expanded */
	{
		SXCascadeOptions options = { .media = { .type = "screen", .width = 800, .height = 600 }, .cache = cache };
		SXCascade *c = SXNewCascade(&options);
		char *image, *margin;

		SXCascadeAddDocumentStyle(c, document, "http://t/dir/");
		image = valueOf(c, document, "p", "background-image");
		margin = valueOf(c, document, "p", "margin-right");
		CHECK_STR(image, "url(\"http://t/dir/a.png\")");
		CHECK_STR(margin, "2px");
		{
			/* a shorthand of a CSS-wide keyword: each longhand inherits */
			SXStyle *body = SXComputeStyle(c, SXQuerySelector(document, "body"), NULL, SXPseudoNone);
			SXStyle *p = SXComputeStyle(c, SXGetElementById(document, "p"), body, SXPseudoNone);
			char *padding = SXStyleValueText(p, "padding-top");

			CHECK_STR(padding, "3px");
			free(padding);
			SXFreeStyle(p);
			SXFreeStyle(body);
		}
		free(image);
		free(margin);
		SXFreeCascade(c);
	}
	SXFreeStyleCache(cache);
	SXFreeNode(document);
}

int main(void)
{
	RUN(testResolveURL);
	RUN(testMatrices);
	RUN(testPaths);
	RUN(testDevices);
	RUN(testImages);
	RUN(testPlatform);
	RUN(testParseHTML);
	RUN(testParseHTMLBytes);
	RUN(testParseXML);
	RUN(testBuild);
	RUN(testSerializeXML);
	RUN(testStyle);
	RUN(testLayout);
	RUN(testPaint);
	RUN(testPages);
	RUN(testTextDevice);
	RUN(testLinkDevice);
	RUN(testPaintLinks);
	RUN(testDrawListOfSite);
	RUN(testStyleCache);
	RUN(testLayoutPrevious);
	RUN(testEncodeText);
	RUN(testUtf8);
	RUN(testVersion);
	return testsDone();
}
