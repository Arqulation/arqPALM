/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The files, from "Palm File Format Specification": a header of 78 bytes, a list of the records (8 bytes each) or the
// resources (10 bytes), and their data in the list's order. Nothing a file says is believed before it is checked.
#include "files.h"
#include "card.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum { HEADER = 78, ATTRIBUTES = 32, INFO = 52, SORT = 56, TYPE = 60, ITEMS = 76 };
enum { BIGGEST = 64 << 20 };   // more than any machine's memory

static uint32_t itemOffset(const struct PalmDatabase* d, unsigned index) {
	return palmLong(d->data + HEADER + (d->resources ? index * 10 + 6 : index * 8));
}

// Whether it is a database, all of its list and data in the file
static bool understand(struct PalmDatabase* d) {
	if (d->size < HEADER || !d->data[0] || !memchr(d->data, 0, 32)) {
		return false;
	}
	d->resources = palmHalf(d->data + ATTRIBUTES) & 1;
	d->items = palmHalf(d->data + ITEMS);
	size_t const list = HEADER + (size_t) d->items * (d->resources ? 10 : 8);
	if (list > d->size) {
		return false;
	}
	uint32_t before = (uint32_t) list;
	for (unsigned i = 0; i < d->items; i++) {
		uint32_t const at = itemOffset(d, i);
		if (at < before || at > d->size) {
			return false;
		}
		before = at;
	}
	return true;
}

bool palmDatabaseItem(const struct PalmDatabase* d, unsigned index, struct PalmItem* item) {
	if (index >= d->items) {
		return false;
	}
	memset(item, 0, sizeof(*item));
	uint32_t const at = itemOffset(d, index);
	item->data = d->data + at;
	item->size = (index + 1 < d->items ? itemOffset(d, index + 1) : (uint32_t) d->size) - at;
	const uint8_t* const entry = d->data + HEADER + index * (d->resources ? 10 : 8);
	if (d->resources) {
		item->type = palmLong(entry);
		item->id = palmHalf(entry + 4);
	} else {
		item->attributes = entry[4];
		item->unique = palmLong(entry + 4) & 0xffffff;
	}
	return true;
}

struct PalmItem palmDatabaseInfo(const struct PalmDatabase* d) {
	struct PalmItem item;
	memset(&item, 0, sizeof(item));
	uint32_t const at = palmLong(d->data + INFO), sort = palmLong(d->data + SORT);
	uint32_t const end = sort > at ? sort : d->items ? itemOffset(d, 0) : (uint32_t) d->size;
	if (at >= HEADER && at < end && end <= d->size) {
		item.data = d->data + at;
		item.size = end - at;
	}
	return item;
}

static void take(struct PalmFiles* files, uint8_t* data, size_t size) {
	struct PalmDatabase d = { data, size, 0, false };
	if (data && !files->card && palmCardBlocks(data, size)) {
		files->card = data;
		files->cardSize = size;
		return;
	}
	if (!data || files->count == PALM_FILES_MOST || !understand(&d)) {
		free(data);
		return;
	}
	if (files->program < 0 && d.resources && !memcmp(data + TYPE, "appl", 4)) {
		files->program = files->count;
	}
	files->of[files->count++] = d;
}

// --- Zips

static uint32_t little(const uint8_t* p, int bytes) {
	uint32_t v = 0;
	while (bytes--) {
		v = v << 8 | p[bytes];
	}
	return v;
}

static uint8_t* unpack(const uint8_t* data, size_t size, const uint8_t* entry) {
	uint32_t const method = little(entry + 10, 2), packed = little(entry + 20, 4), whole = little(entry + 24, 4), at = little(entry + 42, 4);
	if ((little(entry + 8, 2) & 1) || at > size || size - at < 30 || little(data + at, 4) != 0x04034b50 || whole > BIGGEST || !whole) {
		return NULL;
	}
	size_t const start = (size_t) at + 30 + little(data + at + 26, 2) + little(data + at + 28, 2);
	if (start > size || size - start < packed) {
		return NULL;
	}
	uint8_t* const out = malloc(whole);
	bool good = false;
	if (out && method == 0 && packed == whole) {
		memcpy(out, data + start, whole);
		good = true;
	} else if (out && method == 8) {
		z_stream stream;
		memset(&stream, 0, sizeof(stream));
		if (inflateInit2(&stream, -MAX_WBITS) == Z_OK) {
			stream.next_in = (Bytef*) (uintptr_t) (data + start);
			stream.avail_in = packed;
			stream.next_out = out;
			stream.avail_out = whole;
			good = inflate(&stream, Z_FINISH) == Z_STREAM_END && stream.total_out == whole;
			inflateEnd(&stream);
		}
	}
	if (!good || crc32(0, out, whole) != little(entry + 16, 4)) {
		free(out);
		return NULL;
	}
	return out;
}

static void readZip(struct PalmFiles* files, const uint8_t* data, size_t size) {
	enum { END = 22, ENTRY = 46 };
	size_t end = size - END;
	while (little(data + end, 4) != 0x06054b50) {
		if (!end || size - end > END + 0xffff) {
			return;
		}
		end--;
	}
	size_t at = little(data + end + 16, 4);
	for (uint32_t left = little(data + end + 10, 2); left; left--) {
		if (at > size || size - at < ENTRY || little(data + at, 4) != 0x02014b50) {
			return;
		}
		// (Not by its name's ending: some have none, or another)
		take(files, unpack(data, size, data + at), little(data + at + 24, 4));
		at += ENTRY + little(data + at + 28, 2) + little(data + at + 30, 2) + little(data + at + 32, 2);
	}
}

bool palmFilesRead(struct PalmFiles* files, const uint8_t* data, size_t size) {
	memset(files, 0, sizeof(*files));
	files->program = -1;
	palmFilesAdd(files, data, size);
	return files->count > 0 || files->card;
}

void palmFilesAdd(struct PalmFiles* files, const uint8_t* data, size_t size) {
	if (size > 22 && !memcmp(data, "PK\3\4", 4)) {
		readZip(files, data, size);
	} else if (size && size <= BIGGEST) {
		uint8_t* const copy = malloc(size);
		if (copy) {
			memcpy(copy, data, size);
		}
		take(files, copy, size);
	}
}

void palmFilesFree(struct PalmFiles* files) {
	free(files->card);
	for (int i = 0; i < files->count; i++) {
		free(files->of[i].data);
	}
	files->count = 0;
	files->program = -1;
}
