/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "keep.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// The file, little-endian: "arqPALM1", the model (and from bit 8 its ROM's version), its number of pages (more
// than its memory has when there was a card: a PalmWritten), the clock (8 bytes, as the machine has it), the host's
// time (8 bytes); for each page its packed size (0 for one of zeros only) and those bytes; and the CRC-32 of it all.
enum { HEAD = 32, MODEL = 8, COUNT = 12, CLOCK = 16, NOW = 24 };
static const char magic[8] = { 'a', 'r', 'q', 'P', 'A', 'L', 'M', '1' };

static void put(uint8_t* p, uint64_t v, int bytes) {
	for (int i = 0; i < bytes; i++) {
		p[i] = (uint8_t) (v >> 8 * i);
	}
}
static uint64_t get(const uint8_t* p, int bytes) {
	uint64_t v = 0;
	for (int i = bytes; i--;) {
		v = v << 8 | p[i];
	}
	return v;
}

// An m515's system once found half of its memory here, and clears one of another size than it has: those are told apart
static char edition(const struct Palm* palm) { return palm->model == PALM_M515 ? '2' : magic[7]; }

struct PalmKept palmKept(struct Palm* palm) {
	struct PalmKept kept = { palm->ram, palmModels[palm->model].ramSize, (uint8_t*) palm->card.written, palm->model | (uint32_t) palm->version << 8, edition(palm), { 0 } };
	dbClockGet(&palm->m.db, kept.clock);
	return kept;
}

enum { CARD_PAGES = DISK_KEPT / PALM_PAGE };
static unsigned pages(const struct PalmKept* kept) { return kept->ramSize / PALM_PAGE + (kept->written ? CARD_PAGES : 0); }

void palmKeepFree(struct PalmKeep* keep) {
	for (int i = 0; i < PALM_PAGES; i++) {
		free(keep->packed[i]);
	}
	memset(keep, 0, sizeof(*keep));
}

static bool empty(const uint8_t* page) { return !page[0] && !memcmp(page, page + 1, PALM_PAGE - 1); }

static void look(struct PalmKeep* keep, const struct PalmKept* kept, unsigned n) {
	unsigned const memory = kept->ramSize / PALM_PAGE;
	const uint8_t* const page = n < memory ? kept->ram + n * PALM_PAGE : kept->written + (n - memory) * PALM_PAGE;
	uint32_t const sum = (uint32_t) crc32(crc32(0, NULL, 0), page, PALM_PAGE);
	if (keep->known && sum == keep->sum[n]) {
		return;
	}
	uint8_t* packed = NULL;
	uLongf size = 0;
	if (!empty(page)) {
		size = compressBound(PALM_PAGE);
		packed = malloc(size);
		if (!packed || compress2(packed, &size, page, PALM_PAGE, 1) != Z_OK) {
			free(packed);
			keep->changed = true;   // (and stays so: tried again the next time round)
			keep->sum[n] = ~sum;
			return;
		}
		uint8_t* const less = realloc(packed, size);
		packed = less ? less : packed;
	}
	free(keep->packed[n]);
	keep->packed[n] = packed;
	keep->size[n] = (uint32_t) size;
	keep->sum[n] = sum;
	keep->changed = keep->unsaved = true;
}

bool palmKeepStep(struct PalmKeep* keep, const struct PalmKept* kept) {
	look(keep, kept, keep->at);
	if (++keep->at < pages(kept)) {
		return false;
	}
	// Any page may have changed after it was looked at. But if none had when it was, all of them are as they were
	// together just before the first of those changes.
	bool const together = keep->known && !keep->changed;
	keep->at = 0;
	keep->known = true;
	keep->changed = false;
	return together && keep->unsaved;
}

bool palmKeepAll(struct PalmKeep* keep, const struct PalmKept* kept) {
	for (unsigned n = 0; n < pages(kept); n++) {
		look(keep, kept, n);
	}
	keep->at = 0;
	keep->known = true;
	keep->changed = false;
	return keep->unsaved;
}

uint8_t* palmKeepFile(struct PalmKeep* keep, const struct PalmKept* kept, uint64_t now, size_t* size) {
	size_t all = HEAD + 4;
	for (unsigned n = 0; n < pages(kept); n++) {
		all += 4 + keep->size[n];
	}
	uint8_t* const data = calloc(1, all);
	if (!data) {
		return NULL;
	}
	memcpy(data, magic, sizeof(magic));
	data[7] = (uint8_t) kept->edition;
	put(data + MODEL, kept->machine, 4);
	put(data + COUNT, pages(kept), 4);
	memcpy(data + CLOCK, kept->clock, PALM_CLOCK);
	put(data + NOW, now, 8);
	uint8_t* p = data + HEAD;
	for (unsigned n = 0; n < pages(kept); n++) {
		put(p, keep->size[n], 4);
		if (keep->size[n]) {
			memcpy(p + 4, keep->packed[n], keep->size[n]);
		}
		p += 4 + keep->size[n];
	}
	put(p, crc32(crc32(0, NULL, 0), data, (uInt) (all - 4)), 4);
	keep->unsaved = false;
	*size = all;
	return data;
}

bool palmKeepTake(struct PalmKept* kept, const uint8_t* data, size_t size, uint64_t now, uint64_t* ago) {
	unsigned const memory = kept->ramSize / PALM_PAGE, count = size < HEAD ? 0 : (unsigned) get(data + COUNT, 4);
	if (size < HEAD + 4 || size > UINT32_MAX || memcmp(data, magic, sizeof(magic) - 1) || data[7] != (uint8_t) kept->edition ||
		get(data + MODEL, 4) != kept->machine || (count != memory && count != memory + CARD_PAGES) ||
		get(data + size - 4, 4) != crc32(crc32(0, NULL, 0), data, (uInt) (size - 4))) {
		return false;
	}
	uint8_t* const ram = calloc(count, PALM_PAGE);
	size_t at = HEAD;
	size_t const end = size - 4;
	bool good = ram != NULL;
	for (unsigned n = 0; good && n < count; n++) {
		size_t const packed = end - at >= 4 ? (size_t) get(data + at, 4) : SIZE_MAX;
		good = packed != SIZE_MAX && packed <= end - at - 4;
		if (good && packed) {
			uLongf length = PALM_PAGE;
			good = uncompress(ram + n * PALM_PAGE, &length, data + at + 4, (uLong) packed) == Z_OK && length == PALM_PAGE;
		}
		at += good ? 4 + packed : 0;
	}
	if (good) {
		uint64_t const then = get(data + NOW, 8);
		memcpy(kept->ram, ram, kept->ramSize);
		if (kept->written) {   // (one from before there was a card has nothing of it)
			memset(kept->written, 0, DISK_KEPT);
			if (count > memory) {
				memcpy(kept->written, ram + kept->ramSize, DISK_KEPT);
			}
		}
		memcpy(kept->clock, data + CLOCK, PALM_CLOCK);
		*ago = now > then ? now - then : 0;
	}
	free(ram);
	return good;
}

bool palmKeepRead(struct Palm* palm, const uint8_t* data, size_t size, uint64_t now) {
	struct PalmKept kept = palmKept(palm);
	uint64_t ago = 0;
	if (!palmKeepTake(&kept, data, size, now, &ago)) {
		return false;
	}
	palmDiskKept(&palm->card);
	palmForgetPlaces(palm);
	dbClockSet(&palm->m.db, kept.clock, ago);
	palmReset(palm);
	return true;
}

void palmLeave(struct Palm* palm) {
	struct PalmInput const before = palm->input;
	memset(&palm->input, 0, sizeof(palm->input));
	for (int frame = 0; frame < 180; frame++) {
		palm->input.pen = frame >= 4 && frame < 12;
		palm->input.penX = 14;
		palm->input.penY = PALM_HEIGHT + 15;
		palmRunFrame(palm);
	}
	palm->input = before;
}
