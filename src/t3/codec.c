/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include <string.h>

// TI's TSC2101: touch screen, battery and sound, in pages of registers behind a serial bus of 16-bit words. The first word
// after its select falls is a command; the words after it go through the registers from there

enum { DATA_X = 0, DATA_Y = 1, DATA_Z1 = 2, DATA_Z2 = 3, DATA_BATTERY = 5, DATA_AUX1 = 7, DATA_AUX2 = 8, DATA_TEMP1 = 9, DATA_TEMP2 = 10 };
// Which bit of the status says that a reading is new
static const uint8_t newBit[11] = { 10, 9, 8, 7, 0, 6, 0, 4, 3, 2, 1 };

void t3CodecReset(struct T3Codec* c) {
	bool const down = c->down;
	uint16_t const x = c->x, y = c->y;
	memset(c, 0, sizeof(*c));
	c->down = down;
	c->x = x;
	c->y = y;
	c->page[1][1] = 0x8000;
	c->page[1][3] = 0x0002;
	c->page[1][4] = 0xffff;
	c->page[2][1] = c->page[2][2] = 0xff00;
	c->page[2][2] = 0xffff;
	c->page[2][5] = 0xfffc;
	c->page[2][37] = 0xffff;
}

static void measured(struct T3Codec* c, int which, uint16_t value) {
	c->page[0][which] = value;
	c->page[1][1] |= 0x0800 | 1u << newBit[which];
}

static void scan(struct T3Codec* c) {
	unsigned const mode = c->page[1][0] >> 10 & 15;
	bool const down = c->down;
	if (mode == 1 || mode == 2 || mode == 3) {
		measured(c, DATA_X, down ? c->x : 0);
	}
	if (mode == 1 || mode == 2 || mode == 4) {
		measured(c, DATA_Y, down ? c->y : 0xfff);
	}
	if (mode == 2 || mode == 5) {
		measured(c, DATA_Z1, down ? 0x400 : 0);
		measured(c, DATA_Z2, down ? 0x800 : 0xfff);
	}
	if (mode == 6 || mode == 11) {
		measured(c, DATA_BATTERY, c->battery);
	}
	if (mode == 8 || mode == 11) {
		measured(c, DATA_AUX1, c->aux);
	}
	if (mode == 7 || mode == 11) {
		measured(c, DATA_AUX2, 0x800);
	}
	if (mode == 10) {
		measured(c, DATA_TEMP1, 0x400);
	}
	if (mode == 12) {
		measured(c, DATA_TEMP2, 0x480);
	}
}

void t3CodecPen(struct T3Codec* c, bool down, uint16_t x, uint16_t y) {
	c->down = down;
	c->x = x;
	c->y = y;
	// It scans by itself while the pen is down, if told to
	if (down && (c->page[1][0] & 0x8000)) {
		scan(c);
	}
}

static uint16_t readRegister(struct T3Codec* c, unsigned page, unsigned at) {
	if (page > 3) {
		return 0xffff;
	}
	uint16_t value = c->page[page][at];
	if (page == 0 && at < 11) {
		c->page[1][1] &= ~(1u << newBit[at]);
		if (!(c->page[1][1] & 0x07de)) {
			c->page[1][1] &= ~0x0800u;
		}
		if (c->down && (c->page[1][0] & 0x8000) && !(c->page[1][1] & 0x0800)) {
			scan(c);
		}
	} else if (page == 1 && at == 0) {
		value = (value & 0x3fff) | 0x4000 | (c->down ? 0x8000 : 0);
	}
	return value;
}

static void writeRegister(struct T3Codec* c, unsigned page, unsigned at, uint16_t value) {
	if (page == 0 || page > 2) {
		return;
	}
	if (page == 1 && at == 4) {
		if (value == 0xbb00) {
			uint16_t const battery = c->battery, aux = c->aux;
			t3CodecReset(c);
			c->battery = battery;
			c->aux = aux;
			c->selected = c->commanded = true;
		}
		return;
	}
	if (page == 1 && at == 1) {
		value = (value & 0xc000) | (c->page[1][1] & 0x3fff);
	}
	if (page == 2 && at == 37) {
		return;
	}
	c->page[page][at] = value;
	if (page == 1 && at == 0 && !(value & 0x4000) && (!(value & 0x8000) || c->down)) {
		scan(c);
	}
}

void t3CodecSelect(struct T3Codec* c, bool selected) {
	if (selected != c->selected) {
		c->selected = selected;
		c->commanded = false;
	}
}

uint16_t t3CodecWord(struct T3Codec* c, uint16_t word) {
	if (!c->selected) {
		return 0xffff;
	}
	if (!c->commanded) {
		c->commanded = true;
		c->command = word;
		return 0;
	}
	unsigned const page = c->command >> 11 & 15, at = c->command >> 5 & 63;
	uint16_t value = 0;
	if (c->command & 0x8000) {
		value = readRegister(c, page, at);
	} else {
		writeRegister(c, page, at, word);
	}
	if (at < 63) {
		c->command += 32;
	}
	return value;
}
