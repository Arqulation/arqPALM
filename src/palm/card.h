/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_CARD_H
#define ARQ_PALM_CARD_H

// An SD card on a serial unit, as the SD specification's SPI mode has it. What it holds is a PalmDisk.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct PalmDisk;

enum { CARD_BLOCK = 512, CARD_REPLY = 80 };

// What a save state holds of it
struct PalmCard {
	bool in;                // it is in the slot
	bool ready;             // out of its idle state
	bool special;           // the next command is an application's
	bool stream;            // blocks follow one another until it is told to stop
	uint8_t shift, bits;    // the byte coming in
	uint8_t out;            // and the one going out
	uint8_t command[6], got;
	uint8_t reply[CARD_REPLY], length, at;
	uint16_t blockLength;
	uint16_t left;          // of a block, with what goes before and after it
	uint32_t address;
	uint16_t crc;
};

// How many blocks a card has, by its image; 0 when it isn't one
uint32_t palmCardBlocks(const uint8_t* data, size_t size);
// Its registers, for a slot of the other kind as well: who made it, and what it is
void palmCardIdentity(uint8_t cid[16]);
void palmCardSpecific(uint8_t csd[16], uint32_t blocks);
uint8_t palmCardCrc7(const uint8_t* bytes, int count);
void palmCardReset(struct PalmCard* card, struct PalmDisk* disk);
// Some bits to it and as many from it
uint16_t palmCardExchange(struct PalmCard* card, struct PalmDisk* disk, uint16_t out, unsigned bits);
void palmCardDeselect(struct PalmCard* card, struct PalmDisk* disk);
// A loaded state's, put in range
void palmCardLoaded(struct PalmCard* card);

#endif
