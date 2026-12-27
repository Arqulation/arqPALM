/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef PALM_KEEP_H
#define PALM_KEEP_H

// A Palm's memory is its disk: programs, their records and scores are all in it, and a battery keeps it. Here it is
// kept as a file, packed page by page, so that nothing long has to be done at once while a game runs.
#include "palm.h"

// Pages of a machine, and the most any has: a Tungsten T3's 64 MB, and what was written to its card
enum { PALM_PAGE = 0x10000, PALM_PAGES = 1024 + DISK_KEPT / 0x10000, PALM_CLOCK = 8 };

// What is kept of a machine, whichever it is
struct PalmKept {
	uint8_t* ram;
	uint32_t ramSize;
	uint8_t* written;            // to its card, DISK_KEPT bytes; NULL without one
	uint32_t machine;            // which one, and which ROM: another's memory isn't taken
	char edition;                // of its memory in the file, '1' unless that once was another
	uint8_t clock[PALM_CLOCK];   // as it has it
};

struct PalmKeep {
	uint8_t* packed[PALM_PAGES];
	uint32_t size[PALM_PAGES], sum[PALM_PAGES];
	unsigned at;        // the page looked at next
	bool known;         // every page has been looked at once
	bool changed;       // one of this round had changed
	bool unsaved;       // the pages differ from the file last written
};

void palmKeepFree(struct PalmKeep* keep);
// Looks at one page, once a frame. True when a whole round found nothing changed since the round before, so the pages
// belong together, and they aren't in the file yet.
bool palmKeepStep(struct PalmKeep* keep, const struct PalmKept* kept);
// All pages at once; true when they aren't in the file yet
bool palmKeepAll(struct PalmKeep* keep, const struct PalmKept* kept);
// The file's contents, in memory the caller frees; now is the time of the host, in seconds. NULL without memory for it.
uint8_t* palmKeepFile(struct PalmKeep* keep, const struct PalmKept* kept, uint64_t now, size_t* size);
// Such a file's memory and clock into kept, and how many seconds ago that was. False, with nothing changed, when the
// file isn't whole or is another machine's.
bool palmKeepTake(struct PalmKept* kept, const uint8_t* data, size_t size, uint64_t now, uint64_t* ago);

// One of the older machines
struct PalmKept palmKept(struct Palm* palm);
// Memory from such a file, into a machine just switched on, which starts from it as after its reset button. Its clock
// has gone on. False, with nothing changed, when the file isn't whole or is another model's.
bool palmKeepRead(struct Palm* palm, const uint8_t* data, size_t size, uint64_t now);
// Goes to the launcher, as its button does: programs save what they have to when they are left
void palmLeave(struct Palm* palm);

#endif
