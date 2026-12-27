/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// filefuzz <seconds> <file> ...: damages .prc, .pdb, .zip and memory (.ram) files in many ways and reads them. Built with
// the address and undefined-behaviour checkers, it stops at the first wrong access. No system ROM is needed.
#include "palm/card.h"
#include "palm/disk.h"
#include "palm/keep.h"
#include "palm/palm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

static struct Palm palm;
static uint32_t dice = 1;
static uint32_t roll(uint32_t sides) {
	dice ^= dice << 13, dice ^= dice >> 17, dice ^= dice << 5;
	return dice % sides;
}

static uint32_t touch(const uint8_t* p, size_t size) {
	uint32_t sum = 0;
	for (size_t i = 0; i < size; i++) {
		sum += p[i];
	}
	return sum;
}

static unsigned long databases, items, memories, cards;
static volatile uint32_t sink;

// A card, written to here and there, with what was written damaged and taken in again as a state or a kept memory is
static void useCard(const uint8_t* image, size_t size) {
	static struct PalmWritten kept;
	struct PalmDisk disk = { 0 };
	if (!palmDiskOpen(&disk, image, size)) {
		return;
	}
	cards++;
	uint8_t block[DISK_BLOCK];
	for (int round = 0; round < 3; round++) {
		for (uint32_t n = roll(40); n--;) {
			memset(block, (int) roll(256), sizeof(block));
			palmDiskWrite(&disk, roll(8) ? roll(disk.blocks) : roll(0xffffffff), block);
		}
		palmDiskErase(&disk, roll(disk.blocks), roll(disk.blocks) >> roll(16));
		palmDiskSave(&disk, (uint8_t*) &kept, roll(2));
		uint32_t* const words = (uint32_t*) &kept;
		for (uint32_t n = roll(6); n--;) {
			words[roll(3) ? 1 + roll(15) : (DISK_HEAD + DISK_BLOCK) / 4 + roll(64)] = roll(2) ? roll(0xffffffff) : roll(DISK_WRITTEN + 2);
		}
		if (roll(2)) {
			palmDiskLoad(&disk, (const uint8_t*) &kept);
		} else {
			memcpy(disk.written, &kept, sizeof(kept));
			palmDiskKept(&disk);
		}
		for (uint32_t n = 200; n--;) {
			const uint8_t* const b = palmDiskBlock(&disk, roll(disk.blocks + 2));
			sink += b ? touch(b, DISK_BLOCK) : 0;
		}
	}
	palmDiskClose(&disk);
}

static void readAll(const uint8_t* data, size_t size) {
	struct PalmFiles files;
	palmFilesRead(&files, data, size);
	for (int i = 0; i < files.count; i++, databases++) {
		const struct PalmDatabase* const d = &files.of[i];
		struct PalmItem item;
		sink += touch(d->data, 78);
		item = palmDatabaseInfo(d);
		sink += touch(item.data, item.size);
		for (unsigned n = 0; n < d->items; n++, items++) {
			if (palmDatabaseItem(d, n, &item)) {
				sink += touch(item.data, item.size);
			}
		}
	}
	palmFilesMakeCard(&files);
	if (files.card) {
		useCard(files.card, files.cardSize);
	}
	palmFilesFree(&files);
}

int main(int argc, char** argv) {
	time_t const end = time(NULL) + (argc > 1 ? atoi(argv[1]) : 1);
	unsigned long tries = 0;
	palmPower(&palm);
	do {
		for (int a = 2; a < argc; a++, tries++) {
			FILE* const f = fopen(argv[a], "rb");
			if (!f) {
				continue;
			}
			static uint8_t whole[4 << 20];
			size_t size = fread(whole, 1, sizeof(whole), f);
			fclose(f);
			bool const memory = size > 8 && !memcmp(whole, "arqPALM1", 8);
			// The start and the end are where a file's lists are
			for (uint32_t n = tries < (unsigned long) argc ? 0 : 1 + roll(12); size && n--;) {
				size_t const at = roll(3) == 0 ? roll((uint32_t) size) : roll(2) ? roll(size < 300 ? (uint32_t) size : 300) : size - 1 - roll(size < 200 ? (uint32_t) size : 200);
				whole[at] = roll(3) ? (uint8_t) roll(256) : roll(2) ? 0xff : 0;
			}
			size = size && !roll(8) ? roll((uint32_t) size) : size;
			uint8_t* const exact = malloc(size ? size : 1);   // (so the checker knows where it ends)
			memcpy(exact, whole, size);
			if (memory && size > 4) {
				uint32_t const sum = (uint32_t) crc32(crc32(0, NULL, 0), exact, (uInt) (size - 4));
				for (int i = 0; i < 4; i++) {
					exact[size - 4 + (size_t) i] = (uint8_t) (sum >> 8 * i);
				}
				memories += palmKeepRead(&palm, exact, size, roll(0xffffffff));
			} else {
				readAll(exact, size);
			}
			free(exact);
		}
	} while (time(NULL) < end);
	printf("%lu files, %lu databases, %lu items, %lu memories, %lu cards read\n", tries, databases, items, memories, cards);
	return 0;
}
