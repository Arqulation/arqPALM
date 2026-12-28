/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "t3.h"

#include "crc32.h"
#include "palm/keep.h"

#include <string.h>

enum {
	T3_MACHINE = 0x40, ZODIAC_MACHINE = 0x41,   // in the file, past the older machines' numbers
	HOME_X = 20, HOME_Y = 465,   // its place in the bar at the foot of the T3's screen
	ZODIAC_RAM_SIZE = 32 << 20,
};

bool t3RomKnown(const uint8_t* data, size_t size, bool zodiac) {
	return size == (zodiac ? ZODIAC_ROM_SIZE : T3_ROM_SIZE) && arqCrc32(data, size) == (zodiac ? 0xb94eb137 : 0x443752f6);
}

static uint32_t* clockOf(struct T3* t3) { return t3->zodiac ? &t3->mx1.rtc : &t3->chip.rtc; }

struct PalmKept t3Kept(struct T3* t3) {
	struct PalmKept kept = { t3->ram, t3->zodiac ? ZODIAC_RAM_SIZE : T3_RAM_SIZE, (uint8_t*) t3->card.written, t3->zodiac ? ZODIAC_MACHINE : T3_MACHINE, '1', { 0 } };
	for (int i = 0; i < 4; ++i) {
		kept.clock[i] = (uint8_t) (*clockOf(t3) >> i * 8);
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
	*clockOf(t3) = rtc + (uint32_t) ago;
	palmDiskKept(&t3->card);
	t3ForgetPlaces(t3);
	t3Button(t3);
	return true;
}

void t3Leave(struct T3* t3) {
	t3Buttons(t3, 0);
	for (int frame = 0; frame < 180; ++frame) {
		bool const home = frame >= 4 && frame < 14;
		if (t3->zodiac) {
			t3Buttons(t3, home ? 1u << ZODIAC_BUTTON_HOME : 0);
		} else {
			t3Pen(t3, home, HOME_X, HOME_Y);
		}
		t3Run(t3, T3_FRAME);
		t3->chip.soundCount = 0;
		t3->ma2.mixed = 0;
	}
}
