/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include <string.h>

// The Zodiac's graphics chip, ATI's Imageon W4200, which has no public manual: what is here was read off how the system's own
// driver uses it. Its window has a page of settings, its registers, and its memory

enum { REGISTERS = 0x10000, REGISTERS_SIZE = 0x4000, MEMORY = 0x200000 };

uint8_t* w4200Memory(struct T3* t3, uint32_t at) {
	return at >= MEMORY && at < MEMORY + W4200_MEMORY_SIZE ? t3->ram + W4200_MEMORY_AT + (at - MEMORY) : NULL;
}

uint32_t w4200Read(struct T3* t3, uint32_t at) {
	struct W4200* const g = &t3->w4200;
	if (at < sizeof(g->settings)) {
		return g->settings[at >> 2];
	}
	if (at - REGISTERS < REGISTERS_SIZE) {
		uint32_t const number = at - REGISTERS;
		return number ? g->registers[number >> 2] : 0x56441002;
	}
	return 0;
}

void w4200Write(struct T3* t3, uint32_t at, uint32_t value, uint32_t mask) {
	struct W4200* const g = &t3->w4200;
	uint32_t* const it = at < sizeof(g->settings) ? &g->settings[at >> 2] : at - REGISTERS < REGISTERS_SIZE ? &g->registers[(at - REGISTERS) >> 2] : NULL;
	if (it) {
		*it = (*it & ~mask) | (value & mask);
	}
}

void w4200Reset(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	memset(g, 0, sizeof(*g));
	g->settings[4] = 1;
}
