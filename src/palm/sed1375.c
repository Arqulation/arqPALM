/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "sed1375.h"

#include <string.h>

enum {
	REVISION = 0x00, MODE1 = 0x02, MODE2 = 0x03, WIDTH = 0x04, BLANK = 0x0a, START = 0x0c, START_HIGH = 0x10, STRIDE = 0x11,
	TABLE_AT = 0x15, TABLE = 0x17,
	PART = 0x20,   // (none of its registers: which of a colour's three parts is next)
};

void sedReset(struct S1dState* s) { memset(s->r, 0, sizeof(s->r)); }

// A colour's parts go through one register, one after the other, and then the next colour's
static uint8_t* part(struct S1dState* s) {
	uint8_t* const p = &s->lut[s->r[TABLE_AT]][s->r[PART] % 3];
	s->r[PART] = (uint8_t) ((s->r[PART] + 1) % 3);
	if (!s->r[PART]) {
		s->r[TABLE_AT]++;
	}
	return p;
}

uint8_t sedRead(struct S1dState* s, uint32_t at, bool blanking) {
	if (at < SED_REGISTERS) {
		return at < S1D_MEMORY ? s->memory[at] : 0;
	}
	switch (at -= SED_REGISTERS) {
	case REVISION: return 0x24;   // what it is
	case BLANK: return (uint8_t) ((s->r[BLANK] & 0x3f) | blanking << 7);
	case TABLE: return *part(s);
	default: return s->r[at];
	}
}

void sedWrite(struct S1dState* s, uint32_t at, uint8_t data) {
	if (at < SED_REGISTERS) {
		if (at < S1D_MEMORY) {
			s->memory[at] = data;
		}
		return;
	}
	at -= SED_REGISTERS;
	if (at == TABLE) {
		*part(s) = data & 0xf0;
		return;
	}
	if (at == TABLE_AT) {
		s->r[PART] = 0;
	}
	s->r[at] = data;
}

void sedDraw(const struct S1dState* s, uint32_t* out, int width, int height, int pitch) {
	unsigned const depth = s->r[MODE1] >> 6, bits = 1u << depth;
	bool const off = (s->r[MODE1] & 8) || (s->r[MODE2] & 3) != 3;   // blanked, or saving power
	uint32_t const invert = s->r[MODE1] & 1 ? 0xffffff : 0;
	uint32_t const start = (s->r[START] | (uint32_t) s->r[START + 1] << 8 | (uint32_t) (s->r[START_HIGH] & 1) << 16) * 2;
	uint32_t const stride = (((s->r[WIDTH] & 0x7fu) + 1) << depth) + s->r[STRIDE] * 2u;
	uint32_t colours[256];
	for (unsigned i = 0; i < 1u << bits; i++) {
		const uint8_t* const c = s->lut[i];
		colours[i] = ((uint32_t) (c[0] >> 4) << 16 | (uint32_t) (c[1] >> 4) << 8 | (uint32_t) (c[2] >> 4)) * 0x11 ^ invert;
	}
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			uint32_t const dot = (uint32_t) x << depth, at = start + stride * (uint32_t) y + (dot >> 3);
			unsigned const byte = at < S1D_MEMORY ? s->memory[at] : 0;
			out[y * pitch + x] = off ? 0 : colours[byte >> (8 - bits - (dot & 7)) & ((1u << bits) - 1)];
		}
	}
}
