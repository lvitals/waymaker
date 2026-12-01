/*
 * accounts.c -- the accounts of people, their names and pictures (WAccounts.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _XOPEN_SOURCE 700
#include "WINGsP.h"
#include <WINGs/WAccounts.h>
#include <WINGs/WBackend.h>
#include <WINGs/WDesktop.h>

#include <ctype.h>
#include <errno.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_PEOPLE_UID 60000	/* above: nobody (65534) and the dynamic users of systemd */
#define DEFAULT_UID_MIN 1000	/* login.defs' UID_MIN when it does not say */
#define INITIALS_NUM 2	/* the initials: this many fifths of the picture tall */
#define INITIALS_DEN 5
#define INITIALS_WORDS 2	/* the first letters of this many words of the name */

static char *servicesRoot, *loginDefs, *pictureFolder;

void WMSetUserPictureFolder(const char *dir)
{
	wfree(pictureFolder);
	pictureFolder = dir ? wstrdup(dir) : NULL;
}

void W_SetAccountsServiceRoot(const char *dir, const char *defs)
{
	wfree(servicesRoot);
	wfree(loginDefs);
	servicesRoot = dir ? wstrdup(dir) : NULL;
	loginDefs = defs ? wstrdup(defs) : NULL;
}

static const char *serviceDir(void)
{
	return servicesRoot ? servicesRoot : "/var/lib/AccountsService";
}

long WMMinimumPeopleUid(void)
{
	FILE *f = fopen(loginDefs ? loginDefs : "/etc/login.defs", "r");
	char line[256];
	long uid = DEFAULT_UID_MIN;

	if (f == NULL)
		return uid;
	while (fgets(line, sizeof(line), f)) {
		char *s = line;

		while (isspace((unsigned char)*s))
			s++;
		if (strncmp(s, "UID_MIN", 7) == 0 && isspace((unsigned char)s[7])) {
			long v = strtol(s + 8, NULL, 10);

			if (v > 0)
				uid = v;
		}
	}
	fclose(f);
	return uid;
}

Bool WMIsLoginShell(const char *shell)
{
	const char *base;

	if (shell == NULL || *shell == 0)
		return False;
	base = strrchr(shell, '/');
	base = base ? base + 1 : shell;
	return strcmp(base, "nologin") != 0 && strcmp(base, "false") != 0 && strcmp(base, "true") != 0 &&
		strcmp(base, "sync") != 0 && strcmp(base, "shutdown") != 0 && strcmp(base, "halt") != 0;
}

static WMUserAccount *makeAccount(const char *name, const char *gecos, const char *home, const char *shell, long uid,
				  long gid)
{
	WMUserAccount *a = wmalloc(sizeof(*a));
	size_t n = gecos ? strcspn(gecos, ",") : 0;

	a->name = wstrdup(name);
	a->realName = n ? wstrndup(gecos, n) : wstrdup(name);
	a->home = wstrdup(home ? home : "/");
	a->shell = wstrdup(shell ? shell : "");
	a->uid = uid;
	a->gid = gid;
	return a;
}

void WMFreeUserAccount(WMUserAccount *a)
{
	if (a == NULL)
		return;
	wfree(a->name);
	wfree(a->realName);
	wfree(a->home);
	wfree(a->shell);
	wfree(a);
}

/* a line of a passwd file split in its seven fields, in place */
static Bool splitPasswd(char *line, char *field[7])
{
	int i;

	line[strcspn(line, "\r\n")] = 0;
	if (*line == 0 || *line == '#' || *line == '+' || *line == '-')
		return False;
	for (i = 0; i < 7; i++) {
		field[i] = line;
		if (i < 6) {
			line = strchr(line, ':');
			if (line == NULL)
				return False;
			*line++ = 0;
		}
	}
	return True;
}

/* AccountsService hides it: SystemAccount=true in its file */
static Bool hiddenByService(const char *name)
{
	char *v = WMUserAccountServiceValue(name, "SystemAccount");
	Bool hidden = v && strcasecmp(v, "true") == 0;

	wfree(v);
	return hidden;
}

static int byRealName(const void *a, const void *b)
{
	const WMUserAccount *x = *(WMUserAccount *const *)a, *y = *(WMUserAccount *const *)b;
	int c = strcasecmp(x->realName, y->realName);

	return c ? c : strcmp(x->name, y->name);
}

static Bool isPerson(long uid, long minUid, const char *shell, const char *name)
{
	return uid >= minUid && uid < MAX_PEOPLE_UID && WMIsLoginShell(shell) && !hiddenByService(name);
}

static Bool listed(WMArray *list, const char *name)
{
	int i;

	for (i = 0; i < WMGetArrayItemCount(list); i++)
		if (strcmp(((WMUserAccount *)WMGetFromArray(list, i))->name, name) == 0)
			return True;
	return False;
}

WMArray *WMReadUserAccounts(const char *passwd, long minUid)
{
	WMArray *list = WMCreateArray(16);

	if (minUid <= 0)
		minUid = WMMinimumPeopleUid();
	if (passwd) {
		FILE *f = fopen(passwd, "r");
		char line[1024], *field[7];

		while (f && fgets(line, sizeof(line), f)) {
			long uid, gid;

			if (!splitPasswd(line, field))
				continue;
			uid = strtol(field[2], NULL, 10);
			gid = strtol(field[3], NULL, 10);
			if (isPerson(uid, minUid, field[6], field[0]) && !listed(list, field[0]))
				WMAddToArray(list, makeAccount(field[0], field[4], field[5], field[6], uid, gid));
		}
		if (f)
			fclose(f);
	} else {
		struct passwd *pw;

		setpwent();
		while ((pw = getpwent()) != NULL)
			if (isPerson((long)pw->pw_uid, minUid, pw->pw_shell, pw->pw_name) && !listed(list, pw->pw_name))
				WMAddToArray(list, makeAccount(pw->pw_name, pw->pw_gecos, pw->pw_dir, pw->pw_shell,
							       (long)pw->pw_uid, (long)pw->pw_gid));
		endpwent();
	}
	WMSortArray(list, byRealName);
	return list;
}

void WMFreeUserAccounts(WMArray *accounts)
{
	int i;

	if (accounts == NULL)
		return;
	for (i = 0; i < WMGetArrayItemCount(accounts); i++)
		WMFreeUserAccount(WMGetFromArray(accounts, i));
	WMFreeArray(accounts);
}

WMUserAccount *WMGetUserAccount(const char *passwd, const char *name)
{
	if (name == NULL || *name == 0)
		return NULL;
	if (passwd) {
		FILE *f = fopen(passwd, "r");
		char line[1024], *field[7];
		WMUserAccount *a = NULL;

		while (f && a == NULL && fgets(line, sizeof(line), f))
			if (splitPasswd(line, field) && strcmp(field[0], name) == 0)
				a = makeAccount(field[0], field[4], field[5], field[6], strtol(field[2], NULL, 10),
						strtol(field[3], NULL, 10));
		if (f)
			fclose(f);
		return a;
	} else {
		struct passwd *pw = getpwnam(name);

		return pw ? makeAccount(pw->pw_name, pw->pw_gecos, pw->pw_dir, pw->pw_shell, (long)pw->pw_uid,
					(long)pw->pw_gid)
			  : NULL;
	}
}

char *WMUserAccountServiceValue(const char *name, const char *key)
{
	char *path, *value = NULL;
	WMKeyFile *kf;

	if (name == NULL || strchr(name, '/') || *name == '.')
		return NULL;
	path = wstrprintf("%s/users/%s", serviceDir(), name);
	kf = WMReadKeyFile(path);
	wfree(path);
	if (kf) {
		const char *v = WMKeyFileString(kf, "User", key);

		value = v ? wstrdup(v) : NULL;
		WMFreeKeyFile(kf);
	}
	return value;
}

static Bool readable(const char *path)
{
	struct stat st;

	return path && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && access(path, R_OK) == 0;
}

/* a call to the accounts service and its reply's first argument as text (new), NULL else */
static char *serviceAnswer(WMDBus *bus, const char *path, const char *iface, const char *member, const char *signature,
			   WMPropList *args)
{
	unsigned serial = WMDBusCall(bus, "org.freedesktop.Accounts", path, iface, member, signature, args);
	char *text = NULL;

	while (serial) {
		WMDBusMessage *msg = WMDBusRead(bus);
		WMPropList *out, *first;

		if (msg == NULL)
			break;
		if (WMDBusMessageReplySerial(msg) != serial) {
			WMDBusFreeMessage(msg);
			continue;
		}
		out = WMDBusMessageArguments(msg);
		first = out && WMIsPLArray(out) && WMGetPropListItemCount(out) > 0 ? WMGetFromPLArray(out, 0) : NULL;
		if (!WMDBusMessageIsError(msg) && first && WMIsPLString(first))
			text = wstrdup(WMGetFromPLString(first));
		if (out)
			WMReleasePropList(out);
		WMDBusFreeMessage(msg);
		break;
	}
	return text;
}

/*
 * The picture the accounts service keeps for the account, asked on the
 * system bus (IconFile) when its file of the account cannot be read (only
 * root reads it): a picture of the system's own (/usr/share/pixmaps/faces)
 * is not copied but named there, so nothing else tells where it is.
 */
static char *serviceIconFile(const char *name)
{
	char *path = wstrprintf("%s/users/%s", serviceDir(), name), *user, *icon = NULL;
	/* refused (the file, or the folder only root opens), not missing */
	Bool hidden = access(path, R_OK) != 0 && errno == EACCES;
	WMPropList *args;
	WMDBus *bus;

	wfree(path);
	if (!hidden || (bus = WMDBusOpenSystem()) == NULL)
		return NULL;
	args = WMCreatePLArray(WMCreatePLString(name), NULL);
	user = serviceAnswer(bus, "/org/freedesktop/Accounts", "org.freedesktop.Accounts", "FindUserByName", "s", args);
	WMReleasePropList(args);
	if (user) {
		args = WMCreatePLArray(WMCreatePLString("org.freedesktop.Accounts.User"), WMCreatePLString("IconFile"), NULL);
		icon = serviceAnswer(bus, user, "org.freedesktop.DBus.Properties", "Get", "ss", args);
		WMReleasePropList(args);
		wfree(user);
	}
	WMDBusClose(bus);
	return icon;
}

char *WMUserAccountPicture(const WMUserAccount *a)
{
	char *path, *icon;

	if (a == NULL || strchr(a->name, '/') || *a->name == '.')
		return NULL;
	/* the login manager's copy, then the one AccountsService was told (Icon=), its own copy, the home's */
	if (pictureFolder) {
		path = wstrprintf("%s/%s", pictureFolder, a->name);
		if (readable(path))
			return path;
		wfree(path);
	}
	icon = WMUserAccountServiceValue(a->name, "Icon");
	if (icon == NULL)
		icon = serviceIconFile(a->name);
	if (readable(icon))
		return icon;
	wfree(icon);
	path = wstrprintf("%s/icons/%s", serviceDir(), a->name);
	if (readable(path))
		return path;
	wfree(path);
	path = wstrprintf("%s/.face", a->home);
	if (readable(path))
		return path;
	wfree(path);
	path = wstrprintf("%s/.face.icon", a->home);
	if (readable(path))
		return path;
	wfree(path);
	return NULL;
}

/* the initials: the first letters of the first two words of the full name */
static void initialsOf(const char *realName, char *out, size_t size)
{
	const char *s = realName;
	size_t n = 0;
	int words = 0;

	while (*s && words < INITIALS_WORDS) {
		while (*s == ' ')
			s++;
		if (*s) {
			int len = wutf8_next(s, strlen(s));
			unsigned cp;

			wutf8_decode(s, strlen(s), &cp);
			if (cp < 0x80)
				cp = (unsigned)toupper((int)cp);
			if (n + 5 < size)
				n += (size_t)wutf8_encode(cp, out + n);
			words++;
			s += len;
			while (*s && *s != ' ')
				s++;
		}
	}
	out[n] = 0;
}

/* a color for a name, always the same, dark enough for white letters */
static void colorOf(const char *name, unsigned char rgb[3])
{
	static const unsigned char palette[][3] = {
		{ 0x35, 0x84, 0xe4 }, { 0x26, 0xa2, 0x69 }, { 0xc0, 0x1c, 0x28 }, { 0x91, 0x41, 0xac },
		{ 0xc6, 0x46, 0x00 }, { 0x1c, 0x71, 0xd8 }, { 0x2e, 0x7d, 0x32 }, { 0x86, 0x5e, 0x3c },
	};
	unsigned h = 5381;

	while (*name)
		h = h * 33 + (unsigned char)*name++;
	memcpy(rgb, palette[h % (sizeof(palette) / sizeof(palette[0]))], 3);
}

static RImage *squareOf(RImage *src, int size);

/* the picture of an account at size x size: its file's, else its initials on the color of its name */
static RImage *accountImage(WMScreen *scr, const char *picture, const char *name, const char *realName, int size)
{
	RImage *img = NULL;

	if (size <= 4)
		return NULL;
	if (picture)
		img = WMLoadUserPicture(picture, size);
	if (img == NULL) {
		/* the initials on the name's color */
		uint32_t *pixels = wmalloc((size_t)size * (size_t)size * 4);
		unsigned char rgb[3];
		char initials[16];
		WMPainter *p = WMCreateImagePainter(scr, pixels, (unsigned)size, (unsigned)size, (unsigned)size, 1.0);
		int i;

		colorOf(name ? name : "", rgb);
		initialsOf(realName ? realName : "?", initials, sizeof(initials));
		if (p) {
			WMColor *back = WMCreateRGBColor(scr, (unsigned short)(rgb[0] * 257), (unsigned short)(rgb[1] * 257),
							 (unsigned short)(rgb[2] * 257), True);
			WMColor *white = WMCreateRGBColor(scr, 0xffff, 0xffff, 0xffff, True);
			WMFont *font = WMBoldSystemFontOfSize(scr, size * INITIALS_NUM / INITIALS_DEN);

			WMPaintFillRect(p, back, 0, 0, (unsigned)size, (unsigned)size);
			if (font) {
				WMPaintText(p, font, white, 0, (size - (int)WMFontHeight(font)) / 2, size, WACenter, False,
					    initials, (int)strlen(initials));
				WMReleaseFont(font);
			}
			WMReleaseColor(back);
			WMReleaseColor(white);
			WMDestroyPainter(p);
		}
		img = RCreateImage((unsigned)size, (unsigned)size, True);
		for (i = 0; img && i < size * size; i++) {
			uint32_t px = pixels[i];
			unsigned al = px >> 24;
			unsigned char *d = img->data + (size_t)i * 4;

			d[0] = (unsigned char)(al ? ((px >> 16) & 0xff) * 255 / al : 0);
			d[1] = (unsigned char)(al ? ((px >> 8) & 0xff) * 255 / al : 0);
			d[2] = (unsigned char)(al ? (px & 0xff) * 255 / al : 0);
			d[3] = (unsigned char)al;
		}
		wfree(pixels);
	}
	return img;
}

/* what the picture of an account is made again from, at the size it takes on the device */
typedef struct {
	WMScreen *scr;
	char *picture, *name, *realName;
} AccountPicture;

static RImage *renderAccountPicture(void *data, unsigned width, unsigned height)
{
	AccountPicture *ap = data;

	return accountImage(ap->scr, ap->picture, ap->name, ap->realName, (int)WMAX(width, height));
}

static void freeAccountPicture(void *data)
{
	AccountPicture *ap = data;

	wfree(ap->picture);
	wfree(ap->name);
	wfree(ap->realName);
	wfree(ap);
}

WMPixmap *WMCreateUserAccountPixmap(WMScreen *scr, const WMUserAccount *a, int size)
{
	AccountPicture *ap = wmalloc(sizeof(AccountPicture));
	RImage *img;
	WMPixmap *pix;

	ap->scr = scr;
	ap->picture = WMUserAccountPicture(a);
	ap->name = a && a->name ? wstrdup(a->name) : NULL;
	ap->realName = a && a->realName ? wstrdup(a->realName) : NULL;
	img = accountImage(scr, ap->picture, ap->name, ap->realName, size);
	if (img == NULL) {
		freeAccountPicture(ap);
		return NULL;
	}
	/* sharp at a zoom: read again from its file (drawn again: an SVG, the initials) at its size there */
	pix = WMCreatePixmapWithRenderer(scr, img, renderAccountPicture, ap, freeAccountPicture);
	RReleaseImage(img);
	return pix;
}

static RImage *renderPictureFile(void *data, unsigned width, unsigned height)
{
	return WMLoadUserPicture(data, (int)WMAX(width, height));
}

WMPixmap *WMCreateUserPicturePixmap(WMScreen *scr, const char *file, int size)
{
	RImage *img = WMLoadUserPicture(file, size);
	WMPixmap *pix;

	if (img == NULL)
		return NULL;
	pix = WMCreatePixmapWithRenderer(scr, img, renderPictureFile, wstrdup(file), wfree);
	RReleaseImage(img);
	return pix;
}

/*
 * A picture of a person from a file at size x size: the middle of the image,
 * square, made smaller (a photograph of 600 pixels a thumbnail, whole, not
 * its corner); an SVG drawn at that size, sharp. NULL: not an image.
 */
RImage *WMLoadUserPicture(const char *file, int size)
{
	char *format;
	RImage *src, *img;

	if (file == NULL || *file == 0 || size <= 0)
		return NULL;
	format = RGetImageFileFormat(file);
	src = format && strcmp(format, "SVG") == 0 ? RLoadSVG(file, size, 0) : RLoadImage(file, 0);
	if (src == NULL)
		return NULL;
	img = src->width > 0 && src->height > 0 ? squareOf(src, size) : NULL;
	RReleaseImage(src);
	return img;
}

/* the middle of an image, square, at size: new */
static RImage *squareOf(RImage *src, int size)
{
	unsigned side = src->width < src->height ? src->width : src->height;
	RImage *cut = RGetSubImage(src, (int)(src->width - side) / 2, (int)(src->height - side) / 2, side, side), *img;

	if (cut == NULL)
		return NULL;
	img = RSmoothScaleImage(cut, (unsigned)size, (unsigned)size);
	RReleaseImage(cut);
	return img;
}

Bool WMSetUserAccountPicture(const char *home, const char *image)
{
	char *face, *tmp;
	RImage *img;
	Bool ok;

	if (home == NULL || *home == 0)
		return False;
	face = wstrprintf("%s/.face", home);
	if (image == NULL) {
		ok = unlink(face) == 0 || access(face, F_OK) != 0;
		wfree(face);
		return ok;
	}
	img = WMLoadUserPicture(image, WMUserPictureSize);
	if (img == NULL) {
		wfree(face);
		return False;
	}
	tmp = wstrprintf("%s.new", face);
	ok = RSaveImage(img, tmp, "PNG") && rename(tmp, face) == 0;
	if (!ok)
		unlink(tmp);
	RReleaseImage(img);
	wfree(tmp);
	wfree(face);
	return ok;
}
