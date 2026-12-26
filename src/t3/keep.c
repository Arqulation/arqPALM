/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "t3.h"

#include "crc32.h"
#include "palm/keep.h"

#include <string.h>

enum {
	T3_MACHINE = 0x40,        // in the file, past the older machines' numbers
	T3_ROM_CRC = 0x443752f6,
	HOME_X = 20, HOME_Y = 465,   // its place in the bar at the foot of the screen
};

bool t3RomKnown(const uint8_t* data, size_t size) { return size == T3_ROM_SIZE && arqCrc32(data, size) == T3_ROM_CRC; }

struct PalmKept t3Kept(struct T3* t3) {
	struct PalmKept kept = { t3->ram, T3_RAM_SIZE, T3_MACHINE, '1', { 0 } };
	for (int i = 0; i < 4; ++i) {
		kept.clock[i] = (uint8_t) (t3->chip.rtc >> i * 8);
	}
	return kept;
}

bool t3KeepRead(struct T3* t3, const uint8_t* data, size_t size, uint64_t now) {
	struct PalmKept kept = t3Kept(t3);
	uint64_t ago = 0;
	if (!palmKeepTake(&kept, data, size, now, &ago)) {
		return false;
	}
	uint32_t rtc = 0;
	for (int i = 0; i < 4; ++i) {
		rtc |= (uint32_t) kept.clock[i] << i * 8;
	}
	t3->chip.rtc = rtc + (uint32_t) ago;
	t3ForgetPlaces(t3);
	t3Button(t3);
	return true;
}

void t3Leave(struct T3* t3) {
	t3Buttons(t3, 0);
	for (int frame = 0; frame < 180; ++frame) {
		t3Pen(t3, frame >= 4 && frame < 14, HOME_X, HOME_Y);
		t3Run(t3, T3_FRAME);
		t3->chip.soundCount = 0;
	}
}
