/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_DISK_H
#define ARQ_PALM_DISK_H

// What a memory card holds: an image that is never changed, and over it the blocks written since. Those are kept with the
// machine's memory and in its states, so a card is always as the memory knows it, and the user's file stays as it is.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// As many blocks can be written as fill 4 MB with what tells them apart
enum { DISK_BLOCK = 512, DISK_WRITTEN = 8000, DISK_KEPT = 4 << 20, DISK_HEAD = 64 };
enum PalmTaking { DISK_IDLE, DISK_ONE, DISK_MANY };

struct PalmWritten {
	uint32_t base;            // the image they are over, by its contents
	uint32_t count;
	// A block on its way to the card
	uint32_t address;
	uint32_t taken;           // how many since the command
	uint32_t eraseFrom, eraseTo;
	uint16_t got;
	uint8_t taking;           // enum PalmTaking
	uint8_t begun;            // past the token before it, on a serial unit
	uint8_t unused[DISK_HEAD - 28];
	uint8_t block[DISK_BLOCK];
	uint32_t number[DISK_WRITTEN];
	uint8_t data[DISK_WRITTEN][DISK_BLOCK];
	uint8_t rest[DISK_KEPT - DISK_HEAD - DISK_BLOCK - DISK_WRITTEN * (4 + DISK_BLOCK)];
};

struct PalmDisk {
	const uint8_t* image;     // the caller's
	size_t size;
	uint32_t blocks;          // 0: there is no card
	uint32_t base;
	bool lost;                // what a file had was written to another card, and left out
	struct PalmWritten* written;
	uint16_t* place;          // for each block, where in written it is, and 1 more; 0 when it isn't
};

// False when it isn't a card's image, or without memory: there is no card then
bool palmDiskOpen(struct PalmDisk* disk, const uint8_t* image, size_t size);
void palmDiskClose(struct PalmDisk* disk);
// A block as it is now; NULL for one of zeros past a trimmed image's end
const uint8_t* palmDiskBlock(const struct PalmDisk* disk, uint32_t block);
// False when there is no room for more
bool palmDiskWrite(struct PalmDisk* disk, uint32_t block, const uint8_t* data);
bool palmDiskErase(struct PalmDisk* disk, uint32_t from, uint32_t to);
// Blocks from an address on are to come, byte by byte; and none any more
void palmDiskTake(struct PalmDisk* disk, uint32_t address, enum PalmTaking taking);
void palmDiskStop(struct PalmDisk* disk);

// What a state has of it: always the same size for a card. A quick one leaves out what isn't used
size_t palmDiskStateSize(const struct PalmDisk* disk);
void palmDiskSave(const struct PalmDisk* disk, uint8_t* out, bool quick);
// Whether such a part is of this card
bool palmDiskFits(const struct PalmDisk* disk, const uint8_t* in);
void palmDiskLoad(struct PalmDisk* disk, const uint8_t* in);
// written was filled from a file. It is emptied when that was over another image
void palmDiskKept(struct PalmDisk* disk);

#endif
