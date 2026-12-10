/*
 * 7z.c -- 7z archives, read and written (7zFormat.txt of the 7-Zip documentation)
 *
 * A 7z file is a signature header, packed streams, and a header at the
 * end that describes everything: the packed streams, the folders that
 * decode them (a folder is a chain of coders: LZMA, LZMA2, a filter...),
 * how each folder's output splits into files (a solid folder holds many),
 * and the files' names, times and attributes. The header may itself be
 * packed in a folder (an "encoded header").
 *
 * Read: the copy, LZMA, LZMA2 and deflate coders and the delta and x86
 * BCJ filters, in any chain of simple (one input, one output) coders;
 * solid folders, encoded headers, empty files and folders, UTF-16 names,
 * modification times, POSIX modes kept in the attributes. Encrypted
 * folders (AES) are listed as encrypted. A folder decoded for one file is
 * kept, so that reading every file of a solid folder decodes it once.
 *
 * Written: one folder per file, LZMA when it makes the file smaller,
 * copy otherwise, each with its CRC; the names, times and modes.
 *
 * Every number of the header is checked against the header's own size
 * before it sizes an allocation, and every stream against the file.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "archiveP.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* The format                                                         */
/* ------------------------------------------------------------------ */

static const unsigned char signature[] = { '7', 'z', 0xbc, 0xaf, 0x27, 0x1c };
#define SIGNATURE_SIZE sizeof(signature)
#define VERSION_MAJOR 0
#define VERSION_MINOR 4		/* the version 7-Zip writes */
#define START_HEADER_SIZE 32	/* signature, version, CRC, next header offset, size and CRC */
#define START_HEADER_CRC_AT 8
#define START_HEADER_CRC_FROM 12	/* the CRC covers the 20 bytes after it */
#define NEXT_HEADER_OFFSET_AT 12
#define NEXT_HEADER_SIZE_AT 20
#define NEXT_HEADER_CRC_AT 28

/* property ids of the header */
enum {
	kEnd = 0x00,
	kHeader = 0x01,
	kArchiveProperties = 0x02,
	kAdditionalStreamsInfo = 0x03,
	kMainStreamsInfo = 0x04,
	kFilesInfo = 0x05,
	kPackInfo = 0x06,
	kUnPackInfo = 0x07,
	kSubStreamsInfo = 0x08,
	kSize = 0x09,
	kCRC = 0x0a,
	kFolder = 0x0b,
	kCodersUnPackSize = 0x0c,
	kNumUnPackStream = 0x0d,
	kEmptyStream = 0x0e,
	kEmptyFile = 0x0f,
	kName = 0x11,
	kMTime = 0x14,
	kWinAttributes = 0x15,
	kEncodedHeader = 0x17,
	kDummy = 0x19
};

/* a coder's flags byte */
#define CODER_ID_SIZE_MASK 0x0f
#define CODER_IS_COMPLEX 0x10
#define CODER_HAS_PROPERTIES 0x20
#define CODER_ALTERNATIVES 0x80	/* reserved: never set in a valid archive */
#define CODER_ID_MAX 8

/* coder ids (7-Zip's Methods.txt) */
static const unsigned char idCopy[] = { 0x00 };
static const unsigned char idDelta[] = { 0x03 };
static const unsigned char idBcjX86[] = { 0x03, 0x03, 0x01, 0x03 };
static const unsigned char idLzma[] = { 0x03, 0x01, 0x01 };
static const unsigned char idLzma2[] = { 0x21 };
static const unsigned char idDeflate[] = { 0x04, 0x01, 0x08 };
static const unsigned char idAes[] = { 0x06, 0xf1, 0x07, 0x01 };

#define NUMBER_MAX_BYTES 8
#define BYTE_BITS 8
#define TOP_BIT 0x80u

/* Windows attributes: the directory bit, and the high 16 bits holding a POSIX st_mode */
#define ATTRIBUTE_DIRECTORY 0x10u
#define ATTRIBUTE_UNIX_EXTENSION 0x8000u
#define ATTRIBUTE_UNIX_SHIFT 16
#define UNIX_PERMISSION_BITS 07777u
#define UNIX_TYPE_DIRECTORY 0040000u
#define UNIX_TYPE_REGULAR 0100000u
#define DEFAULT_FILE_MODE 0644u
#define DEFAULT_DIRECTORY_MODE 0755u

/* FILETIME: 100 ns ticks since 1601-01-01 */
#define FILETIME_TICKS_PER_SECOND 10000000ull
#define FILETIME_UNIX_EPOCH_SECONDS 11644473600ull

/* UTF-16 */
#define UTF16_UNIT_SIZE 2
#define SURROGATE_HIGH_FIRST 0xd800u
#define SURROGATE_LOW_FIRST 0xdc00u
#define SURROGATE_LAST 0xdfffu
#define SURROGATE_BITS 10
#define SUPPLEMENTARY_FIRST 0x10000u
#define REPLACEMENT_CHARACTER 0xfffdu
#define UTF8_MAX_BYTES 4

/* a header packed in a folder may hold another: the nesting allowed */
#define ENCODED_HEADER_DEPTH 4

/* ------------------------------------------------------------------ */
/* Reading the header                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
	const unsigned char *data;
	size_t size, at;
	int failed;
} Reader;

static size_t remaining(const Reader *r)
{
	return r->size - r->at;
}

static unsigned readByte(Reader *r)
{
	if (r->at >= r->size) {
		r->failed = 1;
		return 0;
	}
	return r->data[r->at++];
}

/* a number of 1 to 9 bytes: the leading one bits of the first byte count the bytes that follow */
static uint64_t readNumber(Reader *r)
{
	unsigned first = readByte(r), mask = TOP_BIT;
	uint64_t value = 0;

	for (int i = 0; i < NUMBER_MAX_BYTES; i++) {
		if ((first & mask) == 0)
			return value | ((uint64_t)(first & (mask - 1)) << (BYTE_BITS * i));
		value |= (uint64_t)readByte(r) << (BYTE_BITS * i);
		mask >>= 1;
	}
	return value;
}

static uint32_t readUInt32(Reader *r)
{
	if (remaining(r) < 4) {
		r->failed = 1;
		return 0;
	}
	r->at += 4;
	return QL_LE32(r->data + r->at - 4);
}

static uint64_t readUInt64(Reader *r)
{
	if (remaining(r) < 8) {
		r->failed = 1;
		return 0;
	}
	r->at += 8;
	return QL_LE64(r->data + r->at - 8);
}

static void skipBytes(Reader *r, uint64_t count)
{
	if (count > remaining(r)) {
		r->failed = 1;
		r->at = r->size;
		return;
	}
	r->at += (size_t)count;
}

/* a count that sizes an array of items each at least minBytes long in the header: no larger than it can be */
static uint64_t readCount(Reader *r, size_t minBytes)
{
	uint64_t count = readNumber(r);

	if (minBytes && count > remaining(r) / minBytes)
		r->failed = 1;
	return r->failed ? 0 : count;
}

static void *allocArray(uint64_t count, size_t size)
{
	if (count > SIZE_MAX / (size ? size : 1))
		return NULL;
	return calloc(count ? (size_t)count : 1, size);
}

/* a bit vector, most significant bit first: one flag per item */
static unsigned char *readBits(Reader *r, uint64_t count)
{
	unsigned char *bits = allocArray(count, 1);
	unsigned byte = 0, mask = 0;

	if (bits == NULL) {
		r->failed = 1;
		return NULL;
	}
	for (uint64_t i = 0; i < count; i++) {
		if (mask == 0) {
			byte = readByte(r);
			mask = TOP_BIT;
		}
		bits[i] = (byte & mask) != 0;
		mask >>= 1;
	}
	return bits;
}

/* "all are defined" or a bit vector */
static unsigned char *readDefined(Reader *r, uint64_t count)
{
	unsigned char *bits;

	if (readByte(r) == 0)
		return readBits(r, count);
	if ((bits = allocArray(count, 1)) == NULL) {
		r->failed = 1;
		return NULL;
	}
	memset(bits, 1, (size_t)count);
	return bits;
}

typedef struct {
	const unsigned char *id;
	unsigned idSize;
	unsigned inStreams, outStreams;
	const unsigned char *properties;
	size_t propertiesSize;
} Coder;

typedef struct {
	uint64_t in, out;
} BindPair;

typedef struct {
	Coder *coders;
	uint64_t coderCount;
	uint64_t inTotal, outTotal;
	BindPair *binds;
	uint64_t bindCount;
	uint64_t *packedIn;	/* the folder's in streams fed by packed streams, in the order of those */
	uint64_t packedCount;
	uint64_t firstPack;	/* its first packed stream among all */
	uint64_t *unpackSizes;	/* one per out stream */
	uint32_t crc;
	int hasCrc;
	uint64_t substreams;	/* the files it holds */
} Folder;

typedef struct {
	uint64_t packPosition;	/* from the end of the start header */
	uint64_t packCount;
	uint64_t *packSizes;
	uint64_t *packOffsets;	/* each stream's offset in the file */
	Folder *folders;
	uint64_t folderCount;
	uint64_t substreamCount;
	uint64_t *substreamSizes;
	uint32_t *substreamCrcs;
	unsigned char *substreamHasCrc;
} Streams;

static void freeStreams(Streams *s)
{
	for (uint64_t i = 0; s->folders && i < s->folderCount; i++) {
		free(s->folders[i].coders);
		free(s->folders[i].binds);
		free(s->folders[i].packedIn);
		free(s->folders[i].unpackSizes);
	}
	free(s->folders);
	free(s->packSizes);
	free(s->packOffsets);
	free(s->substreamSizes);
	free(s->substreamCrcs);
	free(s->substreamHasCrc);
	memset(s, 0, sizeof(*s));
}

static int readPackInfo(Reader *r, Streams *s, uint64_t fileSize)
{
	uint64_t offset;
	unsigned id;

	s->packPosition = readNumber(r);
	s->packCount = readCount(r, 1);
	s->packSizes = allocArray(s->packCount, sizeof(uint64_t));
	s->packOffsets = allocArray(s->packCount, sizeof(uint64_t));
	if (r->failed || !s->packSizes || !s->packOffsets)
		return 0;
	while ((id = readByte(r)) != kEnd && !r->failed) {
		if (id == kSize) {
			for (uint64_t i = 0; i < s->packCount; i++)
				s->packSizes[i] = readNumber(r);
		} else if (id == kCRC) {
			free(readDefined(r, s->packCount));
			/* the packed streams' CRCs: the unpacked ones are what is checked */
			for (uint64_t i = 0; i < s->packCount && !r->failed; i++)
				readUInt32(r);
		} else {
			skipBytes(r, readNumber(r));
		}
	}
	/* every packed stream lies in the file */
	if (s->packPosition > fileSize - START_HEADER_SIZE)
		return 0;
	offset = START_HEADER_SIZE + s->packPosition;
	for (uint64_t i = 0; i < s->packCount; i++) {
		if (s->packSizes[i] > fileSize - offset)
			return 0;
		s->packOffsets[i] = offset;
		offset += s->packSizes[i];
	}
	return !r->failed;
}

static int readFolder(Reader *r, Folder *f)
{
	f->coderCount = readCount(r, 2);
	if (r->failed || f->coderCount == 0 || (f->coders = allocArray(f->coderCount, sizeof(Coder))) == NULL)
		return 0;
	for (uint64_t i = 0; i < f->coderCount; i++) {
		Coder *c = &f->coders[i];
		unsigned flags = readByte(r);

		c->idSize = flags & CODER_ID_SIZE_MASK;
		if ((flags & CODER_ALTERNATIVES) || c->idSize > CODER_ID_MAX || c->idSize > remaining(r))
			return 0;
		c->id = r->data + r->at;
		r->at += c->idSize;
		c->inStreams = c->outStreams = 1;
		if (flags & CODER_IS_COMPLEX) {
			uint64_t in = readCount(r, 0), out = readCount(r, 0);

			/* each stream needs a bind pair or a packed stream described in the header */
			if (in > remaining(r) + 1 || out > remaining(r) + 1)
				return 0;
			c->inStreams = (unsigned)in;
			c->outStreams = (unsigned)out;
		}
		if (flags & CODER_HAS_PROPERTIES) {
			uint64_t size = readNumber(r);

			if (size > remaining(r))
				return 0;
			c->properties = r->data + r->at;
			c->propertiesSize = (size_t)size;
			r->at += (size_t)size;
		}
		f->inTotal += c->inStreams;
		f->outTotal += c->outStreams;
	}
	if (r->failed || f->outTotal == 0 || f->inTotal < f->outTotal - 1)
		return 0;
	f->bindCount = f->outTotal - 1;
	f->packedCount = f->inTotal - f->bindCount;
	f->binds = allocArray(f->bindCount, sizeof(BindPair));
	f->packedIn = allocArray(f->packedCount, sizeof(uint64_t));
	f->unpackSizes = allocArray(f->outTotal, sizeof(uint64_t));
	if (!f->binds || !f->packedIn || !f->unpackSizes)
		return 0;
	for (uint64_t i = 0; i < f->bindCount; i++) {
		f->binds[i].in = readNumber(r);
		f->binds[i].out = readNumber(r);
		if (f->binds[i].in >= f->inTotal || f->binds[i].out >= f->outTotal)
			return 0;
	}
	if (f->packedCount == 1) {
		/* the one in stream no bind pair feeds */
		for (uint64_t in = 0; in < f->inTotal; in++) {
			uint64_t j;

			for (j = 0; j < f->bindCount && f->binds[j].in != in; j++)
				;
			if (j == f->bindCount) {
				f->packedIn[0] = in;
				break;
			}
		}
	} else {
		for (uint64_t i = 0; i < f->packedCount; i++)
			if ((f->packedIn[i] = readNumber(r)) >= f->inTotal)
				return 0;
	}
	return !r->failed;
}

static int readUnpackInfo(Reader *r, Streams *s)
{
	uint64_t pack = 0;
	unsigned id;

	if (readByte(r) != kFolder)
		return 0;
	s->folderCount = readCount(r, 2);
	if (r->failed || readByte(r) != 0)	/* "external": folders kept elsewhere, never written */
		return 0;
	if ((s->folders = allocArray(s->folderCount, sizeof(Folder))) == NULL)
		return 0;
	for (uint64_t i = 0; i < s->folderCount; i++) {
		if (!readFolder(r, &s->folders[i]))
			return 0;
		s->folders[i].firstPack = pack;
		s->folders[i].substreams = 1;
		pack += s->folders[i].packedCount;
		if (pack > s->packCount)
			return 0;
	}
	if (readByte(r) != kCodersUnPackSize)
		return 0;
	for (uint64_t i = 0; i < s->folderCount; i++)
		for (uint64_t j = 0; j < s->folders[i].outTotal; j++)
			s->folders[i].unpackSizes[j] = readNumber(r);
	while ((id = readByte(r)) != kEnd && !r->failed) {
		if (id == kCRC) {
			unsigned char *defined = readDefined(r, s->folderCount);

			for (uint64_t i = 0; defined && i < s->folderCount; i++)
				if ((s->folders[i].hasCrc = defined[i]))
					s->folders[i].crc = readUInt32(r);
			free(defined);
		} else {
			skipBytes(r, readNumber(r));
		}
	}
	return !r->failed;
}

/* the out stream of a folder that no bind pair takes: the folder's output */
static uint64_t mainOut(const Folder *f)
{
	for (uint64_t out = 0; out < f->outTotal; out++) {
		uint64_t j;

		for (j = 0; j < f->bindCount && f->binds[j].out != out; j++)
			;
		if (j == f->bindCount)
			return out;
	}
	return 0;
}

static uint64_t folderSize(const Folder *f)
{
	return f->unpackSizes[mainOut(f)];
}

static int readSubStreamsInfo(Reader *r, Streams *s)
{
	unsigned id = readByte(r);
	uint64_t total = 0, next = 0, unknown = 0;

	if (id == kNumUnPackStream) {
		for (uint64_t i = 0; i < s->folderCount; i++)
			s->folders[i].substreams = readCount(r, 0);
		id = readByte(r);
	}
	for (uint64_t i = 0; i < s->folderCount; i++) {
		if (s->folders[i].substreams > UINT64_MAX - total)
			return 0;
		total += s->folders[i].substreams;
	}
	/* every substream but a folder's last takes a size in the header */
	if (r->failed || total > remaining(r) + s->folderCount)
		return 0;
	s->substreamCount = total;
	s->substreamSizes = allocArray(total, sizeof(uint64_t));
	s->substreamCrcs = allocArray(total, sizeof(uint32_t));
	s->substreamHasCrc = allocArray(total, 1);
	if (!s->substreamSizes || !s->substreamCrcs || !s->substreamHasCrc)
		return 0;
	for (uint64_t i = 0; i < s->folderCount; i++) {
		const Folder *f = &s->folders[i];
		uint64_t left = folderSize(f);

		if (f->substreams == 0)
			continue;
		for (uint64_t j = 0; j + 1 < f->substreams; j++) {
			uint64_t size = id == kSize ? readNumber(r) : 0;

			if (size > left)
				return 0;
			s->substreamSizes[next++] = size;
			left -= size;
		}
		s->substreamSizes[next++] = left;
	}
	if (id == kSize)
		id = readByte(r);

	/* a folder of one file with a CRC gives it; the others come here */
	next = 0;
	for (uint64_t i = 0; i < s->folderCount; i++) {
		const Folder *f = &s->folders[i];

		if (f->substreams == 1 && f->hasCrc) {
			s->substreamHasCrc[next] = 1;
			s->substreamCrcs[next] = f->crc;
		} else {
			unknown += f->substreams;
		}
		next += f->substreams;
	}
	while (id != kEnd && !r->failed) {
		if (id == kCRC) {
			unsigned char *defined = readDefined(r, unknown);
			uint64_t k = 0;

			next = 0;
			for (uint64_t i = 0; defined && i < s->folderCount; i++) {
				const Folder *f = &s->folders[i];

				if (f->substreams == 1 && f->hasCrc) {
					next++;
					continue;
				}
				for (uint64_t j = 0; j < f->substreams; j++, next++, k++)
					if ((s->substreamHasCrc[next] = defined[k]))
						s->substreamCrcs[next] = readUInt32(r);
			}
			free(defined);
		} else {
			skipBytes(r, readNumber(r));
		}
		id = readByte(r);
	}
	return !r->failed;
}

/* each folder holds one file: what the header says when it has no SubStreamsInfo */
static int defaultSubStreams(Streams *s)
{
	s->substreamCount = s->folderCount;
	s->substreamSizes = allocArray(s->folderCount, sizeof(uint64_t));
	s->substreamCrcs = allocArray(s->folderCount, sizeof(uint32_t));
	s->substreamHasCrc = allocArray(s->folderCount, 1);
	if (!s->substreamSizes || !s->substreamCrcs || !s->substreamHasCrc)
		return 0;
	for (uint64_t i = 0; i < s->folderCount; i++) {
		s->substreamSizes[i] = folderSize(&s->folders[i]);
		s->substreamHasCrc[i] = (unsigned char)s->folders[i].hasCrc;
		s->substreamCrcs[i] = s->folders[i].crc;
	}
	return 1;
}

static int readStreamsInfo(Reader *r, Streams *s, uint64_t fileSize)
{
	unsigned id = readByte(r);
	int haveSubStreams = 0;

	if (id == kPackInfo) {
		if (!readPackInfo(r, s, fileSize))
			return 0;
		id = readByte(r);
	}
	if (id == kUnPackInfo) {
		if (!readUnpackInfo(r, s))
			return 0;
		id = readByte(r);
	}
	if (id == kSubStreamsInfo) {
		if (!readSubStreamsInfo(r, s))
			return 0;
		haveSubStreams = 1;
		id = readByte(r);
	}
	if (!haveSubStreams && !defaultSubStreams(s))
		return 0;
	return id == kEnd && !r->failed;
}

/* ------------------------------------------------------------------ */
/* Decoding a folder                                                  */
/* ------------------------------------------------------------------ */

static int sameId(const Coder *c, const unsigned char *id, size_t size)
{
	return c->idSize == size && memcmp(c->id, id, size) == 0;
}

#define IS_CODER(c, id) sameId((c), (id), sizeof(id))

/* the delta filter: each byte is the difference from the byte `distance` before it */
#define DELTA_PROPERTIES_SIZE 1

static void undoDelta(unsigned char *data, size_t size, unsigned distance)
{
	for (size_t i = distance; i < size; i++)
		data[i] = (unsigned char)(data[i] + data[i - distance]);
}

/*
 * The x86 BCJ filter: the 32 bit operand of each CALL (E8) and JMP (E9)
 * was turned from relative to absolute, so that repeated calls compress
 * better. Undone here over the whole stream, starting at address 0, by
 * the rules of the LZMA SDK's converter: an operand is converted only when
 * its top byte is 0x00 or 0xff, and the bytes just before it decide
 * whether the opcode byte could be part of a previous instruction.
 */
#define X86_OPCODE_MASK 0xfe
#define X86_CALL 0xe8		/* E8 CALL and E9 JMP */
#define X86_INSTRUCTION_SIZE 5	/* the opcode and its operand */
#define X86_OPERAND_TOP 4	/* the operand's most significant byte */

static int x86TopByte(unsigned byte)
{
	return byte == 0x00 || byte == 0xff;
}

static void undoBcjX86(unsigned char *data, size_t size)
{
	size_t pos = 0;
	unsigned mask = 0;	/* which of the three bytes before held an opcode */
	size_t limit;

	if (size < X86_INSTRUCTION_SIZE)
		return;
	limit = size - (X86_INSTRUCTION_SIZE - 1);
	for (;;) {
		size_t at = pos, gap;
		unsigned char *p;

		while (at < limit && (data[at] & X86_OPCODE_MASK) != X86_CALL)
			at++;
		gap = at - pos;
		pos = at;
		if (at >= limit)
			return;
		p = data + at;
		if (gap > 2) {
			mask = 0;
		} else {
			mask >>= gap;
			if (mask != 0 && (mask > 4 || mask == 3 || x86TopByte(p[(mask >> 1) + 1]))) {
				mask = (mask >> 1) | 4;
				pos++;
				continue;
			}
		}
		if (x86TopByte(p[X86_OPERAND_TOP])) {
			uint32_t v = QL_LE32(p + 1);
			uint32_t address = (uint32_t)(pos + X86_INSTRUCTION_SIZE);

			pos += X86_INSTRUCTION_SIZE;
			v -= address;
			if (mask != 0) {
				unsigned shift = (mask & 6) << 2;

				if (x86TopByte((v >> shift) & 0xff)) {
					v ^= ((uint32_t)0x100 << shift) - 1;
					v -= address;
				}
				mask = 0;
			}
			/* the top byte is 0x00 or 0xff, following bit 24 */
			v = (v & 0x00ffffffu) | ((v & 0x01000000u) ? 0xff000000u : 0);
			QL_PutLE32(p + 1, v);
		} else {
			mask = (mask >> 1) | 4;
			pos++;
		}
	}
}

typedef struct {
	const QLArchive *archive;
	const Streams *streams;
	const Folder *folder;
	int depth;
} FolderDecoder;

static QLArchiveStatus decodeOut(FolderDecoder *d, uint64_t out, unsigned char **result);

/* the bytes that feed in stream `in` of the folder: a packed stream or another coder's output */
static QLArchiveStatus decodeIn(FolderDecoder *d, uint64_t in, unsigned char **data, size_t *size)
{
	const Folder *f = d->folder;

	for (uint64_t i = 0; i < f->bindCount; i++) {
		if (f->binds[i].in == in) {
			uint64_t produced = f->unpackSizes[f->binds[i].out];

			if (produced > SIZE_MAX - 1)
				return QLArchiveErrorTooLarge;
			*size = (size_t)produced;
			return decodeOut(d, f->binds[i].out, data);
		}
	}
	for (uint64_t i = 0; i < f->packedCount; i++) {
		if (f->packedIn[i] == in) {
			uint64_t pack = f->firstPack + i;
			uint64_t length = d->streams->packSizes[pack];

			if (!QL_ArchiveHasRange(d->archive, d->streams->packOffsets[pack], length))
				return QLArchiveErrorCorrupt;
			*size = (size_t)length;
			*data = QL_ArchiveCopy(d->archive, d->streams->packOffsets[pack], (size_t)length);
			return *data ? QLArchiveOK : QLArchiveErrorNoMemory;
		}
	}
	return QLArchiveErrorCorrupt;
}

/* the coder that produces out stream `out`, and its first in stream */
static const Coder *coderOfOut(const Folder *f, uint64_t out, uint64_t *firstIn)
{
	uint64_t in = 0, o = 0;

	for (uint64_t i = 0; i < f->coderCount; i++) {
		const Coder *c = &f->coders[i];

		if (out < o + c->outStreams) {
			*firstIn = in;
			return c;
		}
		in += c->inStreams;
		o += c->outStreams;
	}
	return NULL;
}

static QLArchiveStatus runCoder(const SXPlatform *platform, const Coder *c, unsigned char *in, size_t inSize, size_t outSize,
				unsigned char **out)
{
	*out = NULL;
	if (IS_CODER(c, idCopy) || IS_CODER(c, idDelta) || IS_CODER(c, idBcjX86)) {
		/* the filters keep the size; copy may only drop padding at the end */
		int sizeFits = IS_CODER(c, idCopy) ? inSize >= outSize : inSize == outSize;

		if (!sizeFits || (IS_CODER(c, idDelta) && c->propertiesSize != DELTA_PROPERTIES_SIZE)) {
			free(in);
			return QLArchiveErrorCorrupt;
		}
		if (IS_CODER(c, idDelta)) {
			undoDelta(in, inSize, c->properties[0] + 1u);
		} else if (IS_CODER(c, idBcjX86)) {
			undoBcjX86(in, inSize);
		}
		*out = in;
		return QLArchiveOK;
	}
	if (IS_CODER(c, idLzma)) {
		if (c->propertiesSize == QLLzmaPropertiesSize)
			*out = QLLzmaDecode(c->properties, in, inSize, outSize);
	} else if (IS_CODER(c, idLzma2)) {
		if (c->propertiesSize == 1)
			*out = QLLzma2Decode(c->properties[0], in, inSize, outSize);
	} else if (IS_CODER(c, idDeflate) && QL_ArchiveCanInflate(platform)) {
		size_t produced = 0;

		*out = platform->inflate(platform->data, in, inSize, outSize, &produced, NULL);
		if (*out && produced != outSize) {
			free(*out);
			*out = NULL;
		}
	} else {
		free(in);
		return QLArchiveErrorUnsupported;
	}
	free(in);
	return *out ? QLArchiveOK : QLArchiveErrorCorrupt;
}

static QLArchiveStatus decodeOut(FolderDecoder *d, uint64_t out, unsigned char **result)
{
	uint64_t firstIn = 0;
	const Coder *c = coderOfOut(d->folder, out, &firstIn);
	unsigned char *in = NULL;
	size_t inSize = 0;
	uint64_t outSize = d->folder->unpackSizes[out];
	QLArchiveStatus status;

	*result = NULL;
	if (c == NULL || d->depth++ > (int)d->folder->coderCount)
		return QLArchiveErrorCorrupt;	/* a bind pair loop */
	if (c->inStreams != 1 || c->outStreams != 1)
		return QLArchiveErrorUnsupported;	/* BCJ2 and other coders of several streams */
	if (outSize > SIZE_MAX - 1)
		return QLArchiveErrorTooLarge;
	if ((status = decodeIn(d, firstIn, &in, &inSize)) != QLArchiveOK)
		return status;
	return runCoder(d->archive->platform, c, in, inSize, (size_t)outSize, result);
}

static QLArchiveStatus decodeFolder(const QLArchive *a, const Streams *s, const Folder *f, unsigned char **out,
				    size_t *size)
{
	FolderDecoder d = { a, s, f, 0 };
	uint64_t total = folderSize(f);
	QLArchiveStatus status;

	if (total > SIZE_MAX - 1)
		return QLArchiveErrorTooLarge;
	status = decodeOut(&d, mainOut(f), out);
	if (status != QLArchiveOK)
		return status;
	*size = (size_t)total;
	if (f->hasCrc && QL_ArchiveCrc32(a->platform, *out, *size) != f->crc) {
		free(*out);
		*out = NULL;
		return QLArchiveErrorCorrupt;
	}
	return QLArchiveOK;
}

static int folderEncrypted(const Folder *f)
{
	for (uint64_t i = 0; i < f->coderCount; i++)
		if (IS_CODER(&f->coders[i], idAes))
			return 1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Listing                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
	Streams streams;
	unsigned char *header;	/* a header that was packed, unpacked: the coders point into it */
	/* the folder decoded last, kept for the next file of the same solid folder */
	uint64_t cachedFolder;
	unsigned char *cached;
	size_t cachedSize;
} ArchiveState;

static void freeArchiveState(QLArchive *a)
{
	ArchiveState *st = a->state;

	if (st == NULL)
		return;
	freeStreams(&st->streams);
	free(st->header);
	free(st->cached);
	free(st);
	a->state = NULL;
}

static int sevenDetect(const unsigned char *data, size_t size)
{
	return size >= START_HEADER_SIZE && memcmp(data, signature, SIGNATURE_SIZE) == 0;
}

/* UTF-16LE names, each ended by a zero unit, as UTF-8 */
static char *readName(Reader *r)
{
	size_t start = r->at, units = 0, at;
	char *name, *p;

	while (remaining(r) >= UTF16_UNIT_SIZE && QL_LE16(r->data + r->at) != 0) {
		r->at += UTF16_UNIT_SIZE;
		units++;
	}
	if (remaining(r) < UTF16_UNIT_SIZE) {
		r->failed = 1;
		return NULL;
	}
	r->at += UTF16_UNIT_SIZE;
	if (units > (SIZE_MAX - 1) / UTF8_MAX_BYTES || (name = malloc(units * UTF8_MAX_BYTES + 1)) == NULL) {
		r->failed = 1;
		return NULL;
	}
	p = name;
	for (at = start; at < start + units * UTF16_UNIT_SIZE; at += UTF16_UNIT_SIZE) {
		uint32_t c = QL_LE16(r->data + at);

		if (c >= SURROGATE_HIGH_FIRST && c < SURROGATE_LOW_FIRST && at + UTF16_UNIT_SIZE < start + units * UTF16_UNIT_SIZE) {
			uint32_t low = QL_LE16(r->data + at + UTF16_UNIT_SIZE);

			if (low >= SURROGATE_LOW_FIRST && low <= SURROGATE_LAST) {
				c = SUPPLEMENTARY_FIRST + ((c - SURROGATE_HIGH_FIRST) << SURROGATE_BITS)
				    + (low - SURROGATE_LOW_FIRST);
				at += UTF16_UNIT_SIZE;
			}
		}
		if (c >= SURROGATE_HIGH_FIRST && c <= SURROGATE_LAST)
			c = REPLACEMENT_CHARACTER;	/* a lone surrogate */
		if (c < 0x80) {
			*p++ = (char)c;
		} else if (c < 0x800) {
			*p++ = (char)(0xc0 | (c >> 6));
			*p++ = (char)(0x80 | (c & 0x3f));
		} else if (c < SUPPLEMENTARY_FIRST) {
			*p++ = (char)(0xe0 | (c >> 12));
			*p++ = (char)(0x80 | ((c >> 6) & 0x3f));
			*p++ = (char)(0x80 | (c & 0x3f));
		} else {
			*p++ = (char)(0xf0 | (c >> 18));
			*p++ = (char)(0x80 | ((c >> 12) & 0x3f));
			*p++ = (char)(0x80 | ((c >> 6) & 0x3f));
			*p++ = (char)(0x80 | (c & 0x3f));
		}
	}
	*p = '\0';
	return name;
}

typedef struct {
	uint64_t count;
	unsigned char *emptyStream, *emptyFile;
	char **names;
	unsigned char *hasTime, *hasAttributes;
	uint64_t *times;
	uint32_t *attributes;
} Files;

static void freeFiles(Files *f)
{
	for (uint64_t i = 0; f->names && i < f->count; i++)
		free(f->names[i]);
	free(f->names);
	free(f->emptyStream);
	free(f->emptyFile);
	free(f->hasTime);
	free(f->hasAttributes);
	free(f->times);
	free(f->attributes);
}

static int readFilesInfo(Reader *r, Files *f)
{
	uint64_t emptyCount = 0;

	f->count = readCount(r, 0);
	/* every file has at least the zero unit ending its name, when names are given; bound the count by the header */
	if (r->failed || f->count > remaining(r) * BYTE_BITS)
		return 0;
	for (;;) {
		unsigned id = (unsigned)readNumber(r);
		uint64_t size;
		Reader property;

		if (r->failed)
			return 0;
		if (id == kEnd)
			break;
		size = readNumber(r);
		if (size > remaining(r))
			return 0;
		property = (Reader){ r->data + r->at, (size_t)size, 0, 0 };
		r->at += (size_t)size;
		switch (id) {
		case kEmptyStream:
			free(f->emptyStream);
			if ((f->emptyStream = readBits(&property, f->count)) == NULL)
				return 0;
			emptyCount = 0;
			for (uint64_t i = 0; i < f->count; i++)
				emptyCount += f->emptyStream[i];
			break;
		case kEmptyFile:
			free(f->emptyFile);
			if ((f->emptyFile = readBits(&property, emptyCount)) == NULL)
				return 0;
			break;
		case kName:
			if (readByte(&property) != 0 || f->names)
				return 0;
			if ((f->names = allocArray(f->count, sizeof(char *))) == NULL)
				return 0;
			for (uint64_t i = 0; i < f->count; i++)
				if ((f->names[i] = readName(&property)) == NULL)
					return 0;
			break;
		case kMTime:
			free(f->hasTime);
			free(f->times);
			f->hasTime = readDefined(&property, f->count);
			f->times = allocArray(f->count, sizeof(uint64_t));
			if (!f->hasTime || !f->times || readByte(&property) != 0)
				return 0;
			for (uint64_t i = 0; i < f->count; i++)
				if (f->hasTime[i])
					f->times[i] = readUInt64(&property);
			break;
		case kWinAttributes:
			free(f->hasAttributes);
			free(f->attributes);
			f->hasAttributes = readDefined(&property, f->count);
			f->attributes = allocArray(f->count, sizeof(uint32_t));
			if (!f->hasAttributes || !f->attributes || readByte(&property) != 0)
				return 0;
			for (uint64_t i = 0; i < f->count; i++)
				if (f->hasAttributes[i])
					f->attributes[i] = readUInt32(&property);
			break;
		default:
			/* times of creation and access, anti items, comments, padding: not kept here */
			break;
		}
		if (property.failed)
			return 0;
	}
	return 1;
}

static time_t unixTime(uint64_t filetime)
{
	uint64_t seconds = filetime / FILETIME_TICKS_PER_SECOND;

	if (seconds < FILETIME_UNIX_EPOCH_SECONDS)
		return (time_t)-1;
	return (time_t)(seconds - FILETIME_UNIX_EPOCH_SECONDS);
}

/* the header, packed in a folder: unpacked, its CRC checked */
static QLArchiveStatus unpackHeader(QLArchive *a, Reader *r, unsigned char **header, size_t *size)
{
	Streams s = { 0 };
	QLArchiveStatus status;

	if (!readStreamsInfo(r, &s, a->size) || s.folderCount == 0) {
		freeStreams(&s);
		return QLArchiveErrorCorrupt;
	}
	status = folderEncrypted(&s.folders[0]) ? QLArchiveErrorUnsupported
						 : decodeFolder(a, &s, &s.folders[0], header, size);
	freeStreams(&s);
	return status;
}

static QLArchiveStatus listEntries(QLArchive *a, ArchiveState *st, Files *files)
{
	const Streams *s = &st->streams;
	uint64_t substream = 0, folder = 0, emptyIndex = 0, withinFolder = 0, offset = 0;

	for (uint64_t i = 0; i < files->count; i++) {
		int hasStream = !(files->emptyStream && files->emptyStream[i]);
		int isEmptyFile = !hasStream && files->emptyFile && files->emptyFile[emptyIndex];
		uint32_t attributes = files->hasAttributes && files->hasAttributes[i] ? files->attributes[i] : 0;
		QLArchiveEntry e = { 0 };
		QL_ArchiveLocation where = { 0 };
		QLArchiveStatus status;

		if (!hasStream)
			emptyIndex++;
		e.name = files->names ? files->names[i] : "";
		e.kind = (!hasStream && !isEmptyFile) || (attributes & ATTRIBUTE_DIRECTORY) ? QLArchiveEntryDirectory
											     : QLArchiveEntryFile;
		e.modified = files->hasTime && files->hasTime[i] ? unixTime(files->times[i]) : (time_t)-1;
		if (attributes & ATTRIBUTE_UNIX_EXTENSION)
			e.mode = (attributes >> ATTRIBUTE_UNIX_SHIFT) & UNIX_PERMISSION_BITS;
		if (hasStream) {
			const Folder *f;

			while (folder < s->folderCount && withinFolder >= s->folders[folder].substreams) {
				folder++;
				withinFolder = 0;
				offset = 0;
			}
			if (folder >= s->folderCount || substream >= s->substreamCount)
				return QLArchiveErrorCorrupt;
			f = &s->folders[folder];
			e.size = s->substreamSizes[substream];
			/* in a solid folder, the file's share of the packed bytes */
			for (uint64_t p = 0; p < f->packedCount; p++)
				e.storedSize += s->packSizes[f->firstPack + p];
			if (folderSize(f) > 0 && f->substreams > 1)
				e.storedSize = (uint64_t)((double)e.storedSize * ((double)e.size / (double)folderSize(f)));
			e.encrypted = folderEncrypted(f);
			where.headerOffset = folder;
			where.dataOffset = offset;
			where.hasCrc = s->substreamHasCrc[substream];
			where.crc = s->substreamCrcs[substream];
			offset += e.size;
			withinFolder++;
			substream++;
		}
		if (e.kind == QLArchiveEntryDirectory) {
			size_t length = strlen(e.name);
			char *named = malloc(length + 2);

			if (named == NULL)
				return QLArchiveErrorNoMemory;
			memcpy(named, e.name, length);
			named[length] = '/';
			named[length + 1] = '\0';
			if (length && e.name[length - 1] == '/')
				named[length] = '\0';
			e.name = named;
			status = QL_ArchiveAppend(a, &e, &where);
			free(named);
		} else {
			status = QL_ArchiveAppend(a, &e, &where);
		}
		if (status != QLArchiveOK)
			return status;
	}
	return QLArchiveOK;
}

static QLArchiveStatus sevenList(QLArchive *a)
{
	uint64_t nextOffset = QL_LE64(a->data + NEXT_HEADER_OFFSET_AT);
	uint64_t nextSize = QL_LE64(a->data + NEXT_HEADER_SIZE_AT);
	uint32_t nextCrc = QL_LE32(a->data + NEXT_HEADER_CRC_AT);
	unsigned char *owned = NULL;
	Reader r;
	ArchiveState *st;
	Files files = { 0 };
	QLArchiveStatus status = QLArchiveErrorCorrupt;
	unsigned id;

	if (a->data[SIGNATURE_SIZE] != VERSION_MAJOR)
		return QLArchiveErrorUnsupported;
	if (QL_ArchiveCrc32(a->platform, a->data + START_HEADER_CRC_FROM, START_HEADER_SIZE - START_HEADER_CRC_FROM)
	    != QL_LE32(a->data + START_HEADER_CRC_AT))
		return QLArchiveErrorCorrupt;
	if ((st = calloc(1, sizeof(ArchiveState))) == NULL)
		return QLArchiveErrorNoMemory;
	a->state = st;
	if (nextSize == 0)
		return QLArchiveOK;	/* an empty archive */
	if (nextOffset > a->size - START_HEADER_SIZE || !QL_ArchiveHasRange(a, START_HEADER_SIZE + nextOffset, nextSize))
		return QLArchiveErrorCorrupt;
	r = (Reader){ a->data + START_HEADER_SIZE + nextOffset, (size_t)nextSize, 0, 0 };
	if (QL_ArchiveCrc32(a->platform, r.data, r.size) != nextCrc)
		return QLArchiveErrorCorrupt;

	for (int depth = 0; (id = readByte(&r)) == kEncodedHeader; depth++) {
		unsigned char *header = NULL;
		size_t size = 0;

		if (depth == ENCODED_HEADER_DEPTH)
			goto done;
		status = unpackHeader(a, &r, &header, &size);
		free(owned);
		owned = header;
		if (status != QLArchiveOK)
			goto done;
		r = (Reader){ header, size, 0, 0 };
		status = QLArchiveErrorCorrupt;
	}
	if (id != kHeader)
		goto done;
	id = readByte(&r);
	if (id == kArchiveProperties) {
		while (!r.failed && readNumber(&r) != kEnd)
			skipBytes(&r, readNumber(&r));
		id = readByte(&r);
	}
	if (id == kAdditionalStreamsInfo) {
		Streams additional = { 0 };
		int ok = readStreamsInfo(&r, &additional, a->size);

		freeStreams(&additional);
		if (!ok)
			goto done;
		id = readByte(&r);
	}
	if (id == kMainStreamsInfo) {
		if (!readStreamsInfo(&r, &st->streams, a->size))
			goto done;
		id = readByte(&r);
	}
	if (id == kFilesInfo) {
		if (!readFilesInfo(&r, &files))
			goto done;
		id = readByte(&r);
	}
	if (id != kEnd || r.failed)
		goto done;
	st->cachedFolder = UINT64_MAX;
	status = listEntries(a, st, &files);
done:
	freeFiles(&files);
	st->header = owned;	/* freed with the archive, whatever happened */
	return status;
}

static QLArchiveStatus sevenRead(QLArchive *a, int index, size_t prefix, unsigned char **out, size_t *size)
{
	ArchiveState *st = a->state;
	const QL_ArchiveLocation *where = &a->locations[index];
	const QLArchiveEntry *e = &a->entries[index];
	size_t length = (size_t)e->size;
	QLArchiveStatus status;

	if (e->size == 0) {
		*out = malloc(1);
		*size = 0;
		return *out ? QLArchiveOK : QLArchiveErrorNoMemory;
	}
	if (st->cachedFolder != where->headerOffset) {
		free(st->cached);
		st->cached = NULL;
		st->cachedFolder = UINT64_MAX;
		status = decodeFolder(a, &st->streams, &st->streams.folders[where->headerOffset], &st->cached,
				      &st->cachedSize);
		if (status != QLArchiveOK)
			return status;
		st->cachedFolder = where->headerOffset;
	}
	if (where->dataOffset > st->cachedSize || length > st->cachedSize - where->dataOffset)
		return QLArchiveErrorCorrupt;
	if (prefix && prefix < length)
		length = prefix;
	else if (where->hasCrc && QL_ArchiveCrc32(a->platform, st->cached + where->dataOffset, length) != where->crc)
		return QLArchiveErrorCorrupt;
	if ((*out = malloc(length ? length : 1)) == NULL)
		return QLArchiveErrorNoMemory;
	memcpy(*out, st->cached + where->dataOffset, length);
	*size = length;
	return QLArchiveOK;
}

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name;
	int isDirectory, hasStream;
	time_t modified;
	unsigned mode;
} WrittenFile;

typedef struct {
	int lzma;	/* else copy */
	unsigned char properties[QLLzmaPropertiesSize];
	uint64_t packSize, unpackSize;
	uint32_t crc;
} WrittenFolder;

typedef struct {
	WrittenFile *files;
	size_t fileCount, fileCapacity;
	WrittenFolder *folders;
	size_t folderCount, folderCapacity;
} WriterState;

/* a growing buffer for the header */
typedef struct {
	unsigned char *data;
	size_t size, capacity;
	int failed;
} Buffer;

#define BUFFER_FIRST_CAPACITY 256

static void put(Buffer *b, const void *data, size_t size)
{
	if (b->failed)
		return;
	if (size > b->capacity - b->size) {
		size_t capacity = b->capacity ? b->capacity : BUFFER_FIRST_CAPACITY;
		unsigned char *grown;

		while (capacity - b->size < size)
			capacity *= 2;
		if ((grown = realloc(b->data, capacity)) == NULL) {
			b->failed = 1;
			return;
		}
		b->data = grown;
		b->capacity = capacity;
	}
	memcpy(b->data + b->size, data, size);
	b->size += size;
}

static void putByte(Buffer *b, unsigned byte)
{
	unsigned char c = (unsigned char)byte;

	put(b, &c, 1);
}

/* the shortest form: with n bytes after it, the first byte's n top bits are set and the value is below 2^(7(n + 1)) */
static void putNumber(Buffer *b, uint64_t value)
{
	unsigned char bytes[1 + NUMBER_MAX_BYTES];
	unsigned extra, first = 0, mask = TOP_BIT;

	for (extra = 0; extra < NUMBER_MAX_BYTES; extra++) {
		if (value < (uint64_t)1 << ((BYTE_BITS - 1) * (extra + 1))) {
			first |= (unsigned)(value >> (BYTE_BITS * extra));
			break;
		}
		first |= mask;
		mask >>= 1;
	}
	bytes[0] = (unsigned char)first;
	for (unsigned i = 0; i < extra; i++)
		bytes[1 + i] = (unsigned char)(value >> (BYTE_BITS * i));
	put(b, bytes, 1 + extra);
}

static void putUInt32(Buffer *b, uint32_t value)
{
	unsigned char bytes[4];

	QL_PutLE32(bytes, value);
	put(b, bytes, sizeof(bytes));
}

static void putUInt64(Buffer *b, uint64_t value)
{
	unsigned char bytes[8];

	QL_PutLE64(bytes, value);
	put(b, bytes, sizeof(bytes));
}

static void putBits(Buffer *b, const unsigned char *bits, size_t count)
{
	unsigned byte = 0, mask = TOP_BIT;

	for (size_t i = 0; i < count; i++) {
		if (bits[i])
			byte |= mask;
		mask >>= 1;
		if (mask == 0) {
			putByte(b, byte);
			byte = 0;
			mask = TOP_BIT;
		}
	}
	if (mask != TOP_BIT)
		putByte(b, byte);
}

/* a property of FilesInfo: its id, its size, its bytes */
static void putProperty(Buffer *b, unsigned id, const Buffer *body)
{
	putNumber(b, id);
	putNumber(b, body->size);
	put(b, body->data, body->size);
}

static int growArray(void **array, size_t *capacity, size_t count, size_t size)
{
	size_t wanted;
	void *grown;

	if (count < *capacity)
		return 1;
	wanted = *capacity ? *capacity * 2 : BUFFER_FIRST_CAPACITY;
	if ((grown = realloc(*array, wanted * size)) == NULL)
		return 0;
	*array = grown;
	*capacity = wanted;
	return 1;
}

static QLArchiveStatus sevenAdd(QLArchiveWriter *w, const QL_ArchiveItem *item)
{
	WriterState *st = w->state;
	WrittenFile *file;

	if (st == NULL) {
		static const unsigned char placeholder[START_HEADER_SIZE];

		/* the start header is written last, once the header's place is known */
		if ((st = calloc(1, sizeof(WriterState))) == NULL)
			return QLArchiveErrorNoMemory;
		w->state = st;
		if (QL_ArchiveWrite(w, placeholder, sizeof(placeholder)) != QLArchiveOK)
			return w->error;
	}
	if (!growArray((void **)&st->files, &st->fileCapacity, st->fileCount, sizeof(WrittenFile)))
		return QLArchiveErrorNoMemory;
	file = &st->files[st->fileCount];
	memset(file, 0, sizeof(*file));
	/* folders are kept without the '/' that ends their names here */
	if ((file->name = strdup(item->name)) == NULL)
		return QLArchiveErrorNoMemory;
	st->fileCount++;
	file->isDirectory = item->kind == QLArchiveEntryDirectory;
	if (file->isDirectory) {
		size_t length = strlen(file->name);

		if (length && file->name[length - 1] == '/')
			file->name[length - 1] = '\0';
	}
	file->modified = item->modified;
	file->mode = item->mode;
	file->hasStream = !file->isDirectory && item->size > 0;
	if (file->hasStream) {
		WrittenFolder *folder;
		unsigned char *packed = NULL;
		size_t packedSize = 0;

		if (!growArray((void **)&st->folders, &st->folderCapacity, st->folderCount, sizeof(WrittenFolder)))
			return QLArchiveErrorNoMemory;
		folder = &st->folders[st->folderCount++];
		memset(folder, 0, sizeof(*folder));
		folder->unpackSize = item->size;
		folder->crc = QL_ArchiveCrc32(w->platform, item->data, item->size);
		if (item->method == QLArchiveCompress)
			packed = QLLzmaEncode(item->data, item->size, w->level, folder->properties, &packedSize);
		folder->lzma = packed && packedSize < item->size;
		if (folder->lzma) {
			folder->packSize = packedSize;
			QL_ArchiveWrite(w, packed, packedSize);
		} else {
			folder->packSize = item->size;
			QL_ArchiveWrite(w, item->data, item->size);
		}
		free(packed);
	}
	return w->error;
}

static uint64_t filetimeOf(time_t t)
{
	if (t < 0)
		return 0;
	return ((uint64_t)t + FILETIME_UNIX_EPOCH_SECONDS) * FILETIME_TICKS_PER_SECOND;
}

static void putStreamsInfo(Buffer *h, const WriterState *st)
{
	putByte(h, kMainStreamsInfo);
	putByte(h, kPackInfo);
	putNumber(h, 0);	/* the packed streams start right after the start header */
	putNumber(h, st->folderCount);
	putByte(h, kSize);
	for (size_t i = 0; i < st->folderCount; i++)
		putNumber(h, st->folders[i].packSize);
	putByte(h, kEnd);

	putByte(h, kUnPackInfo);
	putByte(h, kFolder);
	putNumber(h, st->folderCount);
	putByte(h, 0);		/* not external */
	for (size_t i = 0; i < st->folderCount; i++) {
		const WrittenFolder *f = &st->folders[i];

		putNumber(h, 1);	/* one coder */
		if (f->lzma) {
			putByte(h, sizeof(idLzma) | CODER_HAS_PROPERTIES);
			put(h, idLzma, sizeof(idLzma));
			putNumber(h, QLLzmaPropertiesSize);
			put(h, f->properties, QLLzmaPropertiesSize);
		} else {
			putByte(h, sizeof(idCopy));
			put(h, idCopy, sizeof(idCopy));
		}
	}
	putByte(h, kCodersUnPackSize);
	for (size_t i = 0; i < st->folderCount; i++)
		putNumber(h, st->folders[i].unpackSize);
	putByte(h, kEnd);

	/* the files' CRCs where 7-Zip writes them: some readers look for them nowhere else */
	putByte(h, kSubStreamsInfo);
	putByte(h, kCRC);
	putByte(h, 1);		/* all defined */
	for (size_t i = 0; i < st->folderCount; i++)
		putUInt32(h, st->folders[i].crc);
	putByte(h, kEnd);
	putByte(h, kEnd);
}

/* a name as UTF-16LE with its ending zero; invalid UTF-8 bytes become U+FFFD */
static void putName(Buffer *b, const char *name)
{
	const unsigned char *p = (const unsigned char *)name;
	unsigned char unit[UTF16_UNIT_SIZE];

	while (*p) {
		uint32_t c = *p;
		int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;

		if (c >= 0x80 && extra == 0) {
			c = REPLACEMENT_CHARACTER;
			p++;
		} else {
			c &= extra ? (0x3fu >> extra) : 0x7fu;
			p++;
			for (int i = 0; i < extra; i++, p++) {
				if ((*p & 0xc0) != 0x80) {
					c = REPLACEMENT_CHARACTER;
					break;
				}
				c = (c << 6) | (*p & 0x3f);
			}
		}
		if (c >= SUPPLEMENTARY_FIRST) {
			c -= SUPPLEMENTARY_FIRST;
			QL_PutLE16(unit, SURROGATE_HIGH_FIRST + (c >> SURROGATE_BITS));
			put(b, unit, sizeof(unit));
			c = SURROGATE_LOW_FIRST + (c & ((1u << SURROGATE_BITS) - 1));
		}
		QL_PutLE16(unit, c);
		put(b, unit, sizeof(unit));
	}
	QL_PutLE16(unit, 0);
	put(b, unit, sizeof(unit));
}

static void putFilesInfo(Buffer *h, const WriterState *st)
{
	Buffer body = { 0 };
	unsigned char *bits = calloc(st->fileCount ? st->fileCount : 1, 1);
	size_t empty = 0;

	if (bits == NULL) {
		h->failed = 1;
		return;
	}
	putByte(h, kFilesInfo);
	putNumber(h, st->fileCount);

	for (size_t i = 0; i < st->fileCount; i++)
		empty += (bits[i] = (unsigned char)!st->files[i].hasStream);
	if (empty) {
		putBits(&body, bits, st->fileCount);
		putProperty(h, kEmptyStream, &body);
		body.size = 0;
		empty = 0;
		for (size_t i = 0; i < st->fileCount; i++)
			if (!st->files[i].hasStream)
				bits[empty++] = (unsigned char)!st->files[i].isDirectory;
		putBits(&body, bits, empty);
		putProperty(h, kEmptyFile, &body);
		body.size = 0;
	}

	putByte(&body, 0);	/* not external */
	for (size_t i = 0; i < st->fileCount; i++)
		putName(&body, st->files[i].name);
	putProperty(h, kName, &body);
	body.size = 0;

	putByte(&body, 1);	/* all defined */
	putByte(&body, 0);
	for (size_t i = 0; i < st->fileCount; i++)
		putUInt64(&body, filetimeOf(st->files[i].modified));
	putProperty(h, kMTime, &body);
	body.size = 0;

	putByte(&body, 1);
	putByte(&body, 0);
	for (size_t i = 0; i < st->fileCount; i++) {
		const WrittenFile *f = &st->files[i];
		unsigned mode = f->mode ? f->mode : f->isDirectory ? DEFAULT_DIRECTORY_MODE : DEFAULT_FILE_MODE;
		uint32_t type = f->isDirectory ? UNIX_TYPE_DIRECTORY : UNIX_TYPE_REGULAR;

		putUInt32(&body, ((type | (mode & UNIX_PERMISSION_BITS)) << ATTRIBUTE_UNIX_SHIFT)
					 | ATTRIBUTE_UNIX_EXTENSION | (f->isDirectory ? ATTRIBUTE_DIRECTORY : 0));
	}
	putProperty(h, kWinAttributes, &body);
	putByte(h, kEnd);
	if (body.failed)
		h->failed = 1;
	free(body.data);
	free(bits);
}

static QLArchiveStatus sevenFinish(QLArchiveWriter *w)
{
	WriterState *st = w->state;
	unsigned char start[START_HEADER_SIZE] = { 0 };
	Buffer h = { 0 };
	uint64_t headerOffset;

	if (st == NULL) {
		/* no entry: the start header alone */
		static const unsigned char placeholder[START_HEADER_SIZE];

		if (QL_ArchiveWrite(w, placeholder, sizeof(placeholder)) != QLArchiveOK)
			return w->error;
		headerOffset = 0;
	} else {
		headerOffset = w->offset - START_HEADER_SIZE;
		putByte(&h, kHeader);
		if (st->folderCount)
			putStreamsInfo(&h, st);
		putFilesInfo(&h, st);
		putByte(&h, kEnd);
		if (h.failed) {
			free(h.data);
			return QLArchiveErrorNoMemory;
		}
		QL_ArchiveWrite(w, h.data, h.size);
	}
	memcpy(start, signature, SIGNATURE_SIZE);
	start[SIGNATURE_SIZE] = VERSION_MAJOR;
	start[SIGNATURE_SIZE + 1] = VERSION_MINOR;
	QL_PutLE64(start + NEXT_HEADER_OFFSET_AT, headerOffset);
	QL_PutLE64(start + NEXT_HEADER_SIZE_AT, h.size);
	QL_PutLE32(start + NEXT_HEADER_CRC_AT, h.size ? QL_ArchiveCrc32(w->platform, h.data, h.size) : 0);
	QL_PutLE32(start + START_HEADER_CRC_AT,
		  QL_ArchiveCrc32(w->platform, start + START_HEADER_CRC_FROM, START_HEADER_SIZE - START_HEADER_CRC_FROM));
	free(h.data);
	if (w->error != QLArchiveOK)
		return w->error;
	if (fseek(w->file, 0, SEEK_SET) != 0 || fwrite(start, 1, sizeof(start), w->file) != sizeof(start)
	    || fseek(w->file, 0, SEEK_END) != 0)
		return QLArchiveErrorWrite;
	return QLArchiveOK;
}

static void sevenFreeState(QLArchiveWriter *w)
{
	WriterState *st = w->state;

	if (st == NULL)
		return;
	for (size_t i = 0; i < st->fileCount; i++)
		free(st->files[i].name);
	free(st->files);
	free(st->folders);
	free(st);
	w->state = NULL;
}

const QL_ArchiveBackend QL_SevenZipBackend = {
	QLArchive7z, "7z", sevenDetect, sevenList, sevenRead, sevenAdd, sevenFinish, sevenFreeState, freeArchiveState, 1
};
