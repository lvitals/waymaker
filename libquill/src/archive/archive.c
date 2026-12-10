/*
 * archive.c -- the formats of archives behind one interface (QLArchive.h)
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
static const QL_ArchiveBackend *const backends[] = { &QL_TarBackend, &QL_SevenZipBackend, &QL_ZipBackend };
#define BACKEND_COUNT (sizeof(backends) / sizeof(backends[0]))

#define FIRST_ENTRY_CAPACITY 64
/* the permissions a new archive gets, less the umask: those of any file a program creates */
#define NEW_FILE_PERMISSIONS (S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH)
/* names tried for the file written beside the destination before giving up */
#define TEMPORARY_NAME_ATTEMPTS 100

const char *QLArchiveStatusString(QLArchiveStatus status)
{
	switch (status) {
	case QLArchiveOK:
		return N_("No error");
	case QLArchiveErrorOpen:
		return N_("The file cannot be opened");
	case QLArchiveErrorFormat:
		return N_("Not an archive of a known format");
	case QLArchiveErrorCorrupt:
		return N_("The archive is damaged");
	case QLArchiveErrorUnsupported:
		return N_("The archive uses a compression or encryption that cannot be read");
	case QLArchiveErrorTooLarge:
		return N_("The entry is too large");
	case QLArchiveErrorNoMemory:
		return N_("Not enough memory");
	case QLArchiveErrorWrite:
		return N_("The archive cannot be written");
	case QLArchiveErrorInvalid:
		return N_("Invalid argument");
	}
	return N_("Unknown error");
}

static const QL_ArchiveBackend *backendOf(QLArchiveFormat format)
{
	size_t i;

	for (i = 0; i < BACKEND_COUNT; i++)
		if (backends[i]->format == format)
			return backends[i];
	return NULL;
}

const char *QLArchiveFormatName(QLArchiveFormat format)
{
	const QL_ArchiveBackend *b = backendOf(format);

	return b ? b->name : NULL;
}

static void setStatus(QLArchiveStatus *status, QLArchiveStatus value)
{
	if (status)
		*status = value;
}

/* ------------------------------------------------------------------ */
/* Reading                                                            */
/* ------------------------------------------------------------------ */

static const QL_ArchiveBackend *detect(const unsigned char *data, size_t size)
{
	size_t i;

	for (i = 0; i < BACKEND_COUNT; i++)
		if (backends[i]->detect(data, size))
			return backends[i];
	return NULL;
}

int QLDetectArchiveData(const void *data, size_t size, QLArchiveFormat *format)
{
	const QL_ArchiveBackend *b = detect(data, size);

	if (b && format)
		*format = b->format;
	return b != NULL;
}

QLArchiveStatus QL_ArchiveAppend(QLArchive *archive, const QLArchiveEntry *entry, const QL_ArchiveLocation *location)
{
	QLArchiveEntry *e;
	char *name;

	if (archive->count == archive->capacity) {
		int capacity = archive->capacity ? archive->capacity * 2 : FIRST_ENTRY_CAPACITY;
		QLArchiveEntry *entries = realloc(archive->entries, (size_t)capacity * sizeof(*entries));
		QL_ArchiveLocation *locations;

		if (entries == NULL)
			return QLArchiveErrorNoMemory;
		archive->entries = entries;
		locations = realloc(archive->locations, (size_t)capacity * sizeof(*locations));
		if (locations == NULL)
			return QLArchiveErrorNoMemory;
		archive->locations = locations;
		archive->capacity = capacity;
	}
	name = strdup(entry->name);
	if (name == NULL)
		return QLArchiveErrorNoMemory;
	e = &archive->entries[archive->count];
	*e = *entry;
	e->name = name;
	archive->locations[archive->count++] = *location;
	return QLArchiveOK;
}

int QL_ArchiveHasRange(const QLArchive *archive, uint64_t offset, uint64_t length)
{
	return offset <= archive->size && length <= archive->size - offset;
}

unsigned char *QL_ArchiveCopy(const QLArchive *archive, uint64_t offset, size_t length)
{
	unsigned char *copy = malloc(length ? length : 1);

	if (copy)
		memcpy(copy, archive->data + offset, length);
	return copy;
}

/* the platform has the CRC-32 a format that keeps checksums needs */
static int platformServes(const QL_ArchiveBackend *backend, const SXPlatform *platform)
{
	return !backend->checksummed || (platform && platform->crc32);
}

static QLArchive *openData(const unsigned char *data, size_t size, void *mapping, const SXPlatform *platform,
			   QLArchiveStatus *status)
{
	const QL_ArchiveBackend *backend = detect(data, size);
	QLArchive *archive;
	QLArchiveStatus result;

	if (backend == NULL) {
		setStatus(status, QLArchiveErrorFormat);
		return NULL;
	}
	if (!platformServes(backend, platform)) {
		setStatus(status, QLArchiveErrorUnsupported);
		return NULL;
	}
	archive = calloc(1, sizeof(QLArchive));
	if (archive == NULL) {
		setStatus(status, QLArchiveErrorNoMemory);
		return NULL;
	}
	archive->backend = backend;
	archive->data = data;
	archive->size = size;
	archive->mapping = mapping;
	archive->mappingSize = mapping ? size : 0;
	archive->platform = platform;
	result = backend->list(archive);
	if (result != QLArchiveOK) {
		QLCloseArchive(archive);
		setStatus(status, result);
		return NULL;
	}
	setStatus(status, QLArchiveOK);
	return archive;
}

QLArchive *QLOpenArchiveData(const void *data, size_t size, const SXPlatform *platform, QLArchiveStatus *status)
{
	return openData(data, size, NULL, platform, status);
}

QLArchive *QLOpenArchive(const char *path, const SXPlatform *platform, QLArchiveStatus *status)
{
	struct stat st;
	void *mapping;
	QLArchive *archive;
	int fd = open(path, O_RDONLY);

	if (fd < 0) {
		setStatus(status, QLArchiveErrorOpen);
		return NULL;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		setStatus(status, QLArchiveErrorOpen);
		return NULL;
	}
	if ((uint64_t)st.st_size > SIZE_MAX) {
		close(fd);
		setStatus(status, QLArchiveErrorTooLarge);
		return NULL;
	}
	if (st.st_size == 0) {
		close(fd);
		setStatus(status, QLArchiveErrorFormat);
		return NULL;
	}
	mapping = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);	/* the mapping keeps the file */
	if (mapping == MAP_FAILED) {
		setStatus(status, QLArchiveErrorOpen);
		return NULL;
	}
	archive = openData(mapping, (size_t)st.st_size, mapping, platform, status);
	if (archive == NULL)
		munmap(mapping, (size_t)st.st_size);
	return archive;
}

void QLCloseArchive(QLArchive *archive)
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

QLArchiveFormat QLGetArchiveFormat(QLArchive *archive)
{
	return archive->backend->format;
}

int QLArchiveEntryCount(QLArchive *archive)
{
	return archive->count;
}

const QLArchiveEntry *QLGetArchiveEntry(QLArchive *archive, int index)
{
	if (index < 0 || index >= archive->count)
		return NULL;
	return &archive->entries[index];
}

int QLFindArchiveEntry(QLArchive *archive, const char *name)
{
	int i;

	for (i = 0; i < archive->count; i++)
		if (strcmp(archive->entries[i].name, name) == 0)
			return i;
	return -1;
}

static unsigned char *readEntry(QLArchive *archive, int index, size_t prefix, size_t *size, QLArchiveStatus *status)
{
	const QLArchiveEntry *e = QLGetArchiveEntry(archive, index);
	unsigned char *out = NULL;
	QLArchiveStatus result;

	if (e == NULL || e->kind != QLArchiveEntryFile) {
		setStatus(status, QLArchiveErrorInvalid);
		return NULL;
	}
	if (e->encrypted) {
		setStatus(status, QLArchiveErrorUnsupported);
		return NULL;
	}
	if (e->size > SIZE_MAX - 1) {
		setStatus(status, QLArchiveErrorTooLarge);
		return NULL;
	}
	result = archive->backend->read(archive, index, prefix, &out, size);
	setStatus(status, result);
	return result == QLArchiveOK ? out : NULL;
}

unsigned char *QLReadArchiveEntry(QLArchive *archive, int index, size_t *size, QLArchiveStatus *status)
{
	return readEntry(archive, index, 0, size, status);
}

unsigned char *QLReadArchiveEntryPrefix(QLArchive *archive, int index, size_t count, size_t *size,
					QLArchiveStatus *status)
{
	if (count == 0) {
		setStatus(status, QLArchiveErrorInvalid);
		return NULL;
	}
	return readEntry(archive, index, count, size, status);
}

/* ------------------------------------------------------------------ */
/* Writing                                                            */
/* ------------------------------------------------------------------ */

QLArchiveStatus QL_ArchiveWrite(QLArchiveWriter *writer, const void *data, size_t size)
{
	if (writer->error != QLArchiveOK)
		return writer->error;
	if (size && fwrite(data, 1, size, writer->file) != size) {
		writer->error = QLArchiveErrorWrite;
		return writer->error;
	}
	writer->offset += size;
	return QLArchiveOK;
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

QLArchiveWriter *QLCreateArchiveWriter(const char *path, QLArchiveFormat format, const SXPlatform *platform,
				       QLArchiveStatus *status)
{
	const QL_ArchiveBackend *backend = backendOf(format);
	QLArchiveWriter *writer;

	if (backend == NULL || path == NULL || *path == 0) {
		setStatus(status, QLArchiveErrorInvalid);
		return NULL;
	}
	if (!platformServes(backend, platform)) {
		setStatus(status, QLArchiveErrorUnsupported);
		return NULL;
	}
	writer = calloc(1, sizeof(QLArchiveWriter));
	if (writer == NULL) {
		setStatus(status, QLArchiveErrorNoMemory);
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
		setStatus(status, QLArchiveErrorWrite);
		return NULL;
	}
	setStatus(status, QLArchiveOK);
	return writer;
}

void QLSetArchiveWriterLevel(QLArchiveWriter *writer, SXCompressLevel level)
{
	writer->level = level;
}

static QLArchiveStatus addItem(QLArchiveWriter *writer, QL_ArchiveItem *item)
{
	char *name;
	QLArchiveStatus result;

	if (writer->error != QLArchiveOK)
		return writer->error;
	if (item->name == NULL || *item->name == 0)
		return QLArchiveErrorInvalid;
	if (item->modified == (time_t)-1)
		item->modified = time(NULL);
	if (item->kind == QLArchiveEntryDirectory && item->name[strlen(item->name) - 1] != '/')
		name = QL_Strconcat(item->name, "/");
	else
		name = QL_Strdup(item->name);
	item->name = name;
	result = writer->backend->add(writer, item);
	QL_Free(name);
	if (result != QLArchiveOK && writer->error == QLArchiveOK)
		writer->error = result;
	return result;
}

QLArchiveStatus QLAddArchiveFile(QLArchiveWriter *writer, const char *name, const void *data, size_t size,
				 QLArchiveMethod method, time_t modified)
{
	QL_ArchiveItem item;

	item.name = name;
	item.kind = QLArchiveEntryFile;
	item.data = data;
	item.size = size;
	item.method = method;
	item.modified = modified;
	item.mode = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;
	return addItem(writer, &item);
}

QLArchiveStatus QLAddArchiveDirectory(QLArchiveWriter *writer, const char *name, time_t modified)
{
	QL_ArchiveItem item;

	item.name = name;
	item.kind = QLArchiveEntryDirectory;
	item.data = NULL;
	item.size = 0;
	item.method = QLArchiveStore;
	item.modified = modified;
	item.mode = S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH;
	return addItem(writer, &item);
}

static void freeWriter(QLArchiveWriter *writer)
{
	if (writer->backend->freeState)
		writer->backend->freeState(writer);
	QL_Free(writer->path);
	QL_Free(writer->temporaryPath);
	free(writer);
}

void QLCancelArchiveWriter(QLArchiveWriter *writer)
{
	if (writer == NULL)
		return;
	if (writer->file)
		fclose(writer->file);
	unlink(writer->temporaryPath);
	freeWriter(writer);
}

QLArchiveStatus QLFinishArchiveWriter(QLArchiveWriter *writer)
{
	QLArchiveStatus result = writer->error;
	struct stat old;

	if (result == QLArchiveOK)
		result = writer->backend->finish(writer);
	if (result == QLArchiveOK && (fflush(writer->file) != 0 || fsync(fileno(writer->file)) != 0))
		result = QLArchiveErrorWrite;
	if (result == QLArchiveOK && stat(writer->path, &old) == 0)
		fchmod(fileno(writer->file), old.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO));
	if (fclose(writer->file) != 0 && result == QLArchiveOK)
		result = QLArchiveErrorWrite;
	writer->file = NULL;
	if (result == QLArchiveOK && rename(writer->temporaryPath, writer->path) != 0)
		result = QLArchiveErrorWrite;
	if (result != QLArchiveOK)
		unlink(writer->temporaryPath);
	freeWriter(writer);
	return result;
}
