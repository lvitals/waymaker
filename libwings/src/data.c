/*
 * data.c -- WMData, reference counted byte buffer
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wutilP.h"

#include <string.h>

struct W_Data {
	unsigned length;
	unsigned capacity;
	unsigned growth;
	unsigned char *bytes;
	unsigned format;
	int retainCount;
};

WMData *WMCreateDataWithCapacity(unsigned capacity)
{
	WMData *data = wmalloc(sizeof(WMData));

	data->capacity = capacity ? capacity : 1;
	data->growth = data->capacity / 2 > 0 ? data->capacity / 2 : 1;
	data->bytes = wmalloc(data->capacity);
	data->retainCount = 1;
	return data;
}

WMData *WMCreateDataWithLength(unsigned length)
{
	WMData *data = WMCreateDataWithCapacity(length);

	data->length = length;
	return data;
}

WMData *WMCreateDataWithBytes(const void *bytes, unsigned length)
{
	WMData *data = WMCreateDataWithCapacity(length);

	if (length)
		memcpy(data->bytes, bytes, length);
	data->length = length;
	return data;
}

WMData *WMCreateDataWithData(WMData *other)
{
	WMData *data = WMCreateDataWithBytes(other->bytes, other->length);

	data->format = other->format;
	return data;
}

WMData *WMRetainData(WMData *data)
{
	data->retainCount++;
	return data;
}

void WMReleaseData(WMData *data)
{
	if (data == NULL)
		return;
	if (--data->retainCount > 0)
		return;
	wfree(data->bytes);
	wfree(data);
}

const void *WMDataBytes(WMData *data)
{
	return data->bytes;
}

void *WMGetDataBytesMutable(WMData *data)
{
	return data->bytes;
}

void WMGetDataBytes(WMData *data, void *buffer)
{
	memcpy(buffer, data->bytes, data->length);
}

void WMGetDataBytesWithLength(WMData *data, void *buffer, unsigned length)
{
	memcpy(buffer, data->bytes, WMIN(length, data->length));
}

static Bool clampRange(WMData *data, WMRange *range)
{
	if (range->position < 0 || range->count < 0 || (unsigned)range->position > data->length)
		return False;
	if ((unsigned)(range->position + range->count) > data->length)
		range->count = (int)data->length - range->position;
	return True;
}

void WMGetDataBytesWithRange(WMData *data, void *buffer, WMRange range)
{
	if (!clampRange(data, &range))
		return;
	memcpy(buffer, data->bytes + range.position, (size_t)range.count);
}

WMData *WMGetSubdataWithRange(WMData *data, WMRange range)
{
	if (!clampRange(data, &range))
		return WMCreateDataWithCapacity(0);
	return WMCreateDataWithBytes(data->bytes + range.position, (unsigned)range.count);
}

Bool WMIsDataEqualToData(WMData *data, WMData *other)
{
	if (data->length != other->length)
		return False;
	return memcmp(data->bytes, other->bytes, data->length) == 0;
}

unsigned WMGetDataLength(WMData *data)
{
	return data->length;
}

static void reserve(WMData *data, unsigned needed)
{
	if (needed <= data->capacity)
		return;
	while (data->capacity < needed) {
		data->capacity += data->growth;
		data->growth = data->capacity / 2 > data->growth ? data->capacity / 2 : data->growth;
	}
	data->bytes = wrealloc(data->bytes, data->capacity);
}

void WMSetDataLength(WMData *data, unsigned length)
{
	reserve(data, length);
	if (length > data->length)
		memset(data->bytes + data->length, 0, length - data->length);
	data->length = length;
}

void WMAppendDataBytes(WMData *data, const void *bytes, unsigned length)
{
	reserve(data, data->length + length);
	memcpy(data->bytes + data->length, bytes, length);
	data->length += length;
}

void WMAppendData(WMData *data, WMData *other)
{
	if (other->length > 0)
		WMAppendDataBytes(data, other->bytes, other->length);
}

void WMReplaceDataBytesInRange(WMData *data, WMRange range, const void *bytes)
{
	if (!clampRange(data, &range))
		return;
	memcpy(data->bytes + range.position, bytes, (size_t)range.count);
}

void WMResetDataBytesInRange(WMData *data, WMRange range)
{
	if (!clampRange(data, &range))
		return;
	memset(data->bytes + range.position, 0, (size_t)range.count);
}

void WMSetData(WMData *data, WMData *other)
{
	reserve(data, other->length);
	memcpy(data->bytes, other->bytes, other->length);
	data->length = other->length;
}

void WMSetDataFormat(WMData *data, unsigned format)
{
	data->format = format;
}

unsigned WMGetDataFormat(WMData *data)
{
	return data->format;
}
