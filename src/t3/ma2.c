/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include "ymf262.h"

#include <math.h>
#include <string.h>

// The Zodiac's music chip, one of Yamaha's MA-2 family: 16 FM voices of two operators, or some of four, much like its OPL3. What
// its registers do was read off how the system's own driver uses them and off the instruments it gives it; its operators are
// taken to be the OPL3's. The system plays its songs itself, and only takes the beat from the chip: a queue of events with times,
// in which it puts nothing but waits. The part that plays recorded sounds isn't here: what is given to it is over at once.
// The processor sees two bytes: a register's number, then its value. There are two banks of registers

enum { INDEX = 0, VALUE = 1 };
enum { BANK = 15, QUEUE = 0, WANTED = 6, STATUS = 8, RECORDED = 10, KIND = 14, OPERATORS = 0x10, NUMBERS = 0xb0, KEYS = 0xc0, SHAPES = 0xd0, VOLUMES = 0xe0, SIDES = 0xf0 };
enum { POWER = 0x100, RUNS = 0x101, BEAT = 0x102, MASTER = 0x110, READY = 0x138, BENDS = 0x1c0, OCTAVES = 0x1d0, LOUDNESS = 0x1e0 };   // the second bank's
enum { KIND_MA2 = 3, QUEUE_LOW = 0x01, QUEUE_FEW = 16, KEY_HELD = 0x20 };
enum { IRQ_PORT = 1, IRQ_PIN = 15 };
enum { ALONE = 1, HOLDS = 4, SHAKES = 8, LINGERS = 2 };   // an operator's first register: its rates by the key, held level, vibrato, slow release
enum { SAMPLES = 49716, WAVE = 1024, QUIET = 0x380, SILENT = 0x3ff, MINUS = 0x8000, NOTHING = 0x7fff };

static uint16_t sine[WAVE / 4];   // as attenuation, 256 steps for 6 dB
static uint16_t power[256];       // what the first 256 steps leave

static void tables(void) {
	for (int n = 0; n < WAVE / 4; ++n) {
		sine[n] = (uint16_t) (-256 * log2(sin((2 * n + 1) * 3.14159265358979323846 / 1024)) + 0.5);
	}
	struct Ymf262 other;   // (makes the tables that are taken from it)
	ymf262Power(&other, YMF262_SAMPLE);
	for (unsigned n = 0; n < 256; ++n) {
		power[n] = (uint16_t) ymf262Volume(n);
	}
}

static void queueLine(struct T3* t3) {
	const struct Ma2* const c = &t3->ma2;
	bool const asks = (c->registers[WANTED] & QUEUE_LOW) && c->queued < QUEUE_FEW && (c->registers[RUNS] & 1);
	if (asks == (t3->mx1.port[IRQ_PORT].in >> IRQ_PIN & 1)) {   // (low when it asks)
		mx1Pin(t3, IRQ_PORT, IRQ_PIN, !asks);
	}
}

void ma2Reset(struct T3* t3) {
	memset(&t3->ma2, 0, sizeof(t3->ma2));
	for (int i = 0; i < MA2_OPERATORS; ++i) {
		t3->ma2.operator[i].envelope = SILENT;
		t3->ma2.operator[i].state = YMF262_RELEASE;
	}
	tables();
}

// --- The voices ---

static bool four(const struct Ma2* c, int voice) { return (c->registers[SHAPES + voice] & 7) > 1; }

// A voice's operators lie 4 apart, eight voices' in a row
static int operatorOf(int voice, int n) { return (voice & 8) * 2 + (voice & 7) + (voice & 4) + 4 * n; }

static uint8_t rateOf(unsigned rate, unsigned key) { return (uint8_t) (!rate ? 0 : 4 * rate + key < 63 ? 4 * rate + key : 63); }

static void refresh(struct Ma2* c, int voice) {
	static const uint8_t keyLevels[16] = { 0, 24, 32, 37, 40, 43, 45, 47, 48, 50, 51, 52, 53, 54, 55, 56 }, keyScales[4] = { 0, 2, 1, 3 };
	unsigned const number = c->registers[NUMBERS + voice] | (c->registers[KEYS + voice] & 3u) << 8;
	int const octave = c->registers[KEYS + voice] >> 2 & 7, moved = octave + 1 - (c->registers[OCTAVES + voice] & 3);
	unsigned const key = (unsigned) octave << 1 | number >> 9;
	int const scaled = keyLevels[number >> 6] - 8 * (7 - octave);
	for (int n = 0; n < (four(c, voice) ? 4 : 2); ++n) {
		int const at = operatorOf(voice, n);
		struct Ma2Operator* const o = &c->operator[at];
		const uint8_t* const r = c->registers + OPERATORS + at;
		unsigned const times = r[0] >> 4, scale = keyScales[r[0x60] & 3], raise = r[0] & ALONE ? key : key >> 2, sustain = r[0x40] & 15;
		o->step = ((moved < 0 ? number << 2 >> 1 : number << 2 << moved) >> 2) * (times ? 2 * times : 1) >> 1;
		o->level = (uint16_t) ((r[0x60] >> 2) * 8 + (scale && scaled > 0 ? (unsigned) scaled << scale : 0));
		o->sustain = (uint16_t) ((sustain == 15 ? 31 : sustain) << 5);
		o->rates[YMF262_ATTACK] = rateOf(r[0x40] >> 4, raise);
		o->rates[YMF262_DECAY] = rateOf(r[0x20] & 15, raise);
		o->rates[YMF262_RELEASE] = rateOf(r[0] & LINGERS ? 4 : r[0x20] >> 4, raise);
		o->rates[YMF262_SUSTAIN] = r[0] & HOLDS ? 0 : rateOf(r[0x20] >> 4, raise);
	}
}

static void key(struct Ma2* c, int voice, bool on) {
	for (int n = 0; n < (four(c, voice) ? 4 : 2); ++n) {
		struct Ma2Operator* const o = &c->operator[operatorOf(voice, n)];
		if (on) {
			o->state = YMF262_ATTACK;
			o->phase = 0;
			o->envelope = o->rates[YMF262_ATTACK] >= 62 ? 0 : o->envelope;
		} else {
			o->state = YMF262_RELEASE;
		}
	}
	c->sounding = true;
}

static void envelope(struct Ma2Operator* o, uint32_t clock) {
	if (o->state == YMF262_ATTACK && !o->envelope) {
		o->state = YMF262_DECAY;
	}
	if (o->state == YMF262_DECAY && o->envelope >= o->sustain) {
		o->state = YMF262_SUSTAIN;
	}
	unsigned const rate = o->rates[o->state];
	if (rate < 48 && clock & ((1u << (11 - rate / 4)) - 1)) {
		return;   // (a slow one, between its turns)
	}
	unsigned const by = ymf262Turn(rate, clock);
	if (o->state != YMF262_ATTACK) {
		o->envelope = (uint16_t) (o->envelope + by < SILENT ? o->envelope + by : SILENT);
	} else if (rate < 62) {
		o->envelope = (uint16_t) (o->envelope + (~(int) o->envelope * (int) by >> 4));
	}
}

// The OPL3's eight waves: a sine, its upper half, both halves upwards, their rising quarters, the first and third of these twice as fast, a square, a sawtooth
static unsigned waveAt(unsigned wave, unsigned place) {
	bool const half = place >> 9 & 1;
	switch (wave) {
	case 1:
		if (half) {
			return NOTHING;
		}
		break;
	case 3:
		if (place & 0x100) {
			return NOTHING;
		}
		break;
	case 4:
	case 5:
		if (half) {
			return NOTHING;
		}
		place <<= 1;
		break;
	case 6:
		return half ? MINUS : 0;
	case 7:
		return half ? MINUS | (~place & 0x3ff) << 3 : (place & 0x3ff) << 3;
	default:
		break;
	}
	unsigned const at = place & 0xff, minus = (place & 0x200) && (wave == 0 || wave == 4) ? MINUS : 0;
	return minus | sine[place & 0x100 ? 255 - at : at];
}

// From -64 to 64 and back, a period in 32 bits
static int swing(uint32_t phase) {
	int const at = (int) (phase >> 24);
	return at < 64 ? at : at < 192 ? 128 - at : at - 256;
}

static int32_t sample(const struct Ma2* c, int at, uint32_t slow, int32_t bend) {
	static const uint8_t depths[4] = { 14, 30, 62, 126 };   // 1.3, 2.8, 5.8 and 11.8 dB
	const struct Ma2Operator* const o = &c->operator[at];
	if (o->envelope > QUIET) {
		return 0;
	}
	unsigned const last = c->registers[OPERATORS + at + 0x80];
	unsigned const level = o->envelope + o->level + (last & 8 ? depths[last >> 4 & 3] * (unsigned) (64 + swing(slow)) >> 7 : 0);
	unsigned const wave = waveAt(last & 7, ((o->phase >> 10) + (unsigned) bend) & (WAVE - 1));
	if (wave == NOTHING) {
		return 0;
	}
	unsigned const quiet = (wave & 0x7fff) + (level < SILENT ? level : SILENT) * 4;
	int32_t const volume = quiet >> 8 < 16 ? power[quiet & 255] >> (quiet >> 8) : 0;
	return wave & MINUS ? -volume : volume;
}

static int32_t voiceSample(struct Ma2* c, int voice, uint32_t slow) {
	unsigned const shape = c->registers[SHAPES + voice], feedback = shape >> 3 & 7;
	int const at = operatorOf(voice, 0);
	struct Ma2Operator* const o = &c->operator[at];
	int32_t const one = sample(c, at, slow, feedback ? (o->output + o->prior) >> (10 - feedback) : 0);
	o->prior = o->output;
	o->output = (int16_t) one;
#define NEXT(n, bend) sample(c, at + 4 * (n), slow, (bend) >> 1)
	switch (shape & 7) {
	case 0:
		return NEXT(1, one);
	case 1:
		return one + NEXT(1, 0);
	case 2:
		return one + NEXT(1, 0) + NEXT(2, 0) + NEXT(3, 0);
	case 3:
		return NEXT(3, one + NEXT(2, NEXT(1, 0)));
	case 4:
		return NEXT(3, NEXT(2, NEXT(1, one)));
	case 5:
		return NEXT(1, one) + NEXT(3, NEXT(2, 0));
	case 6:
		return one + NEXT(3, NEXT(2, NEXT(1, 0)));
	default:
		return one + NEXT(2, NEXT(1, 0)) + NEXT(3, 0);
	}
#undef NEXT
}

// The chip's next samples, one voice after the other: its registers stay as they are meanwhile
static void clockVoices(struct Ma2* c, int32_t (*out)[2], int count) {
	static const uint32_t speeds[4] = { 155504, 345565, 509709, 604740 };   // 1.8, 4, 5.9 and 7 times a second
	static const uint16_t depths[4] = { 129, 254, 513, 1022 };              // 3.4, 6.7, 13.5 and 26.8 cents
	memset(out, 0, (size_t) count * sizeof(*out));
	uint32_t const before = c->clock;
	c->clock += (uint32_t) count;
	if (!c->sounding || !count) {
		return;
	}
	bool any = false;
	int const master = c->registers[MASTER] & 31;
	for (int voice = 0; voice < 16; ++voice) {
		if (voice & 4 && four(c, voice - 4)) {
			continue;   // (its operators are the other's)
		}
		uint32_t const speed = speeds[c->registers[SHAPES + voice] >> 6];
		int const operators = four(c, voice) ? 4 : 2, bends = c->registers[BENDS + voice] & 7;
		// Volumes go by the square, as MIDI's do
		int const note = c->registers[VOLUMES + voice] & 31, song = c->registers[LOUDNESS + voice] & 31, side = c->registers[SIDES + voice] & 127;
		int64_t const loud = (int64_t) (note * note) * (song * song) * (master * master);
		int const left = side > 64 ? 127 - side : 64, right = side < 64 ? side : 64;
		bool heard = false;
		for (int i = 0; i < count; ++i) {
			uint32_t const clock = before + 1 + (uint32_t) i, slow = clock * speed;
			heard = false;
			for (int n = 0; n < operators; ++n) {
				int const at = operatorOf(voice, n);
				struct Ma2Operator* const o = &c->operator[at];
				if (o->state == YMF262_RELEASE && o->envelope == SILENT) {
					continue;
				}
				heard = true;
				envelope(o, clock);
				uint32_t step = o->step;
				if (bends && c->registers[OPERATORS + at] & SHAKES) {
					step = (uint32_t) ((int32_t) step + (int32_t) ((int64_t) step * depths[c->registers[OPERATORS + at + 0x80] >> 6] * (swing(slow) * bends) / (64 * 65536)));
				}
				o->phase = (o->phase + step) & 0xfffff;
			}
			if (!heard) {
				break;   // (nor will it be until its next key)
			}
			int32_t const level = (int32_t) (voiceSample(c, voice, slow) * loud / (31 * 31 * 31 * 31 * 31 * 31 / 64)) / 64;
			out[i][0] += level * left / 64;
			out[i][1] += level * right / 64;
		}
		any |= heard;
	}
	c->sounding = any;
}

// Plays up to now. Its samples come a little faster than those that are heard
static void catchUp(struct Ma2* c) {
	enum { PAIRS = 64 };
	while (c->part >= T3_CLOCK) {
		uint32_t const due = t3Clocks(c->part);
		int const pairs = due < PAIRS ? (int) due : PAIRS;
		int32_t samples[PAIRS + PAIRS / 16 + 2][2];
		clockVoices(c, samples, (int) ((c->between + (uint32_t) pairs * SAMPLES) / T3_RATE));
		const int32_t (*next)[2] = (const int32_t (*)[2]) samples;
		for (int i = 0; i < pairs; ++i) {
			for (c->between += SAMPLES; c->between >= T3_RATE; c->between -= T3_RATE, ++next) {
				memcpy(c->last, c->next, sizeof(c->last));
				memcpy(c->next, *next, sizeof(c->next));
			}
			if (c->mixed < T3_PAIRS) {
				for (int side = 0; side < 2; ++side) {
					c->mix[c->mixed][side] = (c->last[side] + t3OfRate((int64_t) (c->next[side] - c->last[side]) * c->between)) / 2;
				}
				++c->mixed;
			}
		}
		c->part -= (uint64_t) pairs * T3_CLOCK;
	}
}

// --- The queue ---

// How long a wait's units are, in ticks: 1, 2, 4, 5, 10, 20, 40 or 50 ms
static uint32_t beatOf(const struct Ma2* c) {
	static const uint8_t units[8] = { 1, 2, 4, 5, 10, 20, 40, 50 };
	return units[c->registers[BEAT] >> 4 & 7] * (T3_CLOCK / 1000);
}

static void queueTake(struct Ma2* c, int count) {
	c->queued = (uint8_t) (c->queued - count);
	memmove(c->queue, c->queue + count, c->queued);
}

uint32_t ma2NextEnd(const struct T3* t3) {
	const struct Ma2* const c = &t3->ma2;
	int const size = c->queue[0] & 0x80 ? 4 : 3;
	if (c->queued < size || !(c->registers[RUNS] & 1)) {
		return UINT32_MAX;
	}
	uint32_t const all = (size == 4 ? ((c->queue[0] & 0x7fu) + 1) * 128 + (c->queue[1] & 0x7f) : c->queue[0]) * beatOf(c);
	return all > c->waited ? all - c->waited : 0;
}

static void queueRun(struct T3* t3, uint32_t ticks) {
	struct Ma2* const c = &t3->ma2;
	if (!c->queued || !(c->registers[RUNS] & 1)) {
		return;
	}
	while (c->queued) {
		// A wait of a byte, or two when its upper bit is set, then an event of two
		int const size = c->queue[0] & 0x80 ? 4 : 3;
		if (c->queued < size) {
			break;
		}
		uint32_t const units = size == 4 ? ((c->queue[0] & 0x7fu) + 1) * 128 + (c->queue[1] & 0x7f) : c->queue[0];
		uint32_t const left = units * beatOf(c) - (c->waited < units * beatOf(c) ? c->waited : units * beatOf(c));
		if (ticks < left) {
			c->waited += ticks;
			break;
		}
		ticks -= left;
		c->waited = 0;
		if (t3->log && (c->queue[size - 2] != 0xff || c->queue[size - 1])) {
			t3->log(t3, "music chip's event", c->queue[size - 2], c->queue[size - 1]);
		}
		queueTake(c, size);
	}
	queueLine(t3);
}

void ma2Run(struct T3* t3, uint32_t ticks) {
	struct Ma2* const c = &t3->ma2;
	queueRun(t3, ticks);
	c->part += ticks * (uint64_t) T3_RATE;
	if (c->part >= T3_FRAME * (uint64_t) T3_RATE) {
		catchUp(c);
	}
}

void ma2Drop(struct T3* t3) {
	catchUp(&t3->ma2);
	t3->ma2.mixed = 0;
}

void ma2Mix(struct T3* t3, int16_t out[MA2_PAIRS * 2]) {
	struct Ma2* const c = &t3->ma2;
	catchUp(c);
	for (uint32_t i = 0; i < c->mixed * 2; ++i) {
		int32_t const sum = out[i] + c->mix[i / 2][i & 1];
		out[i] = (int16_t) (sum < -32768 ? -32768 : sum > 32767 ? 32767 : sum);
	}
	c->mixed = 0;
}

// --- The registers ---

// (the last two are the same in both banks)
static unsigned numberOf(const struct Ma2* c) { return c->index | (c->index == KIND || c->index == BANK ? 0 : (c->registers[BANK] & 1u) << 8); }

uint32_t ma2Read(struct T3* t3, uint32_t at) {
	struct Ma2* const c = &t3->ma2;
	if ((at & 1) == INDEX) {
		return 0;
	}
	unsigned const number = numberOf(c);
	uint8_t value = c->registers[number];
	switch (number) {
	case KIND:
		value = KIND_MA2;
		break;
	case STATUS:
		value = c->queued < QUEUE_FEW;
		break;
	case STATUS + 1:
		value = 0;
		break;
	case RECORDED:
		value = 5;   // (room for more, and all of it played)
		break;
	case POWER:
		value &= 0xbf;   // (never busy)
		break;
	case READY:
		value = 7;
		break;
	default:
		break;
	}
	if (t3->log) {
		t3->log(t3, "music chip read", number, value);
	}
	return value;
}

void ma2Write(struct T3* t3, uint32_t at, uint8_t value) {
	struct Ma2* const c = &t3->ma2;
	if ((at & 1) == INDEX) {
		c->index = value;
		return;
	}
	unsigned const number = numberOf(c);
	uint8_t const before = c->registers[number];
	if (t3->log) {
		t3->log(t3, "music chip write", number, value);
	}
	if (number == QUEUE) {
		if (c->queued < sizeof(c->queue)) {
			c->queue[c->queued++] = value;
		}
		queueLine(t3);
		return;
	}
	catchUp(c);
	c->registers[number] = value;
	if (number == WANTED || number == RUNS) {
		queueLine(t3);
	} else if (number >= OPERATORS && number < NUMBERS) {
		int const place = (int) (number - OPERATORS) & 31, voice = (place >> 4) * 8 + (place & 3) + (place >> 3 & 1) * 4;
		refresh(c, voice);
		refresh(c, voice & ~4);
	} else if (number >= NUMBERS && number < VOLUMES) {
		int const voice = (int) number & 15;
		refresh(c, voice);
		if (number >= KEYS && number < SHAPES && (value ^ before) & KEY_HELD) {
			key(c, voice, value & KEY_HELD);
		}
	} else if (number >= OCTAVES && number < LOUDNESS) {
		refresh(c, (int) number & 15);
	}
}
