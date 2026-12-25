/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "s1d13706.h"

#include <string.h>

void s1dReset(struct S1dState* s) {
	memset(s->r, 0, sizeof(s->r));
	s->r[0xa0] = 0x01;   // saving power, until it is told not to
}

uint8_t s1dReadRegister(const struct S1dState* s, uint8_t at, bool blanking) {
	switch (at) {
	case 0x00: return 0x28;   // what it is
	case 0x01: return S1D_MEMORY >> 12;
	case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0f: return 0;   // to write only
	case 0xa0: return (uint8_t) ((s->r[0xa0] & 1) | (s->r[0xa0] & 1) << 3 | blanking << 7);
	case 0xa2: return s->r[0xa2] & 0x80;
	default: return s->r[at];
	}
}

void s1dWriteRegister(struct S1dState* s, uint8_t at, uint8_t data) {
	switch (at) {
	case 0x00: case 0x01: case 0x02: case 0x0c: case 0x0d: case 0x0e: return;   // to read only
	case 0x0b:
		for (int i = 0; i < 3; i++) {
			s->lut[data][i] = s->r[0x0a - i] & 0xfc;
		}
		break;
	case 0x0f:
		for (int i = 0; i < 3; i++) {
			s->r[0x0e - i] = s->lut[data][i];
		}
		break;
	case 0xa2:
		if (data & 1) {
			s1dReset(s);
			return;
		}
		break;
	}
	s->r[at] = data;
}

static uint32_t colour(uint8_t r, uint8_t g, uint8_t b) {
	// 6 bits of each
	return (uint32_t) (r | r >> 6) << 16 | (uint32_t) (g | g >> 6) << 8 | (uint32_t) (b | b >> 6);
}

struct Window { uint32_t start, stride; int x0, y0, x1, y1; };

static uint32_t reg(const struct S1dState* s, uint8_t at, uint32_t mask) {
	return (s->r[at] | (uint32_t) s->r[at + 1] << 8 | (uint32_t) s->r[at + 2] << 16) & mask;
}

void s1dDraw(const struct S1dState* s, uint32_t* out, int width, int height, int pitch) {
	uint8_t const mode = s->r[0x70], effects = s->r[0x71];
	unsigned const depth = mode & 7, bits = 1u << depth;
	if ((s->r[0xa0] & 1) || (mode & 0x80) || depth > 4) {
		for (int y = 0; y < height; y++) {
			memset(out + y * pitch, 0, (size_t) width * sizeof(*out));
		}
		return;
	}
	uint32_t const invert = mode & 0x10 ? 0xffffff : 0;
	uint32_t const swap = (effects & 0x40 ? 1u : 0u) | (effects & 0x80 ? 2u : 0u);
	uint32_t colours[256];
	for (unsigned i = 0; bits < 16 && i < 1u << bits; i++) {
		colours[i] = colour(s->lut[i][0], s->lut[i][1], s->lut[i][2]) ^ invert;
	}
	// The main window, and the one that can be laid over it. (How it turns the picture round isn't in: no Palm's
	// system is known to use that.)
	struct Window windows[2] = { { reg(s, 0x74, 0x1ffff), reg(s, 0x78, 0x3ff), 0, 0, width, height } };
	int count = 1;
	if (effects & 0x10) {
		int const unit = 32 >> depth;
		windows[count++] = (struct Window) {
			reg(s, 0x7c, 0x1ffff), reg(s, 0x80, 0x3ff),
			(int) reg(s, 0x84, 0x3ff) * unit, (int) reg(s, 0x88, 0x3ff), ((int) reg(s, 0x8c, 0x3ff) + 1) * unit, (int) reg(s, 0x90, 0x3ff) + 1,
		};
	}
	for (int n = 0; n < count; n++) {
		struct Window const w = windows[n];
		for (int y = w.y0; y < w.y1 && y < height; y++) {
			uint32_t const line = (w.start + w.stride * (uint32_t) (y - w.y0)) * 4;
			for (int x = w.x0; x < w.x1 && x < width; x++) {
				uint32_t const dot = (uint32_t) (x - w.x0);
				uint32_t colourOf;
				if (depth == 4) {
					uint32_t const at = line + dot * 2;
					uint32_t const low = at ^ swap, high = (at + 1) ^ swap;
					unsigned const v = low < S1D_MEMORY && high < S1D_MEMORY ? s->memory[low] | (unsigned) s->memory[high] << 8 : 0;
					colourOf = ((v >> 11) * 0x21u >> 2) << 16 | ((v >> 5 & 63) * 0x41u >> 4) << 8 | ((v & 31) * 0x21u >> 2);
					colourOf ^= invert;
				} else {
					uint32_t const at = (line + (dot << depth >> 3)) ^ swap;
					unsigned const byte = at < S1D_MEMORY ? s->memory[at] : 0;
					colourOf = colours[byte >> (8 - bits - (dot << depth & 7)) & ((1u << bits) - 1)];
				}
				out[y * pitch + x] = colourOf;
			}
		}
	}
}
