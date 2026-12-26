/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include <string.h>

// The Zodiac's graphics chip, ATI's Imageon W4200, which has no public manual: what is here was read off how the system's own
// driver uses it. Its window has a page of settings, its registers, and its memory

// (The driver also sets where its two memories are, always to this)
enum { REGISTERS = 0x10000, REGISTERS_SIZE = 0x4000, INNER = 0x100000, INNER_SIZE = 384 << 10, OUTER = 0x800000, RING_WINDOW = 0x80000, CARD = 0x202000 };
enum { RING_SIZE = 64 << 10 };   // the end of the inner memory

uint8_t* w4200Memory(struct T3* t3, uint32_t at) {
	uint8_t* const memory = t3->ram + W4200_MEMORY_AT;
	if (at - RING_WINDOW < RING_SIZE) {
		at += INNER + INNER_SIZE - RING_SIZE - RING_WINDOW;
	}
	return at >= OUTER && at - OUTER < W4200_MEMORY_SIZE ? memory + (at - OUTER) : at - INNER < INNER_SIZE ? memory + W4200_MEMORY_SIZE + (at - INNER) : NULL;
}

enum {
	CHIP = 0x000, MEMORY_STATUS = 0x1b8,
	// The ring of commands: 8 bytes times two to the power of its low bits, and how far each side is, in words
	RING_CONTROL = 0x210, RING_AT = 0x214, RING_READ = 0x21c, RING_WRITTEN = 0x220,
	TARGET_AT = 0x1004, TARGET_PITCH = 0x1008, BRUSH_COLOUR = 0x107c, CLIP_FIRST = 0x11bc, CLIP_END = 0x11c0,
	SCREEN_CONTROL = 0x414, SCREEN_SIZE = 0x420, SCREEN_TOP = 0x428, SCREEN_STATUS = 0x54c, IN_BLANK = 0x400, SCREEN_AT = 0x418, SCREEN_PITCH = 0x41c, SCREEN_LOCK = 0x4d8,
};

static uint32_t* reg(struct W4200* g, uint32_t number) { return &g->registers[number >> 2 & 4095]; }

static uint32_t memoryWord(struct T3* t3, uint32_t at) {
	const uint8_t* const p = w4200Memory(t3, at & ~3u);
	uint32_t value = 0;
	if (p) {
		memcpy(&value, p, 4);
	}
	return value;
}

static void say(struct T3* t3, const char* what, uint32_t address, uint32_t value) {
	if (t3->log) {
		t3->log(t3, what, address, value);
	}
}

static void setRegister(struct T3* t3, uint32_t number, uint32_t value);

// Fills a rectangle of the picture it draws to, within what may be drawn
static void paint(struct T3* t3, int left, int top, int width, int height) {
	struct W4200* const g = &t3->w4200;
	uint32_t const first = *reg(g, CLIP_FIRST), end = *reg(g, CLIP_END), at = *reg(g, TARGET_AT) & 0xffffff, pitch = *reg(g, TARGET_PITCH) & 0x3fff;
	uint16_t const colour = (uint16_t) *reg(g, BRUSH_COLOUR);
	int const right = left + width < (int) (end & 0x3fff) ? left + width : (int) (end & 0x3fff);
	int const bottom = top + height < (int) (end >> 16 & 0x3fff) ? top + height : (int) (end >> 16 & 0x3fff);
	left = left > (int) (first & 0x3fff) ? left : (int) (first & 0x3fff);
	top = top > (int) (first >> 16 & 0x3fff) ? top : (int) (first >> 16 & 0x3fff);
	for (int y = top; y < bottom; ++y) {
		for (int x = left; x < right; ++x) {
			uint8_t* const p = w4200Memory(t3, at + ((uint32_t) y * pitch + (uint32_t) x) * 2);
			if (p) {
				memcpy(p, &colour, 2);
			}
		}
	}
}

static void command(struct T3* t3, unsigned number, const uint32_t* words, uint32_t count) {
	switch (number) {
	case 0x1a:
		for (uint32_t i = 0; i + 1 < count; i += 2) {
			paint(t3, (int) (words[i] >> 16), (int) (words[i] & 0xffff), (int) (words[i + 1] >> 16), (int) (words[i + 1] & 0xffff));
		}
		break;
	default:
		say(t3, "unknown command", number, count);
	}
}

// Takes what the driver put in the ring: runs of registers (kind 0), two registers (1), nothing (2), and commands (3)
static void runRing(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	uint32_t const mask = (2u << (*reg(g, RING_CONTROL) & 63)) - 1, from = *reg(g, RING_AT) & 0xfffffc;
	uint32_t at = *reg(g, RING_READ) & mask;
	uint32_t const end = *reg(g, RING_WRITTEN) & mask;
	while (at != end) {
		uint32_t const head = memoryWord(t3, from + at * 4), kind = head >> 30, count = kind == 1 ? 2 : kind == 2 ? 0 : (head >> 16 & 0x3fff) + 1;
		static uint32_t words[0x4000];
		at = (at + 1) & mask;
		say(t3, "packet", at, head);
		for (uint32_t i = 0; i < count; ++i) {
			words[i] = memoryWord(t3, from + at * 4);
			at = at == end ? at : (at + 1) & mask;
			uint32_t const number = kind == 0 ? ((head & 0x1fff) + (head & 0x8000 ? 0 : i)) * 4 : (head >> i * 11 & 0x7ff) * 4;
			say(t3, "word", kind == 3 ? i : number, words[i]);
			if (kind < 2) {
				setRegister(t3, number, words[i]);
			}
		}
		if (kind == 3) {
			command(t3, head >> 8 & 0xff, words, count);
		}
	}
	*reg(g, RING_READ) = end;
}

static void setRegister(struct T3* t3, uint32_t number, uint32_t value) {
	if (number == RING_AT) {   // a new ring starts at its beginning
		*reg(&t3->w4200, RING_READ) = 0;
	}
	struct W4200* const g = &t3->w4200;
	*reg(g, number) = value;
	if (number == RING_WRITTEN) {
		runRing(t3);
	}
}

// The picture is read from its first line to its last, of a count of lines that is a little more
static bool inBlank(struct W4200* g) {
	uint32_t const lines = (*reg(g, SCREEN_SIZE) >> 16 & 0x3ff) + 1;
	return g->beam * (uint64_t) lines / T3_FRAME < (*reg(g, SCREEN_TOP) & 0x3ff);
}

void w4200Run(struct T3* t3, uint32_t ticks) {
	struct W4200* const g = &t3->w4200;
	g->beam = (g->beam + ticks) % T3_FRAME;
}

static uint32_t readRegister(struct T3* t3, uint32_t number) {
	uint32_t const value = *reg(&t3->w4200, number);
	switch (number) {
	case CHIP:
		return 0x57441002;
	case MEMORY_STATUS:
		return value | 1;
	case SCREEN_LOCK:   // nothing waits for the picture's end
		return value & ~2u;
	case SCREEN_STATUS:
		return (value & ~(uint32_t) IN_BLANK) | (inBlank(&t3->w4200) ? IN_BLANK : 0);
	case SCREEN_CONTROL:   // two parts of it stop when told
		return (value & ~0x06000000u) | (value & 0x01800000) << 2;
	default:
		return value;
	}
}

uint32_t w4200Read(struct T3* t3, uint32_t at) {
	struct W4200* const g = &t3->w4200;
	return at < sizeof(g->settings) ? g->settings[at >> 2]
		: at - REGISTERS < REGISTERS_SIZE ? readRegister(t3, at - REGISTERS)
		: at - CARD < sizeof(g->card) ? g->card[(at - CARD) >> 2] : 0;
}

void w4200Write(struct T3* t3, uint32_t at, uint32_t value, uint32_t mask) {
	struct W4200* const g = &t3->w4200;
	if (at < sizeof(g->settings)) {
		g->settings[at >> 2] = (g->settings[at >> 2] & ~mask) | (value & mask);
	} else if (at - REGISTERS < REGISTERS_SIZE) {
		setRegister(t3, at - REGISTERS, (*reg(g, at - REGISTERS) & ~mask) | (value & mask));
	} else if (at - CARD < sizeof(g->card)) {
		uint32_t* const p = &g->card[(at - CARD) >> 2];
		*p = (*p & ~mask) | (value & mask);
	}
}

// The panel stands on its side, so a picture as the user sees it is read turned: down its lines, from their ends
void w4200Draw(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	uint32_t const pitch = *reg(g, SCREEN_PITCH) & 0xffff, turned = *reg(g, SCREEN_CONTROL) & 0x30;
	uint32_t const from = (*reg(g, SCREEN_AT) & 0xfffffc) - (turned ? T3_HEIGHT * 2 - 4 : 0);
	t3->width = turned ? T3_HEIGHT : T3_WIDTH;
	t3->height = turned ? T3_WIDTH : T3_HEIGHT;
	for (int y = 0; y < t3->height; ++y) {
		for (int x = 0; x < t3->width; ++x) {
			const uint8_t* const p = w4200Memory(t3, from + (uint32_t) y * pitch + (uint32_t) x * 2);
			t3->picture[y * t3->width + x] = p ? (uint16_t) (p[0] | p[1] << 8) : 0;
		}
	}
}

void w4200Reset(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	memset(g, 0, sizeof(*g));
	g->settings[4] = 1;
}
