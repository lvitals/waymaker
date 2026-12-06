/*
 * show.c -- wterm -show: pictures shown in the terminal it runs in
 *
 * Each file is read by libwings (every format it reads) and sent with the
 * kitty graphics protocol as RGB or RGBA pixels, transmitted directly in
 * base64 chunks: any terminal that speaks the protocol shows them, also
 * over ssh. A picture wider than the terminal is scaled down to its width.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "show.h"

#include <WINGs/WINGs.h>

#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MAX_SIDE 4096	/* pixels, each side: what wterm keeps of a picture */
#define CHUNK 3072	/* bytes of pixels a chunk: 4096 in base64, as the protocol asks */

static const char base64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void putBase64(const unsigned char *p, size_t n, FILE *out)
{
	char buf[CHUNK / 3 * 4];
	size_t i, k = 0;

	for (i = 0; i + 2 < n; i += 3) {
		unsigned v = (unsigned)p[i] << 16 | (unsigned)p[i + 1] << 8 | p[i + 2];

		buf[k++] = base64[v >> 18];
		buf[k++] = base64[(v >> 12) & 63];
		buf[k++] = base64[(v >> 6) & 63];
		buf[k++] = base64[v & 63];
	}
	if (i < n) {
		unsigned v = (unsigned)p[i] << 16 | (i + 1 < n ? (unsigned)p[i + 1] << 8 : 0);

		buf[k++] = base64[v >> 18];
		buf[k++] = base64[(v >> 12) & 63];
		buf[k++] = i + 1 < n ? base64[(v >> 6) & 63] : '=';
		buf[k++] = '=';
	}
	fwrite(buf, 1, k, out);
}

/* the widest a picture can be: the terminal's width in pixels (0: not told), at most MAX_SIDE */
static unsigned widestPicture(void)
{
	struct winsize ws;

	if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_xpixel > 0)
		return ws.ws_xpixel < MAX_SIDE ? ws.ws_xpixel : MAX_SIDE;
	return MAX_SIDE;
}

/* the picture at most maxWidth wide and MAX_SIDE high, its proportions kept (new, or image itself) */
static RImage *fitted(RImage *image, unsigned maxWidth)
{
	double scale = 1.0;

	if ((unsigned)image->width > maxWidth)
		scale = (double)maxWidth / image->width;
	if (image->height * scale > MAX_SIDE)
		scale = (double)MAX_SIDE / image->height;
	if (scale >= 1.0)
		return image;
	return RSmoothScaleImage(image, (unsigned)(image->width * scale) > 0 ? (unsigned)(image->width * scale) : 1,
				 (unsigned)(image->height * scale) > 0 ? (unsigned)(image->height * scale) : 1);
}

/* a=T: transmitted and shown at the cursor; q=2: no answer; the cursor then on the next line */
static void sendPicture(const RImage *image, FILE *out)
{
	int bpp = image->format == RRGBAFormat ? 4 : 3;
	size_t len = (size_t)image->width * (size_t)image->height * (size_t)bpp, off;

	for (off = 0; off < len; off += CHUNK) {
		size_t n = len - off < CHUNK ? len - off : CHUNK;
		int more = off + n < len;

		if (off == 0)
			fprintf(out, "\033_Ga=T,q=2,f=%d,s=%d,v=%d,m=%d;", bpp * 8, image->width, image->height, more);
		else
			fprintf(out, "\033_Gm=%d;", more);
		putBase64(image->data + off, n, out);
		fputs("\033\\", out);
	}
	fputs("\r\n", out);
}

int showPictures(char **files)
{
	unsigned maxWidth = widestPicture();
	int status = 0;

	for (; *files; files++) {
		RImage *image = RLoadImage(*files, 0), *shown;

		if (image == NULL) {
			fprintf(stderr, _("wterm: cannot read %s: %s\n"), *files, RMessageForError(RErrorCode));
			status = 1;
			continue;
		}
		shown = fitted(image, maxWidth);
		if (shown == NULL) {
			fprintf(stderr, _("wterm: cannot read %s: %s\n"), *files, RMessageForError(RErrorCode));
			status = 1;
		} else {
			sendPicture(shown, stdout);
			fflush(stdout);
		}
		if (shown != image && shown)
			RReleaseImage(shown);
		RReleaseImage(image);
	}
	return status;
}
