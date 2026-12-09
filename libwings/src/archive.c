/*
 * archive.c -- the formats of archives behind one interface (WArchive.h)
 *
 * Opening maps the file, asks each backend whether the data is its own
 * and lets that one list the entries. Writing goes to a new file beside
 * the destination, made with O_EXCL so that the umask gives it the usual
 * permissions, and renamed over the destination once it is complete.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "archiveP.h"

#include "quillbaseP.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* the backends, tried in order: those with a signature at the start before ZIP, found at the end */
static const W_ArchiveBackend *const backends[] = { &W_TarBackend, &W_SevenZipBackend, &W_ZipBackend };
#define BACKEND_COUNT (sizeof(backends) / sizeof(backends[0]))

#define FIRST_ENTRY_CAPACITY 64
/* the permissions a new archive gets, less the umask: those of any file a program creates */
#define NEW_FILE_PERMISSIONS (S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH)
/* names tried for the file written beside the destination before giving up */
#define TEMPORARY_NAME_ATTEMPTS 100

const char *WMArchiveStatusString(WMArchiveStatus status)
{
	switch (status) {
	case WMArchiveOK:
		return N_("No error");
	case WMArchiveErrorOpen:
		return N_("The file cannot be opened");
	case WMArchiveErrorFormat:
		return N_("Not an archive of a known format");
	case WMArchiveErrorCorrupt:
		return N_("The archive is damaged");
	case WMArchiveErrorUnsupported:
		return N_("The archive uses a compression or encryption that cannot be read");
	case WMArchiveErrorTooLarge:
		return N_("The entry is too large");
	case WMArchiveErrorNoMemory:
		return N_("Not enough memory");
	case WMArchiveErrorWrite:
		return N_("The archive cannot be written");
	case WMArchiveErrorInvalid:
		return N_("Invalid argument");
	}
	return N_("Unknown error");
}

static const W_ArchiveBackend *backendOf(WMArchiveFormat format)
{
	size_t i;

	for (i = 0; i < BACKEND_COUNT; i++)
		if (backends[i]->format == format)
			return backends[i];
	return NULL;
}

const char *WMArchiveFormatName(WMArchiveFormat format)
{
	const W_ArchiveBackend *b = backendOf(format);

	return b ? b->name : NULL;
}

static void setStatus(WMArchiveStatus *status, WMArchiveStatus value)
{
	if (status)
		*status = value;
}

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

static const W_ArchiveBackend *detect(const unsigned char *data, size_t size)
{
	size_t i;

	for (i = 0; i < BACKEND_COUNT; i++)
		if (backends[i]->detect(data, size))
			return backends[i];
	return NULL;
}

int WMDetectArchiveData(const void *data, size_t size, WMArchiveFormat *format)
{
	const W_ArchiveBackend *b = detect(data, size);

	if (b && format)
		*format = b->format;
	return b != NULL;
}

WMArchiveStatus W_ArchiveAppend(WMArchive *archive, const WMArchiveEntry *entry, const W_ArchiveLocation *location)
{
	WMArchiveEntry *e;
	char *name;

	if (archive->count == archive->capacity) {
		int capacity = archive->capacity ? archive->capacity * 2 : FIRST_ENTRY_CAPACITY;
		WMArchiveEntry *entries = realloc(archive->entries, (size_t)capacity * sizeof(*entries));
		W_ArchiveLocation *locations;

		if (entries == NULL)
			return WMArchiveErrorNoMemory;
		archive->entries = entries;
		locations = realloc(archive->locations, (size_t)capacity * sizeof(*locations));
		if (locations == NULL)
			return WMArchiveErrorNoMemory;
		archive->locations = locations;
		archive->capacity = capacity;
	}
	name = strdup(entry->name);
	if (name == NULL)
		return WMArchiveErrorNoMemory;
	e = &archive->entries[archive->count];
	*e = *entry;
	e->name = name;
	archive->locations[archive->count++] = *location;
	return WMArchiveOK;
}

int W_ArchiveHasRange(const WMArchive *archive, uint64_t offset, uint64_t length)
{
	return offset <= archive->size && length <= archive->size - offset;
}

unsigned char *W_ArchiveCopy(const WMArchive *archive, uint64_t offset, size_t length)
{
	unsigned char *copy = malloc(length ? length : 1);

	if (copy)
		memcpy(copy, archive->data + offset, length);
	return copy;
}

/* the platform has the CRC-32 a format that keeps checksums needs */
static int platformServes(const W_ArchiveBackend *backend, const SXPlatform *platform)
{
	return !backend->checksummed || (platform && platform->crc32);
}

static WMArchive *openData(const unsigned char *data, size_t size, void *mapping, const SXPlatform *platform,
			   WMArchiveStatus *status)
{
	const W_ArchiveBackend *backend = detect(data, size);
	WMArchive *archive;
	WMArchiveStatus result;

	if (backend == NULL) {
		setStatus(status, WMArchiveErrorFormat);
		return NULL;
	}
	if (!platformServes(backend, platform)) {
		setStatus(status, WMArchiveErrorUnsupported);
		return NULL;
	}
	archive = calloc(1, sizeof(WMArchive));
	if (archive == NULL) {
		setStatus(status, WMArchiveErrorNoMemory);
		return NULL;
	}
	archive->backend = backend;
	archive->data = data;
	archive->size = size;
	archive->mapping = mapping;
	archive->mappingSize = mapping ? size : 0;
	archive->platform = platform;
	result = backend->list(archive);
	if (result != WMArchiveOK) {
		WMCloseArchive(archive);
		setStatus(status, result);
		return NULL;
	}
	setStatus(status, WMArchiveOK);
	return archive;
}

WMArchive *WMOpenArchiveData(const void *data, size_t size, const SXPlatform *platform, WMArchiveStatus *status)
{
	return openData(data, size, NULL, platform, status);
}

WMArchive *WMOpenArchive(const char *path, const SXPlatform *platform, WMArchiveStatus *status)
{
	struct stat st;
	void *mapping;
	WMArchive *archive;
	int fd = open(path, O_RDONLY);

	if (fd < 0) {
		setStatus(status, WMArchiveErrorOpen);
		return NULL;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		setStatus(status, WMArchiveErrorOpen);
		return NULL;
	}
	if ((uint64_t)st.st_size > SIZE_MAX) {
		close(fd);
		setStatus(status, WMArchiveErrorTooLarge);
		return NULL;
	}
	if (st.st_size == 0) {
		close(fd);
		setStatus(status, WMArchiveErrorFormat);
		return NULL;
	}
	mapping = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);	/* the mapping keeps the file */
	if (mapping == MAP_FAILED) {
		setStatus(status, WMArchiveErrorOpen);
		return NULL;
	}
	archive = openData(mapping, (size_t)st.st_size, mapping, platform, status);
	if (archive == NULL)
		munmap(mapping, (size_t)st.st_size);
	return archive;
}

void WMCloseArchive(WMArchive *archive)
{
	int i;

	if (archive == NULL)
		return;
	if (archive->backend && archive->backend->closeArchive)
		archive->backend->closeArchive(archive);
	for (i = 0; i < archive->count; i++)
		free((char *)archive->entries[i].name);
	free(archive->entries);
	free(archive->locations);
	if (archive->mapping)
		munmap(archive->mapping, archive->mappingSize);
	free(archive);
}

WMArchiveFormat WMGetArchiveFormat(WMArchive *archive)
{
	return archive->backend->format;
}

int WMArchiveEntryCount(WMArchive *archive)
{
	return archive->count;
}

const WMArchiveEntry *WMGetArchiveEntry(WMArchive *archive, int index)
{
	if (index < 0 || index >= archive->count)
		return NULL;
	return &archive->entries[index];
}

int WMFindArchiveEntry(WMArchive *archive, const char *name)
{
	int i;

	for (i = 0; i < archive->count; i++)
		if (strcmp(archive->entries[i].name, name) == 0)
			return i;
	return -1;
}

static unsigned char *readEntry(WMArchive *archive, int index, size_t prefix, size_t *size, WMArchiveStatus *status)
{
	const WMArchiveEntry *e = WMGetArchiveEntry(archive, index);
	unsigned char *out = NULL;
	WMArchiveStatus result;

	if (e == NULL || e->kind != WMArchiveEntryFile) {
		setStatus(status, WMArchiveErrorInvalid);
		return NULL;
	}
	if (e->encrypted) {
		setStatus(status, WMArchiveErrorUnsupported);
		return NULL;
	}
	if (e->size > SIZE_MAX - 1) {
		setStatus(status, WMArchiveErrorTooLarge);
		return NULL;
	}
	result = archive->backend->read(archive, index, prefix, &out, size);
	setStatus(status, result);
	return result == WMArchiveOK ? out : NULL;
}

unsigned char *WMReadArchiveEntry(WMArchive *archive, int index, size_t *size, WMArchiveStatus *status)
{
	return readEntry(archive, index, 0, size, status);
}

unsigned char *WMReadArchiveEntryPrefix(WMArchive *archive, int index, size_t count, size_t *size,
					WMArchiveStatus *status)
{
	if (count == 0) {
		setStatus(status, WMArchiveErrorInvalid);
		return NULL;
	}
	return readEntry(archive, index, count, size, status);
}

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

WMArchiveStatus W_ArchiveWrite(WMArchiveWriter *writer, const void *data, size_t size)
{
	if (writer->error != WMArchiveOK)
		return writer->error;
	if (size && fwrite(data, 1, size, writer->file) != size) {
		writer->error = WMArchiveErrorWrite;
		return writer->error;
	}
	writer->offset += size;
	return WMArchiveOK;
}

/* a new file beside path, named path.<process>.<n>, opened for writing; NULL when none can be made */
static FILE *createBeside(const char *path, char **temporaryPath)
{
	int attempt;

	for (attempt = 0; attempt < TEMPORARY_NAME_ATTEMPTS; attempt++) {
		char *name = QL_Strdupf("%s.%ld.%d", path, (long)getpid(), attempt);
		int fd = open(name, O_WRONLY | O_CREAT | O_EXCL, NEW_FILE_PERMISSIONS);

		if (fd >= 0) {
			FILE *f = fdopen(fd, "wb");

			if (f) {
				*temporaryPath = name;
				return f;
			}
			close(fd);
			unlink(name);
			QL_Free(name);
			return NULL;
		}
		QL_Free(name);
		if (errno != EEXIST)
			return NULL;
	}
	return NULL;
}

WMArchiveWriter *WMCreateArchiveWriter(const char *path, WMArchiveFormat format, const SXPlatform *platform,
				       WMArchiveStatus *status)
{
	const W_ArchiveBackend *backend = backendOf(format);
	WMArchiveWriter *writer;

	if (backend == NULL || path == NULL || *path == 0) {
		setStatus(status, WMArchiveErrorInvalid);
		return NULL;
	}
	if (!platformServes(backend, platform)) {
		setStatus(status, WMArchiveErrorUnsupported);
		return NULL;
	}
	writer = calloc(1, sizeof(WMArchiveWriter));
	if (writer == NULL) {
		setStatus(status, WMArchiveErrorNoMemory);
		return NULL;
	}
	writer->backend = backend;
	writer->platform = platform;
	writer->level = SXCompressDefault;
	writer->path = QL_Strdup(path);
	writer->file = createBeside(path, &writer->temporaryPath);
	if (writer->file == NULL) {
		QL_Free(writer->path);
		free(writer);
		setStatus(status, WMArchiveErrorWrite);
		return NULL;
	}
	setStatus(status, WMArchiveOK);
	return writer;
}

void WMSetArchiveWriterLevel(WMArchiveWriter *writer, SXCompressLevel level)
{
	writer->level = level;
}

static WMArchiveStatus addItem(WMArchiveWriter *writer, W_ArchiveItem *item)
{
	char *name;
	WMArchiveStatus result;

	if (writer->error != WMArchiveOK)
		return writer->error;
	if (item->name == NULL || *item->name == 0)
		return WMArchiveErrorInvalid;
	if (item->modified == (time_t)-1)
		item->modified = time(NULL);
	if (item->kind == WMArchiveEntryDirectory && item->name[strlen(item->name) - 1] != '/')
		name = QL_Strconcat(item->name, "/");
	else
		name = QL_Strdup(item->name);
	item->name = name;
	result = writer->backend->add(writer, item);
	QL_Free(name);
	if (result != WMArchiveOK && writer->error == WMArchiveOK)
		writer->error = result;
	return result;
}

WMArchiveStatus WMAddArchiveFile(WMArchiveWriter *writer, const char *name, const void *data, size_t size,
				 WMArchiveMethod method, time_t modified)
{
	W_ArchiveItem item;

	item.name = name;
	item.kind = WMArchiveEntryFile;
	item.data = data;
	item.size = size;
	item.method = method;
	item.modified = modified;
	item.mode = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;
	return addItem(writer, &item);
}

WMArchiveStatus WMAddArchiveDirectory(WMArchiveWriter *writer, const char *name, time_t modified)
{
	W_ArchiveItem item;

	item.name = name;
	item.kind = WMArchiveEntryDirectory;
	item.data = NULL;
	item.size = 0;
	item.method = WMArchiveStore;
	item.modified = modified;
	item.mode = S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH;
	return addItem(writer, &item);
}

static void freeWriter(WMArchiveWriter *writer)
{
	if (writer->backend->freeState)
		writer->backend->freeState(writer);
	QL_Free(writer->path);
	QL_Free(writer->temporaryPath);
	free(writer);
}

void WMCancelArchiveWriter(WMArchiveWriter *writer)
{
	if (writer == NULL)
		return;
	if (writer->file)
		fclose(writer->file);
	unlink(writer->temporaryPath);
	freeWriter(writer);
}

WMArchiveStatus WMFinishArchiveWriter(WMArchiveWriter *writer)
{
	WMArchiveStatus result = writer->error;
	struct stat old;

	if (result == WMArchiveOK)
		result = writer->backend->finish(writer);
	if (result == WMArchiveOK && (fflush(writer->file) != 0 || fsync(fileno(writer->file)) != 0))
		result = WMArchiveErrorWrite;
	if (result == WMArchiveOK && stat(writer->path, &old) == 0)
		fchmod(fileno(writer->file), old.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO));
	if (fclose(writer->file) != 0 && result == WMArchiveOK)
		result = WMArchiveErrorWrite;
	writer->file = NULL;
	if (result == WMArchiveOK && rename(writer->temporaryPath, writer->path) != 0)
		result = WMArchiveErrorWrite;
	if (result != WMArchiveOK)
		unlink(writer->temporaryPath);
	freeWriter(writer);
	return result;
}
