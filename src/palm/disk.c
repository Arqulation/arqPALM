/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "disk.h"

#include "card.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

_Static_assert(sizeof(struct PalmWritten) == DISK_KEPT && offsetof(struct PalmWritten, block) == DISK_HEAD, "as it is in files");

// The image by its size, its start, where its tables are, and a block here and there: all of a large one takes too long
static uint32_t contents(const uint8_t* image, size_t size) {
	enum { START = 256 << 10, STEP = 128 * DISK_BLOCK };
	uint8_t const length[4] = { (uint8_t) size, (uint8_t) (size >> 8), (uint8_t) (size >> 16), (uint8_t) (size >> 24) };
	uLong sum = crc32(crc32(0, NULL, 0), length, 4);
	sum = crc32(sum, image, (uInt) (size < START ? size : START));
	for (size_t at = START; at + DISK_BLOCK <= size; at += STEP) {
		sum = crc32(sum, image + at, DISK_BLOCK);
	}
	return (uint32_t) sum;
}

bool palmDiskOpen(struct PalmDisk* disk, const uint8_t* image, size_t size) {
	palmDiskClose(disk);
	uint32_t const blocks = image ? palmCardBlocks(image, size) : 0;
	if (!blocks) {
		return false;
	}
	disk->written = calloc(1, sizeof(*disk->written));
	disk->place = calloc(blocks, sizeof(*disk->place));
	if (!disk->written || !disk->place) {
		palmDiskClose(disk);
		return false;
	}
	disk->image = image;
	disk->size = size;
	disk->blocks = blocks;
	disk->base = disk->written->base = contents(image, size);
	return true;
}

void palmDiskClose(struct PalmDisk* disk) {
	free(disk->written);
	free(disk->place);
	memset(disk, 0, sizeof(*disk));
}

const uint8_t* palmDiskBlock(const struct PalmDisk* disk, uint32_t block) {
	if (block >= disk->blocks) {
		return NULL;
	}
	if (disk->place[block]) {
		return disk->written->data[disk->place[block] - 1];
	}
	size_t const at = (size_t) block * DISK_BLOCK;
	return at + DISK_BLOCK <= disk->size ? disk->image + at : NULL;
}

bool palmDiskWrite(struct PalmDisk* disk, uint32_t block, const uint8_t* data) {
	static const uint8_t zeros[DISK_BLOCK];
	if (block >= disk->blocks) {
		return false;
	}
	const uint8_t* const now = palmDiskBlock(disk, block);
	if (!memcmp(now ? now : zeros, data, DISK_BLOCK)) {
		return true;
	}
	struct PalmWritten* const w = disk->written;
	if (!disk->place[block]) {
		if (w->count == DISK_WRITTEN) {
			return false;
		}
		w->number[w->count++] = block;
		disk->place[block] = (uint16_t) w->count;
	}
	memcpy(w->data[disk->place[block] - 1], data, DISK_BLOCK);
	return true;
}

bool palmDiskErase(struct PalmDisk* disk, uint32_t from, uint32_t to) {
	static const uint8_t zeros[DISK_BLOCK];
	bool good = true;
	for (uint32_t block = from; good && block <= to && block < disk->blocks; ++block) {
		good = palmDiskWrite(disk, block, zeros);
	}
	return good;
}

void palmDiskTake(struct PalmDisk* disk, uint32_t address, enum PalmTaking taking) {
	struct PalmWritten* const w = disk->written;
	w->address = address;
	w->taking = (uint8_t) taking;
	w->taken = 0;
	w->got = 0;
	w->begun = 0;
}

void palmDiskStop(struct PalmDisk* disk) {
	if (disk->written) {
		disk->written->taking = DISK_IDLE;
		disk->written->got = disk->written->begun = 0;
	}
}

size_t palmDiskStateSize(const struct PalmDisk* disk) { return disk->blocks ? sizeof(*disk->written) : 0; }

enum { FIXED = DISK_HEAD + DISK_BLOCK };

void palmDiskSave(const struct PalmDisk* disk, uint8_t* out, bool quick) {
	const struct PalmWritten* const w = disk->written;
	if (!disk->blocks) {
		return;
	}
	if (!quick) {
		memcpy(out, w, sizeof(*w));
		return;
	}
	memcpy(out, w, FIXED);
	memcpy(out + offsetof(struct PalmWritten, number), w->number, w->count * sizeof(w->number[0]));
	memcpy(out + offsetof(struct PalmWritten, data), w->data, (size_t) w->count * DISK_BLOCK);
}

bool palmDiskFits(const struct PalmDisk* disk, const uint8_t* in) {
	uint32_t base;
	memcpy(&base, in, sizeof(base));
	return !disk->blocks || base == disk->base;
}

static void forget(struct PalmDisk* disk) {
	for (uint32_t i = 0; i < disk->written->count; ++i) {
		disk->place[disk->written->number[i]] = 0;
	}
}

// What it says of itself in range, whatever a made-up state or file has there, and each block's place
static void loaded(struct PalmDisk* disk) {
	struct PalmWritten* const w = disk->written;
	w->count = w->count > DISK_WRITTEN ? 0 : w->count;
	for (uint32_t i = 0; i < w->count; ++i) {
		w->number[i] = w->number[i] < disk->blocks ? w->number[i] : 0;
		disk->place[w->number[i]] = (uint16_t) (i + 1);
	}
	w->taking = w->taking > DISK_MANY ? DISK_IDLE : w->taking;
	w->got = w->got > DISK_BLOCK + 2 ? 0 : w->got;
}

void palmDiskLoad(struct PalmDisk* disk, const uint8_t* in) {
	struct PalmWritten* const w = disk->written;
	if (!disk->blocks) {
		return;
	}
	uint32_t const before = w->count;
	uint32_t count;
	memcpy(&count, in + offsetof(struct PalmWritten, count), sizeof(count));
	count = count > DISK_WRITTEN ? 0 : count;
	forget(disk);
	memcpy(w, in, FIXED);
	memcpy(w->number, in + offsetof(struct PalmWritten, number), count * sizeof(w->number[0]));
	memcpy(w->data, in + offsetof(struct PalmWritten, data), (size_t) count * DISK_BLOCK);
	if (before > count) {   // (so that the same card always makes the same state)
		memset(w->number + count, 0, (before - count) * sizeof(w->number[0]));
		memset(w->data + count, 0, (size_t) (before - count) * DISK_BLOCK);
	}
	loaded(disk);
}

void palmDiskKept(struct PalmDisk* disk) {
	struct PalmWritten* const w = disk->written;
	if (!disk->blocks) {
		return;
	}
	memset(disk->place, 0, disk->blocks * sizeof(*disk->place));
	if (w->base != disk->base) {
		disk->lost = w->count;
		memset(w, 0, sizeof(*w));
		w->base = disk->base;
	}
	loaded(disk);
	palmDiskStop(disk);
}
