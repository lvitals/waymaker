/*
 * archiveP.h -- what the archive formats share (archive.c) and fill in (archivezip.c, archivetar.c, archive7z.c)
 *
 * A format is a W_ArchiveBackend: a table of operations. archive.c opens
 * the file, picks the backend by the content, keeps the entries and runs
 * the writer's file; a backend only parses and writes its own records.
 * Adding a format (RAR) means a new file with one such table, its
 * name in WMArchiveFormat and in the table of archive.c.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_ARCHIVEP_H
#define WINGS_ARCHIVEP_H

#include <WINGs/WArchive.h>

#include <stdint.h>
#include <stdio.h>

/* where an entry's bytes are and how they are kept: the backend's own data about an entry */
typedef struct {
	uint64_t headerOffset;	/* the entry's own header (ZIP: the local header), from the start of the data */
	uint64_t dataOffset;	/* its bytes, when the listing already knows (tar); else found by read */
	unsigned method;	/* the backend's compression method number */
	uint32_t crc;		/* the checksum of the uncompressed bytes, when the format keeps one */
	int hasCrc;
} W_ArchiveLocation;

struct WMArchive {
	const struct W_ArchiveBackend *backend;
	const unsigned char *data;
	size_t size;
	void *mapping;		/* the mmap of the file, NULL for an archive in memory */
	size_t mappingSize;
	const SXPlatform *platform;	/* given at open: CRC-32 and inflate (may be NULL) */
	WMArchiveEntry *entries;
	W_ArchiveLocation *locations;
	int count, capacity;
	void *state;		/* the backend's (7z: its folders and the one decoded last) */
};

struct WMArchiveWriter {
	const struct W_ArchiveBackend *backend;
	FILE *file;
	char *path, *temporaryPath;
	uint64_t offset;	/* the bytes written so far */
	const SXPlatform *platform;	/* given at create: CRC-32 and deflate (may be NULL) */
	SXCompressLevel level;
	WMArchiveStatus error;	/* the first failure; every later call returns it */
	void *state;		/* the backend's (ZIP: its central directory) */
};

/* an entry as the writer is given it, its name checked and completed */
typedef struct {
	const char *name;
	WMArchiveEntryKind kind;
	const unsigned char *data;
	size_t size;
	WMArchiveMethod method;
	time_t modified;
	unsigned mode;
} W_ArchiveItem;

typedef struct W_ArchiveBackend {
	WMArchiveFormat format;
	const char *name;
	/* the data starts (or, for ZIP, ends) as an archive of this format */
	int (*detect)(const unsigned char *data, size_t size);
	/* every entry added with W_ArchiveAppend */
	WMArchiveStatus (*list)(WMArchive *archive);
	/* the bytes of an entry: all of them (prefix 0, checked) or the first prefix bytes at most */
	WMArchiveStatus (*read)(WMArchive *archive, int index, size_t prefix, unsigned char **out, size_t *size);
	/* an entry written with W_ArchiveWrite */
	WMArchiveStatus (*add)(WMArchiveWriter *writer, const W_ArchiveItem *item);
	/* what ends the archive written */
	WMArchiveStatus (*finish)(WMArchiveWriter *writer);
	/* the writer's state freed (after finish or on cancel) */
	void (*freeState)(WMArchiveWriter *writer);
	/* the archive's state freed when it is closed (NULL: it keeps none) */
	void (*closeArchive)(WMArchive *archive);
	/* the format keeps CRC-32 checksums: it is read and written only with the platform's */
	int checksummed;
} W_ArchiveBackend;

extern const W_ArchiveBackend W_ZipBackend, W_TarBackend, W_SevenZipBackend;

/* an entry added to the listing (its name copied); WMArchiveErrorNoMemory on failure */
WMArchiveStatus W_ArchiveAppend(WMArchive *archive, const WMArchiveEntry *entry, const W_ArchiveLocation *location);
/* the archive's range [offset, offset + length) lies inside its data */
int W_ArchiveHasRange(const WMArchive *archive, uint64_t offset, uint64_t length);
/* bytes appended to the archive being written; the writer's error once one happened */
WMArchiveStatus W_ArchiveWrite(WMArchiveWriter *writer, const void *data, size_t size);
/* a malloc'ed copy of length bytes of the data at offset (bounds already checked) */
unsigned char *W_ArchiveCopy(const WMArchive *archive, uint64_t offset, size_t length);

/* the CRC-32 of size bytes through the platform (the archive or writer checked at open or create that it has
 * one) */
static inline uint32_t W_ArchiveCrc32(const SXPlatform *platform, const void *bytes, size_t size)
{
	return platform->crc32(platform->data, SX_CRC32_INITIAL, bytes, size);
}

/* the platform can inflate deflate streams / deflate bytes */
static inline int W_ArchiveCanInflate(const SXPlatform *platform)
{
	return platform && platform->inflate && platform->inflatePrefix;
}

static inline int W_ArchiveCanDeflate(const SXPlatform *platform)
{
	return platform && platform->deflate;
}

/* little endian numbers, as ZIP and 7z keep them */
static inline unsigned W_LE16(const unsigned char *p)
{
	return (unsigned)p[0] | (unsigned)p[1] << 8;
}

static inline uint32_t W_LE32(const unsigned char *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t W_LE64(const unsigned char *p)
{
	return (uint64_t)W_LE32(p) | (uint64_t)W_LE32(p + 4) << 32;
}

static inline void W_PutLE16(unsigned char *p, unsigned v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
}

static inline void W_PutLE32(unsigned char *p, uint32_t v)
{
	W_PutLE16(p, (unsigned)(v & 0xffffu));
	W_PutLE16(p + 2, (unsigned)(v >> 16));
}

static inline void W_PutLE64(unsigned char *p, uint64_t v)
{
	W_PutLE32(p, (uint32_t)v);
	W_PutLE32(p + 4, (uint32_t)(v >> 32));
}

#endif
