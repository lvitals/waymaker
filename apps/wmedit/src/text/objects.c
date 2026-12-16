/* The objects of a git repository read with no git and no library: a
 * loose one (objects/xx/yyyy...: zlib, RFC 1950) or one of a pack
 * (objects/pack/pack-*.idx, version 2, and its .pack), the deltas of a
 * pack applied (OFS_DELTA, REF_DELTA).  The inflate of DEFLATE (RFC 1951)
 * is here, done as the RFC says it. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "project.h"

#define OBJECT_MAX	((size_t)256 << 20)	/* a larger object is not read */
#define DELTA_DEPTH	1000			/* the longest chain of deltas */

/* --- inflate (RFC 1951) -------------------------------------------------- */

struct inf {
	const unsigned char *in;
	size_t inlen, inpos;
	unsigned long bitbuf;
	int bitcnt;
	unsigned char *out;
	size_t outlen, outcap, max;
	int err;
};

struct huff {
	short count[16];	/* the codes of each length */
	short symbol[320];	/* the symbols, in the order of their codes */
};

static int
getbits(struct inf *s, int need)
{
	unsigned long val = s->bitbuf;

	while(s->bitcnt < need) {
		if(s->inpos >= s->inlen) {
			s->err = 1;
			return 0;
		}
		val |= (unsigned long)s->in[s->inpos++] << s->bitcnt;
		s->bitcnt += 8;
	}
	s->bitbuf = val >> need;
	s->bitcnt -= need;
	return (int)(val & ((1UL << need) - 1));
}

static int
put(struct inf *s, int c)
{
	if(s->outlen == s->outcap) {
		size_t cap = s->outcap ? s->outcap * 2 : 4096;
		unsigned char *p;

		if(cap > s->max)
			cap = s->max;
		if(cap <= s->outlen || (p = realloc(s->out, cap)) == 0) {
			s->err = 1;
			return 0;
		}
		s->out = p;
		s->outcap = cap;
	}
	s->out[s->outlen++] = (unsigned char)c;
	return 1;
}

static int
stored(struct inf *s)
{
	unsigned len;

	s->bitbuf = 0;		/* to a byte */
	s->bitcnt = 0;
	if(s->inpos + 4 > s->inlen)
		return 0;
	len = s->in[s->inpos] | (unsigned)s->in[s->inpos + 1] << 8;
	if((~len & 0xffff) != (s->in[s->inpos + 2] | (unsigned)s->in[s->inpos + 3] << 8))
		return 0;
	s->inpos += 4;
	if(s->inpos + len > s->inlen)
		return 0;
	while(len--)
		if(!put(s, s->in[s->inpos++]))
			return 0;
	return 1;
}

static int
decode(struct inf *s, const struct huff *h)
{
	int code = 0, first = 0, index = 0, len, count;

	for(len = 1; len < 16; len++) {
		code |= getbits(s, 1);
		if(s->err)
			return -1;
		count = h->count[len];
		if(code - count < first)
			return h->symbol[index + (code - first)];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	return -1;
}

/* the codes of n symbols from their lengths: 0 complete, < 0 bad, > 0 incomplete */
static int
construct(struct huff *h, const short *length, int n)
{
	short offs[16];
	int sym, len, left;

	memset(h->count, 0, sizeof h->count);
	for(sym = 0; sym < n; sym++)
		h->count[length[sym]]++;
	if(h->count[0] == n)
		return 0;
	left = 1;
	for(len = 1; len < 16; len++) {
		left <<= 1;
		left -= h->count[len];
		if(left < 0)
			return left;
	}
	offs[1] = 0;
	for(len = 1; len < 15; len++)
		offs[len + 1] = (short)(offs[len] + h->count[len]);
	for(sym = 0; sym < n; sym++)
		if(length[sym] != 0)
			h->symbol[offs[length[sym]]++] = (short)sym;
	return left;
}

static int
codes(struct inf *s, const struct huff *lencode, const struct huff *distcode)
{
	static const short lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
		35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
	static const short lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
		3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
	static const short dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
		257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
	static const short dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
		7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
	int sym, len;
	size_t dist;

	for(;;) {
		sym = decode(s, lencode);
		if(sym < 0)
			return 0;
		if(sym < 256) {
			if(!put(s, sym))
				return 0;
		} else if(sym == 256) {
			return 1;
		} else {
			sym -= 257;
			if(sym >= 29)
				return 0;
			len = lbase[sym] + getbits(s, lext[sym]);
			sym = decode(s, distcode);
			if(sym < 0 || sym >= 30)
				return 0;
			dist = (size_t)dbase[sym] + (size_t)getbits(s, dext[sym]);
			if(s->err || dist > s->outlen)
				return 0;
			while(len--)
				if(!put(s, s->out[s->outlen - dist]))
					return 0;
		}
	}
}

static int
fixed(struct inf *s)
{
	static struct huff lencode, distcode;
	static int made;

	if(!made) {
		short lengths[288];
		int sym;

		for(sym = 0; sym < 144; sym++)
			lengths[sym] = 8;
		for(; sym < 256; sym++)
			lengths[sym] = 9;
		for(; sym < 280; sym++)
			lengths[sym] = 7;
		for(; sym < 288; sym++)
			lengths[sym] = 8;
		construct(&lencode, lengths, 288);
		for(sym = 0; sym < 30; sym++)
			lengths[sym] = 5;
		construct(&distcode, lengths, 30);
		made = 1;
	}
	return codes(s, &lencode, &distcode);
}

static int
dynamic(struct inf *s)
{
	static const short order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
	short lengths[320];
	struct huff lencode, distcode;
	int nlen, ndist, ncode, index, err;

	nlen = getbits(s, 5) + 257;
	ndist = getbits(s, 5) + 1;
	ncode = getbits(s, 4) + 4;
	if(s->err || nlen > 286 || ndist > 30)
		return 0;
	for(index = 0; index < ncode; index++)
		lengths[order[index]] = (short)getbits(s, 3);
	for(; index < 19; index++)
		lengths[order[index]] = 0;
	if(s->err || construct(&lencode, lengths, 19) != 0)
		return 0;
	for(index = 0; index < nlen + ndist; ) {
		int sym = decode(s, &lencode), len, n;

		if(sym < 0)
			return 0;
		if(sym < 16) {
			lengths[index++] = (short)sym;
			continue;
		}
		len = 0;
		if(sym == 16) {
			if(index == 0)
				return 0;
			len = lengths[index - 1];
			n = 3 + getbits(s, 2);
		} else if(sym == 17)
			n = 3 + getbits(s, 3);
		else
			n = 11 + getbits(s, 7);
		if(s->err || index + n > nlen + ndist)
			return 0;
		while(n--)
			lengths[index++] = (short)len;
	}
	if(lengths[256] == 0)
		return 0;
	err = construct(&lencode, lengths, nlen);
	if(err < 0 || (err > 0 && nlen - lencode.count[0] != 1))
		return 0;
	err = construct(&distcode, lengths + nlen, ndist);
	if(err < 0 || (err > 0 && ndist - distcode.count[0] != 1))
		return 0;
	return codes(s, &lencode, &distcode);
}

/* a zlib stream (its two bytes of header first) inflated: at most max
 * bytes (*n: how many), 0 if it is not one */
static unsigned char *
zinflate(const unsigned char *in, size_t inlen, size_t max, size_t *n)
{
	struct inf s;
	int last, type, ok = 1;

	if(inlen < 2 || (in[0] & 0x0f) != 8 || ((unsigned)in[0] << 8 | in[1]) % 31 != 0 || (in[1] & 0x20))
		return 0;
	memset(&s, 0, sizeof s);
	s.in = in + 2;
	s.inlen = inlen - 2;
	s.max = max ? max : 1;
	do {
		last = getbits(&s, 1);
		type = getbits(&s, 2);
		if(s.err)
			ok = 0;
		else if(type == 0)
			ok = stored(&s);
		else if(type == 1)
			ok = fixed(&s);
		else if(type == 2)
			ok = dynamic(&s);
		else
			ok = 0;
	} while(ok && !s.err && !last);
	if(!ok || s.err) {
		free(s.out);
		return 0;
	}
	if(s.out == 0)
		s.out = malloc(1);
	*n = s.outlen;
	return s.out;
}

/* --- the objects --------------------------------------------------------- */

static void
hex(const unsigned char *h, int len, char *out)
{
	static const char digit[] = "0123456789abcdef";
	int i;

	for(i = 0; i < len; i++) {
		out[2 * i] = digit[h[i] >> 4];
		out[2 * i + 1] = digit[h[i] & 15];
	}
	out[2 * len] = 0;
}

/* all of a file (*n bytes): 0 if not read */
static unsigned char *
slurp(const char *path, size_t *n)
{
	int h = file_open(path, 0), k;
	pos_t size;
	unsigned char *p;
	size_t got = 0;

	if(h < 0)
		return 0;
	size = file_size(h);
	if(size == POS_NONE || size > ((pos_t)1 << 31) || (p = malloc((size_t)size + 1)) == 0) {
		file_close(h);
		return 0;
	}
	while(got < (size_t)size &&
	      (k = file_read(h, (char *)p + got, (size_t)size - got > (1 << 20) ? 1 << 20 : (int)((size_t)size - got))) > 0)
		got += (size_t)k;
	file_close(h);
	*n = got;
	return p;
}

static unsigned char *
loose(const char *objects, const unsigned char *hash, int hlen, int *type, size_t *n)
{
	char path[PATH_MAX_ + 80], name[70];
	unsigned char *z, *raw, *body;
	size_t zn, rn, k, size = 0;

	hex(hash, hlen, name);
	if(strlen(objects) + 2 * (size_t)hlen + 4 > sizeof path)
		return 0;
	strcpy(path, objects);
	k = strlen(path);
	path[k] = name[0];
	path[k + 1] = name[1];
	path[k + 2] = '/';
	strcpy(path + k + 3, name + 2);
	if((z = slurp(path, &zn)) == 0)
		return 0;
	raw = zinflate(z, zn, OBJECT_MAX + 64, &rn);
	free(z);
	if(raw == 0)
		return 0;
	for(k = 0; k < rn && raw[k] != ' '; k++)
		;
	*type = k == 4 && memcmp(raw, "blob", 4) == 0 ? 3 : k == 4 && memcmp(raw, "tree", 4) == 0 ? 2 :
		k == 6 && memcmp(raw, "commit", 6) == 0 ? 1 : 4;
	for(k++; k < rn && raw[k] >= '0' && raw[k] <= '9'; k++)
		size = size * 10 + (size_t)(raw[k] - '0');
	if(k >= rn || raw[k] != 0 || rn - k - 1 != size) {
		free(raw);
		return 0;
	}
	if((body = malloc(size + 1)) != 0)
		memcpy(body, raw + k + 1, size);
	free(raw);
	*n = size;
	return body;
}

/* a pack: its index and its bytes, mapped while read */
struct pack {
	unsigned char *idx;
	size_t idxn;
	char *data;
	pos_t datan;
	int h;
};

static uint32_t
be32(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* where the object of hash is in the pack: 0 if not in it */
static int
pack_find(const struct pack *p, const unsigned char *hash, int hlen, uint64_t *off)
{
	const unsigned char *fan, *names;
	uint32_t n, lo, hi;

	if(p->idxn < 8 + 1024 || memcmp(p->idx, "\377tOc", 4) != 0 || be32(p->idx + 4) != 2)
		return 0;
	fan = p->idx + 8;
	n = be32(fan + 255 * 4);
	if(p->idxn < 8 + 1024 + (size_t)n * ((size_t)hlen + 8))
		return 0;
	names = fan + 1024;
	lo = hash[0] ? be32(fan + (hash[0] - 1) * 4) : 0;
	hi = be32(fan + hash[0] * 4);
	while(lo < hi) {
		uint32_t m = lo + (hi - lo) / 2;
		int c = memcmp(names + (size_t)m * (size_t)hlen, hash, (size_t)hlen);

		if(c == 0) {
			const unsigned char *o = names + (size_t)n * (size_t)hlen + (size_t)n * 4 + (size_t)m * 4;
			uint32_t v = be32(o);

			if(v & 0x80000000u) {	/* in the table of large offsets */
				const unsigned char *big = names + (size_t)n * ((size_t)hlen + 8) + (size_t)(v & 0x7fffffffu) * 8;

				if(big + 8 > p->idx + p->idxn)
					return 0;
				*off = (uint64_t)be32(big) << 32 | be32(big + 4);
			} else
				*off = v;
			return 1;
		}
		if(c < 0)
			lo = m + 1;
		else
			hi = m;
	}
	return 0;
}

/* a delta applied to base: the object it makes, 0 if it is not one */
static unsigned char *
patch(const unsigned char *base, size_t basen, const unsigned char *d, size_t dn, size_t *n)
{
	size_t i = 0, src = 0, dst = 0, at = 0;
	int shift;
	unsigned char *out;

	for(shift = 0; i < dn; shift += 7) {	/* the size of the base, then of the result */
		src |= (size_t)(d[i] & 0x7f) << shift;
		if(!(d[i++] & 0x80))
			break;
	}
	for(shift = 0; i < dn; shift += 7) {
		dst |= (size_t)(d[i] & 0x7f) << shift;
		if(!(d[i++] & 0x80))
			break;
	}
	if(src != basen || dst > OBJECT_MAX || (out = malloc(dst + 1)) == 0)
		return 0;
	while(i < dn) {
		unsigned c = d[i++];

		if(c & 0x80) {	/* a copy of the base */
			size_t off = 0, len = 0;
			int b;

			for(b = 0; b < 4; b++)
				if(c & (1u << b)) {
					if(i >= dn)
						goto bad;
					off |= (size_t)d[i++] << (8 * b);
				}
			for(b = 0; b < 3; b++)
				if(c & (0x10u << b)) {
					if(i >= dn)
						goto bad;
					len |= (size_t)d[i++] << (8 * b);
				}
			if(len == 0)
				len = 0x10000;
			if(off + len > basen || at + len > dst)
				goto bad;
			memcpy(out + at, base + off, len);
			at += len;
		} else if(c) {	/* bytes of its own */
			if(i + c > dn || at + c > dst)
				goto bad;
			memcpy(out + at, d + i, c);
			at += c;
			i += c;
		} else
			goto bad;
	}
	if(at != dst)
		goto bad;
	*n = dst;
	return out;
bad:
	free(out);
	return 0;
}

static unsigned char *find_object(const char *objects, const unsigned char *hash, int hlen, int *type, size_t *n,
				  int depth);

/* the object at off of the pack */
static unsigned char *
pack_object(const char *objects, const struct pack *p, uint64_t off, int hlen, int *type, size_t *n, int depth)
{
	const unsigned char *b = (const unsigned char *)p->data, *z;
	uint64_t at = off, size;
	unsigned c;
	int t, shift = 4;
	unsigned char *body, *base, *out;
	size_t bn, basen;

	if(depth > DELTA_DEPTH || at >= p->datan)
		return 0;
	c = b[at++];
	t = (int)(c >> 4 & 7);
	size = c & 15;
	while(c & 0x80) {
		if(at >= p->datan || shift > 60)
			return 0;
		c = b[at++];
		size |= (uint64_t)(c & 0x7f) << shift;
		shift += 7;
	}
	if(size > OBJECT_MAX)
		return 0;
	if(t >= 1 && t <= 4) {
		if((body = zinflate(b + at, (size_t)(p->datan - at), (size_t)size + 1, &bn)) == 0 || bn != size) {
			free(body);
			return 0;
		}
		*type = t;
		*n = bn;
		return body;
	}
	if(t == 6) {	/* OFS_DELTA: its base before it, so far back */
		uint64_t back;

		if(at >= p->datan)
			return 0;
		c = b[at++];
		back = c & 0x7f;
		while(c & 0x80) {
			if(at >= p->datan)
				return 0;
			c = b[at++];
			back = ((back + 1) << 7) | (c & 0x7f);
		}
		if(back > off)
			return 0;
		base = pack_object(objects, p, off - back, hlen, type, &basen, depth + 1);
	} else if(t == 7) {	/* REF_DELTA: its base by its name */
		if(at + (uint64_t)hlen > p->datan)
			return 0;
		z = b + at;
		at += (uint64_t)hlen;
		base = find_object(objects, z, hlen, type, &basen, depth + 1);
	} else
		return 0;
	if(base == 0)
		return 0;
	body = zinflate(b + at, (size_t)(p->datan - at), (size_t)size + 1, &bn);
	if(body == 0 || bn != size) {
		free(body);
		free(base);
		return 0;
	}
	out = patch(base, basen, body, bn, n);
	free(base);
	free(body);
	return out;
}

static unsigned char *
find_object(const char *objects, const unsigned char *hash, int hlen, int *type, size_t *n, int depth)
{
	char dir[PATH_MAX_ + 16], path[PATH_MAX_ + 16], name[PATH_MAX_];
	char **idx = 0;
	int nidx = 0, cap = 0, isdir, i;
	unsigned char *found;

	if((found = loose(objects, hash, hlen, type, n)) != 0)
		return found;
	if(strlen(objects) + 8 > sizeof dir)
		return 0;
	strcpy(dir, objects);
	strcat(dir, "pack/");
	if(dir_open(dir)) {	/* the indexes, all of them first (a pack read opens no folder) */
		while(dir_next(name, sizeof name, &isdir)) {
			size_t k = strlen(name);
			char **g;

			if(isdir || k < 5 || strcmp(name + k - 4, ".idx") != 0 || strlen(dir) + k + 2 > sizeof path)
				continue;
			if(nidx == cap) {
				cap = cap ? cap * 2 : 8;
				if((g = realloc(idx, (size_t)cap * sizeof *idx)) == 0)
					break;
				idx = g;
			}
			if((idx[nidx] = malloc(strlen(dir) + k + 1)) == 0)
				break;
			strcpy(idx[nidx], dir);
			strcat(idx[nidx++], name);
		}
		dir_close();
	}
	for(i = 0; i < nidx; i++) {
		struct pack p;
		uint64_t off;

		if(found == 0 && (p.idx = slurp(idx[i], &p.idxn)) != 0) {
			if(pack_find(&p, hash, hlen, &off)) {
				strcpy(path, idx[i]);
				strcpy(path + strlen(path) - 4, ".pack");
				if((p.h = file_open(path, 0)) >= 0) {
					p.datan = file_size(p.h);
					if(p.datan != POS_NONE && (p.data = file_map(p.h, p.datan, 0)) != 0) {
						found = pack_object(objects, &p, off, hlen, type, n, depth);
						file_unmap(p.data, p.datan);
					}
					file_close(p.h);
				}
			}
			free(p.idx);
		}
		free(idx[i]);
	}
	free(idx);
	return found;
}

unsigned char *
git_object(const char *objects, const unsigned char *hash, int hlen, int *type, size_t *n)
{
	return find_object(objects, hash, hlen, type, n, 0);
}
