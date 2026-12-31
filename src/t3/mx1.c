/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include "jit.h"

#include <string.h>

// The units of Motorola's MC9328MX1 that the Zodiac's system uses. Its interrupt controller has 64 sources, which here end in the
// two lines of the processor: bits 0 and 1 of the T3's, the second the fast one

enum {
	INT_PORT_A = 11, INT_PORT_B = 12, INT_PORT_C = 13, INT_LCD = 14, INT_RTC = 17, INT_RTC_SAMPLE = 18, INT_TIMER2 = 58, INT_TIMER1 = 59,
	INT_PORT_D = 62, INT_DMA = 61, INT_CARD = 35,
};
enum { LINE_NORMAL = 1, LINE_FAST = 2 };
enum { RTC_STOPWATCH = 1, RTC_MINUTE = 2, RTC_ALARM = 4, RTC_DAY = 8, RTC_SECOND = 16, RTC_HOUR = 32, RTC_TWICE = 128 };
enum { FIRST_BANK = 0x08000000, FLASH = 0x10000000, INNER = 0x00300000, INNER_SIZE = 128 << 10 };

static void say(struct T3* t3, const char* what, uint32_t address, uint32_t value) {
	if (t3->log) {
		t3->log(t3, what, address, value);
	}
}

uint8_t* mx1Memory(struct T3* t3, uint32_t physical, bool write) {
	if (physical >= FIRST_BANK && physical < FIRST_BANK + (64u << 20)) {
		return t3->ram + (physical & (MX1_RAM_SIZE - 1));
	}
	if (physical - INNER < INNER_SIZE) {
		return t3->ram + MX1_RAM_SIZE + (physical - INNER);
	}
	// The flash is also at 0, where the chip starts
	if (physical < 0x00100000 || physical - FLASH < T3_ROM_SIZE) {
		return write ? NULL : t3->rom + (physical & (T3_ROM_SIZE - 1));
	}
	if (physical - W4200_AT < W4200_WINDOW) {
		return w4200Memory(t3, physical - W4200_AT);
	}
	return NULL;
}

static uint64_t sources(const struct Mx1* m) { return m->source | m->force; }

static unsigned priority(const struct Mx1* m, int source) { return m->priority[7 - source / 8] >> source % 8 * 4 & 15; }

// The normal interrupt to take first, or -1
static int chosen(const struct Mx1* m) {
	uint64_t const all = sources(m) & m->enabled & ~m->fast;
	int best = -1;
	for (int i = 63; i >= 0 && all; --i) {
		if ((all >> i & 1) && (m->level == 31 || priority(m, i) > m->level) && (best < 0 || priority(m, i) > priority(m, best))) {
			best = i;
		}
	}
	return best;
}

static void lines(struct T3* t3) {
	const struct Mx1* const m = &t3->mx1;
	t3->chip.intPending = (chosen(m) >= 0 ? LINE_NORMAL : 0) | (sources(m) & m->enabled & m->fast ? LINE_FAST : 0);
}

static void source(struct T3* t3, int number, bool on) {
	struct Mx1* const m = &t3->mx1;
	uint64_t const bit = 1ull << number;
	m->source = on ? m->source | bit : m->source & ~bit;
	lines(t3);
}

static uint32_t portLevels(const struct Mx1Port* p) { return (p->data & p->direction) | (p->in & ~p->direction); }

// Each pin as its interrupt has it: turned over where that waits for a fall or a low one, and only where it is let through
static uint32_t portAsks(const struct Mx1Port* p) {
	uint32_t turned = 0;
	for (int i = 0; i < 32; ++i) {
		turned |= (p->sense[i >> 4] >> (i & 15) * 2 & 1) << i;
	}
	return (portLevels(p) ^ turned) & p->mask;
}

// The edges are looked for behind that: an interrupt that waits for a fall and is let through while its pin is low has its edge.
// (So the system finds a card that is already in as it starts; elsewhere it puts such a one out)
static void portMoved(struct T3* t3, int number, uint32_t before) {
	static const uint8_t ints[4] = { INT_PORT_A, INT_PORT_B, INT_PORT_C, INT_PORT_D };
	struct Mx1Port* const p = &t3->mx1.port[number];
	uint32_t const now = portAsks(p);
	for (int i = 0; i < 32; ++i) {
		bool const byLevel = p->sense[i >> 4] >> (i & 15) * 2 & 2;
		if ((now >> i & 1) && (byLevel || !(before >> i & 1))) {
			p->status |= 1u << i;
		}
	}
	source(t3, ints[number], p->status & p->mask);
}

void mx1Pin(struct T3* t3, int port, int pin, bool high) {
	struct Mx1Port* const p = &t3->mx1.port[port];
	uint32_t const before = portAsks(p);
	p->in = high ? p->in | 1u << pin : p->in & ~(1u << pin);
	portMoved(t3, port, before);
}

// The clocks: a 32.768 kHz crystal times 512, then each loop's own factor
static uint32_t loopRate(uint32_t factors) {
	uint32_t const whole = factors >> 10 & 15, part = factors & 0x3ff, of = (factors >> 16 & 0x3ff) + 1, by = (factors >> 26 & 15) + 1;
	static uint32_t last, rate;   // (asked for at every event, and set once)
	if (!rate || factors != last) {
		last = factors;
		rate = (uint32_t) (2ull * 16777216 * ((whole < 5 ? 5 : whole) * (uint64_t) of + part) / of / by);
	}
	return rate;
}

// How many times a second a timer counts
static uint32_t timerRate(const struct Mx1* m, const struct Mx1Timer* t) {
	if (!(t->control & 1)) {
		return 0;
	}
	uint32_t const peripheral = loopRate(m->clocks[3]) / ((m->clocks[8] & 15) + 1);
	uint32_t const by = (t->prescale & 0xff) + 1;
	switch (t->control >> 1 & 7) {
	case 0:
	case 3:
		return 0;
	case 1:
		return peripheral / by;
	case 2:
		return peripheral / 16 / by;
	default:
		return 32768 / by;
	}
}

// Its DMA channels. One that asks at once has its memory moved as it starts; the one that feeds the sound port goes with it
enum { DMA_FROM, DMA_TO, DMA_COUNT, DMA_CONTROL, DMA_REQUEST, DMA_DONE = 7 };
enum { DMA_ENABLED = 1, DMA_REPEATS = 4, DMA_ASKED = 8, SOUND_REQUEST = 16, SOUND_PORT = 0x218000, SOUND_ON = 0x300 };

static void dmaLine(struct T3* t3) { source(t3, INT_DMA, t3->mx1.dma.status & ~t3->mx1.dma.mask & 0x7ff); }

static void dmaEnds(struct T3* t3, int number) {
	struct Mx1* const m = &t3->mx1;
	uint32_t* const r = m->dma.channel[number].registers;
	m->dma.channel[number].done = 0;
	m->dma.channel[number].from = r[DMA_FROM];
	m->dma.channel[number].to = r[DMA_TO];
	if (!(r[DMA_CONTROL] & DMA_REPEATS)) {
		r[DMA_CONTROL] &= ~(uint32_t) DMA_ENABLED;
	}
	m->dma.status |= 1u << number;
	dmaLine(t3);
}

// Every kind of memory lies in one piece at least up to the next page's start
enum { DMA_PAGE = 4096 };

static void dmaPuts(struct T3* t3, uint32_t physical, const uint8_t* from, uint32_t count) {
	uint8_t* const to = mx1Memory(t3, physical, true);
	if (to) {
		uint32_t const page = (uint32_t) (to - t3->ram) >> 12;
		if (to > from && to < from + count) {   // what it wrote is what it reads next
			for (uint32_t i = 0; i < count; ++i) {
				to[i] = from[i];
			}
		} else {
			memmove(to, from, count);
		}
		t3->touched[page] = 0xff;
		if (t3->codePages && t3->codePages[page]) {
			t3JitWrote(t3, (uint32_t) (to - t3->ram), count);
		}
	}
}

static void dmaStarts(struct T3* t3, int number) {
	struct Mx1* const m = &t3->mx1;
	const uint32_t* const r = m->dma.channel[number].registers;
	uint32_t const count = r[DMA_COUNT] & 0xffffff;
	m->dma.channel[number].from = r[DMA_FROM];
	m->dma.channel[number].to = r[DMA_TO];
	m->dma.channel[number].done = 0;
	if (r[DMA_CONTROL] & DMA_ASKED) {
		return;
	}
	if (r[DMA_CONTROL] & 0x3e00) {
		say(t3, "dma of a kind not known", r[DMA_FROM], r[DMA_CONTROL]);
	}
	for (uint32_t i = 0; i < count;) {
		uint32_t const in = DMA_PAGE - (r[DMA_FROM] + i) % DMA_PAGE, out = DMA_PAGE - (r[DMA_TO] + i) % DMA_PAGE;
		uint32_t const most = in < out ? in : out, part = count - i < most ? count - i : most;
		const uint8_t* const from = mx1Memory(t3, r[DMA_FROM] + i, false);
		if (from) {
			dmaPuts(t3, r[DMA_TO] + i, from, part);
		}
		i += part;
	}
	dmaEnds(t3, number);
}

static int soundChannel(const struct Mx1* m) {
	for (int i = 0; i < 11; ++i) {
		const uint32_t* const r = m->dma.channel[i].registers;
		if ((r[DMA_CONTROL] & (DMA_ENABLED | DMA_ASKED)) == (DMA_ENABLED | DMA_ASKED) && r[DMA_REQUEST] == SOUND_REQUEST && r[DMA_TO] == SOUND_PORT) {
			return i;
		}
	}
	return -1;
}

uint32_t mx1SoundRate(const struct T3* t3) {
	const struct Mx1* const m = &t3->mx1;
	const uint32_t* const port = m->plain[SOUND_PORT >> 12 & 63];
	uint32_t const clock = port[0x14 / 4];
	static const uint8_t bits[4] = { 8, 10, 12, 16 };
	uint32_t const by = ((m->clocks[8] >> 16 & 0x7f) + 1) * 4 * (clock & 0x8000 ? 8 : 1) * ((clock & 0xff) + 1) * ((clock >> 8 & 31) + 1) * bits[clock >> 13 & 3];
	return (port[0x08 / 4] & SOUND_ON) == SOUND_ON ? loopRate(m->clocks[3]) / by : 0;
}

static void soundRun(struct T3* t3, uint32_t ticks) {
	struct T3Chip* const c = &t3->chip;
	uint32_t const rate = mx1SoundRate(t3);
	c->soundPart = rate && c->soundPart < T3_CLOCK ? c->soundPart : 0;
	uint64_t part = c->soundPart + (uint64_t) ticks * rate;
	for (; part >= T3_CLOCK; part -= T3_CLOCK) {
		int const number = soundChannel(&t3->mx1);
		uint32_t pair = 0;
		if (number >= 0) {
			const uint8_t* const from = mx1Memory(t3, (t3->mx1.dma.channel[number].from + t3->mx1.dma.channel[number].done) & ~3u, false);
			if (from) {
				memcpy(&pair, from, 4);
			}
			t3->mx1.dma.channel[number].done += 4;
			if (t3->mx1.dma.channel[number].done >= (t3->mx1.dma.channel[number].registers[DMA_COUNT] & 0xffffff)) {
				dmaEnds(t3, number);
			}
		}
		if (c->soundCount < T3_SOUND) {
			c->sound[c->soundCount++] = pair;
		}
	}
	c->soundPart = (uint32_t) part;
}

// The unit of the first card slot. Its registers are kept with the plain units'; three places that it has none at hold a command
// that waits for the clock, the interrupts that came, and how many bytes are still to come. Commands and data take no time
enum { CARD_UNIT = 0x214000 };
enum { CARD_CLOCK, CARD_STATUS, CARD_RATE, CARD_CONTROL, CARD_WAIT, CARD_READ_WAIT, CARD_LENGTH, CARD_BLOCKS, CARD_REVISION, CARD_MASK, CARD_NUMBER,
	CARD_HIGH, CARD_LOW, CARD_ANSWER, CARD_BUFFER, CARD_WAITING = 32, CARD_CAME, CARD_LEFT };
enum { CLOCK_STOP = 1, CLOCK_START = 2, CLOCK_RESET = 8 };
enum { NO_ANSWER = 1 << 1, BUFFER_EMPTY = 1 << 6, BUFFER_FULL = 1 << 7, CLOCK_RUNS = 1 << 8, DATA_PASSED = 1 << 11, WRITTEN = 1 << 12, ANSWER_CAME = 1 << 13, CARD_IS_IN = 1 << 15 };
enum { WITH_ANSWER = 7, LONG_ANSWER = 2, WITH_DATA = 8, WRITES = 16 };
enum { DATA_ASKS = 1, WRITTEN_ASKS = 2, ANSWER_ASKS = 4, BUFFER_ASKS = 8 };
enum { CARD_REQUEST = 13, CARD_PORT = 1, CARD_PIN = 20, CARD_LOCK_PIN = 18 };

static bool cardHere(const struct T3* t3) { return t3->card.blocks && !t3->cardFirst; }

static uint32_t* cardUnit(struct T3* t3) { return t3->mx1.plain[CARD_UNIT >> 12 & 63]; }

static void cardLine(struct T3* t3) {
	const uint32_t* const u = cardUnit(t3);
	source(t3, INT_CARD, (u[CARD_CAME] | (u[CARD_LEFT] ? BUFFER_ASKS : 0)) & ~u[CARD_MASK]);
}

static uint8_t cardTakes(struct T3* t3) {
	uint32_t* const u = cardUnit(t3);
	if (!u[CARD_LEFT]) {
		return 0;
	}
	if (--u[CARD_LEFT] == 0) {
		u[CARD_STATUS] |= DATA_PASSED;
		u[CARD_CAME] |= DATA_ASKS;
	}
	return t3CardByte(t3);
}

static void cardGives(struct T3* t3, uint8_t byte) {
	uint32_t* const u = cardUnit(t3);
	if (!u[CARD_LEFT]) {
		return;
	}
	t3CardPut(t3, byte);
	if (--u[CARD_LEFT] == 0) {   // (the card has it at once)
		u[CARD_STATUS] |= DATA_PASSED | WRITTEN;
		u[CARD_CAME] |= DATA_ASKS | WRITTEN_ASKS;
	}
}

static bool cardWrites(struct T3* t3) { return cardUnit(t3)[CARD_CONTROL] & WRITES; }

// What the card has for a channel that waits for it, or one has for the card
static void cardMoves(struct T3* t3) {
	for (int i = 0; i < 11 && cardUnit(t3)[CARD_LEFT]; ++i) {
		const uint32_t* const r = t3->mx1.dma.channel[i].registers;
		uint32_t const count = r[DMA_COUNT] & 0xffffff;
		if ((r[DMA_CONTROL] & (DMA_ENABLED | DMA_ASKED)) != (DMA_ENABLED | DMA_ASKED) || r[DMA_REQUEST] != CARD_REQUEST || r[cardWrites(t3) ? DMA_TO : DMA_FROM] != CARD_UNIT + CARD_BUFFER * 4) {
			continue;
		}
		while (cardUnit(t3)[CARD_LEFT] && t3->mx1.dma.channel[i].done < count) {
			// As much at once as lies together: the last byte of a block and of a transfer do more than move
			uint32_t const to = t3->mx1.dma.channel[i].to + t3->mx1.dma.channel[i].done, page = 0x1000 - (to & 0xfff);
			uint32_t size = count - t3->mx1.dma.channel[i].done < page ? count - t3->mx1.dma.channel[i].done : page;
			size = size < cardUnit(t3)[CARD_LEFT] ? size : cardUnit(t3)[CARD_LEFT] - 1;
			const uint8_t* const run = size > 1 && !cardWrites(t3) ? t3CardRun(t3, &size) : NULL;
			if (run) {
				dmaPuts(t3, to, run, size);
				t3->mx1.dma.channel[i].done += size;
				cardUnit(t3)[CARD_LEFT] -= size;
				continue;
			}
			uint32_t const done = t3->mx1.dma.channel[i].done++;
			if (cardWrites(t3)) {
				const uint8_t* const from = mx1Memory(t3, t3->mx1.dma.channel[i].from + done, false);
				cardGives(t3, from ? *from : 0);
			} else {
				uint8_t const byte = cardTakes(t3);
				dmaPuts(t3, t3->mx1.dma.channel[i].to + done, &byte, 1);
			}
		}
		if (t3->mx1.dma.channel[i].done >= count) {
			dmaEnds(t3, i);
		}
	}
	cardLine(t3);
}

static void cardCommand(struct T3* t3) {
	uint32_t* const u = cardUnit(t3);
	bool const answered = !t3->cardFirst && t3CardCommand(t3, u[CARD_NUMBER] & 63, u[CARD_HIGH] << 16 | (u[CARD_LOW] & 0xffff));
	u[CARD_WAITING] = 0;
	u[CARD_STATUS] |= ANSWER_CAME | (answered || !(u[CARD_CONTROL] & WITH_ANSWER) ? 0 : NO_ANSWER);
	u[CARD_CAME] |= ANSWER_ASKS;
	if ((u[CARD_CONTROL] & WITH_ANSWER) == LONG_ANSWER && t3->slot.answerSize > 6) {
		t3->slot.answerAt = 1;   // (it leaves out what comes before a long one)
	}
	if ((u[CARD_CONTROL] & WITH_DATA) && answered && (cardWrites(t3) ? t3CardWaits(t3) : t3->slot.left)) {
		u[CARD_LEFT] = (u[CARD_BLOCKS] & 0xffff) * (u[CARD_LENGTH] & 0x3ff);
	}
	cardMoves(t3);
}

static void cardUnitReset(struct T3* t3) {
	uint32_t* const u = cardUnit(t3);
	memset(u, 0, sizeof(t3->mx1.plain[0]));
	u[CARD_RATE] = 0x36;
	u[CARD_WAIT] = 0x40;
	u[CARD_READ_WAIT] = 0xffff;
	u[CARD_REVISION] = 0x0390;
	cardLine(t3);
}

bool mx1StandsStill(uint32_t physical) { return physical - CARD_UNIT < CARD_WAITING * 4 && physical != CARD_UNIT + CARD_ANSWER * 4 && physical != CARD_UNIT + CARD_BUFFER * 4; }

static uint32_t readCard(struct T3* t3, uint32_t at) {
	uint32_t* const u = cardUnit(t3);
	uint32_t value = 0;
	switch (at >> 2 & 63) {
	case CARD_CLOCK:
		return 0;
	case CARD_STATUS:
		return u[CARD_STATUS] | (cardHere(t3) ? CARD_IS_IN : 0) | (u[CARD_LEFT] && !cardWrites(t3) ? BUFFER_FULL : BUFFER_EMPTY);
	case CARD_ANSWER:
		for (int i = 0; i < 2; ++i) {
			value = value << 8 | (t3->slot.answerAt < t3->slot.answerSize ? t3->slot.answer[t3->slot.answerAt++] : 0);
		}
		return value;
	case CARD_BUFFER:
		if (cardWrites(t3)) {
			return 0;
		}
		value = cardTakes(t3);
		value |= (uint32_t) cardTakes(t3) << 8;
		cardLine(t3);
		return value;
	default:
		return (at >> 2 & 63) < CARD_WAITING ? u[at >> 2 & 63] : 0;
	}
}

static void writeCard(struct T3* t3, uint32_t at, uint32_t value) {
	uint32_t* const u = cardUnit(t3);
	switch (at >> 2 & 63) {
	case CARD_CLOCK:
		if (value & CLOCK_RESET) {
			cardUnitReset(t3);
		} else if (value & CLOCK_START) {
			u[CARD_STATUS] |= CLOCK_RUNS;
			if (u[CARD_WAITING]) {
				cardCommand(t3);
			}
		} else if (value & CLOCK_STOP) {   // which also puts out what the last command left
			u[CARD_STATUS] = 0;
		}
		return;
	case CARD_STATUS:
	case CARD_REVISION:
	case CARD_ANSWER:
		return;
	case CARD_BUFFER:
		if (cardWrites(t3)) {
			cardGives(t3, (uint8_t) value);
			cardGives(t3, (uint8_t) (value >> 8));
			cardLine(t3);
		}
		return;
	case CARD_MASK:   // written, it takes the interrupts back
		u[CARD_MASK] = value & 0x7f;
		u[CARD_CAME] = 0;
		cardLine(t3);
		return;
	case CARD_CONTROL:
		u[CARD_WAITING] = 1;
		u[CARD_LEFT] = 0;
		break;
	default:
		break;
	}
	if ((at >> 2 & 63) < CARD_WAITING) {
		u[at >> 2 & 63] = value;
	}
}

static uint32_t* dmaRegister(struct Mx1* m, uint32_t offset) {
	uint32_t const number = (offset - 0x80) >> 6;
	return offset < 0x80 ? offset < 0x0c ? &m->dma.control + (offset >> 2) : &m->dma.others[(offset - 0x0c) >> 2] : number < 11 ? &m->dma.channel[number].registers[offset >> 2 & 15] : &m->dma.others[28];
}

static uint32_t readDma(struct Mx1* m, uint32_t offset) {
	uint32_t const number = (offset - 0x80) >> 6;
	return offset >= 0x80 && number < 11 && (offset >> 2 & 15) == DMA_DONE ? m->dma.channel[number].done : *dmaRegister(m, offset);
}

static void writeDma(struct T3* t3, uint32_t offset, uint32_t value) {
	struct Mx1* const m = &t3->mx1;
	uint32_t const number = (offset - 0x80) >> 6;
	uint32_t* const at = dmaRegister(m, offset);
	uint32_t const was = *at;
	if (offset == 0 && (value & 2)) {
		memset(&m->dma, 0, sizeof(m->dma));
	} else if (offset == 0x04) {
		*at &= ~value;
	} else {
		*at = value;
	}
	if (offset >= 0x80 && number < 11 && (offset >> 2 & 15) == DMA_CONTROL && (value & ~was & DMA_ENABLED)) {
		dmaStarts(t3, (int) number);
		cardMoves(t3);
	}
	dmaLine(t3);
}

uint32_t mx1NextEnd(struct T3* t3) {
	uint32_t next = ma2NextEnd(t3);
	int const number = soundChannel(&t3->mx1);
	if (number >= 0) {
		const struct Mx1Channel* const d = &t3->mx1.dma.channel[number];
		uint32_t const count = d->registers[DMA_COUNT] & 0xffffff, rate = mx1SoundRate(t3);
		uint64_t const parts = (count > d->done + 4 ? (count - d->done + 3) / 4 : 1) * (uint64_t) T3_CLOCK - t3->chip.soundPart;
		if (rate && parts < (uint64_t) rate * T3_FRAME) {
			uint32_t const end = (uint32_t) (parts / rate);
			next = end < next ? end : next;
		}
	}
	return next;
}

uint32_t mx1NextEvent(const struct T3* t3) {
	const struct Mx1* const m = &t3->mx1;
	uint32_t next = T3_CLOCK / 512 - m->samplePart;
	for (int i = 0; i < 2; ++i) {
		const struct Mx1Timer* const t = &m->timer[i];
		uint32_t const rate = timerRate(m, t);
		if (rate && (t->control & 16)) {
			// (divided only when it comes before the others)
			uint32_t const counts = t->compare - t->count;
			uint64_t const parts = (uint64_t) counts * T3_CLOCK - t->part;
			if (counts && parts <= (uint64_t) (next - 1) * rate) {
				next = (uint32_t) ((parts + rate - 1) / rate);
			}
		}
	}
	uint32_t const blank = w4200NextEvent(t3);
	next = blank < next ? blank : next;
	if (soundChannel(m) >= 0 && next > 512) {   // sound's end is seen soon after it
		next = 512;
	}
	return next ? next : 1;
}

static void timerRun(struct T3* t3, int number, uint32_t ticks) {
	struct Mx1Timer* const t = &t3->mx1.timer[number];
	uint32_t const rate = timerRate(&t3->mx1, t);
	uint64_t const all = t->part + (uint64_t) ticks * rate;
	uint32_t const counts = t3Clocks(all), wait = t->compare - t->count;
	t->part = (uint32_t) (all - (uint64_t) counts * T3_CLOCK);
	t->count += counts;
	if (counts && wait && wait <= counts) {
		t->status |= 1;
		if (!(t->control & 0x100)) {
			t->count = t->compare == UINT32_MAX ? counts - wait : (counts - wait) % (t->compare + 1);
		}
	}
	source(t3, number ? INT_TIMER2 : INT_TIMER1, (t->status & 1) && (t->control & 16));
}

static void rtcInterrupts(struct T3* t3) {
	const struct Mx1* const m = &t3->mx1;
	source(t3, INT_RTC, m->rtcStatus & m->rtcEnabled & 0xff);
	source(t3, INT_RTC_SAMPLE, m->rtcStatus & m->rtcEnabled & 0xff00);
}

void mx1Run(struct T3* t3, uint32_t ticks) {
	struct Mx1* const m = &t3->mx1;
	timerRun(t3, 0, ticks);
	timerRun(t3, 1, ticks);
	w4200Run(t3, ticks);
	if (!(m->port[CARD_PORT].in >> CARD_PIN & 1) != cardHere(t3)) {   // low with a card in
		mx1Pin(t3, CARD_PORT, CARD_PIN, !cardHere(t3));
		mx1Pin(t3, CARD_PORT, CARD_LOCK_PIN, !cardHere(t3));   // (high when its switch forbids writing)
	}
	soundRun(t3, ticks);
	ma2Run(t3, ticks);
	m->samplePart += ticks;
	while (m->samplePart >= T3_CLOCK / 512) {
		m->samplePart -= T3_CLOCK / 512;
		++m->samples;
		uint32_t happened = 0;
		for (int i = 0; i < 8; ++i) {   // 512 times a second, 256, ... 4
			if (!(m->samples & ((1u << i) - 1))) {
				happened |= 0x8000u >> i;
			}
		}
		happened |= m->samples & 255 ? 0 : RTC_TWICE;
		if (!(m->samples & 511)) {
			uint32_t const now = ++m->rtc;
			happened |= RTC_SECOND | (now % 60 ? 0 : RTC_MINUTE) | (now % 3600 ? 0 : RTC_HOUR) | (now % 86400 ? 0 : RTC_DAY);
			happened |= now == m->rtcAlarm ? RTC_ALARM : 0;
		}
		m->rtcStatus |= happened & m->rtcEnabled;
		rtcInterrupts(t3);
	}
}

static uint32_t* plainUnit(struct T3* t3, uint32_t at) { return &t3->mx1.plain[at >> 12 & 63][at >> 2 & 63]; }

// The time as days, hours and minutes, or seconds
static uint32_t timePart(uint32_t seconds, uint32_t at) {
	return at == 0x20 ? seconds / 86400 : at == 0 ? (seconds / 3600 % 24) << 8 | seconds / 60 % 60 : seconds % 60;
}
static uint32_t withPart(uint32_t seconds, uint32_t at, uint32_t value) {
	uint32_t const day = at == 0x20 ? value & 0x1ff : seconds / 86400, minutes = at == 0 ? (value >> 8 & 31) * 60 + (value & 63) : seconds / 60 % 1440;
	return day * 86400 + minutes * 60 + (at == 4 ? value & 63 : seconds % 60);
}

// The two-wire bus: bytes pass at once. Its memory takes its own address, a place in it, then bytes
enum { BUS_REPEAT = 0x04, BUS_SEND = 0x10, BUS_MASTER = 0x20, BUS_ON = 0x80 };             // control
enum { BUS_UNANSWERED = 0x01, BUS_PASSED = 0x02, BUS_BUSY = 0x20, BUS_COMPLETE = 0x80 };   // status
enum { BUS_ADDRESS, BUS_PLACE, BUS_DATA };
enum { BUS_MEMORY = 0xa0, BUS_MEMORY_PAGE = 16, BUS_SOURCE = 39 };

static void busLine(struct T3* t3) {
	source(t3, BUS_SOURCE, (t3->mx1.bus.control & 0x40) && (t3->mx1.bus.status & BUS_PASSED));
}

static void busControl(struct T3* t3, uint32_t value) {
	struct Mx1* const m = &t3->mx1;
	if ((value & ~m->bus.control & BUS_MASTER) || (value & BUS_REPEAT)) {
		m->bus.status |= BUS_BUSY;
		m->bus.phase = BUS_ADDRESS;
	} else if (!(value & BUS_MASTER)) {
		m->bus.status &= ~(uint32_t) BUS_BUSY;
	}
	m->bus.control = value & 0xf8;
	busLine(t3);
}

static void busSend(struct T3* t3, uint8_t value) {
	struct Mx1* const m = &t3->mx1;
	uint32_t const sending = BUS_ON | BUS_MASTER | BUS_SEND;
	if ((m->bus.control & sending) != sending) {
		return;
	}
	if (m->bus.phase == BUS_ADDRESS) {
		m->bus.answered = (value & 0xfe) == BUS_MEMORY;
		m->bus.phase = value & 1 ? BUS_DATA : BUS_PLACE;
	} else if (m->bus.phase == BUS_PLACE) {
		m->bus.at = value;
		m->bus.phase = BUS_DATA;
	} else if (m->bus.answered) {
		uint8_t const place = m->bus.at;
		m->bus.memory[place] = value;
		m->bus.at = (uint8_t) ((place & ~(BUS_MEMORY_PAGE - 1)) | ((place + 1) & (BUS_MEMORY_PAGE - 1)));
	}
	m->bus.status = (m->bus.status & ~(uint32_t) BUS_UNANSWERED) | BUS_PASSED | (m->bus.answered ? 0 : BUS_UNANSWERED);
	busLine(t3);
}

// Reading a byte also fetches the next
static uint8_t busTake(struct T3* t3) {
	struct Mx1* const m = &t3->mx1;
	uint8_t const value = m->bus.data;
	if ((m->bus.control & (BUS_ON | BUS_MASTER | BUS_SEND)) == (BUS_ON | BUS_MASTER)) {
		m->bus.data = m->bus.answered ? m->bus.memory[m->bus.at++] : 0xff;
		m->bus.status |= BUS_PASSED;
		busLine(t3);
	}
	return value;
}

// The pen's converter fills 12 places in turn, four at a time: what nothing measures as, across, down, and an input that is not
// used. Its samples have 9 bits, above 7 more
enum { PEN_SAMPLING = 0x02, PEN_REFERENCE = 0x04000000, PEN_WANTED = 0x10, PEN_TOUCHED = 0x40, PEN_LIFTED = 0x400, PEN_LIFT_WANTED = 0x400 };
enum { PEN_SOURCE = 46, PEN_LIFT_SOURCE = 5, PEN_ZERO = 32 << 7 };

static void penLines(struct T3* t3) {
	struct Mx1* const m = &t3->mx1;
	if (!m->pen.down && (m->pen.control & PEN_SAMPLING)) {   // it says so for as long as the pen is up
		m->pen.status |= PEN_LIFTED;
	}
	source(t3, PEN_SOURCE, m->pen.down && (m->pen.enabled & PEN_WANTED));
	source(t3, PEN_LIFT_SOURCE, (m->pen.status & PEN_LIFTED) && (m->pen.enabled & PEN_LIFT_WANTED));
}

void mx1Pen(struct T3* t3, bool down, int x, int y) {
	struct Mx1* const m = &t3->mx1;
	if (down) {
		// The panel stands; when the picture lies, its left side is the panel's foot. Readings fall to the right and downwards
		bool const lies = w4200Lies(t3);
		int const across = lies ? y : x, along = lies ? T3_HEIGHT - 1 - x : y;
		m->pen.x = (uint16_t) (470 - across * 430 / T3_WIDTH);
		m->pen.y = (uint16_t) (470 - along * 430 / T3_HEIGHT);
	}
	m->pen.down = down;
	penLines(t3);
}

static uint32_t penSample(struct Mx1* m) {
	unsigned const place = m->pen.read++;
	if (m->pen.control & PEN_REFERENCE) {
		return place % 3 ? PEN_ZERO + (400 << 7) : PEN_ZERO;
	}
	return PEN_ZERO + (place % 4 == 1 ? (uint32_t) m->pen.x << 7 : place % 4 == 2 ? (uint32_t) m->pen.y << 7 : 0);
}

static uint32_t readPen(struct T3* t3, uint32_t at) {
	struct Mx1* const m = &t3->mx1;
	switch (at & 0xff) {
	case 0x00:
		return penSample(m);
	case 0x10:
		return m->pen.control;
	case 0x18:
		return m->pen.enabled;
	case 0x1c:
		return m->pen.status | (m->pen.down ? PEN_TOUCHED : 0) | (m->pen.control & PEN_SAMPLING ? 3 : 0);
	case 0x34:   // the first four are the newest
		return m->pen.control & PEN_SAMPLING ? 4 : 0;
	default:
		return *plainUnit(t3, at);
	}
}

static void writePen(struct T3* t3, uint32_t at, uint32_t value) {
	struct Mx1* const m = &t3->mx1;
	switch (at & 0xff) {
	case 0x10:
		if (!(m->pen.control & PEN_SAMPLING)) {
			m->pen.read = 0;
		}
		m->pen.control = value & ~0x00800000u;
		break;
	case 0x18:
		m->pen.enabled = value;
		break;
	case 0x1c:
		m->pen.status &= ~value;
		break;
	default:
		*plainUnit(t3, at) = value;
	}
	penLines(t3);
}

static uint32_t readUnit(struct T3* t3, uint32_t at) {
	struct Mx1* const m = &t3->mx1;
	uint32_t const offset = at & 0xfff;
	switch (at >> 12) {
	case 0x202:
	case 0x203: {
		struct Mx1Timer* const t = &m->timer[(at >> 12) - 0x202];
		switch (offset) {
		case 0x00:
			return t->control;
		case 0x04:
			return t->prescale;
		case 0x08:
			return t->compare;
		case 0x10:
			return t->count;
		case 0x14:
			t->seen |= t->status;
			return t->status;
		default:
			return 0;
		}
	}
	case 0x204:
		switch (offset) {
		case 0x00:
		case 0x04:
		case 0x20:
			return timePart(m->rtc, offset);
		case 0x08:
			return timePart(m->rtcAlarm, 0);
		case 0x0c:
			return timePart(m->rtcAlarm, 4);
		case 0x24:
			return timePart(m->rtcAlarm, 0x20);
		case 0x14:
			return m->rtcStatus;
		case 0x18:
			return m->rtcEnabled;
		default:
			return *plainUnit(t3, at);
		}
	case 0x206:
	case 0x207:
	case 0x20a:   // serial ports: nothing comes in, and all that went out has gone
		switch (offset) {
		case 0x94:
			return 0x2000;
		case 0x98:
			return 0x4008;
		case 0xd0:
			return 0x60;
		case 0x84:
			return *plainUnit(t3, at) | 1;
		default:
			return offset < 0x40 ? 0 : *plainUnit(t3, at);
		}
	case 0x209:
		return readDma(m, offset);
	case 0x214:
		return readCard(t3, at);
	case 0x215:
		return readPen(t3, at);
	case 0x217:
		return offset == 0x08 ? t3->mx1.bus.control : offset == 0x0c ? t3->mx1.bus.status : offset == 0x10 ? busTake(t3) : *plainUnit(t3, at);
	case 0x21b:
		if (offset == 0x804) {
			return 0x00d4c01d;
		}
		if (offset < 0x24) {
			return m->clocks[offset >> 2];
		}
		return *plainUnit(t3, at);
	case 0x21c: {
		const struct Mx1Port* const p = &m->port[at >> 8 & 3];
		switch (at & 0xff) {
		case 0x00:
			return p->direction;
		case 0x1c:
			return p->data;
		case 0x24:
			return portLevels(p);
		case 0x28:
		case 0x2c:
			return p->sense[(at & 0xff) == 0x2c];
		case 0x30:
			return p->mask;
		case 0x34:
			return p->status;
		default:
			return p->other[at >> 2 & 31];
		}
	}
	case 0x223: {
		int const first = chosen(m);
		uint64_t const normal = sources(m) & m->enabled & ~m->fast, fast = sources(m) & m->enabled & m->fast;
		switch (offset) {
		case 0x04:
			return m->level;
		case 0x10:
			return (uint32_t) (m->enabled >> 32);
		case 0x14:
			return (uint32_t) m->enabled;
		case 0x18:
			return (uint32_t) (m->fast >> 32);
		case 0x1c:
			return (uint32_t) m->fast;
		case 0x40:
			return first < 0 ? 0xffffffff : (uint32_t) first << 16 | priority(m, first);
		case 0x44:
			for (int i = 63; i >= 0; --i) {
				if (fast >> i & 1) {
					return (uint32_t) i;
				}
			}
			return 0xffffffff;
		case 0x48:
			return (uint32_t) (sources(m) >> 32);
		case 0x4c:
			return (uint32_t) sources(m);
		case 0x50:
			return (uint32_t) (m->force >> 32);
		case 0x54:
			return (uint32_t) m->force;
		case 0x58:
			return (uint32_t) (normal >> 32);
		case 0x5c:
			return (uint32_t) normal;
		case 0x60:
			return (uint32_t) (fast >> 32);
		case 0x64:
			return (uint32_t) fast;
		default:
			return offset >= 0x20 && offset < 0x40 ? m->priority[(offset - 0x20) >> 2] : m->interruptControl;
		}
	}
	default:
		return at >= 0x200000 && at < 0x226000 ? *plainUnit(t3, at) : 0;
	}
}

static void half(uint64_t* whole, bool high, uint32_t value) {
	*whole = high ? (*whole & 0xffffffff) | (uint64_t) value << 32 : (*whole & ~0xffffffffull) | value;
}

static void writeUnit(struct T3* t3, uint32_t at, uint32_t value) {
	struct Mx1* const m = &t3->mx1;
	uint32_t const offset = at & 0xfff;
	switch (at >> 12) {
	case 0x202:
	case 0x203: {
		struct Mx1Timer* const t = &m->timer[(at >> 12) - 0x202];
		switch (offset) {
		case 0x00:
			if (value & 0x8000) {
				*t = (struct Mx1Timer) { .compare = UINT32_MAX, .control = value & 1 };
			} else {
				t->control = value & 0x1ff;
				if (!(value & 1)) {
					t->count = t->part = 0;
				}
			}
			break;
		case 0x04:
			t->prescale = value & 0xff;
			break;
		case 0x08:
			t->compare = value;
			// In restart mode a new target starts the count anew
			if (!(t->control & 0x100)) {
				t->count = 0;
			}
			break;
		case 0x14:
			t->status &= value | ~t->seen;
			t->seen = 0;
			break;
		}
		timerRun(t3, (int) (at >> 12) - 0x202, 0);
		return;
	}
	case 0x204:
		switch (offset) {
		case 0x00:
		case 0x04:
		case 0x20:
			m->rtc = withPart(m->rtc, offset, value);
			break;
		case 0x08:
			m->rtcAlarm = withPart(m->rtcAlarm, 0, value);
			break;
		case 0x0c:
			m->rtcAlarm = withPart(m->rtcAlarm, 4, value);
			break;
		case 0x24:
			m->rtcAlarm = withPart(m->rtcAlarm, 0x20, value);
			break;
		case 0x14:
			m->rtcStatus &= ~value;
			break;
		case 0x18:
			m->rtcEnabled = value & 0xffbf;
			break;
		default:
			*plainUnit(t3, at) = value;
		}
		rtcInterrupts(t3);
		return;
	case 0x209:
		writeDma(t3, offset, value);
		break;
	case 0x214:
		writeCard(t3, at, value);
		break;
	case 0x215:
		writePen(t3, at, value);
		break;
	case 0x217:
		if (offset == 0x08) {
			busControl(t3, value);
		} else if (offset == 0x0c) {   // two of it are put out by writing 0
			t3->mx1.bus.status &= value | ~0x12u;
			busLine(t3);
		} else if (offset == 0x10) {
			busSend(t3, (uint8_t) value);
		} else {
			*plainUnit(t3, at) = value;
		}
		break;
	case 0x21b:
		if (offset < 0x24) {
			// The bits that start the loops anew clear themselves
			m->clocks[offset >> 2] = offset ? value : value & ~0x600000u;
		} else {
			*plainUnit(t3, at) = value;
		}
		return;
	case 0x21c: {
		int const number = (int) (at >> 8 & 3);
		struct Mx1Port* const p = &m->port[number];
		uint32_t const before = portAsks(p);
		switch (at & 0xff) {
		case 0x00:
			p->direction = value;
			break;
		case 0x1c:
			p->data = value;
			break;
		case 0x24:
			break;
		case 0x28:
		case 0x2c:
			p->sense[(at & 0xff) == 0x2c] = value;
			break;
		case 0x30:
			p->mask = value;
			break;
		case 0x34:
			p->status &= ~value;
			break;
		default:
			p->other[at >> 2 & 31] = value;
		}
		portMoved(t3, number, before);
		return;
	}
	case 0x223:
		switch (offset) {
		case 0x00:
			m->interruptControl = value;
			break;
		case 0x04:
			m->level = value & 31;
			break;
		case 0x08:
			m->enabled |= 1ull << (value & 63);
			break;
		case 0x0c:
			m->enabled &= ~(1ull << (value & 63));
			break;
		case 0x10:
		case 0x14:
			half(&m->enabled, offset == 0x10, value);
			break;
		case 0x18:
		case 0x1c:
			half(&m->fast, offset == 0x18, value);
			break;
		case 0x50:
		case 0x54:
			half(&m->force, offset == 0x50, value);
			break;
		default:
			if (offset >= 0x20 && offset < 0x40) {
				m->priority[(offset - 0x20) >> 2] = value;
			}
		}
		lines(t3);
		return;
	default:
		if (at >= 0x200000 && at < 0x226000) {
			*plainUnit(t3, at) = value;
		}
		return;
	}
}

uint32_t mx1Read(struct T3* t3, uint32_t physical, int size) {
	if (physical >> 24 == MA2_AT >> 24) {
		return ma2Read(t3, physical - MA2_AT);
	}
	uint32_t const at = physical & ~3u;
	uint32_t value = (at - W4200_AT < W4200_WINDOW ? w4200Read(t3, at - W4200_AT) : readUnit(t3, at)) >> (physical & 3) * 8;
	value = size == 4 ? value : value & ((1u << size * 8) - 1);
	say(t3, "read", physical, value);
	return value;
}

void mx1Write(struct T3* t3, uint32_t physical, uint32_t value, int size) {
	value = size == 4 ? value : value & ((1u << size * 8) - 1);
	if (physical >> 24 == MA2_AT >> 24) {
		ma2Write(t3, physical - MA2_AT, (uint8_t) value);
		return;
	}
	say(t3, "write", physical, value);
	unsigned const shift = (physical & 3) * 8;
	if (physical - W4200_AT < W4200_WINDOW) {
		w4200Write(t3, (physical & ~3u) - W4200_AT, value << shift, (size == 4 ? 0xffffffffu : (1u << size * 8) - 1) << shift);
		return;
	}
	writeUnit(t3, physical & ~3u, value << shift);
}

// What a Zodiac was given in the factory. The system compares one part with its own copy and starts over when they differ,
// so that part comes from the ROM; the rest is as an unwritten memory has it, and the system then uses its own values
void mx1NewMemory(struct T3* t3) {
	enum { ROM_KEY = 0x7e75c, KEY = 0x50, RUN = 64 };   // the ROM has it packed: two runs, each after a byte that says so
	memset(t3->mx1.bus.memory, 0xff, sizeof(t3->mx1.bus.memory));
	memcpy(t3->mx1.bus.memory + KEY, t3->rom + ROM_KEY, RUN);
	memcpy(t3->mx1.bus.memory + KEY + RUN, t3->rom + ROM_KEY + RUN + 1, RUN);
}

void mx1Reset(struct T3* t3) {
	struct Mx1* const m = &t3->mx1;
	uint8_t given[sizeof(m->bus.memory)];
	memcpy(given, m->bus.memory, sizeof(given));
	memset(m, 0, sizeof(*m));
	memcpy(m->bus.memory, given, sizeof(given));
	m->bus.status = BUS_COMPLETE | BUS_UNANSWERED;
	m->clocks[0] = 0x0f00ac03;
	m->clocks[1] = 0x003f1437;
	m->clocks[3] = 0x043f1437;
	m->level = 31;
	m->timer[0].compare = m->timer[1].compare = UINT32_MAX;
	for (int i = 0; i < 4; ++i) {
		m->port[i].in = 0xffffffff;
	}
	cardUnitReset(t3);
	w4200Reset(t3);
	ma2Reset(t3);
	t3->chip.intMask = LINE_NORMAL | LINE_FAST;
	t3->chip.intFast = LINE_FAST;
}
