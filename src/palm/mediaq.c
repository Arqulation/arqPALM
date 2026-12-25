/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "mediaq.h"

#include <stddef.h>

enum {
	STATUS = 0x004,                              // room in the engine's two queues, and whether it is busy
	CONTROL = 0x180, START = 0x1b0, STRIDE = 0x1b8,
	COMMAND = 0x200, SIZE = 0x204, TO = 0x208, FROM = 0x20c, CLEAR = 0x210, ONES = 0x21c, ZEROS = 0x220, ALIGN = 0x224,
	ENGINE_STRIDE = 0x228, ENGINE_BASE = 0x22c, PATTERN = 0x240, FORE = 0x248, BACK = 0x24c,
	ORDER = 0x380,                               // bit 0: the processor's words are taken as they are, not byte by byte
	IDENTITY = 0x400, CLASS = 0x408,             // as a PCI card has them
	PALETTE = 0x800, DATA = 0xc00, DATA_END = 0x1000,
	SKIP = MQ_REGISTERS, ACROSS = MQ_REGISTERS + 4, DOWN = MQ_REGISTERS + 8, WAITS = MQ_REGISTERS + 12,
};
// The command: the low byte says what becomes of pattern, source and what is there, as Windows has it
enum {
	KIND = 7 << 8, BLOCK = 2 << 8, LINE = 4 << 8, LEFTWARD = 1 << 11, UPWARD = 1 << 12, FROM_PROCESSOR = 1 << 13, ONE_BIT = 1 << 14,
	PATTERNED = 1 << 15, SEE_THROUGH = 1 << 16, BY_PATTERN = 1 << 17, BITS_THROUGH = 1 << 18, ONES_THROUGH = 1 << 19, SOLID = 1 << 30,
};

static uint32_t reg(const uint8_t* mq, uint32_t r) {
	const uint8_t* const p = mq + MQ_MEMORY + r;
	return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}
static void setReg(uint8_t* mq, uint32_t r, uint32_t v) {
	uint8_t* const p = mq + MQ_MEMORY + r;
	p[0] = (uint8_t) v;
	p[1] = (uint8_t) (v >> 8);
	p[2] = (uint8_t) (v >> 16);
	p[3] = (uint8_t) (v >> 24);
}

struct Engine {
	uint8_t* mq;
	uint32_t command, base, stride, clear, fore, back, mask;
	int patternX, patternY;
	bool wide;     // 16 bits a dot, not 8
};

static struct Engine engine(uint8_t* mq) {
	uint32_t const stride = reg(mq, ENGINE_STRIDE), to = reg(mq, TO);
	bool const wide = stride >> 30 & 1;
	uint32_t const mask = wide ? 0xffff : 0xff;
	return (struct Engine) { .mq = mq, .command = reg(mq, COMMAND), .base = reg(mq, ENGINE_BASE), .stride = stride & 0x3ff, .clear = reg(mq, CLEAR) & mask,
		.fore = reg(mq, FORE) & mask, .back = reg(mq, BACK) & mask, .mask = mask, .patternX = to >> 13 & 7, .patternY = (int) (to >> 29), .wide = wide };
}

static uint8_t* dot(const struct Engine* e, int x, int y) {
	uint32_t const at = e->base + e->stride * (uint32_t) y + ((uint32_t) x << e->wide);
	return e->mq + (at & (e->wide ? MQ_MEMORY - 2 : MQ_MEMORY - 1));
}
static uint32_t get(const struct Engine* e, const uint8_t* p) { return e->wide ? (uint32_t) p[0] << 8 | p[1] : *p; }

// One dot, the i-th across and the j-th down of what is drawn, from the source's
static void put(const struct Engine* e, int x, int y, int i, int j, uint32_t source) {
	uint32_t pattern = e->fore;
	if (!(e->command & SOLID) && e->command & PATTERNED) {
		bool const one = e->mq[MQ_MEMORY + PATTERN + ((j + e->patternY) & 7)] >> (7 - ((i + e->patternX) & 7)) & 1;
		if (e->command & BITS_THROUGH && one == !!(e->command & ONES_THROUGH)) {
			return;
		}
		pattern = one ? e->fore : e->back;
	}
	if (e->command & SEE_THROUGH && (e->command & BY_PATTERN ? pattern : source) == e->clear) {
		return;
	}
	uint8_t* const p = dot(e, x, y);
	uint32_t const there = get(e, p);
	uint32_t v = 0;
	for (int n = 0; n < 8; n++) {
		if (e->command >> n & 1) {
			v |= (n & 4 ? pattern : ~pattern) & (n & 2 ? source : ~source) & (n & 1 ? there : ~there);
		}
	}
	if (e->wide) {
		p[0] = (uint8_t) (v >> 8);
		p[1] = (uint8_t) v;
	} else {
		*p = (uint8_t) v;
	}
}

static void block(const struct Engine* e) {
	uint32_t const size = reg(e->mq, SIZE), to = reg(e->mq, TO), from = reg(e->mq, FROM);
	int const width = size & 0xfff, height = size >> 16 & 0xfff, toX = to & 0xfff, toY = to >> 16 & 0xfff, fromX = from & 0xfff, fromY = from >> 16 & 0xfff;
	for (int n = 0; n < height; n++) {
		int const j = e->command & UPWARD ? height - 1 - n : n;
		for (int m = 0; m < width; m++) {
			int const i = e->command & LEFTWARD ? width - 1 - m : m;
			put(e, toX + i, toY + j, i, j, get(e, dot(e, fromX + i, fromY + j)));
		}
	}
}

// Where it starts and how far it goes each way are in one: 13 bits and 17, the long way first. The size has the error it
// starts with, 17 bits, how many dots, and whether down is the long way.
static void line(const struct Engine* e) {
	uint32_t const size = reg(e->mq, SIZE), a = reg(e->mq, TO), b = reg(e->mq, FROM);
	int const count = size >> 17 & 0xfff, far = (int) (a >> 13 & 0xffff), aside = (int) (b >> 13 & 0xffff);
	int const right = e->command & LEFTWARD ? -1 : 1, down = e->command & UPWARD ? -1 : 1;
	bool const steep = size >> 29 & 1;
	int error = (int) (size & 0xffff) - (size & 0x10000 ? 0x10000 : 0);
	int x = a & 0xfff, y = b & 0xfff;
	for (int n = 0; n < count; n++) {
		put(e, x, y, n, 0, 0);
		error += 2 * aside;
		bool const over = error >= 0;
		if (over) {
			error -= 2 * far;
		}
		x += !steep || over ? right : 0;
		y += steep || over ? down : 0;
	}
}

static void command(uint8_t* mq) {
	struct Engine const e = engine(mq);
	setReg(mq, WAITS, 0);
	if ((e.command & KIND) == LINE) {
		line(&e);
	} else if ((e.command & KIND) == BLOCK && e.command & FROM_PROCESSOR) {
		setReg(mq, SKIP, reg(mq, ALIGN) & 0x3f);
		setReg(mq, ACROSS, 0);
		setReg(mq, DOWN, 0);
		setReg(mq, WAITS, (reg(mq, SIZE) & 0xfff) && (reg(mq, SIZE) >> 16 & 0xfff));
	} else if ((e.command & KIND) == BLOCK) {
		block(&e);
	}
}

// Two bytes from the processor. A row starts some bits in, and some are left out between one and the next.
static void data(uint8_t* mq, uint8_t first, uint8_t second) {
	if (!reg(mq, WAITS)) {
		return;
	}
	struct Engine const e = engine(mq);
	bool const oneBit = e.command & ONE_BIT;
	uint32_t const size = reg(mq, SIZE), to = reg(mq, TO), ones = reg(mq, ONES) & e.mask, zeros = reg(mq, ZEROS) & e.mask;
	int const width = size & 0xfff, height = size >> 16 & 0xfff, bits = oneBit ? 1 : e.wide ? 16 : 8;
	uint32_t const word = !oneBit && e.wide ? (uint32_t) second << 8 | first : (uint32_t) first << 8 | second;
	int skip = (int) reg(mq, SKIP), x = (int) reg(mq, ACROSS), y = (int) reg(mq, DOWN);
	for (int left = 16; left >= bits && y < height;) {
		if (skip) {
			int const n = skip < left ? skip : left;
			skip -= n;
			left -= n;
			continue;
		}
		left -= bits;
		uint32_t v = word >> left & ((1u << bits) - 1);
		bool const through = oneBit && e.command & BITS_THROUGH && v == !!(e.command & ONES_THROUGH);
		if (oneBit) {
			v = v ? ones : zeros;
		}
		if (!through) {
			put(&e, (int) (to & 0xfff) + x, (int) (to >> 16 & 0xfff) + y, x, y, v);
		}
		if (++x == width) {
			x = 0;
			y++;
			skip = (int) (reg(mq, ALIGN) >> 25);
		}
	}
	setReg(mq, SKIP, (uint32_t) skip);
	setReg(mq, ACROSS, (uint32_t) x);
	setReg(mq, DOWN, (uint32_t) y);
	setReg(mq, WAITS, y < height);
}

uint16_t mqRead(const uint8_t* mq, uint32_t at) {
	if (at < MQ_MEMORY) {
		return (uint16_t) (mq[at] << 8 | mq[at + 1]);
	}
	uint32_t const r = (at - MQ_MEMORY) & ~3u;
	uint32_t const v = r == STATUS ? 0x1010          // it is done with everything at once: there is room for 16 in both
		: r == IDENTITY ? 0x01204d51 : r == CLASS ? 0x03800000 : reg(mq, r);
	uint16_t const half = (uint16_t) (at & 2 ? v >> 16 : v);
	return mq[MQ_MEMORY + ORDER] & 1 ? half : (uint16_t) (half << 8 | half >> 8);
}

void mqWrite(uint8_t* mq, uint32_t at, uint16_t word, bool upper, bool lower) {
	bool const turned = at >= MQ_MEMORY && mq[MQ_MEMORY + ORDER] & 1;
	uint8_t const high = (uint8_t) (word >> 8), low = (uint8_t) word;
	uint32_t const r = at - MQ_MEMORY;
	if (at >= MQ_MEMORY && r >= DATA && r < DATA_END) {
		data(mq, turned ? low : high, turned ? high : low);
		return;
	}
	if (upper) {
		mq[at + turned] = high;
	}
	if (lower) {
		mq[at + !turned] = low;
	}
	if (at >= MQ_MEMORY && r == COMMAND + 2) {
		command(mq);
	}
}

void mqDraw(const uint8_t* mq, uint32_t* out, int width, int height, int pitch) {
	uint32_t const control = reg(mq, CONTROL), start = reg(mq, START), stride = reg(mq, STRIDE) & 0xffff;
	bool const on = (control & 9) == 9, wide = (control >> 4 & 15) == 12;   // the controller, and its picture; 16 bits a dot
	unsigned const depth = control >> 4 & 3, bits = 1u << depth;            // or 1, 2, 4 or 8
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			uint32_t v = 0;
			if (on && wide) {
				const uint8_t* const p = mq + ((start + stride * (uint32_t) y + 2 * (uint32_t) x) & (MQ_MEMORY - 2));
				uint32_t const c = (uint32_t) p[0] << 8 | p[1], r = c >> 11, g = c >> 5 & 63, b = c & 31;
				v = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
			} else if (on) {
				uint32_t const across = (uint32_t) x << depth, at = (start + stride * (uint32_t) y + (across >> 3)) & (MQ_MEMORY - 1);
				const uint8_t* const c = mq + MQ_MEMORY + PALETTE + 4 * (mq[at] >> (8 - bits - (across & 7)) & ((1u << bits) - 1));
				v = (uint32_t) c[0] << 16 | (uint32_t) c[1] << 8 | c[2];
			}
			out[y * pitch + x] = v;
		}
	}
}
