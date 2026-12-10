/*
 * tar.c -- tar archives (POSIX.1-2008, the pax format), read and written
 *
 * An archive is a sequence of 512 byte blocks: a header block, then the
 * entry's bytes padded to whole blocks; two zero blocks end it. Read:
 * ustar headers (the name with its prefix), pax extended headers (path,
 * size, mtime: they override the next header), GNU long names (type L)
 * and GNU base-256 numbers. Links, devices and FIFOs are not listed.
 *
 * Written: ustar headers; a pax header before an entry whose name or
 * size does not fit; the archive padded to whole records of 20 blocks,
 * the default blocking factor of pax.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "archiveP.h"

#include "quillbaseP.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define BLOCK_SIZE 512
#define RECORD_BLOCKS 20

/* the fields of a header block: offset and length (pax, "ustar Interchange Format") */
typedef struct {
	unsigned offset, length;
} Field;

static const Field fName = { 0, 100 }, fMode = { 100, 8 }, fUid = { 108, 8 }, fGid = { 116, 8 },
	fSize = { 124, 12 }, fMtime = { 136, 12 }, fChecksum = { 148, 8 }, fType = { 156, 1 },
	fMagic = { 257, 6 }, fVersion = { 263, 2 }, fPrefix = { 345, 155 };

#define USTAR_MAGIC "ustar"	/* with its terminating zero: 6 bytes */
#define USTAR_VERSION "00"
#define GNU_MAGIC "ustar  "	/* GNU tar's: magic and version run together */
#define CHECKSUM_SPACE ' '	/* the checksum is computed with its own field as spaces */
#define BASE256_FLAG 0x80u	/* GNU: a number field whose first byte has this bit is binary */
#define OCTAL_BITS 3

/* entry types (typeflag) */
#define TYPE_REGULAR '0'
#define TYPE_REGULAR_OLD '\0'
#define TYPE_CONTIGUOUS '7'
#define TYPE_DIRECTORY '5'
#define TYPE_PAX_HEADER 'x'
#define TYPE_PAX_GLOBAL 'g'
#define TYPE_GNU_LONG_NAME 'L'

/* pax keywords */
#define PAX_PATH "path"
#define PAX_SIZE "size"
#define PAX_MTIME "mtime"

#define DECIMAL_BASE 10

static uint64_t blocksFor(uint64_t size)
{
	return (size + BLOCK_SIZE - 1) / BLOCK_SIZE;
}

/* a numeric field: octal digits (spaces and zeros around them allowed) or GNU base-256 */
static int parseNumber(const unsigned char *block, Field f, uint64_t *value)
{
	const unsigned char *p = block + f.offset, *end = p + f.length;
	uint64_t v = 0;

	if (*p & BASE256_FLAG) {
		v = *p++ & (BASE256_FLAG - 1);
		while (p < end) {
			if (v >> (64 - 8))
				return 0;
			v = v << 8 | *p++;
		}
		*value = v;
		return 1;
	}
	while (p < end && *p == ' ')
		p++;
	if (p == end || *p < '0' || *p > '7')
		return p == end || *p == 0 ? (*value = 0, 1) : 0;
	while (p < end && *p >= '0' && *p <= '7') {
		if (v >> (64 - OCTAL_BITS))
			return 0;
		v = v << OCTAL_BITS | (uint64_t)(*p++ - '0');
	}
	*value = v;
	return 1;
}

static unsigned long checksumOf(const unsigned char *block)
{
	unsigned long sum = 0;
	unsigned i;

	for (i = 0; i < BLOCK_SIZE; i++)
		sum += i >= fChecksum.offset && i < fChecksum.offset + fChecksum.length ? (unsigned)CHECKSUM_SPACE
			: block[i];
	return sum;
}

static int validHeader(const unsigned char *block)
{
	uint64_t stored;

	return parseNumber(block, fChecksum, &stored) && stored == checksumOf(block);
}

static int isZeroBlock(const unsigned char *block)
{
	unsigned i;

	for (i = 0; i < BLOCK_SIZE; i++)
		if (block[i])
			return 0;
	return 1;
}

static int tarDetect(const unsigned char *data, size_t size)
{
	return size >= BLOCK_SIZE && !isZeroBlock(data) && validHeader(data);
}

/* a field's text, up to its first zero */
static size_t fieldLength(const unsigned char *block, Field f)
{
	const unsigned char *zero = memchr(block + f.offset, 0, f.length);

	return zero ? (size_t)(zero - (block + f.offset)) : f.length;
}

/* what pax and GNU headers say about the next entry */
typedef struct {
	char *path;
	uint64_t size, mtime;
	int hasSize, hasMtime;
} Override;

static void clearOverride(Override *o)
{
	free(o->path);
	memset(o, 0, sizeof(*o));
}

/* the records "length keyword=value\n" of a pax header into o */
static int parsePax(const unsigned char *data, uint64_t size, Override *o)
{
	uint64_t at = 0;

	while (at < size) {
		uint64_t length = 0, i = at;
		const unsigned char *record, *equals, *end;

		while (i < size && data[i] >= '0' && data[i] <= '9')
			length = length * DECIMAL_BASE + (uint64_t)(data[i++] - '0');
		if (i >= size || data[i] != ' ' || length == 0 || length > size - at || data[at + length - 1] != '\n')
			return 0;
		record = data + i + 1;
		end = data + at + length - 1;	/* the newline */
		equals = memchr(record, '=', (size_t)(end - record));
		if (equals == NULL)
			return 0;
		if ((size_t)(equals - record) == strlen(PAX_PATH) && memcmp(record, PAX_PATH, strlen(PAX_PATH)) == 0) {
			free(o->path);
			o->path = strndup((const char *)equals + 1, (size_t)(end - equals - 1));
		} else if ((size_t)(equals - record) == strlen(PAX_SIZE) && memcmp(record, PAX_SIZE, strlen(PAX_SIZE)) == 0) {
			o->size = strtoull((const char *)equals + 1, NULL, DECIMAL_BASE);
			o->hasSize = 1;
		} else if ((size_t)(equals - record) == strlen(PAX_MTIME) &&
			   memcmp(record, PAX_MTIME, strlen(PAX_MTIME)) == 0) {
			o->mtime = strtoull((const char *)equals + 1, NULL, DECIMAL_BASE);	/* fractions dropped */
			o->hasMtime = 1;
		}
		at += length;
	}
	return 1;
}

/* the name of a header: its prefix, a '/', its name (ustar), or its name alone */
static char *headerName(const unsigned char *block)
{
	size_t nameLength = fieldLength(block, fName), prefixLength = 0;
	char *name;

	if (memcmp(block + fMagic.offset, USTAR_MAGIC, fMagic.length) == 0)
		prefixLength = fieldLength(block, fPrefix);
	name = malloc(prefixLength + 1 + nameLength + 1);
	if (name == NULL)
		return NULL;
	if (prefixLength) {
		memcpy(name, block + fPrefix.offset, prefixLength);
		name[prefixLength++] = '/';
	}
	memcpy(name + prefixLength, block + fName.offset, nameLength);
	name[prefixLength + nameLength] = 0;
	return name;
}

static QLArchiveStatus tarList(QLArchive *a)
{
	Override override;
	uint64_t at = 0;
	QLArchiveStatus result = QLArchiveOK;

	memset(&override, 0, sizeof(override));
	while (result == QLArchiveOK && QL_ArchiveHasRange(a, at, BLOCK_SIZE) && !isZeroBlock(a->data + at)) {
		const unsigned char *block = a->data + at;
		uint64_t size, mtime, mode, dataAt = at + BLOCK_SIZE;
		int type = block[fType.offset];

		if (!validHeader(block) || !parseNumber(block, fSize, &size) || !parseNumber(block, fMtime, &mtime) ||
		    !parseNumber(block, fMode, &mode)) {
			result = QLArchiveErrorCorrupt;
			break;
		}
		if (override.hasSize && type != TYPE_PAX_HEADER && type != TYPE_GNU_LONG_NAME)
			size = override.size;
		if (!QL_ArchiveHasRange(a, dataAt, blocksFor(size) * BLOCK_SIZE) && !QL_ArchiveHasRange(a, dataAt, size)) {
			result = QLArchiveErrorCorrupt;
			break;
		}
		at = dataAt + blocksFor(size) * BLOCK_SIZE;

		if (type == TYPE_PAX_HEADER) {
			if (!parsePax(a->data + dataAt, size, &override))
				result = QLArchiveErrorCorrupt;
		} else if (type == TYPE_GNU_LONG_NAME) {
			free(override.path);
			override.path = strndup((const char *)a->data + dataAt, (size_t)size);
		} else if (type == TYPE_PAX_GLOBAL) {
			continue;	/* defaults for the whole archive: none of them change what is listed */
		} else if (type == TYPE_REGULAR || type == TYPE_REGULAR_OLD || type == TYPE_CONTIGUOUS ||
			   type == TYPE_DIRECTORY) {
			QLArchiveEntry entry;
			QL_ArchiveLocation location;
			char *name = override.path ? strdup(override.path) : headerName(block);

			if (name == NULL) {
				result = QLArchiveErrorNoMemory;
				break;
			}
			memset(&entry, 0, sizeof(entry));
			memset(&location, 0, sizeof(location));
			entry.name = name;
			entry.kind = type == TYPE_DIRECTORY ? QLArchiveEntryDirectory : QLArchiveEntryFile;
			entry.size = entry.storedSize = entry.kind == QLArchiveEntryFile ? size : 0;
			entry.modified = (time_t)(override.hasMtime ? override.mtime : mtime);
			entry.mode = (unsigned)mode & (S_IRWXU | S_IRWXG | S_IRWXO);
			location.headerOffset = dataAt - BLOCK_SIZE;
			location.dataOffset = dataAt;
			if (!QL_ArchiveHasRange(a, dataAt, entry.size))
				result = QLArchiveErrorCorrupt;
			else
				result = QL_ArchiveAppend(a, &entry, &location);
			free(name);
			clearOverride(&override);
		} else {
			clearOverride(&override);	/* a link, a device, a FIFO: nothing to read */
		}
	}
	clearOverride(&override);
	return result;
}

static QLArchiveStatus tarRead(QLArchive *a, int index, size_t prefix, unsigned char **out, size_t *size)
{
	const QLArchiveEntry *e = &a->entries[index];
	size_t length = prefix && prefix < e->size ? prefix : (size_t)e->size;
	unsigned char *bytes = QL_ArchiveCopy(a, a->locations[index].dataOffset, length);

	if (bytes == NULL)
		return QLArchiveErrorNoMemory;
	*out = bytes;
	*size = length;
	return QLArchiveOK;
}

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

/* the largest number a field of so many octal digits holds (its last byte is the terminator) */
static uint64_t octalLimit(Field f)
{
	return ((uint64_t)1 << (OCTAL_BITS * (f.length - 1))) - 1;
}

static void putOctal(unsigned char *block, Field f, uint64_t value)
{
	unsigned i = f.length - 1;

	block[f.offset + i] = 0;
	while (i-- > 0) {
		block[f.offset + i] = (unsigned char)('0' + (value & 7));
		value >>= OCTAL_BITS;
	}
}

static void putChecksum(unsigned char *block)
{
	/* six digits, a zero, a space: the layout every tar writes */
	unsigned long sum = checksumOf(block);
	unsigned i = fChecksum.length - 2;

	block[fChecksum.offset + i] = 0;
	block[fChecksum.offset + i + 1] = CHECKSUM_SPACE;
	while (i-- > 0) {
		block[fChecksum.offset + i] = (unsigned char)('0' + (sum & 7));
		sum >>= OCTAL_BITS;
	}
}

/* the name split into ustar's prefix and name at a '/': the length of the prefix, -1 when it cannot be */
static long splitName(const char *name)
{
	size_t length = strlen(name), i;

	if (length <= fName.length)
		return 0;
	for (i = length - 1; i > 0; i--)
		if (name[i] == '/' && i <= fPrefix.length && length - i - 1 <= fName.length && length - i - 1 > 0)
			return (long)i;
	return -1;
}

static QLArchiveStatus padToBlock(QLArchiveWriter *w)
{
	static const unsigned char zeros[BLOCK_SIZE];
	size_t used = (size_t)(w->offset % BLOCK_SIZE);

	return used ? QL_ArchiveWrite(w, zeros, BLOCK_SIZE - used) : QLArchiveOK;
}

static void initHeader(unsigned char *block, int type, uint64_t size, time_t modified, unsigned mode)
{
	memset(block, 0, BLOCK_SIZE);
	putOctal(block, fMode, mode);
	putOctal(block, fUid, 0);
	putOctal(block, fGid, 0);
	putOctal(block, fSize, size);
	putOctal(block, fMtime, modified > 0 ? (uint64_t)modified : 0);
	block[fType.offset] = (unsigned char)type;
	memcpy(block + fMagic.offset, USTAR_MAGIC, fMagic.length);
	memcpy(block + fVersion.offset, USTAR_VERSION, fVersion.length);
}

/* "length keyword=value\n", the length counting its own digits */
static char *paxRecord(const char *keyword, const char *value)
{
	size_t body = 1 + strlen(keyword) + 1 + strlen(value) + 1, digits = 1, total;

	for (;;) {
		char probe[24];

		total = body + digits;
		if (snprintf(probe, sizeof(probe), "%zu", total) == (int)digits)
			break;
		digits++;
	}
	return QL_Strdupf("%zu %s=%s\n", total, keyword, value);
}

static QLArchiveStatus writePaxHeader(QLArchiveWriter *w, const QL_ArchiveItem *item, int needPath, int needSize)
{
	unsigned char block[BLOCK_SIZE];
	char *records = QL_Strdup(""), *record, *joined;
	char sizeText[24];

	if (needPath) {
		record = paxRecord(PAX_PATH, item->name);
		joined = QL_Strconcat(records, record);
		QL_Free(records);
		QL_Free(record);
		records = joined;
	}
	if (needSize) {
		snprintf(sizeText, sizeof(sizeText), "%llu", (unsigned long long)item->size);
		record = paxRecord(PAX_SIZE, sizeText);
		joined = QL_Strconcat(records, record);
		QL_Free(records);
		QL_Free(record);
		records = joined;
	}
	initHeader(block, TYPE_PAX_HEADER, strlen(records), item->modified, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
	/* the header's own name: pax leaves it to the writer; this one says what it is for */
	snprintf((char *)block + fName.offset, fName.length, "PaxHeaders/%.80s", item->name);
	putChecksum(block);
	QL_ArchiveWrite(w, block, BLOCK_SIZE);
	QL_ArchiveWrite(w, records, strlen(records));
	QL_Free(records);
	return padToBlock(w);
}

static QLArchiveStatus tarAdd(QLArchiveWriter *w, const QL_ArchiveItem *item)
{
	unsigned char block[BLOCK_SIZE];
	long split = splitName(item->name);
	int needSize = item->size > octalLimit(fSize);
	const char *name = item->name;

	if (split < 0 || needSize)
		writePaxHeader(w, item, split < 0, needSize);
	initHeader(block, item->kind == QLArchiveEntryDirectory ? TYPE_DIRECTORY : TYPE_REGULAR,
		   needSize ? 0 : item->size, item->modified, item->mode);
	if (split > 0) {
		memcpy(block + fPrefix.offset, name, (size_t)split);
		name += split + 1;
	}
	/* a name pax carries is still put, cut, for readers without pax */
	memcpy(block + fName.offset, name, strlen(name) < fName.length ? strlen(name) : fName.length);
	putChecksum(block);
	QL_ArchiveWrite(w, block, BLOCK_SIZE);
	QL_ArchiveWrite(w, item->data, item->size);
	return padToBlock(w);
}

static QLArchiveStatus tarFinish(QLArchiveWriter *w)
{
	static const unsigned char zeros[BLOCK_SIZE];
	const uint64_t recordSize = (uint64_t)RECORD_BLOCKS * BLOCK_SIZE;

	QL_ArchiveWrite(w, zeros, BLOCK_SIZE);
	QL_ArchiveWrite(w, zeros, BLOCK_SIZE);
	while (w->offset % recordSize)
		QL_ArchiveWrite(w, zeros, BLOCK_SIZE);
	return w->error;
}

const QL_ArchiveBackend QL_TarBackend = {
	QLArchiveTar, "tar", tarDetect, tarList, tarRead, tarAdd, tarFinish, NULL, NULL, 0
};
