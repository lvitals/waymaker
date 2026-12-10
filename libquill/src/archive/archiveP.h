/*
 * archiveP.h -- what the archive formats share (archive.c) and fill in (zip.c, tar.c, 7z.c)
 *
 * A format is a QL_ArchiveBackend: a table of operations. archive.c opens
 * the file, picks the backend by the content, keeps the entries and runs
 * the writer's file; a backend only parses and writes its own records.
 * Adding a format (RAR) means a new file with one such table, its
 * name in QLArchiveFormat and in the table of archive.c.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_ARCHIVEP_H
#define WINGS_ARCHIVEP_H

#include <Quill/QLArchive.h>

#include <stdint.h>
#include <stdio.h>

/* where an entry's bytes are and how they are kept: the backend's own data about an entry */
typedef struct {
	uint64_t headerOffset;	/* the entry's own header (ZIP: the local header), from the start of the data */
	uint64_t dataOffset;	/* its bytes, when the listing already knows (tar); else found by read */
	unsigned method;	/* the backend's compression method number */
	uint32_t crc;		/* the checksum of the uncompressed bytes, when the format keeps one */
	int hasCrc;
} QL_ArchiveLocation;

struct QLArchive {
	const struct QL_ArchiveBackend *backend;
	const unsigned char *data;
	size_t size;
	void *mapping;		/* the mmap of the file, NULL for an archive in memory */
	size_t mappingSize;
	const SXPlatform *platform;	/* given at open: CRC-32 and inflate (may be NULL) */
	QLArchiveEntry *entries;
	QL_ArchiveLocation *locations;
	int count, capacity;
	void *state;		/* the backend's (7z: its folders and the one decoded last) */
};

struct QLArchiveWriter {
	const struct QL_ArchiveBackend *backend;
	FILE *file;
	char *path, *temporaryPath;
	uint64_t offset;	/* the bytes written so far */
	const SXPlatform *platform;	/* given at create: CRC-32 and deflate (may be NULL) */
	SXCompressLevel level;
	QLArchiveStatus error;	/* the first failure; every later call returns it */
	void *state;		/* the backend's (ZIP: its central directory) */
};

/* an entry as the writer is given it, its name checked and completed */
typedef struct {
	const char *name;
	QLArchiveEntryKind kind;
	const unsigned char *data;
	size_t size;
	QLArchiveMethod method;
	time_t modified;
	unsigned mode;
} QL_ArchiveItem;

typedef struct QL_ArchiveBackend {
	QLArchiveFormat format;
	const char *name;
	/* the data starts (or, for ZIP, ends) as an archive of this format */
	int (*detect)(const unsigned char *data, size_t size);
	/* every entry added with QL_ArchiveAppend */
	QLArchiveStatus (*list)(QLArchive *archive);
	/* the bytes of an entry: all of them (prefix 0, checked) or the first prefix bytes at most */
	QLArchiveStatus (*read)(QLArchive *archive, int index, size_t prefix, unsigned char **out, size_t *size);
	/* an entry written with QL_ArchiveWrite */
	QLArchiveStatus (*add)(QLArchiveWriter *writer, const QL_ArchiveItem *item);
	/* what ends the archive written */
	QLArchiveStatus (*finish)(QLArchiveWriter *writer);
	/* the writer's state freed (after finish or on cancel) */
	void (*freeState)(QLArchiveWriter *writer);
	/* the archive's state freed when it is closed (NULL: it keeps none) */
	void (*closeArchive)(QLArchive *archive);
	/* the format keeps CRC-32 checksums: it is read and written only with the platform's */
	int checksummed;
} QL_ArchiveBackend;

extern const QL_ArchiveBackend QL_ZipBackend, QL_TarBackend, QL_SevenZipBackend;

/* an entry added to the listing (its name copied); QLArchiveErrorNoMemory on failure */
QLArchiveStatus QL_ArchiveAppend(QLArchive *archive, const QLArchiveEntry *entry, const QL_ArchiveLocation *location);
/* the archive's range [offset, offset + length) lies inside its data */
int QL_ArchiveHasRange(const QLArchive *archive, uint64_t offset, uint64_t length);
/* bytes appended to the archive being written; the writer's error once one happened */
QLArchiveStatus QL_ArchiveWrite(QLArchiveWriter *writer, const void *data, size_t size);
/* a malloc'ed copy of length bytes of the data at offset (bounds already checked) */
unsigned char *QL_ArchiveCopy(const QLArchive *archive, uint64_t offset, size_t length);

/* the CRC-32 of size bytes through the platform (the archive or writer checked at open or create that it has
 * one) */
static inline uint32_t QL_ArchiveCrc32(const SXPlatform *platform, const void *bytes, size_t size)
{
	return platform->crc32(platform->data, SX_CRC32_INITIAL, bytes, size);
}

/* the platform can inflate deflate streams / deflate bytes */
static inline int QL_ArchiveCanInflate(const SXPlatform *platform)
{
	return platform && platform->inflate && platform->inflatePrefix;
}

static inline int QL_ArchiveCanDeflate(const SXPlatform *platform)
{
	return platform && platform->deflate;
}

/* little endian numbers, as ZIP and 7z keep them */
static inline unsigned QL_LE16(const unsigned char *p)
{
	return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static inline uint32_t QL_LE32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t QL_LE64(const unsigned char *p)
{
	return (uint64_t)QL_LE32(p) | (uint64_t)QL_LE32(p + 4) << 32;
}

static inline void QL_PutLE16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
}

static inline void QL_PutLE32(unsigned char *p, uint32_t v)
{
	QL_PutLE16(p, (unsigned)(v & 0xffffu));
	QL_PutLE16(p + 2, (unsigned)(v >> 16));
}

static inline void QL_PutLE64(unsigned char *p, uint64_t v)
{
	QL_PutLE32(p, (uint32_t)v);
	QL_PutLE32(p + 4, (uint32_t)(v >> 32));
}

#endif
