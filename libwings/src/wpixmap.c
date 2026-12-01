/*
 * wpixmap.c -- WMPixmap: an RGBA image owned by a screen
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"

#include <stdlib.h>
#include <string.h>

static WMPixmap *pixmapWithImage(WMScreen *scr, RImage *image)
{
	WMPixmap *pix = wmalloc(sizeof(WMPixmap));

	pix->screen = scr;
	pix->refCount = 1;
	pix->image = image;
	return pix;
}

/* Converts any RImage to a new RGBA copy. */
static RImage *toRGBA(RImage *image)
{
	RImage *copy;
	int x, y;

	if (image->format == RRGBAFormat)
		return RCloneImage(image);
	copy = RCreateImage((unsigned)image->width, (unsigned)image->height, 1);
	if (copy == NULL)
		return NULL;
	for (y = 0; y < image->height; y++)
		for (x = 0; x < image->width; x++) {
			RColor c;

			RGetPixel(image, x, y, &c);
			c.alpha = 255;
			ROperatePixel(copy, RClearOperation, x, y, &c);
		}
	return copy;
}

void WMSetPixmapOutlined(WMPixmap *pixmap, Bool flag)
{
	if (pixmap)
		pixmap->outlined = flag ? True : False;
}

WMPixmap *WMRetainPixmap(WMPixmap *pixmap)
{
	if (pixmap)
		pixmap->refCount++;
	return pixmap;
}

void WMReleasePixmap(WMPixmap *pixmap)
{
	if (pixmap == NULL || --pixmap->refCount > 0)
		return;
	if (pixmap->freeDraw)
		pixmap->freeDraw(pixmap->drawData);
	if (pixmap->freeRender)
		pixmap->freeRender(pixmap->renderData);
	free(pixmap->devPixels);
	free(pixmap->outline);
	RReleaseImage(pixmap->image);
	wfree(pixmap);
}

WMPixmap *WMCreatePixmap(WMScreen *scr, int width, int height, int depth, Bool masked)
{
	RImage *image;

	(void)depth;
	if (width <= 0 || height <= 0)
		return NULL;
	image = RCreateImage((unsigned)width, (unsigned)height, 1);
	if (image == NULL)
		return NULL;
	if (!masked) {
		/* an unmasked pixmap starts opaque black, like a new X pixmap */
		RColor black = { 0, 0, 0, 255 };

		RClearImage(image, &black);
	}
	return pixmapWithImage(scr, image);
}

/*
 * The alpha channel is kept. As with the X version, pixels whose alpha is
 * below `threshold` are fully transparent.
 */
WMPixmap *WMCreatePixmapFromRImage(WMScreen *scr, RImage *image, int threshold)
{
	RImage *copy;

	if (image == NULL)
		return NULL;
	copy = toRGBA(image);
	if (copy == NULL)
		return NULL;
	if (threshold > 0) {
		size_t i, n = (size_t)copy->width * (size_t)copy->height;

		for (i = 0; i < n; i++)
			if (copy->data[i * 4 + 3] < threshold)
				copy->data[i * 4 + 3] = 0;
	}
	return pixmapWithImage(scr, copy);
}

WMPixmap *WMCreatePixmapWithRenderer(WMScreen *scr, RImage *image, WMPixmapRenderProc *render, void *data,
				     void (*freeData)(void *data))
{
	WMPixmap *pix = WMCreatePixmapFromRImage(scr, image, 0);

	if (pix == NULL) {
		if (freeData)
			freeData(data);
		return NULL;
	}
	pix->render = render;
	pix->renderData = data;
	pix->freeRender = freeData;
	return pix;
}

/*
 * The pixmap at the size it takes on a device of that scale, premultiplied
 * ARGB (made once for each size): its renderer's, or its image scaled
 * smoothly. NULL when it cannot be made (it is then painted as any image).
 */
const uint32_t *W_PixmapAtDeviceSize(WMPixmap *pix, unsigned width, unsigned height)
{
	RImage *img = NULL, *fit;
	uint32_t *px;
	size_t i, n;

	if (pix->devPixels && pix->devWidth == width && pix->devHeight == height)
		return pix->devPixels;
	if (width == 0 || height == 0 || width > 8192 || height > 8192)
		return NULL;
	if (pix->render)
		img = pix->render(pix->renderData, width, height);
	if (img == NULL)
		img = RSmoothScaleImage(pix->image, width, height);
	if (img == NULL)
		return NULL;
	/* the renderer's a pixel off (its proportions kept): to the size asked */
	if ((unsigned)img->width != width || (unsigned)img->height != height) {
		fit = RSmoothScaleImage(img, width, height);
		RReleaseImage(img);
		if ((img = fit) == NULL)
			return NULL;
	}
	n = (size_t)width * height;
	px = malloc(n * sizeof(uint32_t));
	if (px == NULL) {
		RReleaseImage(img);
		return NULL;
	}
	for (i = 0; i < n; i++) {
		const unsigned char *s = img->data + i * (img->format == RRGBAFormat ? 4 : 3);
		unsigned a = img->format == RRGBAFormat ? s[3] : 255;

		px[i] = (uint32_t)a << 24 | (uint32_t)(s[0] * a / 255) << 16 | (uint32_t)(s[1] * a / 255) << 8 |
			(uint32_t)(s[2] * a / 255);
	}
	RReleaseImage(img);
	free(pix->devPixels);
	pix->devPixels = px;
	pix->devWidth = width;
	pix->devHeight = height;
	return px;
}

WMPixmap *WMCreatePixmapFromXPMData(WMScreen *scr, char **data)
{
	RImage *image = RCreateImageFromXPMData(data);
	WMPixmap *pix;

	if (image == NULL)
		return NULL;
	pix = WMCreatePixmapFromRImage(scr, image, 0);
	RReleaseImage(image);
	return pix;
}

WMPixmap *WMCreatePixmapFromFile(WMScreen *scr, const char *fileName)
{
	RImage *image = RLoadImage(fileName, 0);
	WMPixmap *pix;

	if (image == NULL)
		return NULL;
	pix = WMCreatePixmapFromRImage(scr, image, 0);
	RReleaseImage(image);
	return pix;
}

WMPixmap *WMCreateBlendedPixmapFromRImage(WMScreen *scr, RImage *image, const RColor *color)
{
	RImage *copy;

	if (image == NULL)
		return NULL;
	copy = toRGBA(image);
	if (copy == NULL)
		return NULL;
	RCombineImageWithColor(copy, color);
	return pixmapWithImage(scr, copy);
}

WMPixmap *WMCreateBlendedPixmapFromFile(WMScreen *scr, const char *fileName, const RColor *color)
{
	return WMCreateScaledBlendedPixmapFromFile(scr, fileName, color, 0, 0);
}

WMPixmap *WMCreateScaledBlendedPixmapFromFile(WMScreen *scr, const char *fileName,
					      const RColor *color, unsigned int width,
					      unsigned int height)
{
	RImage *image = RLoadImage(fileName, 0);
	WMPixmap *pix;

	if (image == NULL)
		return NULL;
	/* scale down only, keeping the aspect ratio */
	if ((width && (unsigned)image->width > width) || (height && (unsigned)image->height > height)) {
		double sx = width ? (double)width / image->width : 1e9;
		double sy = height ? (double)height / image->height : 1e9;
		double s = sx < sy ? sx : sy;
		unsigned nw = (unsigned)(image->width * s + 0.5), nh = (unsigned)(image->height * s + 0.5);
		RImage *scaled;

		if (nw == 0)
			nw = 1;
		if (nh == 0)
			nh = 1;
		scaled = RSmoothScaleImage(image, nw, nh);
		RReleaseImage(image);
		image = scaled;
		if (image == NULL)
			return NULL;
	}
	pix = WMCreateBlendedPixmapFromRImage(scr, image, color);
	RReleaseImage(image);
	return pix;
}

WMSize WMGetPixmapSize(WMPixmap *pixmap)
{
	WMSize size = { 0, 0 };

	if (pixmap) {
		size.width = (unsigned)pixmap->image->width;
		size.height = (unsigned)pixmap->image->height;
	}
	return size;
}

RImage *WMGetPixmapRImage(WMPixmap *pixmap)
{
	return pixmap ? pixmap->image : NULL;
}

/* --- system pixmaps ------------------------------------------------- */

static RColor towards(RColor c, int to, float t)
{
	RColor r = { (unsigned char)(c.red + (to - c.red) * t + 0.5f), (unsigned char)(c.green + (to - c.green) * t + 0.5f),
		     (unsigned char)(c.blue + (to - c.blue) * t + 0.5f), 255 };

	return r;
}

static RColor halfway(RColor a, RColor b)
{
	RColor r = { (unsigned char)((a.red + b.red) / 2), (unsigned char)((a.green + b.green) / 2),
		     (unsigned char)((a.blue + b.blue) / 2), 255 };

	return r;
}

/*
 * WINGs' own pictures (switches, arrows, the dimple, the indicators) in
 * their four tones: white, the face, dark gray, black. With a theme the
 * shapes stay, the tones come from the face of the buttons, as far apart
 * as NeXT's so the marks, edges and shadows show on a light or dark one.
 */
static WMPixmap *renderSysImage(WMScreen *scr, const W_SysImage *def)
{
	RImage *image;
	RColor white = WMGetRColorFromColor(scr->white), black = WMGetRColorFromColor(scr->black);
	RColor gray = WMGetRColorFromColor(scr->gray), dark = WMGetRColorFromColor(scr->darkGray);
	RColor mark = black;
	int x, y, index = (int)(def - W_SysImages);
	const W_SysImage *off = NULL;	/* the same switch when off: where they differ is the mark */
	Bool themed = !WMIsColorEqualToColor(scr->control, scr->gray), lightMark = False;

	if (themed) {
		/* the dimple sits on the knob: its tones from the knob's gray */
		RColor face = WMGetRColorFromColor(index == W_SYSIMG_SCROLLER_DIMPLE ? scr->knob : scr->control);
		Bool isDark = face.red * 299 + face.green * 587 + face.blue * 114 < 128 * 1000;

		gray = face;
		white = towards(face, 255, isDark ? 0.65f : 1.0f);
		dark = towards(face, 0, isDark ? 0.45f : 0.4f);
		black = towards(face, 0, isDark ? 0.8f : 0.8f);
		/* the mark of what is chosen (the check, the radio's dot) in the palette's mark: a light
		 * gray on a dark theme, a dark gray on a light one; the rest keeps WINGs' tones */
		mark = WMGetRColorFromColor(scr->mark);
		lightMark = isDark;
		if (index == W_SYSIMG_CHECK_ON)
			off = &W_SysImages[W_SYSIMG_CHECK_OFF];
		else if (index == W_SYSIMG_RADIO_ON)
			off = &W_SysImages[W_SYSIMG_RADIO_OFF];
		else if (index == W_SYSIMG_TRISTATE_ON || index == W_SYSIMG_TRISTATE_TRI)
			off = &W_SysImages[W_SYSIMG_TRISTATE_OFF];
	}
	image = RCreateImage((unsigned)def->width, (unsigned)def->height, 1);
	for (y = 0; y < def->height; y++) {
		for (x = 0; x < def->width; x++) {
			char ch = def->rows[y][x];
			RColor c;

			/*
			 * The mark keeps each pixel's part of WINGs' drawing: its strokes (#) in
			 * the mark's color, their half tones (%) between it and the face, the
			 * light carving white as in WINGs. On a dark theme the carving is the
			 * face and the half tones the mark too: a 1px light stroke alone is lost
			 * there. The radio's dot is all light: the mark's color.
			 */
			if (themed && ch != '.' && ch != '=' && ch != 'l' &&
			    ((off && off->rows[y][x] != ch) || index == W_SYSIMG_CHECK_MARK)) {
				if (index == W_SYSIMG_RADIO_ON || (ch != ' ' && ch != 'w' && ch != '%' && ch != 'd'))
					c = mark;
				else if (ch == '%' || ch == 'd')
					c = lightMark ? mark : halfway(mark, gray);
				else
					c = lightMark ? gray : white;
				ROperatePixel(image, RClearOperation, x, y, &c);
				continue;
			}
			/* the scrollers' arrows, WINGs' shape: the body in the mark's color, its smoothing
			 * half way to the face; the lit ones (pressed) all in the mark's color */
			if (themed && index >= W_SYSIMG_ARROW_UP && index <= W_SYSIMG_ARROW_RIGHT_HI &&
			    (ch == '#' || ch == '%')) {
				Bool lit = index == W_SYSIMG_ARROW_UP_HI || index == W_SYSIMG_ARROW_DOWN_HI ||
					index == W_SYSIMG_ARROW_LEFT_HI || index == W_SYSIMG_ARROW_RIGHT_HI;

				c = (ch == '#' || lit) ? mark : halfway(mark, gray);
				ROperatePixel(image, RClearOperation, x, y, &c);
				continue;
			}
			switch (ch) {
			case ' ':
			case 'w':
				c = white;
				break;
			case '=':
				c = gray;
				if (def->masked)
					c.alpha = 0;
				break;
			case '.':
			case 'l':
				c = gray;
				break;
			case '%':
			case 'd':
				c = dark;
				break;
			default:
				c = black;
				break;
			}
			ROperatePixel(image, RClearOperation, x, y, &c);
		}
	}
	return pixmapWithImage(scr, image);
}

static WMPixmap *subIcon(WMScreen *scr, RImage *atlas, int x, int y, int w, int h,
			 const RColor *background)
{
	RImage *tmp = RGetSubImage(atlas, x, y, (unsigned)w, (unsigned)h);
	WMPixmap *pix;

	if (tmp == NULL)
		return NULL;
	if (background)
		RCombineImageWithColor(tmp, background);
	pix = WMCreatePixmapFromRImage(scr, tmp, 128);
	RReleaseImage(tmp);
	return pix;
}

void W_InitSystemPixmaps(WMScreen *scr)
{
	RColor gray = { 0xae, 0xaa, 0xae, 255 }, white = { 0xff, 0xff, 0xff, 255 };
	RImage *atlas, *icon;
	int i;

	for (i = 0; i < W_SYSIMG_COUNT; i++)
		scr->sysImages[i] = renderSysImage(scr, &W_SysImages[i]);

	/* the same slices of Images.xpm the original WINGs uses */
	atlas = RCreateImageFromXPMData(W_ImagesXPM());
	if (atlas == NULL) {
		werror("could not decode the built-in widget images: %s", RMessageForError(RErrorCode));
	} else {
		scr->homeIcon = subIcon(scr, atlas, 0, 0, 24, 24, &gray);
		scr->altHomeIcon = subIcon(scr, atlas, 0, 0, 24, 24, &white);
		scr->trashcanIcon = subIcon(scr, atlas, 104, 0, 24, 24, &white);
		scr->altTrashcanIcon = subIcon(scr, atlas, 104, 0, 24, 24, &white);
		scr->createDirIcon = subIcon(scr, atlas, 104, 24, 24, 24, &white);
		scr->altCreateDirIcon = subIcon(scr, atlas, 104, 24, 24, 24, &white);
		scr->disketteIcon = subIcon(scr, atlas, 24, 80, 24, 24, &white);
		scr->altDisketteIcon = subIcon(scr, atlas, 24, 80, 24, 24, &white);
		scr->unmountIcon = subIcon(scr, atlas, 0, 80, 24, 24, &white);
		scr->altUnmountIcon = subIcon(scr, atlas, 0, 80, 24, 24, &white);
		scr->magnifyIcon = subIcon(scr, atlas, 24, 0, 40, 32, &gray);
		scr->wheelIcon = subIcon(scr, atlas, 0, 25, 24, 24, NULL);
		scr->grayIcon = subIcon(scr, atlas, 65, 0, 40, 24, NULL);
		scr->rgbIcon = subIcon(scr, atlas, 25, 33, 40, 24, NULL);
		scr->cmykIcon = subIcon(scr, atlas, 65, 25, 40, 24, NULL);
		scr->hsbIcon = subIcon(scr, atlas, 0, 57, 40, 24, NULL);
		scr->customPaletteIcon = subIcon(scr, atlas, 81, 57, 40, 24, NULL);
		scr->colorListIcon = subIcon(scr, atlas, 41, 57, 40, 24, NULL);
		RReleaseImage(atlas);
	}
	W_InstallVectorIcons(scr);

	icon = RCreateImageFromXPMData(W_DefaultIconXPM());
	if (icon) {
		scr->defaultObjectIcon = WMCreatePixmapFromRImage(scr, icon, 128);
		RReleaseImage(icon);
	}
}

/* in place: the widgets that hold them (arrows, switches) follow */
void W_RecolorSystemPixmaps(WMScreen *scr)
{
	int i;

	for (i = 0; i < W_SYSIMG_COUNT; i++) {
		WMPixmap *fresh = renderSysImage(scr, &W_SysImages[i]);
		RImage *old;

		if (fresh == NULL)
			continue;
		if (scr->sysImages[i] == NULL) {
			scr->sysImages[i] = fresh;
			continue;
		}
		old = scr->sysImages[i]->image;
		scr->sysImages[i]->image = fresh->image;
		fresh->image = old;
		WMReleasePixmap(fresh);
	}
}

/* the file panel's icons (their pictures and the names the theme has) made again when next painted */
void W_ReleaseFileIcons(WMScreen *scr)
{
	if (scr->fileIcons) {
		WMHashEnumerator e = WMEnumerateHashTable(scr->fileIcons);
		void *pix, *key;

		/* NULL items too: the names the theme has no icon for */
		while (WMNextHashEnumeratorItemAndKey(&e, &pix, &key))
			if (pix)
				WMReleasePixmap(pix);
		WMFreeHashTable(scr->fileIcons);
		scr->fileIcons = NULL;
	}
	if (scr->fileIconNames) {
		WMHashEnumerator e = WMEnumerateHashTable(scr->fileIconNames);
		char *name;

		while ((name = WMNextHashEnumeratorItem(&e)) != NULL)
			wfree(name);
		WMFreeHashTable(scr->fileIconNames);
		scr->fileIconNames = NULL;
	}
}

void W_ReleaseSystemPixmaps(WMScreen *scr)
{
	WMPixmap **all[] = {
		&scr->homeIcon, &scr->altHomeIcon, &scr->trashcanIcon, &scr->altTrashcanIcon,
		&scr->createDirIcon, &scr->altCreateDirIcon, &scr->disketteIcon,
		&scr->altDisketteIcon, &scr->unmountIcon, &scr->altUnmountIcon, &scr->magnifyIcon,
		&scr->wheelIcon, &scr->grayIcon, &scr->rgbIcon, &scr->cmykIcon, &scr->hsbIcon,
		&scr->customPaletteIcon, &scr->colorListIcon, &scr->defaultObjectIcon
	};
	size_t i;

	for (i = 0; i < W_SYSIMG_COUNT; i++) {
		WMReleasePixmap(scr->sysImages[i]);
		scr->sysImages[i] = NULL;
	}
	for (i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		WMReleasePixmap(*all[i]);
		*all[i] = NULL;
	}
	W_ReleaseFileIcons(scr);
	if (scr->filePanelFont) {
		WMReleaseFont(scr->filePanelFont);
		scr->filePanelFont = NULL;
	}
}

WMPixmap *W_SysPixmap(WMScreen *scr, int which)
{
	return scr->sysImages[which];
}

/* Return arrow of the default button: drawn from the button arrow image. */
WMPixmap *WMGetSystemPixmap(WMScreen *scr, int image)
{
	switch (image) {
	case WSIReturnArrow:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_BUTTON_ARROW]);
	case WSIHighlightedReturnArrow:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_BUTTON_ARROW_PUSHED]);
	case WSIScrollerDimple:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_SCROLLER_DIMPLE]);
	case WSIArrowLeft:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_LEFT]);
	case WSIHighlightedArrowLeft:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_LEFT_HI]);
	case WSIArrowRight:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_RIGHT]);
	case WSIHighlightedArrowRight:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_RIGHT_HI]);
	case WSIArrowUp:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_UP]);
	case WSIHighlightedArrowUp:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_UP_HI]);
	case WSIArrowDown:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_DOWN]);
	case WSIHighlightedArrowDown:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_ARROW_DOWN_HI]);
	case WSICheckMark:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_CHECK_MARK]);
	case WSISwitchOff:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_CHECK_OFF]);
	case WSISwitchOn:
		return WMRetainPixmap(scr->sysImages[W_SYSIMG_CHECK_ON]);
	default:
		return NULL;
	}
}
