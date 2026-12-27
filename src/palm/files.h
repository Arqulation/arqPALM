/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_FILES_H
#define ARQ_PALM_FILES_H

// A game's files: databases as .prc and .pdb files have them, alone or in a zip.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct PalmDatabase {
	uint8_t* data;
	size_t size;
	unsigned items;    // records or resources
	bool resources;
};

enum { PALM_FILES_MOST = 64 };
// One that is none of the system's: of use only on a card
struct PalmLoose {
	char* name;        // with its folders
	uint8_t* data;
	uint32_t size;
};
struct PalmFiles {
	struct PalmDatabase of[PALM_FILES_MOST];
	int count;
	int program;       // the one to start, or -1
	uint8_t* card;     // or an image of a whole memory card
	size_t cardSize;
	struct PalmLoose* loose;
	int looseCount;
};

// Every database in a file or a zip, and a card's image; false when there is nothing
bool palmFilesRead(struct PalmFiles* files, const uint8_t* data, size_t size);
// Those of another file of the same game, after them
void palmFilesAdd(struct PalmFiles* files, const uint8_t* data, size_t size);
void palmFilesFree(struct PalmFiles* files);
void palmFilesDropLoose(struct PalmFiles* files);
// A card with the loose ones where a Zodiac's program looks for them, unless there are none or a card is there already (makecard.c)
void palmFilesMakeCard(struct PalmFiles* files);

// One record or resource: where its data is, and its size
struct PalmItem {
	const uint8_t* data;
	uint32_t size;
	uint32_t type;     // a resource's
	uint16_t id;
	uint8_t attributes;   // a record's
	uint32_t unique;
};
bool palmDatabaseItem(const struct PalmDatabase* d, unsigned index, struct PalmItem* item);
// What the database keeps for its program besides the records
struct PalmItem palmDatabaseInfo(const struct PalmDatabase* d);

static inline uint16_t palmHalf(const uint8_t* p) { return (uint16_t) (p[0] << 8 | p[1]); }
static inline uint32_t palmLong(const uint8_t* p) { return (uint32_t) palmHalf(p) << 16 | palmHalf(p + 2); }

#endif
