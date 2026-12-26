/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_LOADER_H
#define ARQ_PALM_LOADER_H

// Puts a game's databases into a running system and starts it, by the system's own calls, one after another. How a
// call is made is the machine's: loader.c for those with a 68000, t3/install.c for one that only runs its programs.

#include "files.h"

enum {
	PALM_WINDOW_SIZE = 0x400,
	// In the window: how many words the next call is given, 0xffff after the last one, its answers in D0 and A0, the words
	// themselves, the last argument's first, and the call's number
	PALM_COUNT = 0x100, PALM_RESULT = 0x104, PALM_POINTER = 0x108, PALM_ARGUMENTS = 0x110, PALM_CALL = 0x20,
};
struct PalmLoader {
	uint8_t window[PALM_WINDOW_SIZE];   // words the calls read and write
	uint32_t at;          // where the system sees them
	uint8_t* ram;         // the memory its handles are in, and where that starts
	uint32_t ramBase, ramSize;
	uint32_t time;        // for its clock, or 0
	bool first;           // the first system, whose record of its user is shorter
	bool arm;             // Palm OS 5
	// What the digitiser says at two points, and where they are, each x and y; NULL for the older machines'
	const uint16_t* pen;
	const uint16_t* touches;   // and what its chip read there: x and y, and those as the system has them before that
	const struct PalmFiles* files;
	uint32_t ids[PALM_FILES_MOST];
	int step, file, failed;
	bool start;   // the program, once everything is in
	uint32_t database, handle, info;
	unsigned item, record, calls;
	struct PalmItem now;
};

// The last call is done, or none was made yet: the next one
void palmLoaderNext(struct PalmLoader* l);
bool palmLoaderBegun(const struct PalmLoader* l);
bool palmLoaderOver(const struct PalmLoader* l);

#endif
