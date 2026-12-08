/*
 * thumbnails.c -- the thumbnails of files, as the Thumbnail Managing
 * Standard of freedesktop.org says
 *
 * $XDG_CACHE_HOME/thumbnails/normal (128 pixels) and large (256): a PNG
 * named by the MD5 of the file's URI, its Thumb::URI and Thumb::MTime
 * saying of what and of when it is; made again when the file changed.
 * What could not be made is remembered (thumbnails/fail/libwings) until
 * the file changes. Shared with every program that follows it.
 *
 * Made in the background, one at a time between the events: the images
 * libwings reads itself, the files the program's readers draw (the
 * document engine, when the program links libwdoc and asks for it:
 * WMReadDocumentThumbnails), the others by the installed .thumbnailer
 * files
 * ($XDG_DATA_DIRS/thumbnailers: TryExec, Exec with %i %u %o %s, MimeType),
 * their programs run as children and waited for without stopping.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include <WINGs/WDesktop.h>

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MEMORY_CACHE 256	/* the thumbnails kept in memory */
#define WAIT_MS 50	/* a thumbnailer's end looked for so often */
#define THUMBNAILER_SECONDS 20	/* longer: stopped, a failure */
#define FAIL_DIR "fail/libwings"

/* --- MD5 (RFC 1321): the names of the thumbnails ---------------------------------- */

typedef struct {
	uint32_t a, b, c, d;
	uint64_t len;
	unsigned char buf[64];
	size_t n;
} Md5;

static uint32_t rotl(uint32_t x, int c)
{
	return (x << c) | (x >> (32 - c));
}

static void md5Block(Md5 *m, const unsigned char *p)
{
	static const uint32_t k[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
		0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
		0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
		0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
		0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
		0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
		0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
		0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
	};
	static const int r[64] = {
		7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
		5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
		4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
		6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
	};
	uint32_t w[16], a = m->a, b = m->b, c = m->c, d = m->d;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = (uint32_t)p[i * 4] | (uint32_t)p[i * 4 + 1] << 8 | (uint32_t)p[i * 4 + 2] << 16 | (uint32_t)p[i * 4 + 3] << 24;
	for (i = 0; i < 64; i++) {
		uint32_t f, t;
		int g;

		if (i < 16) {
			f = (b & c) | (~b & d);
			g = i;
		} else if (i < 32) {
			f = (d & b) | (~d & c);
			g = (5 * i + 1) % 16;
		} else if (i < 48) {
			f = b ^ c ^ d;
			g = (3 * i + 5) % 16;
		} else {
			f = c ^ (b | ~d);
			g = (7 * i) % 16;
		}
		t = d;
		d = c;
		c = b;
		b = b + rotl(a + f + k[i] + w[g], r[i]);
		a = t;
	}
	m->a += a;
	m->b += b;
	m->c += c;
	m->d += d;
}

static void md5Add(Md5 *m, const unsigned char *p, size_t len)
{
	m->len += len;
	while (len > 0) {
		size_t take = 64 - m->n < len ? 64 - m->n : len;

		memcpy(m->buf + m->n, p, take);
		m->n += take;
		p += take;
		len -= take;
		if (m->n == 64) {
			md5Block(m, m->buf);
			m->n = 0;
		}
	}
}

/* the MD5 of text, as 32 hex digits: new */
char *W_MD5Hex(const char *text)
{
	Md5 m = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0, { 0 }, 0 };
	unsigned char pad[72], out[16];
	uint64_t bits;
	size_t padLen;
	int i;
	char *hex = wmalloc(33);

	md5Add(&m, (const unsigned char *)text, strlen(text));
	bits = m.len * 8;
	padLen = (m.n < 56 ? 56 - m.n : 120 - m.n);
	memset(pad, 0, sizeof(pad));
	pad[0] = 0x80;
	md5Add(&m, pad, padLen);
	for (i = 0; i < 8; i++)
		pad[i] = (unsigned char)(bits >> (8 * i));
	md5Add(&m, pad, 8);
	for (i = 0; i < 4; i++) {
		out[i] = (unsigned char)(m.a >> (8 * i));
		out[4 + i] = (unsigned char)(m.b >> (8 * i));
		out[8 + i] = (unsigned char)(m.c >> (8 * i));
		out[12 + i] = (unsigned char)(m.d >> (8 * i));
	}
	for (i = 0; i < 16; i++)
		sprintf(hex + 2 * i, "%02x", out[i]);
	return hex;
}

/* --- the thumbnailers installed -------------------------------------------------------- */

typedef struct {
	char *exec;
	char **types;	/* NULL ended */
} Thumbnailer;

static WMArray *thumbnailers;	/* Thumbnailer* */

static void freeThumbnailer(void *data)
{
	Thumbnailer *t = data;

	wfree(t->exec);
	WMFreeStringList(t->types);
	wfree(t);
}

/* a program in PATH (or a path) */
static Bool runnable(const char *program)
{
	const char *path = getenv("PATH");
	char *copy, *dir, *save = NULL;
	Bool found = False;

	if (strchr(program, '/'))
		return access(program, X_OK) == 0;
	if (path == NULL)
		return False;
	copy = wstrdup(path);
	for (dir = strtok_r(copy, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
		char *full = wstrprintf("%s/%s", dir, program);

		found = access(full, X_OK) == 0;
		wfree(full);
	}
	wfree(copy);
	return found;
}

/* the .thumbnailer files, the home's first; those whose program is there */
static void loadThumbnailers(void)
{
	WMArray *dirs;
	WMArrayIterator iter;
	char *dir;

	if (thumbnailers)
		return;
	thumbnailers = WMCreateArrayWithDestructor(8, freeThumbnailer);
	dirs = wxdgsearchpath(WXDGData, "thumbnailers");
	WM_ITERATE_ARRAY(dirs, dir, iter) {
		DIR *d = opendir(dir);
		struct dirent *ent;

		while (d && (ent = readdir(d)) != NULL) {
			size_t n = strlen(ent->d_name);
			char *path;
			WMKeyFile *kf;
			char *exec, *tryExec;

			if (n < 12 || strcmp(ent->d_name + n - 12, ".thumbnailer") != 0)
				continue;
			path = wstrprintf("%s/%s", dir, ent->d_name);
			kf = WMReadKeyFile(path);
			wfree(path);
			if (kf == NULL)
				continue;
			exec = WMKeyFileString(kf, "Thumbnailer Entry", "Exec") ? wstrdup(WMKeyFileString(kf, "Thumbnailer Entry", "Exec")) : NULL;
			tryExec = WMKeyFileString(kf, "Thumbnailer Entry", "TryExec") ?
				wstrdup(WMKeyFileString(kf, "Thumbnailer Entry", "TryExec")) : NULL;
			if (exec && (tryExec == NULL || runnable(tryExec))) {
				Thumbnailer *t = wmalloc(sizeof(Thumbnailer));

				t->exec = exec;
				exec = NULL;
				t->types = WMKeyFileList(kf, "Thumbnailer Entry", "MimeType");
				WMAddToArray(thumbnailers, t);
			}
			wfree(exec);
			wfree(tryExec);
			WMFreeKeyFile(kf);
		}
		if (d)
			closedir(d);
	}
	WMFreeArray(dirs);
}

static Thumbnailer *thumbnailerFor(const char *type)
{
	WMArrayIterator iter;
	Thumbnailer *t;
	int i;

	loadThumbnailers();
	WM_ITERATE_ARRAY(thumbnailers, t, iter)
		for (i = 0; t->types && t->types[i]; i++)
			if (WMMimeTypeIsA(type, t->types[i]))
				return t;
	return NULL;
}

/* --- the caches ------------------------------------------------------------------------ */

typedef struct {
	char *key;	/* "size path" */
	time_t mtime;
	RImage *image;
} Kept;

static Kept kept[MEMORY_CACHE];
static int keptNext;

static RImage *keptImage(const char *key, time_t mtime)
{
	int i;

	for (i = 0; i < MEMORY_CACHE; i++)
		if (kept[i].key && kept[i].mtime == mtime && strcmp(kept[i].key, key) == 0)
			return RRetainImage(kept[i].image);
	return NULL;
}

static void keep(const char *key, time_t mtime, RImage *image)
{
	Kept *k = &kept[keptNext];

	keptNext = (keptNext + 1) % MEMORY_CACHE;
	wfree(k->key);
	if (k->image)
		RReleaseImage(k->image);
	k->key = wstrdup(key);
	k->mtime = mtime;
	k->image = RRetainImage(image);
}

/* normal, large, x-large: the folder of the size asked, and its size */
static const char *flavor(int size, int *pixels)
{
	if (size <= 128) {
		*pixels = 128;
		return "normal";
	}
	if (size <= 256) {
		*pixels = 256;
		return "large";
	}
	*pixels = 512;
	return "x-large";
}

static char *cacheFile(const char *flavorDir, const char *uri)
{
	char *md5 = W_MD5Hex(uri), *dir = wxdguserdir(WXDGCache, "thumbnails"), *file;

	file = wstrprintf("%s/%s/%s.png", dir, flavorDir, md5);
	wfree(md5);
	wfree(dir);
	return file;
}

/* the thumbnail of the file is that of its time now (Thumb::MTime) */
static Bool upToDate(const char *file, time_t mtime)
{
	char *t = RPNGText(file, "Thumb::MTime");
	Bool ok = t && strtoll(t, NULL, 10) == (long long)mtime;

	free(t);
	return ok;
}

/* made folders 0700, as the standard asks */
static void makeDirs(const char *file)
{
	char *dir = wstrdup(file), *p;

	for (p = dir + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(dir, 0700);
			*p = '/';
		}
	wfree(dir);
}

/* image, smaller to fit pixels (never larger), saved with what it is of: written aside, then renamed */
static Bool saveThumbnail(RImage *image, const char *file, const char *uri, time_t mtime, off_t size)
{
	char mt[32], sz[32], *tmp;
	const char *keys[] = { "Thumb::URI", "Thumb::MTime", "Thumb::Size", "Software", NULL };
	const char *values[] = { uri, mt, sz, "libwings", NULL };
	Bool ok;

	snprintf(mt, sizeof(mt), "%lld", (long long)mtime);
	snprintf(sz, sizeof(sz), "%lld", (long long)size);
	makeDirs(file);
	tmp = wstrprintf("%s.%ld.tmp", file, (long)getpid());
	ok = RSavePNGWithText(image, tmp, keys, values) && chmod(tmp, 0600) == 0 && rename(tmp, file) == 0;
	if (!ok)
		unlink(tmp);
	wfree(tmp);
	return ok;
}

static RImage *fitted(RImage *image, int pixels)
{
	int w = image->width, h = image->height;
	double k;
	RImage *small;

	if (w <= pixels && h <= pixels)
		return image;
	k = (double)pixels / (double)WMAX(w, h);
	small = RSmoothScaleImage(image, (unsigned)WMAX(1, (int)(w * k)), (unsigned)WMAX(1, (int)(h * k)));
	RReleaseImage(image);
	return small;
}

/* --- the requests ----------------------------------------------------------------------- */

typedef struct {
	char *path, *uri, *type;
	int size;
	time_t mtime;
	off_t bytes;
	W_ThumbnailReadyProc *ready;
	void *data;
	pid_t pid;	/* its thumbnailer, running */
	char *out;	/* what it writes */
	long started;
} Request;

static WMArray *requests;	/* Request*: the first one being made */
static WMHandlerID work;
static Bool workIsTimer;

static void freeRequest(void *data)
{
	Request *r = data;

	if (r->pid > 0) {
		kill(r->pid, SIGTERM);
		waitpid(r->pid, NULL, 0);
	}
	if (r->out)
		unlink(r->out);
	wfree(r->out);
	wfree(r->path);
	wfree(r->uri);
	wfree(r->type);
	wfree(r);
}

static void workSome(void *data);

static void workLater(long ms)
{
	if (work != NULL)
		return;
	workIsTimer = ms > 0;
	work = ms > 0 ? WMAddTimerHandler((int)ms, workSome, NULL) : WMAddIdleHandler(workSome, NULL);
}

/* what could not be made remembered: not tried again before the file changes */
static void failed(Request *r)
{
	char *file = cacheFile(FAIL_DIR, r->uri);
	RImage *one = RCreateImage(1, 1, True);

	if (one) {
		saveThumbnail(one, file, r->uri, r->mtime, r->bytes);
		RReleaseImage(one);
	}
	wfree(file);
}

static void made(Request *r, RImage *image)
{
	int pixels;
	const char *fl = flavor(r->size, &pixels);
	char *file = cacheFile(fl, r->uri), *key = wstrprintf("%d %s", pixels, r->path);

	image = fitted(image, pixels);
	if (image) {
		saveThumbnail(image, file, r->uri, r->mtime, r->bytes);
		keep(key, r->mtime, image);
		RReleaseImage(image);
		if (r->ready)
			r->ready(r->path, r->data);
	} else {
		failed(r);
	}
	wfree(file);
	wfree(key);
}

/* the Exec of a thumbnailer, its codes given: a new argv (by the quoting of the .desktop files) */
static char **thumbnailerArgv(Thumbnailer *t, Request *r, int pixels)
{
	char **words = W_SplitExecLine(t->exec), **argv;
	int i, n = 0;

	while (words && words[n])
		n++;
	argv = wmalloc(sizeof(char *) * (size_t)(n + 1));
	for (i = 0; i < n; i++) {
		const char *w = words[i];
		char *out = wstrdup(""), *more;
		const char *p;

		for (p = w; *p; p++) {
			char add[32];
			const char *s = add;

			add[0] = 0;
			if (p[0] == '%' && p[1]) {
				p++;
				switch (*p) {
				case 'i':
					s = r->path;
					break;
				case 'u':
					s = r->uri;
					break;
				case 'o':
					s = r->out;
					break;
				case 's':
					snprintf(add, sizeof(add), "%d", pixels);
					break;
				case '%':
					strcpy(add, "%");
					break;
				default:
					break;
				}
			} else {
				add[0] = *p;
				add[1] = 0;
			}
			more = wstrconcat(out, s);
			wfree(out);
			out = more;
		}
		argv[i] = out;
	}
	argv[n] = NULL;
	WMFreeStringList(words);
	return argv;
}

/*
 * The readers of the program: libraries it links that draw thumbnails
 * themselves (the document engine of libwdoc), asked in the order they
 * were added, before the installed thumbnailers
 */
static const W_ThumbnailReader **readers;
static int readerCount;

void W_AddThumbnailReader(const W_ThumbnailReader *reader)
{
	for (int i = 0; i < readerCount; i++)
		if (readers[i] == reader)
			return;
	readers = wrealloc(readers, (size_t)(readerCount + 1) * sizeof(*readers));
	readers[readerCount++] = reader;
}

/* a reader of the program reads the file, by its type or its name */
static Bool readerReads(const char *path, const char *type)
{
	for (int i = 0; i < readerCount; i++)
		if (readers[i]->reads(path, type))
			return True;
	return False;
}

/* the thumbnail a reader of the program draws, as large as fits in pixels x pixels; NULL when none can */
static RImage *readerImage(const char *path, const char *type, int pixels)
{
	for (int i = 0; i < readerCount; i++) {
		RImage *image = readers[i]->reads(path, type) ? readers[i]->draw(path, pixels) : NULL;

		if (image)
			return image;
	}
	return NULL;
}

static void dropRequest(void)
{
	WMDeleteFromArray(requests, 0);
}

/* the first request a step further: an image read, a thumbnailer started, or its end looked for */
static void workSome(void *data)
{
	Request *r;
	int pixels;

	(void)data;
	work = NULL;
	if (requests == NULL || WMGetArrayItemCount(requests) == 0)
		return;
	r = WMGetFromArray(requests, 0);
	flavor(r->size, &pixels);
	if (r->pid > 0) {
		int status;
		pid_t done = waitpid(r->pid, &status, WNOHANG);

		if (done == 0 && wgetmilliseconds() - r->started < THUMBNAILER_SECONDS * 1000) {
			workLater(WAIT_MS);
			return;
		}
		if (done == 0) {
			kill(r->pid, SIGKILL);
			waitpid(r->pid, &status, 0);
			status = 1;
		}
		r->pid = 0;
		{
			RImage *image = WIFEXITED(status) && WEXITSTATUS(status) == 0 ? RLoadImage(r->out, 0) : NULL;

			if (image)
				made(r, image);
			else
				failed(r);
		}
		dropRequest();
		workLater(0);
		return;
	}
	if (strncmp(r->type, "image/", 6) == 0) {
		RImage *image = RLoadImageAtSize(r->path, pixels, pixels);

		if (image == NULL)
			image = RLoadImage(r->path, 0);
		if (image) {
			made(r, image);
			dropRequest();
			workLater(0);
			return;
		}
	}
	{
		/* drawn here; what no reader can draw still goes to a thumbnailer */
		RImage *image = readerImage(r->path, r->type, pixels);

		if (image) {
			made(r, image);
			dropRequest();
			workLater(0);
			return;
		}
	}
	{
		Thumbnailer *t = thumbnailerFor(r->type);

		if (t) {
			char **argv;
			int i;

			r->out = wstrprintf("%s/libwings-thumbnail-%ld-%ld.png", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp",
					    (long)getpid(), wgetmilliseconds());
			argv = thumbnailerArgv(t, r, pixels);
			r->pid = argv[0] ? fork() : -1;
			if (r->pid == 0) {
				int nul = open("/dev/null", O_RDWR);

				if (nul >= 0) {
					dup2(nul, 0);
					dup2(nul, 1);
					dup2(nul, 2);
				}
				execvp(argv[0], argv);
				_exit(127);
			}
			for (i = 0; argv[i]; i++)
				wfree(argv[i]);
			wfree(argv);
			if (r->pid > 0) {
				r->started = wgetmilliseconds();
				workLater(WAIT_MS);
				return;
			}
			r->pid = 0;
		}
	}
	failed(r);
	dropRequest();
	workLater(0);
}

/*
 * The thumbnail of path (its type known) at size: retained (release it),
 * else NULL; when it can be made, it is, in the background, and ready
 * told when it is there (asking again gives it then)
 */
RImage *W_Thumbnail(const char *path, const char *type, int size, W_ThumbnailReadyProc *ready, void *data)
{
	struct stat st;
	int pixels;
	const char *fl = flavor(size, &pixels);
	char *key, *uri, *file;
	RImage *image;
	Request *r;
	int i;

	if (path == NULL || type == NULL || stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return NULL;
	key = wstrprintf("%d %s", pixels, path);
	image = keptImage(key, st.st_mtime);
	if (image) {
		wfree(key);
		return image;
	}
	uri = wfileuri(path);
	file = cacheFile(fl, uri);
	if (upToDate(file, st.st_mtime) && (image = RLoadImage(file, 0)) != NULL) {
		keep(key, st.st_mtime, image);
		wfree(key);
		wfree(uri);
		wfree(file);
		return image;
	}
	wfree(file);
	wfree(key);
	/* one that failed for this time of the file: not again */
	file = cacheFile(FAIL_DIR, uri);
	if (upToDate(file, st.st_mtime) ||
	    (strncmp(type, "image/", 6) != 0 && !readerReads(path, type) && thumbnailerFor(type) == NULL)) {
		wfree(file);
		wfree(uri);
		return NULL;
	}
	wfree(file);
	if (requests == NULL)
		requests = WMCreateArrayWithDestructor(16, freeRequest);
	for (i = 0; i < (int)WMGetArrayItemCount(requests); i++) {
		r = WMGetFromArray(requests, i);
		if (r->size == size && strcmp(r->path, path) == 0) {
			wfree(uri);
			return NULL;	/* asked already */
		}
	}
	r = wmalloc(sizeof(Request));
	r->path = wstrdup(path);
	r->uri = uri;
	r->type = wstrdup(type);
	r->size = size;
	r->mtime = st.st_mtime;
	r->bytes = st.st_size;
	r->ready = ready;
	r->data = data;
	WMAddToArray(requests, r);
	workLater(0);
	return NULL;
}

/* the requests of data forgotten (its window closed) */
void W_ThumbnailsForget(void *data)
{
	int i;

	for (i = requests ? (int)WMGetArrayItemCount(requests) - 1 : -1; i >= 0; i--) {
		Request *r = WMGetFromArray(requests, i);

		if (r->data == data) {
			if (i == 0 && r->pid > 0) {
				r->ready = NULL;	/* the one being made: made, told to nobody */
				continue;
			}
			WMDeleteFromArray(requests, i);
		}
	}
}

/* every request made now (the tests) */
void W_ThumbnailsFinish(void)
{
	long until = wgetmilliseconds() + THUMBNAILER_SECONDS * 1000;

	while (requests && WMGetArrayItemCount(requests) > 0 && wgetmilliseconds() < until) {
		if (work) {
			if (workIsTimer)
				WMDeleteTimerHandler(work);
			else
				WMDeleteIdleHandler(work);
			work = NULL;
		}
		workSome(NULL);
		if (requests && WMGetArrayItemCount(requests) > 0 && ((Request *)WMGetFromArray(requests, 0))->pid > 0) {
			struct timespec t = { 0, WAIT_MS * 1000000L };

			nanosleep(&t, NULL);
		}
	}
}
