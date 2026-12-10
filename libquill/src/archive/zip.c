/*
 * zip.c -- ZIP archives (PKWARE APPNOTE 6.3), read and written
 *
 * Reading starts from the end of central directory record at the end of
 * the file (ZIP64's when the numbers overflow) and lists the central
 * directory; an entry's bytes are found through its local header. Data
 * put before the archive (a self-extracting program) is allowed for: the
 * offsets are then moved by its size, as Info-ZIP does.
 *
 * Writing puts each entry's local header and bytes, then the central
 * directory and its end; ZIP64 records only where a number does not fit
 * in 32 bits. Every entry gets the extended timestamp (UT), so the time
 * read back is the one written, in UTC.
 *
 * Names: UTF-8 when the entry says so (flag bit 11), otherwise IBM code
 * page 437, the encoding of the original ZIP (APPNOTE appendix D).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "archiveP.h"

#include "quillbaseP.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* signatures (APPNOTE 4.3) */
#define LOCAL_HEADER_SIGNATURE 0x04034b50u
#define CENTRAL_HEADER_SIGNATURE 0x02014b50u
#define END_SIGNATURE 0x06054b50u
#define END64_SIGNATURE 0x06064b50u
#define END64_LOCATOR_SIGNATURE 0x07064b50u
#define EMPTY_ARCHIVE_SIGNATURE END_SIGNATURE

/* the local file header (4.3.7) */
enum {
	LOC_SIGNATURE = 0, LOC_VERSION_NEEDED = 4, LOC_FLAGS = 6, LOC_METHOD = 8, LOC_TIME = 10, LOC_DATE = 12,
	LOC_CRC = 14, LOC_COMPRESSED_SIZE = 18, LOC_SIZE = 22, LOC_NAME_LENGTH = 26, LOC_EXTRA_LENGTH = 28,
	LOC_FIXED_SIZE = 30
};

/* the central directory file header (4.3.12) */
enum {
	CEN_SIGNATURE = 0, CEN_VERSION_MADE_BY = 4, CEN_VERSION_NEEDED = 6, CEN_FLAGS = 8, CEN_METHOD = 10,
	CEN_TIME = 12, CEN_DATE = 14, CEN_CRC = 16, CEN_COMPRESSED_SIZE = 20, CEN_SIZE = 24, CEN_NAME_LENGTH = 28,
	CEN_EXTRA_LENGTH = 30, CEN_COMMENT_LENGTH = 32, CEN_DISK = 34, CEN_INTERNAL_ATTRIBUTES = 36,
	CEN_EXTERNAL_ATTRIBUTES = 38, CEN_LOCAL_OFFSET = 42, CEN_FIXED_SIZE = 46
};

/* the end of central directory record (4.3.16) */
enum {
	END_SIGNATURE_AT = 0, END_DISK = 4, END_CENTRAL_DISK = 6, END_DISK_ENTRIES = 8, END_ENTRIES = 10,
	END_CENTRAL_SIZE = 12, END_CENTRAL_OFFSET = 16, END_COMMENT_LENGTH = 20, END_FIXED_SIZE = 22
};

/* the ZIP64 end of central directory locator (4.3.15) and record (4.3.14) */
enum {
	LOCATOR_SIGNATURE = 0, LOCATOR_DISK = 4, LOCATOR_END64_OFFSET = 8, LOCATOR_DISKS = 16, LOCATOR_SIZE = 20
};
enum {
	END64_SIGNATURE_AT = 0, END64_RECORD_SIZE = 4, END64_VERSION_MADE_BY = 12, END64_VERSION_NEEDED = 14,
	END64_DISK = 16, END64_CENTRAL_DISK = 20, END64_DISK_ENTRIES = 24, END64_ENTRIES = 32,
	END64_CENTRAL_SIZE = 40, END64_CENTRAL_OFFSET = 48, END64_FIXED_SIZE = 56
};
/* the record size field counts what follows it */
#define END64_SIZE_FIELD_END (END64_RECORD_SIZE + 8)

/* extra fields (4.5): a two byte id, a two byte size, the data */
#define EXTRA_HEADER_SIZE 4
#define EXTRA_ZIP64 0x0001u
#define EXTRA_TIMESTAMP 0x5455u	/* "UT", extended timestamp (4.6.10 of Info-ZIP's extrafld.txt) */
#define TIMESTAMP_HAS_MODIFIED 0x01u
#define TIMESTAMP_DATA_SIZE 5	/* the flags and the modification time */

#define MAX_COMMENT 0xffffu
#define ZIP32_LIMIT 0xffffffffu	/* a 32 bit field this full means: see the ZIP64 field */
#define ZIP16_LIMIT 0xffffu

#define FLAG_ENCRYPTED 0x0001u
#define FLAG_STRONG_ENCRYPTION 0x0040u
#define FLAG_UTF8 0x0800u

#define METHOD_STORED 0u
#define METHOD_DEFLATED 8u

/* versions: major * 10 + minor (4.4.3) */
#define VERSION_DEFAULT 10
#define VERSION_DEFLATE_OR_FOLDER 20
#define VERSION_ZIP64 45
#define VERSION_WRITTEN 63	/* the APPNOTE this follows */
#define HOST_MSDOS 0u
#define HOST_UNIX 3u
#define HOST_SHIFT 8
#define UNIX_MODE_SHIFT 16	/* the POSIX mode is the high half of the external attributes */
#define MSDOS_DIRECTORY_ATTRIBUTE 0x10u
/* the file type bits of a Unix mode as ZIP keeps them (the traditional S_IFDIR and S_IFREG) */
#define UNIX_TYPE_DIRECTORY 0040000u
#define UNIX_TYPE_REGULAR 0100000u

/* MS-DOS dates and times (4.4.6) */
#define DOS_EPOCH_YEAR 1980
#define TM_YEAR_BASE 1900
#define DOS_YEAR_SHIFT 9
#define DOS_MONTH_SHIFT 5
#define DOS_HOUR_SHIFT 11
#define DOS_MINUTE_SHIFT 5
#define DOS_SECONDS_UNIT 2
#define DOS_YEAR_MASK 0x7fu
#define DOS_MONTH_MASK 0x0fu
#define DOS_DAY_MASK 0x1fu
#define DOS_HOUR_MASK 0x1fu
#define DOS_MINUTE_MASK 0x3fu
#define DOS_SECOND_MASK 0x1fu
#define DOS_LAST_YEAR (DOS_EPOCH_YEAR + (int)DOS_YEAR_MASK)

#define ASCII_LIMIT 0x80u

/* code page 437, bytes 0x80 to 0xFF (APPNOTE appendix D) */
static const unsigned short cp437High[128] = {
	0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7, 0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee,
	0x00ec, 0x00c4, 0x00c5, 0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9, 0x00ff, 0x00d6,
	0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192, 0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa,
	0x00ba, 0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb, 0x2591, 0x2592, 0x2593, 0x2502,
	0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510, 0x2514,
	0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550,
	0x256c, 0x2567, 0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a, 0x2518, 0x250c,
	0x2588, 0x2584, 0x258c, 0x2590, 0x2580, 0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4,
	0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229, 0x2261, 0x00b1, 0x2265, 0x2264, 0x2320,
	0x2321, 0x00f7, 0x2248, 0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x00a0
};

/* a code point below U+10000 as UTF-8 into out; the bytes written */
static size_t putUTF8(char *out, unsigned cp)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp < 0x800) {
		out[0] = (char)(0xc0 | cp >> 6);
		out[1] = (char)(0x80 | (cp & 0x3f));
		return 2;
	}
	out[0] = (char)(0xe0 | cp >> 12);
	out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
	out[2] = (char)(0x80 | (cp & 0x3f));
	return 3;
}

/* the name of an entry as UTF-8, a new string */
static char *entryName(const unsigned char *bytes, size_t length, int utf8)
{
	/* the longest UTF-8 of a code page 437 character takes 3 bytes */
	char *name = malloc(utf8 ? length + 1 : 3 * length + 1), *out = name;
	size_t i;

	if (name == NULL)
		return NULL;
	for (i = 0; i < length; i++) {
		if (utf8 || bytes[i] < ASCII_LIMIT)
			*out++ = (char)bytes[i];
		else
			out += putUTF8(out, cp437High[bytes[i] - ASCII_LIMIT]);
	}
	*out = 0;
	return name;
}

static time_t fromDosTime(unsigned date, unsigned time)
{
	struct tm tm;

	memset(&tm, 0, sizeof(tm));
	tm.tm_year = (int)(date >> DOS_YEAR_SHIFT & DOS_YEAR_MASK) + DOS_EPOCH_YEAR - TM_YEAR_BASE;
	tm.tm_mon = (int)(date >> DOS_MONTH_SHIFT & DOS_MONTH_MASK) - 1;
	tm.tm_mday = (int)(date & DOS_DAY_MASK);
	tm.tm_hour = (int)(time >> DOS_HOUR_SHIFT & DOS_HOUR_MASK);
	tm.tm_min = (int)(time >> DOS_MINUTE_SHIFT & DOS_MINUTE_MASK);
	tm.tm_sec = (int)(time & DOS_SECOND_MASK) * DOS_SECONDS_UNIT;
	tm.tm_isdst = -1;	/* local time, as MS-DOS kept it */
	return mktime(&tm);
}

static void toDosTime(time_t t, unsigned *date, unsigned *time)
{
	struct tm tm;

	if (localtime_r(&t, &tm) == NULL || tm.tm_year + TM_YEAR_BASE < DOS_EPOCH_YEAR) {
		*date = 1u << DOS_MONTH_SHIFT | 1u;	/* 1980-01-01, the earliest it can say */
		*time = 0;
		return;
	}
	if (tm.tm_year + TM_YEAR_BASE > DOS_LAST_YEAR)
		tm.tm_year = DOS_LAST_YEAR - TM_YEAR_BASE;
	*date = (unsigned)(tm.tm_year + TM_YEAR_BASE - DOS_EPOCH_YEAR) << DOS_YEAR_SHIFT |
		(unsigned)(tm.tm_mon + 1) << DOS_MONTH_SHIFT | (unsigned)tm.tm_mday;
	*time = (unsigned)tm.tm_hour << DOS_HOUR_SHIFT | (unsigned)tm.tm_min << DOS_MINUTE_SHIFT |
		(unsigned)(tm.tm_sec / DOS_SECONDS_UNIT);
}

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

/* the end of central directory record: its offset, or -1 when there is none */
static long long findEnd(const unsigned char *data, size_t size)
{
	size_t lowest, at;

	if (size < END_FIXED_SIZE)
		return -1;
	lowest = size - END_FIXED_SIZE > MAX_COMMENT ? size - END_FIXED_SIZE - MAX_COMMENT : 0;
	for (at = size - END_FIXED_SIZE + 1; at-- > lowest;)
		if (QL_LE32(data + at) == END_SIGNATURE &&
		    at + END_FIXED_SIZE + QL_LE16(data + at + END_COMMENT_LENGTH) == size)
			return (long long)at;
	return -1;
}

static int zipDetect(const unsigned char *data, size_t size)
{
	if (size >= 4 && (QL_LE32(data) == LOCAL_HEADER_SIGNATURE || QL_LE32(data) == EMPTY_ARCHIVE_SIGNATURE))
		return 1;
	return findEnd(data, size) >= 0;	/* data before it: a self-extracting archive */
}

/* the directory's place and size */
typedef struct {
	uint64_t entries, size, offset;
	uint64_t endAt;	/* where the record that gave them starts: the directory ends there */
} CentralDirectory;

static QLArchiveStatus readEnd(const QLArchive *a, CentralDirectory *cd)
{
	long long end = findEnd(a->data, a->size);
	const unsigned char *e;

	if (end < 0)
		return QLArchiveErrorCorrupt;
	e = a->data + end;
	if (QL_LE16(e + END_DISK) != QL_LE16(e + END_CENTRAL_DISK))
		return QLArchiveErrorUnsupported;	/* split over several disks */
	cd->entries = QL_LE16(e + END_ENTRIES);
	cd->size = QL_LE32(e + END_CENTRAL_SIZE);
	cd->offset = QL_LE32(e + END_CENTRAL_OFFSET);
	cd->endAt = (uint64_t)end;
	if ((cd->entries == ZIP16_LIMIT || cd->size == ZIP32_LIMIT || cd->offset == ZIP32_LIMIT) &&
	    end >= LOCATOR_SIZE && QL_LE32(e - LOCATOR_SIZE) == END64_LOCATOR_SIGNATURE) {
		uint64_t at = QL_LE64(e - LOCATOR_SIZE + LOCATOR_END64_OFFSET);
		const unsigned char *r;

		if (!QL_ArchiveHasRange(a, at, END64_FIXED_SIZE) || QL_LE32(a->data + at) != END64_SIGNATURE)
			return QLArchiveErrorCorrupt;
		r = a->data + at;
		cd->entries = QL_LE64(r + END64_ENTRIES);
		cd->size = QL_LE64(r + END64_CENTRAL_SIZE);
		cd->offset = QL_LE64(r + END64_CENTRAL_OFFSET);
		cd->endAt = at;
	}
	return QLArchiveOK;
}

/* the sizes and offset the ZIP64 extra field gives, for the 32 bit fields that are full (4.5.3) */
static void readZip64(const unsigned char *field, unsigned length, uint64_t *size, uint64_t *compressed,
		      uint64_t *offset)
{
	uint64_t *wanted[3];
	unsigned n = 0, i;

	wanted[n] = size;
	n += *size == ZIP32_LIMIT;
	wanted[n] = compressed;
	n += *compressed == ZIP32_LIMIT;
	wanted[n] = offset;
	n += offset && *offset == ZIP32_LIMIT;
	for (i = 0; i < n && (i + 1) * sizeof(uint64_t) <= length; i++)
		*wanted[i] = QL_LE64(field + i * sizeof(uint64_t));
}

/* the extra fields of a header: ZIP64 sizes and the extended timestamp */
static void readExtra(const unsigned char *extra, unsigned length, uint64_t *size, uint64_t *compressed,
		      uint64_t *offset, time_t *modified)
{
	unsigned at = 0;

	while (at + EXTRA_HEADER_SIZE <= length) {
		unsigned id = QL_LE16(extra + at), fieldLength = QL_LE16(extra + at + 2);
		const unsigned char *field = extra + at + EXTRA_HEADER_SIZE;

		if (at + EXTRA_HEADER_SIZE + fieldLength > length)
			break;
		if (id == EXTRA_ZIP64)
			readZip64(field, fieldLength, size, compressed, offset);
		else if (id == EXTRA_TIMESTAMP && fieldLength >= TIMESTAMP_DATA_SIZE && (field[0] & TIMESTAMP_HAS_MODIFIED))
			*modified = (time_t)(int32_t)QL_LE32(field + 1);
		at += EXTRA_HEADER_SIZE + fieldLength;
	}
}

/* one central directory header at *at, added; *at moved past it */
static QLArchiveStatus listEntry(QLArchive *a, uint64_t *at, uint64_t shift)
{
	const unsigned char *h;
	unsigned flags, nameLength, extraLength, commentLength, host;
	uint32_t external;
	QLArchiveEntry entry;
	QL_ArchiveLocation location;
	uint64_t size, compressed, offset;
	char *name;
	QLArchiveStatus result;

	if (!QL_ArchiveHasRange(a, *at, CEN_FIXED_SIZE) || QL_LE32(a->data + *at) != CENTRAL_HEADER_SIGNATURE)
		return QLArchiveErrorCorrupt;
	h = a->data + *at;
	flags = QL_LE16(h + CEN_FLAGS);
	nameLength = QL_LE16(h + CEN_NAME_LENGTH);
	extraLength = QL_LE16(h + CEN_EXTRA_LENGTH);
	commentLength = QL_LE16(h + CEN_COMMENT_LENGTH);
	if (!QL_ArchiveHasRange(a, *at, (uint64_t)CEN_FIXED_SIZE + nameLength + extraLength + commentLength))
		return QLArchiveErrorCorrupt;

	size = QL_LE32(h + CEN_SIZE);
	compressed = QL_LE32(h + CEN_COMPRESSED_SIZE);
	offset = QL_LE32(h + CEN_LOCAL_OFFSET);
	memset(&entry, 0, sizeof(entry));
	entry.modified = fromDosTime(QL_LE16(h + CEN_DATE), QL_LE16(h + CEN_TIME));
	readExtra(h + CEN_FIXED_SIZE + nameLength, extraLength, &size, &compressed, &offset, &entry.modified);

	name = entryName(h + CEN_FIXED_SIZE, nameLength, (flags & FLAG_UTF8) != 0);
	if (name == NULL)
		return QLArchiveErrorNoMemory;
	host = QL_LE16(h + CEN_VERSION_MADE_BY) >> HOST_SHIFT;
	external = QL_LE32(h + CEN_EXTERNAL_ATTRIBUTES);
	entry.name = name;
	entry.size = size;
	entry.storedSize = compressed;
	entry.encrypted = (flags & (FLAG_ENCRYPTED | FLAG_STRONG_ENCRYPTION)) != 0;
	entry.mode = host == HOST_UNIX ? (external >> UNIX_MODE_SHIFT) & (S_IRWXU | S_IRWXG | S_IRWXO) : 0;
	entry.kind = (nameLength && name[strlen(name) - 1] == '/') ||
		(host == HOST_UNIX && S_ISDIR(external >> UNIX_MODE_SHIFT)) ||
		(host == HOST_MSDOS && (external & MSDOS_DIRECTORY_ATTRIBUTE)) ? QLArchiveEntryDirectory
		: QLArchiveEntryFile;

	memset(&location, 0, sizeof(location));
	location.headerOffset = offset + shift;
	location.method = QL_LE16(h + CEN_METHOD);
	location.crc = QL_LE32(h + CEN_CRC);
	location.hasCrc = 1;
	result = QL_ArchiveAppend(a, &entry, &location);
	free(name);
	*at += (uint64_t)CEN_FIXED_SIZE + nameLength + extraLength + commentLength;
	return result;
}

static QLArchiveStatus zipList(QLArchive *a)
{
	CentralDirectory cd;
	QLArchiveStatus result = readEnd(a, &cd);
	uint64_t shift = 0, at, i;

	if (result != QLArchiveOK)
		return result;
	/* bytes before the archive: the directory ends where its end record starts, not where it says */
	if (cd.offset + cd.size < cd.endAt)
		shift = cd.endAt - (cd.offset + cd.size);
	if (cd.offset + shift > cd.endAt || cd.size > cd.endAt - (cd.offset + shift))
		return QLArchiveErrorCorrupt;
	at = cd.offset + shift;
	for (i = 0; i < cd.entries; i++)
		if ((result = listEntry(a, &at, shift)) != QLArchiveOK)
			return result;
	return QLArchiveOK;
}

static QLArchiveStatus zipRead(QLArchive *a, int index, size_t prefix, unsigned char **out, size_t *size)
{
	const QLArchiveEntry *e = &a->entries[index];
	const QL_ArchiveLocation *l = &a->locations[index];
	const unsigned char *h;
	uint64_t dataAt;
	size_t produced = 0;
	unsigned char *bytes;

	if (!QL_ArchiveHasRange(a, l->headerOffset, LOC_FIXED_SIZE) ||
	    QL_LE32(a->data + l->headerOffset) != LOCAL_HEADER_SIGNATURE)
		return QLArchiveErrorCorrupt;
	h = a->data + l->headerOffset;
	dataAt = l->headerOffset + LOC_FIXED_SIZE + QL_LE16(h + LOC_NAME_LENGTH) + QL_LE16(h + LOC_EXTRA_LENGTH);
	if (!QL_ArchiveHasRange(a, dataAt, e->storedSize))
		return QLArchiveErrorCorrupt;

	switch (l->method) {
	case METHOD_STORED:
		if (e->storedSize != e->size)
			return QLArchiveErrorCorrupt;
		produced = prefix && prefix < e->size ? prefix : (size_t)e->size;
		bytes = QL_ArchiveCopy(a, dataAt, produced);
		break;
	case METHOD_DEFLATED:
		if (!QL_ArchiveCanInflate(a->platform))
			return QLArchiveErrorUnsupported;
		if (prefix)
			bytes = a->platform->inflatePrefix(a->platform->data, a->data + dataAt, (size_t)e->storedSize,
							   prefix, &produced);
		else
			bytes = a->platform->inflate(a->platform->data, a->data + dataAt, (size_t)e->storedSize,
						     (size_t)e->size, &produced, NULL);
		if (bytes == NULL)
			return QLArchiveErrorCorrupt;
		break;
	default:
		return QLArchiveErrorUnsupported;
	}
	if (bytes == NULL)
		return QLArchiveErrorNoMemory;
	if (!prefix && (produced != e->size || QL_ArchiveCrc32(a->platform, bytes, produced) != l->crc)) {
		free(bytes);
		return QLArchiveErrorCorrupt;
	}
	*out = bytes;
	*size = produced;
	return QLArchiveOK;
}

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

/* what the central directory says of an entry written */
typedef struct {
	char *name;
	unsigned method, flags, dosDate, dosTime;
	uint32_t crc, external;
	uint64_t size, compressed, offset;
	time_t modified;
} CentralRecord;

typedef struct {
	CentralRecord *records;
	size_t count, capacity;
} ZipState;

#define FIRST_RECORD_CAPACITY 64
#define ZIP64_EXTRA_MAX (EXTRA_HEADER_SIZE + 3 * sizeof(uint64_t))
#define TIMESTAMP_EXTRA_SIZE (EXTRA_HEADER_SIZE + TIMESTAMP_DATA_SIZE)
#define EXTRA_MAX (ZIP64_EXTRA_MAX + TIMESTAMP_EXTRA_SIZE)

static ZipState *stateOf(QLArchiveWriter *w)
{
	if (w->state == NULL)
		w->state = calloc(1, sizeof(ZipState));
	return w->state;
}

static int timeFits(time_t t)
{
	return t >= (time_t)INT32_MIN && t <= (time_t)INT32_MAX;
}

/* the extended timestamp extra field into out; its size */
static size_t putTimestamp(unsigned char *out, time_t modified)
{
	if (!timeFits(modified))
		return 0;
	QL_PutLE16(out, EXTRA_TIMESTAMP);
	QL_PutLE16(out + 2, TIMESTAMP_DATA_SIZE);
	out[EXTRA_HEADER_SIZE] = TIMESTAMP_HAS_MODIFIED;
	QL_PutLE32(out + EXTRA_HEADER_SIZE + 1, (uint32_t)(int32_t)modified);
	return TIMESTAMP_EXTRA_SIZE;
}

/* the ZIP64 extra field of the values given (count of them) into out; its size */
static size_t putZip64(unsigned char *out, const uint64_t *values, unsigned count)
{
	unsigned i;

	QL_PutLE16(out, EXTRA_ZIP64);
	QL_PutLE16(out + 2, (unsigned)(count * sizeof(uint64_t)));
	for (i = 0; i < count; i++)
		QL_PutLE64(out + EXTRA_HEADER_SIZE + i * sizeof(uint64_t), values[i]);
	return EXTRA_HEADER_SIZE + count * sizeof(uint64_t);
}

static uint32_t field32(uint64_t v)
{
	return v >= ZIP32_LIMIT ? ZIP32_LIMIT : (uint32_t)v;
}

static unsigned versionNeeded(const CentralRecord *r, int zip64)
{
	if (zip64)
		return VERSION_ZIP64;
	return r->method == METHOD_DEFLATED || r->name[strlen(r->name) - 1] == '/' ? VERSION_DEFLATE_OR_FOLDER
		: VERSION_DEFAULT;
}

static QLArchiveStatus writeLocalHeader(QLArchiveWriter *w, const CentralRecord *r)
{
	unsigned char header[LOC_FIXED_SIZE], extra[EXTRA_MAX];
	size_t nameLength = strlen(r->name), extraLength = 0;
	int zip64 = r->size >= ZIP32_LIMIT || r->compressed >= ZIP32_LIMIT;

	if (zip64) {
		/* in a local header the ZIP64 field holds both sizes (4.5.3) */
		uint64_t sizes[2];

		sizes[0] = r->size;
		sizes[1] = r->compressed;
		extraLength += putZip64(extra, sizes, 2);
	}
	extraLength += putTimestamp(extra + extraLength, r->modified);
	QL_PutLE32(header + LOC_SIGNATURE, LOCAL_HEADER_SIGNATURE);
	QL_PutLE16(header + LOC_VERSION_NEEDED, versionNeeded(r, zip64));
	QL_PutLE16(header + LOC_FLAGS, r->flags);
	QL_PutLE16(header + LOC_METHOD, r->method);
	QL_PutLE16(header + LOC_TIME, r->dosTime);
	QL_PutLE16(header + LOC_DATE, r->dosDate);
	QL_PutLE32(header + LOC_CRC, r->crc);
	QL_PutLE32(header + LOC_COMPRESSED_SIZE, field32(r->compressed));
	QL_PutLE32(header + LOC_SIZE, field32(r->size));
	QL_PutLE16(header + LOC_NAME_LENGTH, (unsigned)nameLength);
	QL_PutLE16(header + LOC_EXTRA_LENGTH, (unsigned)extraLength);
	QL_ArchiveWrite(w, header, sizeof(header));
	QL_ArchiveWrite(w, r->name, nameLength);
	return QL_ArchiveWrite(w, extra, extraLength);
}

static int nameIsASCII(const char *name)
{
	for (; *name; name++)
		if ((unsigned char)*name >= ASCII_LIMIT)
			return 0;
	return 1;
}

static QLArchiveStatus zipAdd(QLArchiveWriter *w, const QL_ArchiveItem *item)
{
	ZipState *state = stateOf(w);
	CentralRecord r;
	unsigned char *deflated = NULL;
	size_t deflatedSize = 0;
	const unsigned char *bytes = item->data;
	QLArchiveStatus result;

	if (state == NULL)
		return QLArchiveErrorNoMemory;
	if (strlen(item->name) > ZIP16_LIMIT)
		return QLArchiveErrorInvalid;
	if (state->count == state->capacity) {
		size_t capacity = state->capacity ? state->capacity * 2 : FIRST_RECORD_CAPACITY;
		CentralRecord *records = realloc(state->records, capacity * sizeof(CentralRecord));

		if (records == NULL)
			return QLArchiveErrorNoMemory;
		state->records = records;
		state->capacity = capacity;
	}
	memset(&r, 0, sizeof(r));
	r.method = METHOD_STORED;
	r.compressed = r.size = item->size;
	/* compressed when the platform deflates; else kept stored, as an entry compression would not make smaller */
	if (item->method == QLArchiveCompress && item->size > 0 && QL_ArchiveCanDeflate(w->platform)) {
		deflated = w->platform->deflate(w->platform->data, item->data, item->size, w->level, &deflatedSize);
		if (deflated == NULL)
			return QLArchiveErrorNoMemory;
		if (deflatedSize < item->size) {
			r.method = METHOD_DEFLATED;
			r.compressed = deflatedSize;
			bytes = deflated;
		}
	}
	r.name = QL_Strdup(item->name);
	r.flags = nameIsASCII(item->name) ? 0 : FLAG_UTF8;
	r.crc = QL_ArchiveCrc32(w->platform, item->data, item->size);
	r.modified = item->modified;
	toDosTime(item->modified, &r.dosDate, &r.dosTime);
	r.external = (uint32_t)((item->kind == QLArchiveEntryDirectory ? UNIX_TYPE_DIRECTORY : UNIX_TYPE_REGULAR) | item->mode)
		<< UNIX_MODE_SHIFT;
	if (item->kind == QLArchiveEntryDirectory)
		r.external |= MSDOS_DIRECTORY_ATTRIBUTE;
	r.offset = w->offset;

	writeLocalHeader(w, &r);
	result = QL_ArchiveWrite(w, bytes, (size_t)r.compressed);
	free(deflated);
	if (result != QLArchiveOK) {
		QL_Free(r.name);
		return result;
	}
	state->records[state->count++] = r;
	return QLArchiveOK;
}

static QLArchiveStatus writeCentralHeader(QLArchiveWriter *w, const CentralRecord *r)
{
	unsigned char header[CEN_FIXED_SIZE], extra[EXTRA_MAX];
	size_t nameLength = strlen(r->name), extraLength = 0;
	uint64_t wide[3];
	unsigned count = 0;

	/* the ZIP64 field holds, in this order, the values whose 32 bit field is full (4.5.3) */
	if (r->size >= ZIP32_LIMIT)
		wide[count++] = r->size;
	if (r->compressed >= ZIP32_LIMIT)
		wide[count++] = r->compressed;
	if (r->offset >= ZIP32_LIMIT)
		wide[count++] = r->offset;
	if (count)
		extraLength += putZip64(extra, wide, count);
	extraLength += putTimestamp(extra + extraLength, r->modified);

	memset(header, 0, sizeof(header));
	QL_PutLE32(header + CEN_SIGNATURE, CENTRAL_HEADER_SIGNATURE);
	QL_PutLE16(header + CEN_VERSION_MADE_BY, HOST_UNIX << HOST_SHIFT | VERSION_WRITTEN);
	QL_PutLE16(header + CEN_VERSION_NEEDED, versionNeeded(r, count > 0));
	QL_PutLE16(header + CEN_FLAGS, r->flags);
	QL_PutLE16(header + CEN_METHOD, r->method);
	QL_PutLE16(header + CEN_TIME, r->dosTime);
	QL_PutLE16(header + CEN_DATE, r->dosDate);
	QL_PutLE32(header + CEN_CRC, r->crc);
	QL_PutLE32(header + CEN_COMPRESSED_SIZE, field32(r->compressed));
	QL_PutLE32(header + CEN_SIZE, field32(r->size));
	QL_PutLE16(header + CEN_NAME_LENGTH, (unsigned)nameLength);
	QL_PutLE16(header + CEN_EXTRA_LENGTH, (unsigned)extraLength);
	QL_PutLE32(header + CEN_EXTERNAL_ATTRIBUTES, r->external);
	QL_PutLE32(header + CEN_LOCAL_OFFSET, field32(r->offset));
	QL_ArchiveWrite(w, header, sizeof(header));
	QL_ArchiveWrite(w, r->name, nameLength);
	return QL_ArchiveWrite(w, extra, extraLength);
}

static void writeEnd64(QLArchiveWriter *w, uint64_t entries, uint64_t size, uint64_t offset)
{
	unsigned char record[END64_FIXED_SIZE], locator[LOCATOR_SIZE];
	uint64_t recordAt = w->offset;

	memset(record, 0, sizeof(record));
	QL_PutLE32(record + END64_SIGNATURE_AT, END64_SIGNATURE);
	QL_PutLE64(record + END64_RECORD_SIZE, END64_FIXED_SIZE - END64_SIZE_FIELD_END);
	QL_PutLE16(record + END64_VERSION_MADE_BY, HOST_UNIX << HOST_SHIFT | VERSION_WRITTEN);
	QL_PutLE16(record + END64_VERSION_NEEDED, VERSION_ZIP64);
	QL_PutLE64(record + END64_DISK_ENTRIES, entries);
	QL_PutLE64(record + END64_ENTRIES, entries);
	QL_PutLE64(record + END64_CENTRAL_SIZE, size);
	QL_PutLE64(record + END64_CENTRAL_OFFSET, offset);
	QL_ArchiveWrite(w, record, sizeof(record));

	memset(locator, 0, sizeof(locator));
	QL_PutLE32(locator + LOCATOR_SIGNATURE, END64_LOCATOR_SIGNATURE);
	QL_PutLE64(locator + LOCATOR_END64_OFFSET, recordAt);
	QL_PutLE32(locator + LOCATOR_DISKS, 1);
	QL_ArchiveWrite(w, locator, sizeof(locator));
}

static QLArchiveStatus zipFinish(QLArchiveWriter *w)
{
	ZipState *state = stateOf(w);
	unsigned char end[END_FIXED_SIZE];
	uint64_t directoryAt = w->offset, directorySize;
	size_t i;

	if (state == NULL)
		return QLArchiveErrorNoMemory;
	for (i = 0; i < state->count; i++)
		writeCentralHeader(w, &state->records[i]);
	directorySize = w->offset - directoryAt;
	if (state->count >= ZIP16_LIMIT || directoryAt >= ZIP32_LIMIT || directorySize >= ZIP32_LIMIT)
		writeEnd64(w, state->count, directorySize, directoryAt);

	memset(end, 0, sizeof(end));
	QL_PutLE32(end + END_SIGNATURE_AT, END_SIGNATURE);
	QL_PutLE16(end + END_DISK_ENTRIES, state->count >= ZIP16_LIMIT ? ZIP16_LIMIT : (unsigned)state->count);
	QL_PutLE16(end + END_ENTRIES, state->count >= ZIP16_LIMIT ? ZIP16_LIMIT : (unsigned)state->count);
	QL_PutLE32(end + END_CENTRAL_SIZE, field32(directorySize));
	QL_PutLE32(end + END_CENTRAL_OFFSET, field32(directoryAt));
	return QL_ArchiveWrite(w, end, sizeof(end));
}

static void zipFreeState(QLArchiveWriter *w)
{
	ZipState *state = w->state;
	size_t i;

	if (state == NULL)
		return;
	for (i = 0; i < state->count; i++)
		QL_Free(state->records[i].name);
	free(state->records);
	free(state);
	w->state = NULL;
}

const QL_ArchiveBackend QL_ZipBackend = {
	QLArchiveZip, "ZIP", zipDetect, zipList, zipRead, zipAdd, zipFinish, zipFreeState, NULL, 1
};
