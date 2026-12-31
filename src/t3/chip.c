/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include "jit.h"

#include <string.h>

// The units of Intel's PXA26x that the Tungsten T3's system uses

static void say(struct T3* t3, const char* what, uint32_t address, uint32_t value) {
	if (t3->log) {
		t3->log(t3, what, address, value);
	}
}

void t3Interrupt(struct T3* t3, int number, bool on) {
	if (on) {
		t3->chip.intPending |= 1u << number;
	} else {
		t3->chip.intPending &= ~(1u << number);
	}
}

// The buttons: a pressed one joins its row to its column, and columns are high unless a row pulls them low
static const uint8_t buttonRows[T3_ROWS] = { 33, 19, 20, 21, 22 };
static const uint8_t buttonColumns[T3_COLUMNS] = { 0, 10, 11 };

static uint32_t pinLevels(const struct T3Chip* c, int bank) {
	uint32_t in = c->pinIn[bank];
	for (int i = 0; c->buttons >> i && bank == 0; ++i) {
		int const row = buttonRows[i / T3_COLUMNS];
		if ((c->buttons >> i & 1) && (c->pinDirection[row >> 5] & ~c->pinOut[row >> 5]) >> (row & 31) & 1) {
			in &= ~(1u << buttonColumns[i % T3_COLUMNS]);
		}
	}
	return (c->pinOut[bank] & c->pinDirection[bank]) | (in & ~c->pinDirection[bank]);
}

static void pinInterrupts(struct T3* t3) {
	struct T3Chip* const c = &t3->chip;
	t3Interrupt(t3, T3_INT_GPIO0, c->pinEdge[0] & 1);
	t3Interrupt(t3, T3_INT_GPIO1, c->pinEdge[0] & 2);
	t3Interrupt(t3, T3_INT_GPIO, (c->pinEdge[0] & ~3u) || c->pinEdge[1] || c->pinEdge[2]);
}

// What this machine has on its pins
enum { PIN_CODEC_SELECT = 24, PIN_PEN = 37, PIN_POWER_CHIP = 14 };

static void pinsMoved(struct T3* t3, int bank, uint32_t before) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const now = pinLevels(c, bank);
	c->pinEdge[bank] |= (now & ~before & c->pinRising[bank]) | (before & ~now & c->pinFalling[bank]);
	pinInterrupts(t3);
	if (bank == 0) {
		t3CodecSelect(&c->codec, !(now >> PIN_CODEC_SELECT & 1));
	}
}

void t3Pin(struct T3* t3, int pin, bool high) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const before = pinLevels(c, pin >> 5), bit = 1u << (pin & 31);
	c->pinIn[pin >> 5] = high ? c->pinIn[pin >> 5] | bit : c->pinIn[pin >> 5] & ~bit;
	pinsMoved(t3, pin >> 5, before);
}

void t3Buttons(struct T3* t3, uint32_t down) {
	if (t3->zodiac) {
		// Each is a pin of a port, low while it is held
		static const uint8_t pins[ZODIAC_BUTTONS][2] = { { 3, 9 }, { 3, 8 }, { 3, 14 }, { 3, 10 }, { 0, 8 }, { 0, 9 }, { 3, 7 }, { 3, 12 }, { 0, 7 } };
		for (int i = 0; i < ZODIAC_BUTTONS; ++i) {
			mx1Pin(t3, pins[i][0], pins[i][1], !(down >> i & 1));
		}
		return;
	}
	uint32_t const before = pinLevels(&t3->chip, 0);
	t3->chip.buttons = down;
	pinsMoved(t3, 0, before);
}

static struct T3DmaChannel* soundChannel(struct T3Chip*);
static void soundRun(struct T3*, uint32_t ticks);

void t3Pen(struct T3* t3, bool down, int x, int y) {
	if (t3->zodiac) {
		mx1Pen(t3, down, x, y);
		return;
	}
	struct T3Chip* const c = &t3->chip;
	x = x < 0 ? 0 : x >= T3_WIDTH ? T3_WIDTH - 1 : x;
	y = y < 0 ? 0 : y >= T3_HEIGHT ? T3_HEIGHT - 1 : y;
	// Its readings fall to the right and downwards
	t3CodecPen(&c->codec, down, (uint16_t) (3800 - x * 3500 / T3_WIDTH), (uint16_t) (3800 - y * 3500 / T3_HEIGHT));
	t3Pin(t3, PIN_PEN, !down);
}

static void timerInterrupts(struct T3* t3) {
	for (int i = 0; i < 4; ++i) {
		t3Interrupt(t3, T3_INT_TIMER0 + i, t3->chip.timerStatus >> i & 1);
	}
}

static void rtcInterrupts(struct T3* t3) {
	t3Interrupt(t3, T3_INT_RTC_ALARM, t3->chip.rtcStatus & 1);
	t3Interrupt(t3, T3_INT_RTC_SECOND, t3->chip.rtcStatus & 2);
}

uint32_t t3NextEvent(const struct T3* t3) {
	if (t3->zodiac) {
		return mx1NextEvent(t3);
	}
	const struct T3Chip* const c = &t3->chip;
	uint32_t next = T3_CLOCK - c->rtcPart;
	for (int i = 0; i < 4; ++i) {
		uint32_t const wait = c->timerMatch[i] - c->timer;
		if (wait && wait < next) {
			next = wait;
		}
	}
	// Sound's end is seen soon after it, also by an idle processor
	return next > 512 && soundChannel((struct T3Chip*) c) ? 512 : next;
}

uint32_t t3NextEnd(struct T3* t3) {
	if (t3->zodiac) {
		return mx1NextEnd(t3);
	}
	struct T3Chip* const c = &t3->chip;
	if (c->wire.leaving) {   // (counted in slices)
		return 0;
	}
	const struct T3DmaChannel* const d = soundChannel(c);
	if (!d || !(c->plain[4][0] & 1)) {
		return UINT32_MAX;
	}
	uint32_t const divider = c->plain[4][0x60 >> 2] & 0x7f, wait = 32 * (divider ? divider : 26), pairs = ((d->command & 0x1fff) + 3) / 4;
	uint32_t const parts = (pairs ? pairs : 1) * wait;
	return parts > c->soundPart ? (parts - c->soundPart + 4) / 5 : 0;
}

void t3ChipCatchUp(struct T3* t3) {
	uint32_t const owed = t3->owed;
	if (owed) {
		t3->owed = 0;
		t3->due = t3->due > owed ? t3->due - owed : 0;
		t3->end = t3->end > owed ? t3->end - owed : 0;
		t3ChipRun(t3, owed);
	}
}

void t3ChipRun(struct T3* t3, uint32_t ticks) {
	if (t3->zodiac) {
		mx1Run(t3, ticks);
		return;
	}
	struct T3Chip* const c = &t3->chip;
	if (!(c->pinIn[0] >> T3_PIN_CARD & 1) != !!t3->card.blocks) {
		t3Pin(t3, T3_PIN_CARD, !t3->card.blocks);
	}
	if (c->wire.leaving && --c->wire.leaving == 0) {
		c->wire.status &= ~5u;
	}
	for (int i = 0; i < 4; ++i) {
		uint32_t const wait = c->timerMatch[i] - c->timer;
		if (wait && wait <= ticks && (c->timerEnable >> i & 1)) {
			c->timerStatus |= 1u << i;
		}
	}
	c->timer += ticks;
	timerInterrupts(t3);
	soundRun(t3, ticks);
	c->rtcPart += ticks;
	if (c->rtcPart >= T3_CLOCK) {
		c->rtcPart -= T3_CLOCK;
		++c->rtc;
		if (c->rtcStatus & 8) {
			c->rtcStatus |= 2;
		}
		if ((c->rtcStatus & 4) && c->rtc == c->rtcAlarm) {
			c->rtcStatus |= 1;
		}
		rtcInterrupts(t3);
	}
}

static uint32_t readWord(struct T3* t3, uint32_t at) {
	uint8_t* const p = t3Memory(t3, at & ~3u, false);
	uint32_t v = 0;
	if (p) {
		memcpy(&v, p, 4);
	}
	return v;
}

enum { DMA_RUN = 1u << 31, DMA_NO_FETCH = 1 << 30, DMA_STOPPED = 8, DMA_ENDED = 4, DMA_STARTED = 2, DMA_ERROR = 1 };
enum { UNIT_SOUND = 0x40400080 };

static void dmaInterrupts(struct T3* t3);

static void dmaStop(struct T3* t3, struct T3DmaChannel* d, uint32_t why) {
	d->status = (d->status & ~(uint32_t) DMA_RUN) | DMA_STOPPED | why;
	d->going = false;
	dmaInterrupts(t3);
}

static bool dmaFetch(struct T3* t3, struct T3DmaChannel* d) {
	if (!(d->status & DMA_NO_FETCH)) {
		if (d->descriptor & 1) {
			dmaStop(t3, d, 0);
			return false;
		}
		uint32_t const at = d->descriptor & ~15u;
		d->descriptor = readWord(t3, at);
		d->source = readWord(t3, at + 4);
		d->target = readWord(t3, at + 8);
		d->command = readWord(t3, at + 12);
	}
	d->going = true;
	if (d->command & 1 << 22) {
		d->status |= DMA_STARTED;
	}
	return true;
}

// A descriptor is done: the next, or the end
static bool dmaNext(struct T3* t3, struct T3DmaChannel* d) {
	if (d->command & 1 << 21) {
		d->status |= DMA_ENDED;
	}
	if (d->status & DMA_NO_FETCH) {
		dmaStop(t3, d, 0);
		return false;
	}
	bool const more = dmaFetch(t3, d);
	dmaInterrupts(t3);
	return more;
}

// Memory to memory at once; for a unit, when that unit asks
static void dmaStart(struct T3* t3, int channel) {
	struct T3DmaChannel* const d = &t3->chip.dma[channel];
	if (!dmaFetch(t3, d)) {
		return;
	}
	for (int guard = 0; guard < 4096 && !(d->command & 0x30000000); ++guard) {
		for (; d->command & 0x1fff; --d->command) {
			const uint8_t* const from = t3Memory(t3, d->source, false);
			uint8_t* const to = t3Memory(t3, d->target, true);
			if (!from || !to) {
				say(t3, "dma to nowhere", d->source, d->target);
				dmaStop(t3, d, DMA_ERROR);
				return;
			}
			*to = *from;
			t3->touched[(to - t3->ram) >> 12] = 0xff;
			if (t3->codePages && t3->codePages[(to - t3->ram) >> 12]) {
				t3JitWrote(t3, (uint32_t) (to - t3->ram), 1);
			}
			d->source += d->command >> 31;
			d->target += d->command >> 30 & 1;
		}
		if (!dmaNext(t3, d)) {
			return;
		}
	}
	if (d->command & 0x30000000) {
		say(t3, "dma for a unit", d->source, d->target);
	}
}

// The sound port takes a pair of 16-bit samples 576000 / its divider times a second, from whichever channel feeds it
static struct T3DmaChannel* soundChannel(struct T3Chip* c) {
	for (int i = 0; i < 16; ++i) {
		if ((c->dma[i].status & DMA_RUN) && c->dma[i].going && (c->dma[i].command & 1 << 28) && c->dma[i].target == UNIT_SOUND) {
			return &c->dma[i];
		}
	}
	return NULL;
}

static void soundRun(struct T3* t3, uint32_t ticks) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const divider = c->plain[4][0x60 >> 2] & 0x7f;
	uint32_t const wait = 32 * (divider ? divider : 26);
	c->soundPart += ticks * 5;
	while (c->soundPart >= wait) {
		c->soundPart -= wait;
		struct T3DmaChannel* const d = soundChannel(c);
		uint32_t pair = 0;
		if (d && (c->plain[4][0] & 1)) {
			pair = readWord(t3, d->source);
			d->source += 4;
			uint32_t const length = d->command & 0x1fff;
			d->command -= length > 4 ? 4 : length;
			if (!(d->command & 0x1fff)) {
				dmaNext(t3, d);
			}
		}
		if (c->soundCount < T3_SOUND) {
			c->sound[c->soundCount++] = pair;
		}
	}
}

static void dmaInterrupts(struct T3* t3) {
	bool on = false;
	for (int i = 0; i < 16; ++i) {
		uint32_t const s = t3->chip.dma[i].status;
		on |= (s & 7) || ((s & 0x20000000) && (s & 8));
	}
	t3Interrupt(t3, T3_INT_DMA, on);
}

static uint32_t serialStatus(const struct T3Serial* s) {
	unsigned const threshold = (s->control[1] >> 10 & 15) + 1;
	return s->status | 4 | (s->count ? 8 : 0) | (s->control[0] & 0x80 ? 0x20 : 0) | (s->count >= threshold ? 0x40 : 0) | (uint32_t) (s->count ? s->count - 1 : 15) << 12;
}

static void serialInterrupts(struct T3* t3) {
	const struct T3Serial* const s = &t3->chip.serial;
	uint32_t const status = serialStatus(s);
	t3Interrupt(t3, T3_INT_SSP, ((status & 0x40) && (s->control[1] & 1)) || ((status & 0x20) && (s->control[1] & 2)) || (status & 0x80));
}

static uint32_t serialRead(struct T3* t3, uint32_t r) {
	struct T3Serial* const s = &t3->chip.serial;
	uint32_t value = 0;
	if (r < 8) {
		return s->control[r >> 2];
	}
	if (r == 8) {
		return serialStatus(s);
	}
	if (r == 0x10 && s->count) {
		value = s->in[0];
		memmove(s->in, s->in + 1, sizeof(s->in) - sizeof(s->in[0]));
		--s->count;
		serialInterrupts(t3);
	}
	return value;
}

static void serialWrite(struct T3* t3, uint32_t r, uint32_t value) {
	struct T3Serial* const s = &t3->chip.serial;
	if (r < 8) {
		s->control[r >> 2] = value;
		if (!(s->control[0] & 0x80)) {
			s->count = 0;
			s->status = 0;
		}
	} else if (r == 8) {
		s->status &= ~(value & 0x80);
	} else if (r == 0x10 && (s->control[0] & 0x80)) {
		uint16_t const answer = t3CodecWord(&t3->chip.codec, (uint16_t) value);
		if (s->count < 16) {
			s->in[s->count++] = answer;
		} else {
			s->status |= 0x80;
		}
	}
	serialInterrupts(t3);
}

// The two-wire bus, a byte at a time. The power chip, a TPS65010 by its address, only keeps its registers,
// but for its own four pins: those that are inputs say what they see, and that is nothing pressed (the power button is
// on the first, high when held)
enum { WIRE_POWER = 0x48, POWER_PINS = 0x10 };
static uint8_t powerRead(const struct T3Wire* w, unsigned at) {
	uint8_t const v = w->power[at];
	return at != POWER_PINS ? v : (uint8_t) ((v & (0xf0 | v >> 4)) | (w->held && !(v & 0x10)));
}

static void wireByte(struct T3* t3) {
	struct T3Wire* const w = &t3->chip.wire;
	uint32_t const c = w->control;
	w->status &= ~2u;
	w->leaving = 0;
	if (c & 1) {
		w->address = (uint8_t) w->data;
		w->named = w->address & 1;
		w->status = (w->status & ~1u) | (w->address & 1) | 4;
		w->status |= 0x40;
		if (w->address >> 1 != WIRE_POWER) {
			w->status |= 0x402;
		}
	} else if (w->address >> 1 != WIRE_POWER) {
		w->status |= w->address & 1 ? 0x80 : 0x442;
	} else if (w->address & 1) {
		w->data = powerRead(w, w->at++ & 31);
		w->status |= 0x80 | (c >> 1 & 2);
	} else {
		if (w->named) {
			w->power[w->at++ & 31] = (uint8_t) w->data;
		} else {
			w->at = (uint8_t) w->data;
			w->named = true;
		}
		w->status |= 0x40;
	}
	say(t3, "wire", w->address, w->data);
	if (c & 2) {
		w->leaving = 2;   // (the system looks that it is busy still once the last byte went)
	}
	w->control &= ~8u;
	t3Interrupt(t3, T3_INT_I2C, (c & 0x100 && w->status & 0x40) || (c & 0x200 && w->status & 0x80) || (c & 0x400 && w->status & 0x400));
}

static uint32_t* wireRegister(struct T3Wire* w, uint32_t r) {
	switch (r) {
	case 0x1688: return &w->data;
	case 0x1690: return &w->control;
	case 0x1698: return &w->status;
	case 0x16a0: return &w->own;
	default: return NULL;
	}
}

static uint32_t* plainUnit(struct T3* t3, uint32_t at) {
	unsigned const page = (at >> 20 & 15) | (at >> 20 & 0x10);
	return &t3->chip.plain[page & 31][at >> 2 & 63];
}

static uint32_t readUnit(struct T3* t3, uint32_t at) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const r = at & 0xffff;
	switch (at >> 20) {
	case 0x400:
		if (r < 0x40) {
			return c->dma[r >> 2].status;
		}
		if (r == 0xf0) {
			uint32_t v = 0;
			for (int i = 0; i < 16; ++i) {
				uint32_t const s = c->dma[i].status;
				v |= (uint32_t) ((s & 7) || ((s & 0x20000000) && (s & 8))) << i;
			}
			return v;
		}
		if (r >= 0x100 && r < 0x1a0) {
			return c->dmaRequest[(r - 0x100) >> 2];
		}
		if (r >= 0x200 && r < 0x300) {
			return (&c->dma[(r - 0x200) >> 4].descriptor)[r >> 2 & 3];
		}
		break;
	case 0x410:
		return serialRead(t3, r);
	case 0x404:
		// The sound port has room, and asks for more
		if (r == 0x0c) {
			return 9;
		}
		break;
	case 0x403: {
		const uint32_t* const w = wireRegister(&c->wire, r);
		return w ? *w : r == 0x1680 ? 3 : 0;
	}
	case 0x401: case 0x402: case 0x407:
		// A serial port with nothing on the other end: always ready to send
		if (r == 0x14) {
			return 0x60;
		}
		if (r == 0x08) {
			return 1;
		}
		if (r == 0) {
			return 0;
		}
		break;
	case 0x409:
		switch (r) {
		case 0: return c->rtc;
		case 4: return c->rtcAlarm;
		case 8: return c->rtcStatus;
		case 12: return c->rtcTrim;
		}
		break;
	case 0x40a:
		switch (r) {
		case 0: case 4: case 8: case 12: return c->timerMatch[r >> 2];
		// As far as it is into this slice
		case 0x10: return c->timer;
		case 0x14: return c->timerStatus;
		case 0x18: return c->watchdog;
		case 0x1c: return c->timerEnable;
		}
		break;
	case 0x40d:
		switch (r) {
		case 0: return c->intPending & c->intMask & ~c->intFast;
		case 4: return c->intMask;
		case 8: return c->intFast;
		case 12: return c->intPending & c->intMask & c->intFast;
		case 0x10: return c->intPending;
		case 0x14: return c->intIdle;
		}
		break;
	case 0x40e: {
		unsigned const bank = (r >> 2) % 3;
		if (r < 0x0c) {
			return pinLevels(c, bank);
		}
		if (r < 0x18) {
			return c->pinDirection[bank];
		}
		if (r < 0x30) {
			return 0;
		}
		if (r < 0x3c) {
			return c->pinRising[bank];
		}
		if (r < 0x48) {
			return c->pinFalling[bank];
		}
		if (r < 0x54) {
			return c->pinEdge[bank];
		}
		if (r < 0x6c) {
			return c->pinFunction[(r - 0x54) >> 2];
		}
		break;
	}
	case 0x40f:
		return r == 0x30 ? c->resetStatus : c->power[r >> 2 & 15];
	case 0x413:
		// The slow crystal is on and steady
		return r == 8 ? c->clocks[2] | 1 : c->clocks[(r >> 2) % 3];
	case 0x440:
		if (r < 0x10) {
			return c->lcd[r >> 2];
		}
		if (r == 0x38) {
			return c->lcdStatus;
		}
		if (r >= 0x200 && r < 0x220) {
			return (&c->lcdDma[(r - 0x200) >> 4].descriptor)[r >> 2 & 3];
		}
		break;
	case 0x480:
		return c->memory[r >> 2 & 31];
	default:
		break;
	}
	return at >> 28 == 4 ? *plainUnit(t3, at) : 0;
}

static void writeUnit(struct T3* t3, uint32_t at, uint32_t value) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const r = at & 0xffff;
	switch (at >> 20) {
	case 0x400:
		if (r < 0x40) {
			struct T3DmaChannel* const d = &c->dma[r >> 2];
			bool const was = d->status & 0x80000000;
			d->status = (value & 0xe0000000) | (d->status & 0x10f & ~(value & 7));
			if (value & DMA_RUN) {
				d->status &= ~(uint32_t) DMA_STOPPED;
				if (!was) {
					dmaStart(t3, r >> 2);
				}
			} else {
				d->status |= DMA_STOPPED;
				d->going = false;
			}
			dmaInterrupts(t3);
			return;
		}
		if (r >= 0x100 && r < 0x1a0) {
			c->dmaRequest[(r - 0x100) >> 2] = value;
			return;
		}
		if (r >= 0x200 && r < 0x300) {
			(&c->dma[(r - 0x200) >> 4].descriptor)[r >> 2 & 3] = value;
			return;
		}
		break;
	case 0x410:
		serialWrite(t3, r, value);
		return;
	case 0x403: {
		uint32_t* const w = wireRegister(&c->wire, r);
		if (r == 0x1698) {
			c->wire.status &= ~(value & 0x7f0);
			t3Interrupt(t3, T3_INT_I2C, false);
		} else if (w) {
			*w = value;
			if (r == 0x1690) {
				if (value & 0x4000) {
					memset(&c->wire.status, 0, sizeof(c->wire.status));
				} else if (value & 8) {
					wireByte(t3);
				} else if (value & 0x10) {
					c->wire.status &= ~5u;
				}
			}
		}
		return;
	}
	case 0x409:
		switch (r) {
		case 0:
			c->rtc = value;
			c->rtcPart = 0;
			return;
		case 4:
			c->rtcAlarm = value;
			return;
		case 8:
			c->rtcStatus = (c->rtcStatus & 3 & ~value) | (value & 12);
			rtcInterrupts(t3);
			return;
		case 12:
			c->rtcTrim = value;
			return;
		}
		break;
	case 0x40a:
		switch (r) {
		case 0: case 4: case 8: case 12:
			c->timerMatch[r >> 2] = value;
			t3->left = 0;
			return;
		case 0x10:
			c->timer = value;
			return;
		case 0x14:
			c->timerStatus &= ~value;
			timerInterrupts(t3);
			return;
		case 0x18:
			c->watchdog |= value & 1;
			return;
		case 0x1c:
			c->timerEnable = value & 15;
			return;
		}
		break;
	case 0x40d:
		switch (r) {
		case 4:
			c->intMask = value;
			return;
		case 8:
			c->intFast = value;
			return;
		case 0x14:
			c->intIdle = value;
			return;
		}
		break;
	case 0x40e: {
		unsigned const bank = (r >> 2) % 3;
		uint32_t const before = pinLevels(c, bank), columns = pinLevels(c, 0);
		if (r >= 0x54 && r < 0x6c) {
			c->pinFunction[(r - 0x54) >> 2] = value;
			return;
		}
		if (r >= 0x0c && r < 0x18) {
			c->pinDirection[bank] = value;
		} else if (r >= 0x18 && r < 0x24) {
			c->pinOut[bank] |= value;
		} else if (r >= 0x24 && r < 0x30) {
			c->pinOut[bank] &= ~value;
		} else if (r >= 0x30 && r < 0x3c) {
			c->pinRising[bank] = value;
		} else if (r >= 0x3c && r < 0x48) {
			c->pinFalling[bank] = value;
		} else if (r >= 0x48 && r < 0x54) {
			c->pinEdge[bank] &= ~value;
		}
		pinsMoved(t3, bank, before);
		if (bank) {
			// A row of buttons may be here
			pinsMoved(t3, 0, columns);
		}
		return;
	}
	case 0x40f:
		if (r == 0x30) {
			c->resetStatus &= ~value;
		} else if (r == 4) {
			c->power[1] &= ~value;
		} else {
			c->power[r >> 2 & 15] = value;
		}
		return;
	case 0x413:
		c->clocks[(r >> 2) % 3] = value;
		return;
	case 0x440:
		if (r < 0x10) {
			if (r == 0 && (c->lcd[0] & 1) && !(value & 1)) {
				c->lcdStatus |= 0x80;
			}
			// Asked to stop after this frame: it has
			if (r == 0 && (value & 0x400)) {
				value &= ~0x401u;
				c->lcdStatus |= 1;
			}
			c->lcd[r >> 2] = value;
			return;
		}
		if (r == 0x38) {
			c->lcdStatus &= ~value;
			return;
		}
		if (r >= 0x200 && r < 0x220) {
			(&c->lcdDma[(r - 0x200) >> 4].descriptor)[r >> 2 & 3] = value;
			return;
		}
		break;
	case 0x480:
		c->memory[r >> 2 & 31] = value;
		return;
	default:
		break;
	}
	if (at >> 28 == 4) {
		*plainUnit(t3, at) = value;
	}
}

uint32_t t3ChipRead(struct T3* t3, uint32_t physical, int size) {
	t3->stillAt = NO_STILL;
	t3ChipCatchUp(t3);
	if (t3->zodiac) {
		return mx1Read(t3, physical, size);
	}
	if (physical >> 24 == 8) {   // (each of its registers is read once, as that changes some)
		uint32_t const value = t3SlotRead(t3, physical) | (size == 4 ? (uint32_t) t3SlotRead(t3, physical + 2) << 16 : 0);
		say(t3, "read", physical, value);
		return size == 1 ? value >> (physical & 1) * 8 & 0xff : value;
	}
	uint32_t value = readUnit(t3, physical & ~3u) >> (physical & 3) * 8;
	value = size == 4 ? value : value & ((1u << size * 8) - 1);
	say(t3, "read", physical, value);
	return value;
}

void t3ChipWrite(struct T3* t3, uint32_t physical, uint32_t value, int size) {
	t3->stillAt = NO_STILL;
	t3ChipCatchUp(t3);
	t3->due = 0;   // (it may change what comes next)
	if (t3->zodiac) {
		mx1Write(t3, physical, value, size);
		return;
	}
	value = size == 4 ? value : value & ((1u << size * 8) - 1);
	say(t3, "write", physical, value);
	if (physical >> 24 == 8) {
		t3SlotWrite(t3, physical, (uint16_t) value);
		if (size == 4) {
			t3SlotWrite(t3, physical + 2, (uint16_t) (value >> 16));
		}
		return;
	}
	writeUnit(t3, physical & ~3u, value << (physical & 3) * 8);
}

bool t3ChipPins(struct T3* t3, uint32_t physical, uint32_t value) {
	t3ChipCatchUp(t3);
	struct T3Chip* const c = &t3->chip;
	unsigned const bank = (physical >> 2 & 63) % 3;
	uint32_t const before = pinLevels(c, bank), columns = pinLevels(c, 0), out = c->pinOut[bank];
	bool quiet = !(c->intPending & c->intMask);
	c->pinOut[bank] = (physical & 63) < 0x24 ? out | value : out & ~value;
	uint32_t const now = pinLevels(c, bank), columnsNow = pinLevels(c, 0);
	quiet = quiet && !((now & ~before & c->pinRising[bank]) | (before & ~now & c->pinFalling[bank]) | (columnsNow & ~columns & c->pinRising[0]) | (columns & ~columnsNow & c->pinFalling[0]));
	c->pinOut[bank] = out;
	if (quiet) {
		t3ChipWrite(t3, physical, value, 4);
	}
	return quiet;
}

// In fifths of the crystal's ticks: a pair comes each `wait` of them, and the last came soundPart ago
void t3Sound(struct T3* t3, int16_t before[4], int16_t out[T3_PAIRS * 2]) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const divider = c->plain[4][0x60 >> 2] & 0x7f, rate = t3->zodiac ? mx1SoundRate(t3) : 0;
	// (the Zodiac's rate is no part of the crystal's, so its time is counted in parts of a pair)
	int64_t const wait = t3->zodiac ? T3_CLOCK : 32 * (int64_t) (divider ? divider : 26), length = (int64_t) T3_FRAME * (t3->zodiac ? (rate ? rate : 44100) : 5);
	uint32_t const count = c->soundCount;
	// (when the first of this frame came)
	int64_t const first = length - c->soundPart - (int64_t) (count ? count - 1 : 0) * wait;
	// Where each of what is heard lies: before the first, or so far into its pair
	int64_t at = -first, into = 0;
	int64_t const step = length / T3_PAIRS;
	int32_t const rest = (int32_t) (length % T3_PAIRS);
	int32_t over = 0, pair = 0;
	for (int i = 0; i < T3_PAIRS; ++i) {
		if (at >= 0) {
			for (into = at - pair * wait; into >= wait; into -= wait) {
				++pair;
			}
		}
		// A pair late, so that the one after it is there as well
		int32_t const n = at < 0 ? -1 : pair < (int32_t) count ? pair : (int32_t) count - 1;
		int64_t const part = at < 0 ? at + wait : into;
		at += step;
		if ((over += rest) >= T3_PAIRS) {
			over -= T3_PAIRS;
			++at;
		}
		for (int side = 0; side < 2; ++side) {
			int const to = n >= 0 ? (int16_t) (c->sound[n] >> side * 16) : before[2 + side];
			int const from = n >= 1 ? (int16_t) (c->sound[n - 1] >> side * 16) : before[n ? side : 2 + side];
			out[i * 2 + side] = (int16_t) (from + (t3->zodiac ? t3OfClock((to - from) * (part < 0 ? 0 : part)) : (to - from) * (int32_t) (part < 0 ? 0 : part) / (int32_t) wait));
		}
	}
	for (int side = 0; side < 2 && count; ++side) {
		before[side] = count > 1 ? (int16_t) (c->sound[count - 2] >> side * 16) : before[2 + side];
		before[2 + side] = (int16_t) (c->sound[count - 1] >> side * 16);
	}
	c->soundCount = 0;
	if (t3->zodiac) {
		ma2Mix(t3, out);
	}
}

void t3Stick(struct T3* t3, int x, int y) {
	// (as far as it was moved for the calibration it is started with: install.c)
	t3->w4200.stickX = (uint16_t) (512 - x * 400 / 32768);
	t3->w4200.stickY = (uint16_t) (512 + y * 400 / 32768);
}
void t3PowerButton(struct T3* t3, bool held) {
	if (t3->zodiac) {
		mx1Pin(t3, 0, 10, !held);
		return;
	}
	if (t3->chip.wire.held != held) {
		t3->chip.wire.held = held;
		t3Pin(t3, PIN_POWER_CHIP, !held);
	}
}

void t3ChipReset(struct T3* t3) {
	memset(&t3->chip, 0, sizeof(t3->chip));
	// A hard reset; every pin not driven is taken as high
	t3->chip.resetStatus = 1;
	t3->chip.clocks[0] = 0x121;
	t3->chip.clocks[1] = 0x17def;
	memset(t3->chip.pinIn, 0xff, sizeof(t3->chip.pinIn));
	for (int i = 0; i < 16; ++i) {
		t3->chip.dma[i].status = DMA_STOPPED;
	}
	t3SlotReset(t3);
	t3CodecReset(&t3->chip.codec);
	// 4.1 volts through the chip's divider by 5, of its 2.5 volts
	t3->chip.codec.battery = 0x540;
	t3->chip.codec.aux = 0x800;
	if (t3->zodiac) {
		mx1Reset(t3);
	}
}

// The picture the LCD unit's first channel reads: frames of dots by the palette or of 16 bits, and the palette in between
uint32_t t3Screen(struct T3* t3, uint32_t* size) {
	*size = (T3_WIDTH * T3_HEIGHT * 2 + 0x1fff) & ~0xfffu;
	if (t3->zodiac) {
		return w4200Screen(t3);
	}
	uint32_t at = t3->chip.lcdDma[0].descriptor;
	for (int guard = 0; guard < 4; ++guard) {
		if (!(readWord(t3, at + 12) & 0x04000000)) {   // (that is the palette)
			const uint8_t* const p = t3Memory(t3, readWord(t3, at + 4) & ~7u, false);
			return p && p >= t3->ram && p < t3->ram + T3_RAM_SIZE ? (uint32_t) (p - t3->ram) : 0;
		}
		at = readWord(t3, at);
	}
	return 0;
}

void t3Draw(struct T3* t3, bool seen) {
	if (t3->zodiac) {
		w4200Draw(t3, seen);
		return;
	}
	struct T3Chip* const c = &t3->chip;
	uint32_t at = c->lcdDma[0].descriptor;
	unsigned const depth = 1u << (c->lcd[3] >> 24 & 7);
	uint32_t const size = (uint32_t) T3_WIDTH * T3_HEIGHT * depth / 8;
	uint32_t done = 0;
	if (seen) {
		memset(t3->picture, 0, sizeof(t3->picture));
	}
	if (!(c->lcd[0] & 1) || depth > 16) {
		return;
	}
	for (int guard = 0; guard < 16 && done < size; ++guard) {
		uint32_t const from = readWord(t3, at + 4) & ~7u, command = readWord(t3, at + 12), length = command & 0x1fffff;
		if (command & 0x04000000) {
			for (uint32_t i = 0; i < length / 2 && i < 256; ++i) {
				c->palette[i] = (uint16_t) (readWord(t3, from + i * 2) >> (i & 1) * 16);
			}
		} else if (!seen) {
			done += length;
		} else {
			// By pieces of at most 1 KB, the smallest page there is
			for (uint32_t i = 0, piece; i < length && done < size; i += piece, done += piece) {
				piece = 1024 - ((from + i) & 1023);
				piece = piece > length - i ? length - i : piece;
				piece = piece > size - done ? size - done : piece;
				const uint8_t* const p = t3Memory(t3, from + i, false);
				if (!p) {
					continue;
				}
				if (depth == 16) {
					memcpy((uint8_t*) t3->picture + done, p, piece);
					continue;
				}
				for (uint32_t byte = 0; byte < piece; ++byte) {
					for (unsigned dot = 0; dot < 8 / depth; ++dot) {
						t3->picture[(done + byte) * (8 / depth) + dot] = c->palette[p[byte] >> dot * depth & ((1u << depth) - 1)];
					}
				}
			}
		}
		at = readWord(t3, at);
	}
}
