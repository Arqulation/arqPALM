/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include <stdlib.h>
#include <string.h>

// The Zodiac's graphics chip, ATI's Imageon W4200, which has no public manual: what is here was read off how the system's own
// driver uses it. Its window has a page of settings, its registers, and its memory

// (The driver also sets where its two memories are, always to this)
enum { REGISTERS = 0x10000, REGISTERS_SIZE = 0x4000, INNER = 0x100000, INNER_SIZE = 384 << 10, OUTER = 0x800000, RING_WINDOW = 0x80000, CARD = 0x202000 };
enum { RING_SIZE = 64 << 10, BATTERY = 890 };   // the end of the inner memory

uint8_t* w4200Memory(struct T3* t3, uint32_t at) {
	uint8_t* const memory = t3->ram + W4200_MEMORY_AT;
	if (at - RING_WINDOW < 2 * RING_SIZE) {   // twice, so that a command may be written over the ring's end
		at = INNER + INNER_SIZE - RING_SIZE + (at & (RING_SIZE - 1));
	}
	return at >= OUTER && at - OUTER < W4200_MEMORY_SIZE ? memory + (at - OUTER) : at - INNER < INNER_SIZE ? memory + W4200_MEMORY_SIZE + (at - INNER) : NULL;
}

enum {
	CHIP = 0x000, MEMORY_STATUS = 0x1b8,
	// The ring of commands: 8 bytes times two to the power of its low bits, and how far each side is, in words
	RING_CONTROL = 0x210, RING_AT = 0x214, RING_READ = 0x21c, RING_WRITTEN = 0x220,
	DRAW_CONTROL = 0x106c, BITS_FRONT = 0x1240, BITS_BACK = 0x1244,
	COVER_FROM = 0x1058, COVER_AT = 0x1060, COVER_PITCH = 0x1064, DRAW_MASK = 0x123c, SOURCE_AT = 0x11ac, SOURCE_PITCH = 0x11b0,
	CONVERTER_INPUT = 0xd08, CONVERTER_START = 0xd0c, CONVERTER_COUNT = 0xd10, CONVERTER_SAMPLES = 0xd14,
	// A picture made larger or smaller: how far to go on in the source for each dot, in 256ths, down and across; where from, in
	// quarters of a dot; where to; and its size, which starts it. It comes from COVER_AT, as the other picture of a cover does
	SCALE_STEP = 0x1048, SCALE_FROM = 0x1190, SCALE_TO = 0x1194, SCALE_SIZE = 0x1198, SCALE_HOW = 0x1220, SCALE_SHARP = 1, SCALE_OPERATION = 0x12c8, SCALES = 1 << 24,
	// Without that bit it is a copy from SOURCE_AT, in whole dots, that goes any way: whether it goes right and down in the target,
	// then in the source, and whether each goes along its lines first
	WAYS = 0x11c8, TO_RIGHT = 1, TO_DOWN = 2, FROM_RIGHT = 4, FROM_DOWN = 8, TO_LINES = 16, FROM_LINES = 32,
	TARGET_AT = 0x1004, TARGET_PITCH = 0x1008, BRUSH_COLOUR = 0x107c, CLIP_FIRST = 0x11bc, CLIP_END = 0x11c0,
	INTERRUPTS_WANTED = 0x200, INTERRUPTS = 0x204, BLANK_BEGINS = 1,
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

// The converter measures the stick, what is plugged in below, or the battery, and says with each sample what it is of. How long
// it takes is not known: 50 us a sample is taken here. That it takes some time matters. The system reads the stick at every
// third of its looks at the buttons, 10 ms apart by one timer, and takes a direction for a press when a look is 10 ms after
// the one before by another timer, which only the wait for the converter makes true.
enum { CONVERSION = T3_CLOCK / 20000 };
static void convert(struct W4200* g) {
	g->sampleCount = 0;
	switch (*reg(g, CONVERTER_INPUT) & 7) {
	case 0:
		g->samples[1] = 1u << 24 | g->stickX;
		g->samples[0] = 2u << 24 | g->stickY;
		g->sampleCount = 2;
		break;
	case 1:   // nothing is
		g->samples[0] = 9u << 24 | 1023;
		g->sampleCount = 1;
		break;
	case 2:
		g->samples[0] = 10u << 24 | BATTERY;
		g->sampleCount = 1;
		break;
	}
	g->converting = (uint16_t) (g->sampleCount * CONVERSION);
}

static void setRegister(struct T3* t3, uint32_t number, uint32_t value);

// What a picture's dots are (DRAW_CONTROL): one bit each for two colours, or with those that are 0 left out, colours, or how much
// of another picture to see
enum { PICTURE_BITS = 0, PICTURE_BITS_CLEAR = 1, PICTURE_COLOURS = 11, PICTURE_COVER = 13 };

// How many dots from an address lie in one piece of memory: up to the next page's start
static int together(uint32_t at, int width) {
	int const most = at % 4096 == 4095 ? 1 : (int) (4096 - at % 4096) / 2;
	return width < most ? width : most;
}

// A line of dots; those where there is no memory are 0
static void readLine(struct T3* t3, uint32_t at, int width, uint16_t* line) {
	for (int part; width > 0; width -= part, line += part, at += (uint32_t) part * 2) {
		part = together(at, width);
		const uint8_t* const p = w4200Memory(t3, at);
		if (p) {
			memcpy(line, p, (size_t) part * 2);
		} else {
			memset(line, 0, (size_t) part * 2);
		}
	}
}

// Every raster operation is a table of what comes out for each of the eight mixes of brush, source and what was there. The brush
// is the same for a whole line, which leaves four: the bits that come out where the source is set or not, and what was there is
// set or not. A bit that the mask leaves out stays as it was
struct Mix { uint16_t setSet, setClear, clearSet, clearClear; };
static struct Mix mixOf(unsigned operation, uint16_t brush, uint16_t mask) {
	uint16_t out[4];
	for (unsigned i = 0; i < 4; ++i) {
		uint16_t const bits = (uint16_t) ((operation >> (4 + i) & 1 ? brush : 0) | (operation >> i & 1 ? ~brush : 0));
		out[i] = (uint16_t) ((bits & mask) | (i & 1 ? ~mask : 0));
	}
	return (struct Mix) { out[3], out[2], out[1], out[0] };
}

// Where clear is set, all 16 bits of it, a dot stays as it was
static void mixLine(struct Mix m, uint16_t* restrict to, const uint16_t* restrict source, const uint16_t* restrict clear, int width) {
	bool const plain = m.setSet == 0xffff && m.setClear == 0xffff && !m.clearSet && !m.clearClear;
	if (!source) {
		for (int i = 0; i < width; ++i) {
			to[i] = (uint16_t) ((to[i] & m.clearSet) | (~to[i] & m.clearClear));
		}
	} else if (clear && plain) {
		for (int i = 0; i < width; ++i) {
			to[i] = (uint16_t) ((to[i] & clear[i]) | (source[i] & ~clear[i]));
		}
	} else if (clear) {
		for (int i = 0; i < width; ++i) {
			uint16_t const s = source[i], t = to[i];
			uint16_t const out = (uint16_t) ((t & ((s & m.setSet) | (~s & m.clearSet))) | (~t & ((s & m.setClear) | (~s & m.clearClear))));
			to[i] = (uint16_t) ((t & clear[i]) | (out & ~clear[i]));
		}
	} else if (plain) {
		memcpy(to, source, (size_t) width * 2);
	} else {
		for (int i = 0; i < width; ++i) {
			uint16_t const s = source[i], t = to[i];
			to[i] = (uint16_t) ((t & ((s & m.setSet) | (~s & m.clearSet))) | (~t & ((s & m.setClear) | (~s & m.clearClear))));
		}
	}
}

// One line of a picture, from its source when there is one.
static void drawLineBy(struct T3* t3, unsigned operation, int x, int y, int width, const uint16_t* source, const uint16_t* clear) {
	struct W4200* const g = &t3->w4200;
	uint32_t const first = *reg(g, CLIP_FIRST), end = *reg(g, CLIP_END), pitch = *reg(g, TARGET_PITCH) & 0x3fff;
	int const left = (int) (first & 0x3fff), right = (int) (end & 0x3fff);
	if (y < (int) (first >> 16 & 0x3fff) || y >= (int) (end >> 16 & 0x3fff)) {
		return;
	}
	int i = x < left ? left - x : 0;
	width = x + width > right ? right - x : width;
	struct Mix const m = mixOf(operation, (uint16_t) *reg(g, BRUSH_COLOUR), (uint16_t) *reg(g, DRAW_MASK));
	for (int part; i < width; i += part) {
		uint32_t const at = (*reg(g, TARGET_AT) & 0xfffffe) + ((uint32_t) y * pitch + (uint32_t) (x + i)) * 2;
		part = together(at, width - i);
		uint8_t* const p = w4200Memory(t3, at);
		if (p) {
			mixLine(m, (uint16_t*) p, source ? source + i : NULL, clear ? clear + i : NULL, part);
			t3->touched[(p - t3->ram) >> 12] = 0xff;
			t3->rest.drawn = true;
		}
	}
}

static void drawLine(struct T3* t3, int x, int y, int width, const uint16_t* source, const uint16_t* clear) {
	drawLineBy(t3, *reg(&t3->w4200, DRAW_CONTROL) >> 17 & 0xff, x, y, width, source, clear);
}

// A line of one picture over another, by how much of it covers each dot in 15ths
static void blendLine(uint16_t* restrict out, const uint16_t* restrict over, const uint16_t* restrict under, const uint8_t* restrict covers, int width) {
	for (int i = 0; i < width; ++i) {
		uint16_t const a = over[i], b = under[i], cover = covers[i], rest = (uint16_t) (15 - cover);
		uint16_t const red = (uint16_t) ((uint16_t) ((a >> 11) * cover + (b >> 11) * rest + 7) / 15);
		uint16_t const green = (uint16_t) ((uint16_t) ((a >> 5 & 63) * cover + (b >> 5 & 63) * rest + 7) / 15);
		uint16_t const blue = (uint16_t) ((uint16_t) ((a & 31) * cover + (b & 31) * rest + 7) / 15);
		out[i] = (uint16_t) (red << 11 | green << 5 | blue);
	}
}

// Two dots mixed, by how much of the second in 32nds: the three colours are spread out so that each has room
static uint32_t spread(uint16_t dot) { return (dot | (uint32_t) dot << 16) & 0x07e0f81f; }
static uint16_t between(uint16_t a, uint16_t b, unsigned part) {
	uint32_t const mixed = (spread(a) * (32 - part) + spread(b) * part) >> 5 & 0x07e0f81f;
	return (uint16_t) (mixed | mixed >> 16);
}

// A smooth one mixes the four dots around each place, and nothing from beyond the last that a sharp one would show. (The chip's
// own rounding is not known: it is taken to mix in 32nds, from the corner of the first dot)
static void scale(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	uint32_t const from = *reg(g, SCALE_FROM), to = *reg(g, SCALE_TO), size = *reg(g, SCALE_SIZE), step = *reg(g, SCALE_STEP);
	uint32_t const at = *reg(g, COVER_AT) & 0xfffffe, pitch = *reg(g, COVER_PITCH) & 0x3fff;
	int const width = (int) (size >> 16 & 0xfff), height = (int) (size & 0xfff);
	bool const smooth = !(*reg(g, SCALE_HOW) & SCALE_SHARP);
	uint32_t const across = step & 0xffff, down = step >> 16, firstX = (from >> 16) << 6, firstY = (from & 0xffff) << 6;
	if (!width || !height) {
		return;
	}
	uint32_t const left = firstX >> 8, right = (firstX + (uint32_t) (width - 1) * across) >> 8, bottom = (firstY + (uint32_t) (height - 1) * down) >> 8;
	static uint16_t source[0x10000], rows[2][0x1000], line[0x1000];
	uint32_t have[2] = { UINT32_MAX, UINT32_MAX };   // which lines of the source are in rows, made as wide as they will be
	int const count = right - left < 0x10000 ? (int) (right - left) + 1 : 0x10000;
	for (int row = 0; row < height; ++row) {
		uint32_t const y = firstY + (uint32_t) row * down, wanted[2] = { y >> 8, y >> 8 < bottom ? (y >> 8) + 1 : bottom };
		unsigned const part = smooth ? y >> 3 & 31 : 0;
		for (int k = 0; k < (part ? 2 : 1); ++k) {
			uint32_t const which = wanted[k] & 1;
			if (have[which] == wanted[k]) {
				continue;
			}
			have[which] = wanted[k];
			readLine(t3, at + (wanted[k] * pitch + left) * 2, count, source);
			for (int i = 0; i < width; ++i) {
				uint32_t const x = firstX + (uint32_t) i * across, dot = ((x >> 8) - left) & 0xffff;
				unsigned const over = smooth && x >> 8 < right ? x >> 3 & 31 : 0;
				rows[which][i] = over ? between(source[dot], source[(dot + 1) & 0xffff], over) : source[dot];
			}
		}
		const uint16_t* out = rows[wanted[0] & 1];
		if (part && wanted[0] != wanted[1]) {
			const uint16_t* const next = rows[wanted[1] & 1];
			for (int i = 0; i < width; ++i) {
				line[i] = between(out[i], next[i], part);
			}
			out = line;
		}
		drawLineBy(t3, *reg(g, SCALE_OPERATION) >> 16 & 0xff, (int16_t) (to >> 16), (int16_t) to + row, width, out, NULL);
	}
}

// Copies a part of a picture, from the side that keeps what is still to be copied
static void copy(struct T3* t3, uint32_t from, uint32_t to, uint32_t size, bool clear, uint16_t clearColour) {
	struct W4200* const g = &t3->w4200;
	uint32_t const at = *reg(g, SOURCE_AT) & 0xfffffe, pitch = *reg(g, SOURCE_PITCH) & 0x3fff;
	int const width = (int) (size >> 16 & 0xfff), height = (int) (size & 0xfff), x = (int16_t) (to >> 16), y = (int16_t) to;
	uint32_t const fromX = from >> 16 & 0x3fff, fromY = from & 0x3fff;
	bool const upwards = at == (*reg(g, TARGET_AT) & 0xfffffe) && y > (int) fromY;
	static uint16_t line[0x1000];
	static uint16_t out[0x1000];
	for (int i = 0; i < height; ++i) {
		int const row = upwards ? height - 1 - i : i;
		readLine(t3, at + ((fromY + (uint32_t) row) * pitch + fromX) * 2, width, line);
		for (int j = 0; clear && j < width; ++j) {
			out[j] = line[j] == clearColour ? 0xffff : 0;
		}
		drawLine(t3, x, y + row, width, line, clear ? out : NULL);
	}
}

// A picture that comes with the command
static void picture(struct T3* t3, const uint32_t* words, uint32_t count) {
	struct W4200* const g = &t3->w4200;
	int const width = (int) (words[1] & 0xfff), height = (int) (words[1] >> 16 & 0xfff), x = (int16_t) words[0], y = (int16_t) (words[0] >> 16);
	const uint8_t* const data = (const uint8_t*) (words + 2);
	uint32_t const size = (count - 2) * 4;
	unsigned const kind = *reg(g, DRAW_CONTROL) >> 12 & 15;
	static uint16_t line[0x1000];
	static uint16_t clear[0x1000];
	uint32_t const step = kind == PICTURE_BITS || kind == PICTURE_BITS_CLEAR ? (uint32_t) (width + 31) / 32 * 4 : kind == PICTURE_COLOURS ? (uint32_t) (width + 1) / 2 * 4 : 0;
	if (count < 2 || (!step && kind != PICTURE_COVER)) {
		say(t3, "unknown picture", kind, words[1]);
		return;
	}
	for (int row = 0; row < height; ++row) {
		if (kind == PICTURE_COVER) {
			// How much of each dot another picture covers, in 15ths; its rows follow each other without a gap
			uint32_t const first = (uint32_t) row * (uint32_t) width;
			if ((first + (uint32_t) width + 1) / 2 > size) {
				return;
			}
			uint32_t const from = *reg(g, COVER_FROM), pitch = *reg(g, COVER_PITCH) & 0x3fff;
			static uint16_t over[0x1000], under[0x1000];
			static uint8_t covers[0x1000];
			for (int i = 0; i < width; ++i) {
				covers[i] = data[(first + (uint32_t) i) / 2] >> ((first + (uint32_t) i) & 1) * 4 & 15;
			}
			readLine(t3, (*reg(g, COVER_AT) & 0xfffffe) + (((from & 0xffff) + (uint32_t) row) * pitch + (from >> 16)) * 2, width, over);
			readLine(t3, (*reg(g, TARGET_AT) & 0xfffffe) + ((uint32_t) (y + row) * (*reg(g, TARGET_PITCH) & 0x3fff) + (uint32_t) x) * 2, width, under);
			blendLine(line, over, under, covers, width);
			drawLine(t3, x, y + row, width, line, NULL);
			continue;
		}
		const uint8_t* const from = data + (uint32_t) row * step;
		if (((uint32_t) row + 1) * step > size) {
			return;
		}
		if (kind == PICTURE_COLOURS) {
			memcpy(line, from, (size_t) width * 2);
			drawLine(t3, x, y + row, width, line, NULL);
			continue;
		}
		for (int i = 0; i < width; ++i) {
			bool const set = from[i >> 3] << (i & 7) & 0x80;
			line[i] = (uint16_t) *reg(g, set ? BITS_FRONT : BITS_BACK);
			clear[i] = set ? 0 : 0xffff;
		}
		drawLine(t3, x, y + row, width, line, kind == PICTURE_BITS_CLEAR ? clear : NULL);
	}
}

// Lines from each point to the next, their y in the upper half. A line leaves out its last dot, which the next one starts with:
// the driver gives the last point twice for that. (Which dots the chip takes on the way at a slant is not known: the nearest)
static void lines(struct T3* t3, const uint32_t* points, uint32_t count) {
	for (uint32_t i = 0; i + 1 < count; ++i) {
		int x = (int16_t) points[i], y = (int16_t) (points[i] >> 16);
		int const toX = (int16_t) points[i + 1], toY = (int16_t) (points[i + 1] >> 16);
		int const across = abs(toX - x), down = abs(toY - y), stepX = x < toX ? 1 : -1, stepY = y < toY ? 1 : -1;
		int left = across > down ? across : down, off = across - down;
		do {
			drawLine(t3, x, y, 1, NULL, NULL);
			int const twice = off * 2;
			if (twice > -down) {
				off -= down;
				x += stepX;
			}
			if (twice < across) {
				off += across;
				y += stepY;
			}
		} while (--left > 0);
	}
}

static void command(struct T3* t3, unsigned number, const uint32_t* words, uint32_t count) {
	switch (number) {
	case 0x15:
		lines(t3, words, count);
		break;
	case 0x19:
		picture(t3, words, count);
		break;
	case 0x1a:
		for (uint32_t i = 0; i + 1 < count; i += 2) {
			for (uint32_t y = 0; y < (words[i + 1] & 0xfff); ++y) {
				drawLine(t3, (int16_t) (words[i] >> 16), (int16_t) words[i] + (int) y, (int) (words[i + 1] >> 16 & 0xfff), NULL, NULL);
			}
		}
		break;
	case 0x1b:
		for (uint32_t i = 0; i + 2 < count; i += 3) {
			copy(t3, words[i], words[i + 1], words[i + 2], false, 0);
		}
		break;
	case 0x1c:
		copy(t3, words[3], words[4], words[5], (words[0] & 7) == 5, (uint16_t) words[1]);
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

static void interruptPin(struct T3*);
// A copy that may mirror a picture or give it a quarter turn. (One onto itself is taken to read each line before it writes it)
static void turned(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	uint32_t const from = *reg(g, SCALE_FROM), to = *reg(g, SCALE_TO), size = *reg(g, SCALE_SIZE), ways = *reg(g, WAYS);
	uint32_t const at = *reg(g, SOURCE_AT) & 0xfffffe, pitch = *reg(g, SOURCE_PITCH) & 0x3fff;
	int const width = (int) (size >> 16 & 0xfff), height = (int) (size & 0xfff), toX = (int16_t) (to >> 16), toY = (int16_t) to;
	int const fromX = (int) (from >> 16 & 0x3fff), fromY = (int) (from & 0x3fff), right = ways & FROM_RIGHT ? 1 : -1, down = ways & FROM_DOWN ? 1 : -1;
	bool const turns = !(ways & TO_LINES) != !(ways & FROM_LINES), mirrored = (right > 0) != !!(ways & TO_RIGHT);
	static uint16_t source[0x1000], line[0x1000];
	for (int row = 0; row < height; ++row) {
		if (!turns) {
			readLine(t3, at + (uint32_t) ((fromY + row * down) * (int) pitch + fromX - (right < 0 ? width - 1 : 0)) * 2, width, mirrored ? source : line);
			for (int i = 0; mirrored && i < width; ++i) {
				line[i] = source[width - 1 - i];
			}
		}
		for (int i = 0; turns && i < width; ++i) {
			readLine(t3, at + (uint32_t) ((fromY + i * down) * (int) pitch + fromX + row * right) * 2, 1, &line[ways & TO_RIGHT ? i : width - 1 - i]);
		}
		drawLineBy(t3, *reg(g, SCALE_OPERATION) >> 16 & 0xff, ways & TO_RIGHT ? toX : toX - (width - 1), ways & TO_DOWN ? toY + row : toY - row, width, line, NULL);
	}
}

static void setRegister(struct T3* t3, uint32_t number, uint32_t value) {
	if (number == CONVERTER_START && (value & ~*reg(&t3->w4200, number) & 0x400)) {
		convert(&t3->w4200);
	}
	if (number == RING_AT) {   // a new ring starts at its beginning
		*reg(&t3->w4200, RING_READ) = 0;
	}
	struct W4200* const g = &t3->w4200;
	*reg(g, number) = number == INTERRUPTS ? *reg(g, number) & ~value : value;
	if (number == RING_WRITTEN) {
		runRing(t3);
	} else if (number == INTERRUPTS || number == INTERRUPTS_WANTED) {
		interruptPin(t3);
	} else if (number == SCALE_SIZE) {
		if (*reg(g, SCALE_OPERATION) & SCALES) {
			scale(t3);
		} else {
			turned(t3);
		}
	}
}

// The first card slot's controller. It gives a command to the card and takes its answer, as halves of 16 bits with the lowest
// first and the checksum left out, and passes blocks through a port of 32 bits: each is waited for by a bit in the second
// status, and a run of blocks is stopped by the controller itself. Commands and data take no time. How many bytes and blocks are
// still to come is kept where it has no registers
enum { SLOT_COMMAND = 0x00, SLOT_LOW = 0x08, SLOT_HIGH = 0x0c, SLOT_BLOCKS = 0x14, SLOT_ANSWER = 0x18, SLOT_DONE = 0x38, SLOT_STATE = 0x3c, SLOT_DATA = 0x60,
	SLOT_REGISTERS = 0x100, SLOT_BYTES_LEFT = 0x100, SLOT_BLOCKS_LEFT = 0x104, SLOT_KEPT_END = 0x108 };
enum { SLOT_WITH_DATA = 1 << 11, SLOT_READS = 1 << 12, SLOT_RUN = 1 << 13 };
enum { COMMAND_DONE = 1, RUN_DONE = 4 };   // of SLOT_DONE, taken back by writing them as 0
enum { SLOT_QUIET = 1 << 7, BLOCK_CAME = 1 << 8, BLOCK_WANTED = 1 << 9, SLOT_SILENCE = 1 << 15 };   // of SLOT_STATE
enum { SLOT_PINS = 0x910, SLOT_LOCKED = 1, SLOT_CARD_IN = 4 };   // (a register of the chip's)

static uint32_t* slotRegister(struct W4200* g, uint32_t at) { return &g->card[at >> 2]; }

static void slotCommand(struct T3* t3, uint32_t value) {
	struct W4200* const g = &t3->w4200;
	const uint8_t* const answer = t3->slot.answer;
	bool const answered = t3->cardFirst && t3CardCommand(t3, value & 63, *slotRegister(g, SLOT_HIGH) << 16 | (*slotRegister(g, SLOT_LOW) & 0xffff));
	int const last = answered ? t3->slot.answerSize - 2 : 0;   // what is before the checksum
	for (int i = 0; i < 8; ++i) {
		int const at = last - 2 * i;
		*slotRegister(g, SLOT_ANSWER + 4 * (uint32_t) i) = (at > 0 ? answer[at] : 0u) | (at > 1 ? (uint32_t) answer[at - 1] << 8 : 0u);
	}
	*slotRegister(g, SLOT_DONE) |= COMMAND_DONE;
	*slotRegister(g, SLOT_STATE) |= SLOT_QUIET | (answered ? 0 : SLOT_SILENCE);
	*slotRegister(g, SLOT_BYTES_LEFT) = *slotRegister(g, SLOT_BLOCKS_LEFT) = 0;
	if (answered && (value & SLOT_WITH_DATA) && (value & SLOT_READS ? t3->slot.left : t3CardWaits(t3))) {
		uint32_t const blocks = value & SLOT_RUN ? *slotRegister(g, SLOT_BLOCKS) & 0xffff : 1;
		*slotRegister(g, SLOT_BLOCKS_LEFT) = blocks;
		*slotRegister(g, SLOT_BYTES_LEFT) = blocks ? 512 : 0;
		*slotRegister(g, SLOT_STATE) |= !blocks ? 0 : value & SLOT_READS ? BLOCK_CAME : BLOCK_WANTED;
	}
}

// Four bytes were passed
static void slotPassed(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	uint32_t const how = *slotRegister(g, SLOT_COMMAND);
	if ((*slotRegister(g, SLOT_BYTES_LEFT) -= 4) > 0) {
		return;
	}
	if (--*slotRegister(g, SLOT_BLOCKS_LEFT) > 0) {
		*slotRegister(g, SLOT_BYTES_LEFT) = 512;
		*slotRegister(g, SLOT_STATE) |= how & SLOT_READS ? BLOCK_CAME : BLOCK_WANTED;
		return;
	}
	if (how & SLOT_RUN) {
		t3CardCommand(t3, 12, 0);
	}
	*slotRegister(g, SLOT_DONE) |= RUN_DONE;
}

static uint32_t slotRead(struct T3* t3, uint32_t at) {
	struct W4200* const g = &t3->w4200;
	uint32_t value = 0;
	if (at == SLOT_DATA) {
		if (*slotRegister(g, SLOT_BYTES_LEFT) && (*slotRegister(g, SLOT_COMMAND) & SLOT_READS)) {
			for (int i = 0; i < 4; ++i) {
				value |= (uint32_t) t3CardByte(t3) << i * 8;
			}
			slotPassed(t3);
		}
		return value;
	}
	return at >= SLOT_REGISTERS && at < SLOT_KEPT_END ? 0 : *slotRegister(g, at);
}

static void slotWrite(struct T3* t3, uint32_t at, uint32_t value) {
	struct W4200* const g = &t3->w4200;
	if (at == SLOT_DATA) {
		if (*slotRegister(g, SLOT_BYTES_LEFT) && !(*slotRegister(g, SLOT_COMMAND) & SLOT_READS)) {
			for (int i = 0; i < 4; ++i) {
				t3CardPut(t3, (uint8_t) (value >> i * 8));
			}
			slotPassed(t3);
		}
	} else if (at == SLOT_DONE || at == SLOT_STATE) {
		*slotRegister(g, at) &= value;
	} else if ((at < SLOT_ANSWER || at >= SLOT_DONE) && (at < SLOT_REGISTERS || at >= SLOT_KEPT_END)) {
		*slotRegister(g, at) = value;
		if (at == SLOT_COMMAND) {
			slotCommand(t3, value);
		}
	}
}

// The picture is read from its first line to its last, of a count of lines that is a little more
static bool inBlank(struct W4200* g) {
	uint32_t const lines = (*reg(g, SCREEN_SIZE) >> 16 & 0x3ff) + 1;
	return g->beam * lines / T3_FRAME < (*reg(g, SCREEN_TOP) & 0x3ff);
}

// Its interrupts pull a pin of the MX1 low until they are put out, by writing them back. Only the one for the start of the blank
// is known, which page flips wait for; it is taken to come only while it is wanted
static void interruptPin(struct T3* t3) {
	mx1Pin(t3, 0, 13, !(*reg(&t3->w4200, INTERRUPTS) & *reg(&t3->w4200, INTERRUPTS_WANTED)));
}

void w4200Run(struct T3* t3, uint32_t ticks) {
	struct W4200* const g = &t3->w4200;
	g->beam += ticks;
	if (g->beam >= T3_FRAME) {
		g->beam %= T3_FRAME;
		if (*reg(g, INTERRUPTS_WANTED) & BLANK_BEGINS) {
			*reg(g, INTERRUPTS) |= BLANK_BEGINS;
			interruptPin(t3);
		}
	}
	g->converting = ticks < g->converting ? (uint16_t) (g->converting - ticks) : 0;
}

uint32_t w4200NextEvent(const struct T3* t3) {
	return t3->w4200.registers[INTERRUPTS_WANTED / 4] & BLANK_BEGINS ? T3_FRAME - t3->w4200.beam : T3_FRAME;
}

static uint32_t readRegister(struct T3* t3, uint32_t number) {
	uint32_t const value = *reg(&t3->w4200, number);
	switch (number) {
	case CHIP:
		return 0x57441002;
	case CONVERTER_COUNT:
		return (value & ~0x01f00000u) | (t3->w4200.converting ? 0u : (uint32_t) t3->w4200.sampleCount << 20);
	case CONVERTER_SAMPLES:
		return t3->w4200.sampleCount && !t3->w4200.converting ? t3->w4200.samples[--t3->w4200.sampleCount] : 0;
	case MEMORY_STATUS:
		return value | 1;
	case SLOT_PINS:
		return (value & ~(uint32_t) (SLOT_CARD_IN | SLOT_LOCKED)) | (t3->cardFirst && t3->card.blocks ? SLOT_CARD_IN : 0);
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

bool w4200StandsStill(uint32_t at) { return at < sizeof(((struct W4200*) 0)->settings) || (at - REGISTERS < REGISTERS_SIZE && at - REGISTERS != CONVERTER_SAMPLES); }

uint32_t w4200Read(struct T3* t3, uint32_t at) {
	struct W4200* const g = &t3->w4200;
	return at < sizeof(g->settings) ? g->settings[at >> 2]
		: at - REGISTERS < REGISTERS_SIZE ? readRegister(t3, at - REGISTERS)
		: at - CARD < sizeof(g->card) ? slotRead(t3, at - CARD) : 0;
}

void w4200Write(struct T3* t3, uint32_t at, uint32_t value, uint32_t mask) {
	struct W4200* const g = &t3->w4200;
	if (at < sizeof(g->settings)) {
		g->settings[at >> 2] = (g->settings[at >> 2] & ~mask) | (value & mask);
	} else if (at - REGISTERS < REGISTERS_SIZE) {
		setRegister(t3, at - REGISTERS, (*reg(g, at - REGISTERS) & ~mask) | (value & mask));
	} else if (at - CARD < sizeof(g->card)) {
		slotWrite(t3, at - CARD, (g->card[(at - CARD) >> 2] & ~mask) | (value & mask));
	}
}

bool w4200Lies(const struct T3* t3) { return t3->w4200.registers[SCREEN_CONTROL / 4] & 0x30; }

// The panel stands on its side, so a picture as the user sees it is read turned: down its lines, from their ends
uint32_t w4200Screen(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	const uint8_t* const p = w4200Memory(t3, (*reg(g, SCREEN_AT) & 0xfffffc) - (w4200Lies(t3) ? T3_HEIGHT * 2 - 4 : 0));
	return p ? (uint32_t) (p - t3->ram) : 0;
}

void w4200Draw(struct T3* t3, bool seen) {
	struct W4200* const g = &t3->w4200;
	uint32_t const pitch = *reg(g, SCREEN_PITCH) & 0xffff;
	bool const turned = w4200Lies(t3);
	uint32_t const from = (*reg(g, SCREEN_AT) & 0xfffffc) - (turned ? T3_HEIGHT * 2 - 4 : 0);
	t3->width = turned ? T3_HEIGHT : T3_WIDTH;
	t3->height = turned ? T3_WIDTH : T3_HEIGHT;
	for (int y = 0; seen && y < t3->height; ++y) {
		readLine(t3, from + (uint32_t) y * pitch, t3->width, &t3->picture[y * t3->width]);
	}
}

void w4200Reset(struct T3* t3) {
	struct W4200* const g = &t3->w4200;
	memset(g, 0, sizeof(*g));
	g->settings[4] = 1;
	g->stickX = g->stickY = 512;
	*reg(g, DRAW_MASK) = 0xffffffff;
}
