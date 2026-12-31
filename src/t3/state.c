/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include "jit.h"

#include <string.h>

// States: a header with a mark, everything that changes field by field (no host pointers), the RAM, the mark again, and what was written to the card (one from before a card could be put in at any time ends there when none was in)

enum { PAGE = 4096, PAGES = T3_RAM_SIZE / PAGE };

struct Header { char name[8]; uint32_t mark, unused; };
static const char stateNames[2][9] = { "arqT3 5\0", "arqZod 3" };
enum { STATE_REST = sizeof(struct T3Cpu) + sizeof(struct T3Control) + sizeof(struct T3Chip) + 8 + 4 + 2 + sizeof(struct T3Rest) + sizeof(struct T3Slot), ZODIAC_REST = sizeof(struct Mx1) + sizeof(struct W4200) + sizeof(struct Ma2) };

static size_t memoryAt(const struct T3* t3) { return sizeof(struct Header) + STATE_REST + (t3->zodiac ? ZODIAC_REST : 0); }

static size_t diskAt(const struct T3* t3) { return memoryAt(t3) + T3_RAM_SIZE + 4; }
size_t t3StateSize(const struct T3* t3) { return diskAt(t3) + DISK_KEPT; }

uint32_t t3StateCard(const struct T3* t3, const uint8_t* in, size_t size) { return size == t3StateSize(t3) ? palmDiskOf(in + diskAt(t3)) : 0; }

static void part(uint8_t** at, void* it, size_t size, bool save) {
	if (save) {
		memcpy(*at, it, size);
	} else {
		memcpy(it, *at, size);
	}
	*at += size;
}

static void parts(struct T3* t3, uint8_t* at, bool save) {
	part(&at, &t3->cpu, sizeof(t3->cpu), save);
	part(&at, &t3->cp, sizeof(t3->cp), save);
	part(&at, &t3->chip, sizeof(t3->chip), save);
	part(&at, &t3->instructions, 8, save);
	part(&at, &t3->left, 4, save);
	part(&at, &t3->idle, 1, save);
	part(&at, &t3->asleep, 1, save);
	part(&at, &t3->rest, sizeof(t3->rest), save);
	part(&at, &t3->slot, sizeof(t3->slot), save);
	if (t3->zodiac) {
		part(&at, &t3->mx1, sizeof(t3->mx1), save);
		part(&at, &t3->w4200, sizeof(t3->w4200), save);
		part(&at, &t3->ma2, sizeof(t3->ma2), save);
	}
}

static void saveRest(const struct T3* t3, uint8_t* out, uint32_t mark) {
	struct Header header = { .mark = mark };
	memcpy(header.name, stateNames[t3->zodiac], sizeof(header.name));
	memcpy(out, &header, sizeof(header));
	parts((struct T3*) t3, out + sizeof(header), true);
	memcpy(out + memoryAt(t3) + T3_RAM_SIZE, &mark, 4);
}

void t3SaveState(const struct T3* t3, uint8_t* out) {
	saveRest(t3, out, 0);
	memcpy(out + memoryAt(t3), t3->ram, T3_RAM_SIZE);
	palmDiskSave(&t3->card, out + diskAt(t3), false);
}

void t3ForgetPlaces(struct T3* t3) { memset(t3->places, 0, sizeof(t3->places)); }

// Which of the places this is, if it still has at both its ends the mark it was given
static int placeOf(const struct T3* t3, const uint8_t* at) {
	for (int i = 0; i < T3_PLACES; ++i) {
		if (t3->places[i].at == at) {
			uint32_t first, last;
			memcpy(&first, at + offsetof(struct Header, mark), 4);
			memcpy(&last, at + memoryAt(t3) + T3_RAM_SIZE, 4);
			return first && first == last && first == t3->places[i].mark ? i : -1;
		}
	}
	return -1;
}

void t3SaveQuick(struct T3* t3, uint8_t* out) {
	int place = placeOf(t3, out);
	bool const known = place >= 0;
	if (!known) {
		place = (int) (t3->marks % T3_PLACES);
		for (int i = 0; i < T3_PLACES; ++i) {
			if (t3->places[i].at == out) {
				place = i;
			}
		}
	}
	uint8_t const bit = (uint8_t) (1u << place);
	for (size_t n = 0; n < PAGES; ++n) {
		if (!known || (t3->touched[n] & bit)) {
			memcpy(out + memoryAt(t3) + n * PAGE, t3->ram + n * PAGE, PAGE);
			t3->touched[n] &= (uint8_t) ~bit;
		}
	}
	// The next write to each page is seen again
	t3ForgetAllWrites(t3);
	t3->marks = t3->marks + 1 ? t3->marks + 1 : 1;
	t3->places[place].at = out;
	t3->places[place].mark = t3->marks;
	saveRest(t3, out, t3->marks);
	palmDiskSave(&t3->card, out + diskAt(t3), true);
}

static void loadPage(struct T3* t3, size_t n, const uint8_t* from) {
	uint8_t* const to = t3->ram + n * PAGE;
	// Compiled code stays where the memory is the same
	if (t3->codePages && t3->codePages[n]) {
		if (!memcmp(to, from, PAGE)) {
			return;
		}
		t3JitWrote(t3, (uint32_t) (n * PAGE), PAGE);
	}
	memcpy(to, from, PAGE);
}

bool t3LoadState(struct T3* t3, const uint8_t* in, size_t size) {
	if ((size != t3StateSize(t3) && size != diskAt(t3)) || memcmp(in, stateNames[t3->zodiac], 8) || t3StateCard(t3, in, size) != t3->card.base) {
		return false;
	}
	int const place = placeOf(t3, in);
	uint8_t const bit = (uint8_t) (place < 0 ? 0 : 1u << place);
	for (size_t n = 0; n < PAGES; ++n) {
		if (place < 0) {
			loadPage(t3, n, in + memoryAt(t3) + n * PAGE);
		} else if (t3->touched[n] & bit) {
			loadPage(t3, n, in + memoryAt(t3) + n * PAGE);
			t3->touched[n] = (uint8_t) ~bit;   // (the other places may have it as it was)
		}
	}
	if (place < 0) {
		t3ForgetPlaces(t3);
	}
	parts(t3, (uint8_t*) in + sizeof(struct Header), false);
	t3SlotLoaded(t3);
	if (size > diskAt(t3)) {
		palmDiskLoad(&t3->card, in + diskAt(t3));
	}
	t3ForgetPages(t3);
	return true;
}
