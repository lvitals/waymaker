/*
 * WArchive.h -- archives read and written without libraries: ZIP, tar and 7z
 *
 * An archive holds named entries (files and folders). WMArchive lists
 * them and reads the bytes of one; WMArchiveWriter makes a new archive,
 * entry by entry, and puts it in place only once it is complete. The
 * documents built on archives (comic books, EPUB, OpenDocument, XPS) use
 * these; so may any program.
 *
 *   WMArchiveStatus status;
 *   WMArchive *a = WMOpenArchive("book.cbz", platform, &status);
 *   int i;
 *
 *   for (i = 0; a && i < WMArchiveEntryCount(a); i++) {
 *           const WMArchiveEntry *e = WMGetArchiveEntry(a, i);
 *           size_t size;
 *           unsigned char *bytes = WMReadArchiveEntry(a, i, &size, &status);
 *
 *           ...
 *           free(bytes);
 *   }
 *   WMCloseArchive(a);
 *
 * Names are UTF-8 with '/' between folders, as the archive stores them.
 * They come from the file and may hold ".." or start with '/': a program
 * that writes entries to the disk checks them first.
 *
 * What depends on the system comes from the platform given at open or
 * create (Sextant/SXPlatform.h; libwings gives WMSextantPlatform(),
 * WEngines.h): the CRC-32 of ZIP and 7z, deflate. Without it (NULL, or an
 * operation it lacks) only what needs none works: tar; ZIP and 7z give
 * WMArchiveErrorUnsupported, a deflated entry too; a ZIP written keeps
 * its entries stored. LZMA, LZMA2 and the 7z filters are the archives' own.
 *
 * Buffers returned are malloc'ed and belong to the caller (free()).
 * An archive is used from one thread at a time: reading may keep what it
 * decoded (a solid 7z folder) for the next read.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WARCHIVE_H_
#define _WARCHIVE_H_

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include <Sextant/SXPlatform.h>	/* deflate and CRC-32, SXCompressLevel */

typedef struct WMArchive WMArchive;
typedef struct WMArchiveWriter WMArchiveWriter;

typedef enum {
	WMArchiveZip,	/* PKWARE APPNOTE: stored and deflated entries, ZIP64 */
	WMArchiveTar,	/* POSIX ustar and pax, GNU long names */
	WMArchive7z,	/* 7-Zip: copy, LZMA, LZMA2, deflate, delta and x86 BCJ; solid folders; encoded headers */
	WMArchiveFormatCount
} WMArchiveFormat;

typedef enum {
	WMArchiveOK,
	WMArchiveErrorOpen,		/* the file cannot be opened or read */
	WMArchiveErrorFormat,		/* not an archive of a format known here */
	WMArchiveErrorCorrupt,		/* damaged: sizes, offsets or checksums that do not agree */
	WMArchiveErrorUnsupported,	/* a compression method or an encryption not read here */
	WMArchiveErrorTooLarge,		/* larger than the memory can hold */
	WMArchiveErrorNoMemory,
	WMArchiveErrorWrite,		/* the new archive cannot be written */
	WMArchiveErrorInvalid		/* an argument out of range (an entry index, an empty name) */
} WMArchiveStatus;

/* the status in words, in English: a program shows _(it), the translations are in libwings' catalog */
const char *WMArchiveStatusString(WMArchiveStatus status);
/* "ZIP", "tar", "7z" */
const char *WMArchiveFormatName(WMArchiveFormat format);

typedef enum {
	WMArchiveEntryFile,
	WMArchiveEntryDirectory
} WMArchiveEntryKind;

typedef struct {
	const char *name;	/* UTF-8, '/' separated; a folder's ends with '/' */
	WMArchiveEntryKind kind;
	uint64_t size;		/* its bytes once uncompressed */
	uint64_t storedSize;	/* its bytes in the archive */
	time_t modified;	/* (time_t)-1 when unknown */
	unsigned mode;		/* the POSIX permission bits, 0 when the archive has none */
	int encrypted;		/* its bytes cannot be read here */
} WMArchiveEntry;

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

/* the format of an archive by its first bytes (and, for ZIP, its last); 0 when none */
int WMDetectArchiveData(const void *data, size_t size, WMArchiveFormat *format);

/* an archive file opened and its entries listed; NULL (and *status, which may be NULL) on failure */
WMArchive *WMOpenArchive(const char *path, const SXPlatform *platform, WMArchiveStatus *status);
/* an archive in memory: data stays the caller's and must outlive the archive */
WMArchive *WMOpenArchiveData(const void *data, size_t size, const SXPlatform *platform, WMArchiveStatus *status);
void WMCloseArchive(WMArchive *archive);

WMArchiveFormat WMGetArchiveFormat(WMArchive *archive);
int WMArchiveEntryCount(WMArchive *archive);
/* entry index (0 to WMArchiveEntryCount - 1), owned by the archive; NULL out of range */
const WMArchiveEntry *WMGetArchiveEntry(WMArchive *archive, int index);
/* the index of the entry of that exact name, -1 when there is none */
int WMFindArchiveEntry(WMArchive *archive, const char *name);

/*
 * The bytes of entry index, uncompressed and checked against the
 * checksum the archive keeps; NULL and *status on failure. The size
 * the archive declares bounds the work: an entry cannot uncompress to
 * more than it says.
 */
unsigned char *WMReadArchiveEntry(WMArchive *archive, int index, size_t *size, WMArchiveStatus *status);
/* its first count bytes at most (no checksum: the rest is not read), to tell what the entry is */
unsigned char *WMReadArchiveEntryPrefix(WMArchive *archive, int index, size_t count, size_t *size,
					WMArchiveStatus *status);

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

typedef enum {
	WMArchiveStore,		/* as it is: what must stay readable without uncompressing (EPUB's mimetype) */
	WMArchiveCompress	/* compressed when that makes it smaller (deflate in ZIP, LZMA in 7z; tar stores everything) */
} WMArchiveMethod;

/*
 * A new archive that will become path: written beside it under another
 * name, it replaces path only at WMFinishArchiveWriter (keeping the
 * permissions of the file it replaces). NULL and *status on failure.
 */
WMArchiveWriter *WMCreateArchiveWriter(const char *path, WMArchiveFormat format, const SXPlatform *platform,
				       WMArchiveStatus *status);
/* how hard WMArchiveCompress compresses the entries added after (default SXCompressDefault) */
void WMSetArchiveWriterLevel(WMArchiveWriter *writer, SXCompressLevel level);
/* a file entry; modified (time_t)-1 for the current time */
WMArchiveStatus WMAddArchiveFile(WMArchiveWriter *writer, const char *name, const void *data, size_t size,
				 WMArchiveMethod method, time_t modified);
/* a folder entry (a '/' is added to the name when it has none) */
WMArchiveStatus WMAddArchiveDirectory(WMArchiveWriter *writer, const char *name, time_t modified);
/* the archive completed and put in place of path; the writer is freed either way */
WMArchiveStatus WMFinishArchiveWriter(WMArchiveWriter *writer);
/* the archive abandoned: path untouched, the writer freed */
void WMCancelArchiveWriter(WMArchiveWriter *writer);

/* ------------------------------------------------------------------ */
/* LZMA and LZMA2                                                     */
/* ------------------------------------------------------------------ */

/* the properties of an LZMA stream as 7z keeps them: lc/lp/pb in one byte, the dictionary size */
#define WMLzmaPropertiesSize 5

/*
 * An LZMA stream decoded to exactly outSize bytes (the size 7z keeps
 * beside it); an end marker before that is accepted only at outSize.
 * NULL when the stream is damaged or its properties are not valid.
 */
unsigned char *WMLzmaDecode(const unsigned char properties[WMLzmaPropertiesSize], const void *data, size_t size,
			    size_t outSize);

/* an LZMA2 stream (chunks of LZMA and stored data) decoded to exactly outSize bytes; dictionaryProperty is
 * its one byte of properties */
unsigned char *WMLzma2Decode(unsigned char dictionaryProperty, const void *data, size_t size, size_t outSize);

/*
 * data compressed with LZMA, without an end marker (the reader knows the
 * size); properties receives the five bytes the decoder needs. NULL when
 * memory runs out or the data is 4 GiB or more (positions are kept in 32
 * bits; 7z splits larger files with LZMA2).
 */
unsigned char *WMLzmaEncode(const void *data, size_t size, SXCompressLevel level,
			    unsigned char properties[WMLzmaPropertiesSize], size_t *outSize);

#endif
