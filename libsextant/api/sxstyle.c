/*
 * sxstyle.c -- the style of Sextant's API (SXStyle.h) on the cascade of the core
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <Sextant/SXStyle.h>

#include "csscascadeP.h"

#include <string.h>

SXStyleCache *SXNewStyleCache(void)
{
	return W_NewCSSStyleCache();
}

void SXFreeStyleCache(SXStyleCache *cache)
{
	W_FreeCSSStyleCache(cache);
}

SXCascade *SXNewCascade(const SXCascadeOptions *options)
{
	W_CSSCascadeOptions o;

	memset(&o, 0, sizeof(o));
	if (options) {
		o.media.type = options->media.type;
		o.media.width = options->media.width;
		o.media.height = options->media.height;
		o.media.deviceWidth = options->media.deviceWidth;
		o.media.deviceHeight = options->media.deviceHeight;
		o.media.resolution = options->media.resolution;
		o.media.fontSize = options->media.fontSize;
		o.media.color = options->media.color;
		o.media.colorIndex = options->media.colorIndex;
		o.media.monochrome = options->media.monochrome;
		o.media.grid = options->media.grid;
		o.media.feature = options->media.feature;
		o.media.data = options->media.data;
		o.environment = options->environment;
		o.data = options->data;
		o.platform = options->platform;
		o.cache = options->cache;
	}
	return W_NewCSSCascade(&o);
}

void SXFreeCascade(SXCascade *cascade)
{
	W_FreeCSSCascade(cascade);
}

void SXCascadeAddStyleSheet(SXCascade *cascade, SXOrigin origin, const char *text, const char *url)
{
	W_CSSOrigin o = origin == SXOriginUserAgent ? W_CSSOriginUserAgent
	    : origin == SXOriginUser ? W_CSSOriginUser : W_CSSOriginAuthor;

	W_CSSCascadeAddText(cascade, o, text, url);
}

void SXCascadeAddDocumentStyle(SXCascade *cascade, const SXNode *document, const char *url)
{
	W_CSSCascadeAddDocument(cascade, document, url);
}

void SXCascadeAddHTMLStyle(SXCascade *cascade, const SXNode *document)
{
	W_CSSCascadeAddHTMLStyle(cascade, document);
}

static W_CSSPseudoElement corePseudo(SXPseudoElement pseudo)
{
	switch (pseudo) {
	case SXPseudoNone:
		break;
	case SXPseudoBefore:
		return W_CSSPseudoBefore;
	case SXPseudoAfter:
		return W_CSSPseudoAfter;
	case SXPseudoMarker:
		return W_CSSPseudoMarker;
	case SXPseudoFirstLine:
		return W_CSSPseudoFirstLine;
	case SXPseudoFirstLetter:
		return W_CSSPseudoFirstLetter;
	case SXPseudoPlaceholder:
		return W_CSSPseudoPlaceholder;
	case SXPseudoSelection:
		return W_CSSPseudoSelection;
	case SXPseudoBackdrop:
		return W_CSSPseudoBackdrop;
	}
	return W_CSSNoPseudoElement;
}

SXStyle *SXComputeStyle(SXCascade *cascade, const SXNode *element, const SXStyle *parent, SXPseudoElement pseudo)
{
	return W_CSSComputeStyle(cascade, element, parent, corePseudo(pseudo));
}

void SXFreeStyle(SXStyle *style)
{
	W_FreeCSSStyle(style);
}

char *SXStyleValueText(const SXStyle *style, const char *property)
{
	return W_CSSStyleValueText(style, property);
}
