/* What git keeps of a work tree, read from its index (.git/index) with
 * no git run: a file not in it is new (untracked), one in it whose size,
 * time or mode is not the one kept is modified (when only its time is
 * not, its content is hashed as git hashes a blob and the hash compared),
 * one gone from the disk too.  A folder: modified when a file of the
 * index under it is, new when none is.
 *
 * The index (Documentation/gitformat-index.txt): its versions 2, 3 and 4,
 * SHA-1 or SHA-256 names.  A split index or a sparse one is not read
 * (nothing is said of that work tree).  The files are looked at again at
 * each pass (vcs_pass: when the Explorer reads its folders again), the
 * index read again when it changed. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "project.h"

#define INDEX_MAX	((pos_t)1 << 30)	/* a larger index is not read */

struct ventry {
	size_t name;		/* in names */
	unsigned len;
	uint32_t mtime, mtime_ns, size, mode;
	unsigned flags, xflags;
	unsigned char hash[32];
	/* what was seen of it */
	unsigned pass;
	char state;
	char hashed;		/* hstate is of the file of hsize, hmtime */
	char hstate;
	pos_t hsize;
	unsigned long hmtime, hmtime_ns;
};

static struct {
	char top[PATH_MAX_ + 2];	/* the work tree's folder, ended by a '/' */
	char index[PATH_MAX_ + 2];
	char objects[PATH_MAX_ + 2];	/* the folder of the objects, ended by a '/' */
	pos_t stamp;		/* of the index read */
	int ok;			/* read */
	int hashlen;		/* 20 SHA-1, 32 SHA-256 */
	uint32_t imtime, imtime_ns;	/* the index's own time: racy entries */
	struct ventry *e;
	int n;
	char *names;
	unsigned pass;
} R;

/* --- SHA-1 (FIPS 180-4): the name of a blob ------------------------------ */

struct sha1 {
	uint32_t h[5];
	unsigned char block[64];
	uint64_t len;
	int used;
};

static uint32_t
rol(uint32_t x, int n)
{
	return x << n | x >> (32 - n);
}

static void
sha1_block(struct sha1 *s, const unsigned char *p)
{
	uint32_t w[80], a, b, c, d, e, f, k, t;
	int i;

	for(i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
		       (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for(; i < 80; i++)
		w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
	for(i = 0; i < 80; i++) {
		if(i < 20)
			f = (b & c) | (~b & d), k = 0x5A827999;
		else if(i < 40)
			f = b ^ c ^ d, k = 0x6ED9EBA1;
		else if(i < 60)
			f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
		else
			f = b ^ c ^ d, k = 0xCA62C1D6;
		t = rol(a, 5) + f + e + k + w[i];
		e = d, d = c, c = rol(b, 30), b = a, a = t;
	}
	s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e;
}

static void
sha1_start(struct sha1 *s)
{
	static const uint32_t h0[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };

	memcpy(s->h, h0, sizeof h0);
	s->len = 0;
	s->used = 0;
}

static void
sha1_add(struct sha1 *s, const void *data, size_t n)
{
	const unsigned char *p = data;

	s->len += n;
	while(n > 0) {
		size_t k = 64 - (size_t)s->used;

		if(k > n)
			k = n;
		memcpy(s->block + s->used, p, k);
		s->used += (int)k;
		p += k;
		n -= k;
		if(s->used == 64) {
			sha1_block(s, s->block);
			s->used = 0;
		}
	}
}

static void
sha1_end(struct sha1 *s, unsigned char *out)
{
	uint64_t bits = s->len * 8;
	unsigned char pad = 0x80, len[8];
	int i;

	sha1_add(s, &pad, 1);
	pad = 0;
	while(s->used != 56)
		sha1_add(s, &pad, 1);
	for(i = 0; i < 8; i++)
		len[i] = (unsigned char)(bits >> (56 - 8 * i));
	sha1_add(s, len, 8);
	for(i = 0; i < 20; i++)
		out[i] = (unsigned char)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

/* --- the index read ------------------------------------------------------ */

static uint32_t
be32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* all of a file, at most max bytes (*n: how many): 0 if not read */
static char *
read_all(const char *path, pos_t max, size_t *n)
{
	int h = file_open(path, 0), k;
	pos_t size;
	char *p;
	size_t got = 0;

	if(h < 0)
		return 0;
	size = file_size(h);
	if(size == POS_NONE || size > max || (p = malloc((size_t)size + 1)) == 0) {
		file_close(h);
		return 0;
	}
	while(got < (size_t)size && (k = file_read(h, p + got, (int)((size_t)size - got > 65536 ? 65536 : (size_t)size - got))) > 0)
		got += (size_t)k;
	file_close(h);
	p[got] = 0;
	*n = got;
	return p;
}

/* the folder of git's own files: .git, or where a .git file says it is
 * (a work tree added, a submodule): ended by a '/'; 0 if none */
static int
git_dir(const char *top, char *out)
{
	char path[PATH_MAX_ + 8], *s, *e;
	size_t n;
	int kind;

	strcpy(path, top);
	strcat(path, ".git");
	kind = file_kind(path);
	if(kind == 2) {
		strcpy(out, path);
		strcat(out, "/");
		return 1;
	}
	if(kind != 1 || (s = read_all(path, 4096, &n)) == 0)
		return 0;
	if(strncmp(s, "gitdir:", 7) != 0) {
		free(s);
		return 0;
	}
	for(e = s + 7; *e == ' ' || *e == '\t'; e++)
		;
	n = strcspn(e, "\r\n");
	e[n] = 0;
	if(n == 0 || strlen(top) + n + 2 > PATH_MAX_) {
		free(s);
		return 0;
	}
	if(issep(e[0]))
		strcpy(out, e);
	else
		path_join(out, top, e);
	free(s);
	n = strlen(out);
	if(n == 0 || !issep(out[n - 1]))
		strcat(out, "/");
	return 1;
}

/* the names of the objects of the repository: 32 when its config says
 * extensions.objectformat = sha256 (a work tree added: the config of the
 * repository it is of, its commondir) */
static int
hash_length(const char *gitdir)
{
	char path[PATH_MAX_ + 16], common[PATH_MAX_ + 2], *s, *p;
	size_t n;
	int len = 20;

	strcpy(common, gitdir);
	strcpy(path, gitdir);
	strcat(path, "commondir");
	if((s = read_all(path, 4096, &n)) != 0) {
		s[strcspn(s, "\r\n")] = 0;
		if(s[0] && strlen(gitdir) + strlen(s) + 2 < sizeof common) {
			if(issep(s[0]))
				strcpy(common, s);
			else
				path_join(common, gitdir, s);
			n = strlen(common);
			if(!issep(common[n - 1]))
				strcat(common, "/");
		}
		free(s);
	}
	if(strlen(common) + 9 < sizeof R.objects) {
		strcpy(R.objects, common);
		strcat(R.objects, "objects/");
	}
	strcpy(path, common);
	strcat(path, "config");
	if((s = read_all(path, 1 << 20, &n)) == 0)
		return len;
	for(p = s; *p; p++)
		*p = (char)(*p >= 'A' && *p <= 'Z' ? *p + 32 : *p);
	for(p = s; (p = strstr(p, "objectformat")) != 0; p += 12) {
		const char *v = p + 12;

		while(*v == ' ' || *v == '\t')
			v++;
		if(*v != '=')
			continue;
		for(v++; *v == ' ' || *v == '\t'; v++)
			;
		if(strncmp(v, "sha256", 6) == 0)
			len = 32;
	}
	free(s);
	return len;
}

static void
forget(void)
{
	free(R.e);
	free(R.names);
	R.e = 0;
	R.names = 0;
	R.n = 0;
	R.ok = 0;
}

/* the names: room for need bytes */
static int
room(size_t *cap, size_t need)
{
	char *p;
	size_t c = *cap;

	if(need <= c)
		return 1;
	while(c < need)
		c *= 2;
	if((p = realloc(R.names, c)) == 0)
		return 0;
	R.names = p;
	*cap = c;
	return 1;
}

/* the index's entries, from its bytes: 0 if it is not one read here */
static int
parse(const unsigned char *b, size_t n)
{
	size_t at = 12, used = 0, cap, end, prev = 0, prevlen = 0;
	uint32_t ver, count, i;
	int H = R.hashlen;

	if(n < 12 + (size_t)H || memcmp(b, "DIRC", 4) != 0)
		return 0;
	ver = be32(b + 4);
	count = be32(b + 8);
	if(ver < 2 || ver > 4 || count > n / 16)
		return 0;
	end = n - (size_t)H;	/* its own hash at the end */
	cap = n + 1;	/* the names: fewer bytes than the index (version 4: grown) */
	if((R.e = calloc(count ? count : 1, sizeof *R.e)) == 0 || (R.names = malloc(cap)) == 0)
		return 0;
	for(i = 0; i < count; i++) {
		struct ventry *e = &R.e[i];
		size_t start = at, p, k;

		if(at + 42 + (size_t)H > end)
			return 0;
		e->mtime = be32(b + at + 8);
		e->mtime_ns = be32(b + at + 12);
		e->mode = be32(b + at + 24);
		e->size = be32(b + at + 36);
		memcpy(e->hash, b + at + 40, (size_t)H);
		e->flags = (unsigned)b[at + 40 + H] << 8 | b[at + 41 + H];
		p = at + 42 + (size_t)H;
		if(ver >= 3 && (e->flags & 0x4000)) {
			if(p + 2 > end)
				return 0;
			e->xflags = (unsigned)b[p] << 8 | b[p + 1];
			p += 2;
		}
		if(ver == 4) {	/* the bytes of the name before taken off, then the rest */
			size_t strip, c = b[p++];

			strip = c & 127;
			while(c & 128) {
				if(p >= end)
					return 0;
				c = b[p++];
				strip = ((strip + 1) << 7) | (c & 127);
			}
			if(strip > prevlen)
				return 0;
			for(k = p; k < end && b[k]; k++)
				;
			if(k >= end || !room(&cap, used + (prevlen - strip) + (k - p) + 1))
				return 0;
			e->name = used;
			memmove(R.names + used, R.names + prev, prevlen - strip);
			used += prevlen - strip;
			memcpy(R.names + used, b + p, k - p);
			used += k - p;
			R.names[used++] = 0;
			e->len = (unsigned)(used - 1 - e->name);
			at = k + 1;
		} else {
			for(k = p; k < end && b[k]; k++)
				;
			if(k >= end || !room(&cap, used + (k - p) + 1))
				return 0;
			e->name = used;
			e->len = (unsigned)(k - p);
			memcpy(R.names + used, b + p, k - p + 1);
			used += k - p + 1;
			at = start + ((k - start + 8) & ~(size_t)7);
		}
		prev = e->name;
		prevlen = e->len;
	}
	R.n = (int)count;
	/* the extensions: a split index, a sparse one, not read here */
	while(at + 8 <= end) {
		uint32_t len = be32(b + at + 4);

		if(memcmp(b + at, "link", 4) == 0 || memcmp(b + at, "sdir", 4) == 0)
			return 0;
		if(len > end - at - 8)
			break;
		at += 8 + len;
	}
	return 1;
}

int
vcs_open(const char *top)
{
	char gitdir[PATH_MAX_ + 2];
	struct file_stat st;
	unsigned char *b;
	size_t n;
	pos_t stamp;

	if(strcmp(top, R.top) != 0) {
		forget();
		R.stamp = 0;
		R.index[0] = 0;
		if(strlen(top) + 8 > sizeof R.top || !git_dir(top, gitdir) || strlen(gitdir) + 8 > sizeof R.index) {
			R.top[0] = 0;
			return 0;
		}
		strcpy(R.top, top);
		strcpy(R.index, gitdir);
		strcat(R.index, "index");
		R.hashlen = hash_length(gitdir);
	}
	if(R.index[0] == 0)
		return 0;
	stamp = file_stamp(R.index);
	if(stamp == R.stamp)
		return R.ok;
	forget();
	R.stamp = stamp;
	R.pass++;
	if(stamp == 0 || !file_stat(R.index, &st))	/* none yet: every file is new */
		return R.ok = 1;
	R.imtime = (uint32_t)st.mtime;
	R.imtime_ns = (uint32_t)st.mtime_ns;
	if((b = (unsigned char *)read_all(R.index, INDEX_MAX, &n)) == 0)
		return 0;
	if(!parse(b, n))
		forget();
	else
		R.ok = 1;
	free(b);
	return R.ok;
}

void
vcs_pass(void)
{
	R.pass++;
}

/* --- what a file is -------------------------------------------------------- */

/* the first entry whose name is not before s (n bytes) */
static int
lower_bound(const char *s, size_t n)
{
	int lo = 0, hi = R.n;

	while(lo < hi) {
		int m = (lo + hi) / 2;
		const struct ventry *e = &R.e[m];
		size_t k = e->len < n ? e->len : n;
		int c = memcmp(R.names + e->name, s, k);

		if(c < 0 || (c == 0 && e->len < n))
			lo = m + 1;
		else
			hi = m;
	}
	return lo;
}

/* the file hashed as git names a blob ("blob <size>\0" and its bytes):
 * it is that of e */
static int
same_content(const struct ventry *e, const char *path, pos_t size)
{
	unsigned char buf[65536], out[20];
	char head[32];
	struct sha1 s;
	int h, k, n;
	pos_t got = 0;

	if(R.hashlen != 20)
		return 0;	/* SHA-256: not hashed here, said modified */
	if((h = file_open(path, 0)) < 0)
		return 0;
	sha1_start(&s);
	n = 0;
	memcpy(head, "blob ", 5);
	n = 5 + udec(head + 5, size);
	head[n++] = 0;
	sha1_add(&s, head, (size_t)n);
	while((k = file_read(h, (char *)buf, sizeof buf)) > 0) {
		sha1_add(&s, buf, (size_t)k);
		got += (pos_t)k;
	}
	file_close(h);
	if(got != size)
		return 0;
	sha1_end(&s, out);
	return memcmp(out, e->hash, 20) == 0;
}

static int
entry_state(struct ventry *e)
{
	char path[PATH_MAX_ + 2];
	struct file_stat st;
	unsigned type = e->mode >> 12;
	int racy;

	if(e->pass == R.pass)
		return e->state;
	e->pass = R.pass;
	e->state = VCS_CLEAN;
	if((e->flags >> 12) & 3)	/* a merge not done: a conflict */
		return e->state = VCS_MODIFIED;
	if(e->xflags & 0x2000)		/* git add -N: new */
		return e->state = VCS_UNTRACKED;
	if((e->flags & 0x8000) || (e->xflags & 0x4000) || type == 016)	/* assumed unchanged, not checked out, a submodule */
		return e->state;
	if(strlen(R.top) + e->len + 1 > sizeof path)
		return e->state;
	strcpy(path, R.top);
	strcat(path, R.names + e->name);
	if(!file_stat(path, &st))	/* deleted */
		return e->state = VCS_MODIFIED;
	if((type == 012) != (st.kind == 3) || (type == 010 && st.kind != 1))
		return e->state = VCS_MODIFIED;
	if(type == 010 && ((e->mode & 0100) != 0) != st.exec)
		return e->state = VCS_MODIFIED;
	racy = e->mtime > R.imtime || (e->mtime == R.imtime && e->mtime_ns >= R.imtime_ns);
	if((uint32_t)st.size == e->size && (uint32_t)st.mtime == e->mtime &&
	   (uint32_t)st.mtime_ns == e->mtime_ns && !racy)
		return e->state;
	if((uint32_t)st.size != e->size && (e->size != 0 || st.size == 0))
		return e->state = VCS_MODIFIED;
	if(type == 012)		/* a link of that length */
		return e->state;
	if(e->hashed && e->hsize == st.size && e->hmtime == st.mtime && e->hmtime_ns == st.mtime_ns)
		return e->state = e->hstate;
	e->hstate = same_content(e, path, st.size) ? VCS_CLEAN : VCS_MODIFIED;
	e->hashed = 1;
	e->hsize = st.size;
	e->hmtime = st.mtime;
	e->hmtime_ns = st.mtime_ns;
	return e->state = e->hstate;
}

int
vcs_status(const char *rel, int isdir)
{
	size_t n = strlen(rel);
	int i, state;

	if(!R.ok)
		return VCS_CLEAN;
	while(n > 0 && issep(rel[n - 1]))
		n--;
	i = lower_bound(rel, n);
	if(!isdir) {
		if(i >= R.n || R.e[i].len != n || memcmp(R.names + R.e[i].name, rel, n) != 0)
			return VCS_UNTRACKED;
		for(state = VCS_CLEAN; i < R.n && R.e[i].len == n && memcmp(R.names + R.e[i].name, rel, n) == 0; i++)
			if(entry_state(&R.e[i]) > state)
				state = entry_state(&R.e[i]);
		return state;
	}
	if(i < R.n && R.e[i].len == n && memcmp(R.names + R.e[i].name, rel, n) == 0)
		return (R.e[i].mode >> 12) == 016 ? VCS_CLEAN : entry_state(&R.e[i]);	/* a submodule */
	state = VCS_UNTRACKED;
	for(; i < R.n; i++) {	/* those under it: "rel/..." */
		const struct ventry *e = &R.e[i];
		const char *s = R.names + e->name;

		if(e->len <= n || memcmp(s, rel, n) != 0)
			break;
		if(n > 0 && s[n] != '/') {
			if((unsigned char)s[n] < '/')	/* "rel-x", "rel.x": before "rel/" */
				continue;
			break;
		}
		if(state == VCS_UNTRACKED)
			state = VCS_CLEAN;
		if(entry_state(&R.e[i]) == VCS_MODIFIED)
			return VCS_MODIFIED;
	}
	return state;
}

unsigned char *
vcs_blob(const char *rel, size_t *n)
{
	size_t len = strlen(rel);
	int i, type;
	unsigned char *p;

	if(!R.ok)
		return 0;
	i = lower_bound(rel, len);
	if(i >= R.n || R.e[i].len != len || memcmp(R.names + R.e[i].name, rel, len) != 0 ||
	   (R.e[i].mode >> 12) == 016)
		return 0;
	p = git_object(R.objects, R.e[i].hash, R.hashlen, &type, n);
	if(p && type != 3) {	/* not a blob */
		free(p);
		return 0;
	}
	return p;
}

int
vcs_top(const char *path, char *top)
{
	char probe[PATH_MAX_ + 8];
	size_t cut = strlen(path);

	if(cut + 6 > sizeof probe)
		return 0;
	while(cut > 0) {
		while(cut > 0 && !issep(path[cut - 1]))	/* the folder it is in */
			cut--;
		if(cut == 0)
			break;
		memcpy(probe, path, cut);
		strcpy(probe + cut, ".git");
		if(file_kind(probe) != 0) {
			memcpy(top, path, cut);
			top[cut] = 0;
			return 1;
		}
		cut--;	/* past the separator */
	}
	return 0;
}

const char *
vcs_index_path(void)
{
	return R.index;
}
