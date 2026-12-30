/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "dragonball.h"

#include <string.h>

// Its registers, by their offsets
enum {
	SCR = 0x000, PCR = 0x003, IDR = 0x004, IODCR = 0x008,
	CSGBA = 0x100, CSGBB = 0x102, CSGBC = 0x104, CSGBD = 0x106, CSUGBA = 0x108, CSCTRL1 = 0x10a, CSCTRL2 = 0x10c,
	DRAMMC = 0xc00, CSA = 0x110, CSB = 0x112, CSC = 0x114, CSD = 0x116, EMUCS = 0x118, CSCTRL3 = 0x150,
	PLLCR = 0x200, PLLFSR = 0x202, PCTLR = 0x207,
	IVR = 0x300, ICR = 0x302, IMR = 0x304, ISR = 0x30c, IPR = 0x310, ILCR = 0x314,
	PORTS = 0x400, PORTS_END = 0x450, DIR = 0, DATA = 1, PULL = 2, SEL = 3, PDPOL = 0x41c, PDIRQEN = 0x41d, PDKBEN = 0x41e, PDIRQEG = 0x41f,
	PWMC1 = 0x500, PWMS1 = 0x502, PWMP1 = 0x504, PWMC2 = 0x510,
	TCTL = 0x600, TPRER = 0x602, TCMP = 0x604, TCR = 0x606, TCN = 0x608, TSTAT = 0x60a, TIMER_SIZE = 0x10,
	SPIRXD = 0x700, SPITXD = 0x702, SPICONT1 = 0x704, SPIINTCS = 0x706, SPITEST = 0x708,
	SPIDATA2 = 0x800, SPICONT2 = 0x802,
	LSSA = 0xa00, LVPW = 0xa05, LXMAX = 0xa08, LYMAX = 0xa0a, LPICF = 0xa20, LPOLCF = 0xa21, LPXCD = 0xa25, LCKCON = 0xa27, LPOSR = 0xa2d,
	LGPMR = 0xa33,
	UART1 = 0x900, UART2 = 0x910, USTCNT = 0, UBAUD = 2, URX = 4, UTX = 6, HMARK = 0x91c,
	RTCTIME = 0xb00, RTCALRM = 0xb04, WATCHDOG = 0xb0a, RTCCTL = 0xb0c, RTCISR = 0xb0e, RTCIENR = 0xb10, STPWCH = 0xb12,
	DAYR = 0xb1a, DAYALRM = 0xb1c,
	// The first DragonBall's own
	GRPBASEA = 0x100, GRPMASKA = 0x108, CSA0 = 0x110, PWMC = 0x500, PWMP = 0x502, PWMW = 0x504, PWMCNT = 0x506, LGPMR_FIRST = 0xa32,
	TIMER2_FIRST = 0x60c, TIMER2_FIRST_END = 0x618, WATCHDOG_FIRST = 0x618, WATCHDOG_FIRST_END = 0x620, WATCHDOG_KEPT = 0x630,
};

// The interrupts, by their bits in IMR, ISR and IPR
enum {
	INT_SPI2 = 1 << 0, INT_TIMER1 = 1 << 1, INT_UART1 = 1 << 2, INT_WATCHDOG = 1 << 3, INT_RTC = 1 << 4, INT_TIMER2 = 1 << 5,
	INT_KEYS = 1 << 6, INT_PWM1 = 1 << 7, INT_INT0 = 1 << 8, INT_UART2 = 1 << 12, INT_PWM2 = 1 << 13,
	INT_IRQ1 = 1 << 16, INT_IRQ2 = 1 << 17, INT_IRQ3 = 1 << 18, INT_IRQ6 = 1 << 19, INT_IRQ5 = 1 << 20, INT_SPI1 = 1 << 21,
	INT_REALTIME = 1 << 22,
	// The first DragonBall's, where they are other ones (its pen's is the EZ's IRQ5)
	FIRST_TIMER2 = 1 << 1, FIRST_TIMER1 = 1 << 22,
};

static inline uint16_t get(const struct DbState* s, uint32_t at) { return (uint16_t) (s->r[at] << 8 | s->r[at + 1]); }
static inline uint32_t get32(const struct DbState* s, uint32_t at) { return (uint32_t) get(s, at) << 16 | get(s, at + 2); }
static inline bool first(const struct DbState* s) { return s->chip == DB_FIRST; }
static inline void set(struct DbState* s, uint32_t at, uint16_t value) { s->r[at] = (uint8_t) (value >> 8); s->r[at + 1] = (uint8_t) value; }

struct Reset { uint16_t at, value; };

void dbReset(struct DbState* s, enum DbChip chip, bool power) {
	static const struct Reset ez[] = {
		{ SCR, 0x1c00 }, { IDR, 0x4500 }, { CSD, 0x0200 }, { EMUCS, 0x0060 },
		{ PLLCR, 0x2420 }, { PLLFSR, 0x0123 }, { PCTLR - 1, 0x001f }, { IMR, 0x00ff }, { IMR + 2, 0xffff },
		{ 0x402, 0xff00 }, { 0x40a, 0xffff }, { 0x412, 0xffff }, { 0x41a, 0xfff0 }, { 0x422, 0xffff }, { 0x42a, 0xff00 },
		{ 0x432, 0x3d08 }, { PWMC1, 0x0020 }, { PWMP1, 0xfe00 }, { TCMP, 0xffff }, { UART1 + UBAUD, 0x003f },
		{ LPXCD - 1, 0x0000 }, { LVPW - 1, 0x00ff }, { LXMAX, 0x03f0 }, { LYMAX, 0x01ff }, { 0xa1c, 0x0101 }, { 0xa1e, 0x007f }, { 0xa28, 0x00ff },
		{ 0xa30, 0x00b9 }, { LGPMR - 1, 0x0084 }, { WATCHDOG, 0x0001 },
	};
	static const struct Reset vz[] = {
		{ SCR, 0x1c00 }, { IDR, 0x5600 }, { IODCR, 0x1fff },
		{ CSA, 0x00b0 }, { CSD, 0x0200 }, { EMUCS, 0x0060 }, { CSCTRL2, 0x1000 }, { CSCTRL3, 0x9c00 },
		{ PLLCR, 0x24b3 }, { PLLFSR, 0x0347 }, { PCTLR - 1, 0x001f },
		{ IMR, 0x00ff }, { IMR + 2, 0xffff }, { ILCR, 0x6533 },
		{ 0x400, 0x00ff }, { 0x402, 0xff00 }, { 0x408, 0x00ff }, { 0x40a, 0xffff }, { 0x410, 0x0000 }, { 0x412, 0xffff },
		{ 0x418, 0x00ff }, { 0x41a, 0xfff0 }, { 0x420, 0x00ff }, { 0x422, 0xffff }, { 0x428, 0x00ff }, { 0x42a, 0xff87 },
		{ 0x430, 0x003f }, { 0x432, 0x3d08 }, { 0x438, 0x00ff }, { 0x43a, 0xffef }, { 0x440, 0x000f }, { 0x442, 0xffff },
		{ 0x448, 0x0020 }, { 0x44a, 0x3f3f },
		{ PWMC1, 0x0020 }, { PWMP1, 0xfe00 },
		{ 0x604, 0xffff }, { 0x614, 0xffff }, { UART1 + UBAUD, 0x0002 }, { UART2 + UBAUD, 0x0002 }, { HMARK, 0x0102 },
		{ 0xa1e, 0x007f }, { 0xa28, 0x00ff }, { 0xa32, 0x0084 }, { 0xa38, 0x0062 },
		{ WATCHDOG, 0x0001 }, { RTCCTL, 0x0080 }, { STPWCH, 0x003f }, { 0xc04, 0x003c },
	};
	static const struct Reset one[] = {
		{ SCR, 0x0c00 }, { CSA0, 0x0001 }, { CSA0 + 2, 0x0006 }, { PLLCR, 0x2410 }, { PLLFSR, 0x0123 }, { PCTLR - 1, 0x001f },
		{ IMR, 0x00ff }, { IMR + 2, 0xffff }, { 0x41a, 0xff00 }, { 0x422, 0x8080 }, { 0x42a, 0xffff }, { 0x432, 0xffff }, { 0x442, 0x3f3f }, { 0x44a, 0xff02 },
		{ TCMP, 0xffff }, { TCMP + TIMER_SIZE, 0xffff }, { WATCHDOG_KEPT, 0x0001 }, { WATCHDOG_KEPT + 2, 0xffff }, { UART1 + UBAUD, 0x003f },
		{ LVPW - 1, 0x00ff }, { LXMAX, 0x03ff }, { LYMAX, 0x01ff }, { 0xa1c, 0x0101 }, { 0xa1e, 0x007f }, { LCKCON - 1, 0x0040 },
		{ 0xa30, 0x00b9 }, { LGPMR_FIRST, 0x1073 },
	};
	// The time of day isn't touched by a reset, nor what counts it
	uint8_t time[4], day[2];
	memcpy(time, s->r + RTCTIME, 4);
	memcpy(day, s->r + DAYR, 2);
	uint32_t const second = s->second, tick = s->tick;
	uint64_t const clock = s->clock, tickAt = s->tickAt;
	memset(s, 0, sizeof(*s));
	s->tickClocks = 506;
	if (power) {
		// Where in a tick of the crystal power comes on is chance. Of 64 places a timer's interrupt can have from it, one
		// stops a Palm V's Spanish system for good: as it starts, its stack reaches into the interrupts' for a moment
		s->tickAt = 304;
	} else {
		memcpy(s->r + RTCTIME, time, 4);
		memcpy(s->r + DAYR, day, 2);
		s->second = second;
		s->tick = tick;
		s->clock = clock;
		s->tickAt = tickAt;
	}
	s->chip = (uint8_t) chip;
	const struct Reset* const resets = chip == DB_FIRST ? one : chip == DB_EZ ? ez : vz;
	size_t const size = chip == DB_FIRST ? sizeof(one) : chip == DB_EZ ? sizeof(ez) : sizeof(vz);
	for (unsigned i = 0; i < size / sizeof(struct Reset); i++) {
		set(s, resets[i].at, resets[i].value);
	}
	memset(s->pins, 0xff, sizeof(s->pins));
	s->next = s->clock;
}

// SYSCLK's own time: the clocks it didn't sleep through
static inline uint64_t systemTime(const struct DbState* s) { return (s->asleep ? s->sleepAt : s->clock) - s->slept; }

// --- Interrupts

static uint16_t uartPending(const struct DbState* s, uint32_t uart) {
	// Its transmitter always has room (nothing is on the other end), its receiver nothing to give
	uint16_t const control = get(s, uart + USTCNT);
	return (control & 0xa000) == 0xa000 && (control & 0x0007);
}

static uint16_t spi1Status(const struct DbState* s) {
	unsigned const rx = s->spi1RxCount, tx = s->spi1TxCount;
	return (uint16_t) ((get(s, SPIINTCS) & 0x0040) | (rx == 8) << 5 | (rx >= 4) << 4 | (rx > 0) << 3 | (tx == 8) << 2 | (tx <= 4) << 1 | (tx == 0));
}

// The first DragonBall's external interrupts 1, 2, 3 and 6 are on port M's pins 5 to 2, the later ones' on port D's 4 to 7
static bool irqOn(const struct DbState* s, int i) {
	return !(first(s) ? s->r[PORTS + 8 * DB_PORT_M + SEL] & 0x20 >> i : s->r[PORTS + 8 * DB_PORT_D + SEL] & 0x10 << i);
}
static unsigned irqPin(const struct DbState* s, const uint8_t pins[DB_PORTS], int i) {
	return first(s) ? pins[DB_PORT_M] >> (5 - i) & 1 : pins[DB_PORT_D] >> (4 + i) & 1;
}

static uint32_t pendingFirst(const struct DbState* s) {
	uint32_t p = s->edges;
	if ((get(s, SPICONT2) & 0x00c0) == 0x00c0) {
		p |= INT_SPI2;
	}
	for (int i = 0; i < 2; i++) {
		if (s->timer[i].status && (get(s, TCTL + i * TIMER_SIZE) & 0x0010)) {
			p |= i ? FIRST_TIMER2 : FIRST_TIMER1;
		}
	}
	if (uartPending(s, UART1)) {
		p |= INT_UART1;
	}
	if (get(s, RTCISR) & get(s, RTCIENR) & 0x001f) {
		p |= INT_RTC;
	}
	if (s->pwmIrq && (get(s, PWMC) & 0x4000)) {
		p |= INT_PWM1;
	}
	// All of port D's pins can ask, each by itself and together as the keyboard's
	p |= (uint32_t) (uint8_t) ((s->pins[DB_PORT_D] ^ s->r[PDPOL]) & s->r[PDIRQEN] & ~s->r[PDIRQEG]) << 8;
	if (p & 0xff00) {
		p |= INT_KEYS;
	}
	uint16_t const control = get(s, ICR);
	for (int i = 0; i < 4; i++) {
		if (irqOn(s, i) && !(control & 0x0800 >> i) && irqPin(s, s->pins, i) == (control >> (15 - i) & 1u)) {
			p |= INT_IRQ1 << i;
		}
	}
	if (!(s->r[PORTS + 8 * DB_PORT_M + SEL] & 0x40) && !(s->pins[DB_PORT_M] & 0x40)) {
		p |= INT_IRQ5;   // the pen
	}
	return p;
}

static uint32_t pending(const struct DbState* s) {
	if (first(s)) {
		return pendingFirst(s);
	}
	uint32_t p = s->edges;
	uint16_t const spi2 = get(s, SPICONT2);
	if ((spi2 & 0x00c0) == 0x00c0) {
		p |= INT_SPI2;
	}
	for (int i = 0; i < 2; i++) {
		if (s->timer[i].status && (get(s, TCTL + i * TIMER_SIZE) & 0x0010)) {
			p |= i ? INT_TIMER2 : INT_TIMER1;
		}
	}
	if (uartPending(s, UART1)) {
		p |= INT_UART1;
	}
	if (uartPending(s, UART2)) {
		p |= INT_UART2;
	}
	if ((get(s, WATCHDOG) & 0x0082) == 0x0082) {
		p |= INT_WATCHDOG;
	}
	uint16_t const clock = get(s, RTCISR) & get(s, RTCIENR);
	if (clock & 0x003f) {
		p |= INT_RTC;
	}
	if (clock & 0xff00) {
		p |= INT_REALTIME;
	}
	if (s->pwmIrq && (get(s, PWMC1) & 0x0040)) {
		p |= INT_PWM1;
	}
	if ((get(s, SPICONT1) & 0x0200) && (spi1Status(s) & s->r[SPIINTCS])) {
		p |= INT_SPI1;
	}
	// The pins of port D
	uint8_t const d = s->pins[DB_PORT_D], inputs = (uint8_t) ~s->r[PORTS + 8 * DB_PORT_D + DIR];
	if (~d & inputs & s->r[PDKBEN]) {
		p |= INT_KEYS;
	}
	uint8_t const level = (uint8_t) ((d ^ s->r[PDPOL]) & s->r[PDIRQEN] & ~s->r[PDIRQEG] & 0x0f);
	p |= (uint32_t) level << 8;
	uint16_t const control = get(s, ICR);
	for (int i = 0; i < 4; i++) {
		// IRQ1, 2, 3 and 6, by their level: which of the two asks is in the control register
		if (irqOn(s, i) && !(control & 0x0800 >> i) && irqPin(s, s->pins, i) == (control >> (15 - i) & 1u)) {
			p |= INT_IRQ1 << i;
		}
	}
	if (!(s->r[PORTS + 8 * DB_PORT_F + SEL] & 2) && (s->pins[DB_PORT_F] >> 1 & 1) == (control >> 7 & 1)) {
		p |= INT_IRQ5;
	}
	return p;
}

// Asks the processor for the highest of what is pending and not masked, and wakes the chip for it
static void interrupts(struct DbState* s) {
	static const uint8_t levels[23] = { 4, 6, 4, 4, 4, 0, 4, 6, 4, 4, 4, 4, 0, 0, 0, 0, 1, 2, 3, 6, 5, 0, 4 };
	static const uint8_t firsts[23] = { 4, 4, 4, 4, 4, 0, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 1, 2, 3, 6, 5, 6, 6 };
	uint32_t asked = pending(s) & ~get32(s, IMR) & 0x7fffff;
	uint16_t const programmed = get(s, ILCR);
	uint8_t level = 0;
	while (asked) {
		int const bit = __builtin_ctz(asked);
		asked &= asked - 1;
		uint8_t const l = first(s) ? firsts[bit] : bit == 5 ? programmed & 7 : bit == 13 ? programmed >> 4 & 7 : bit == 12 ? programmed >> 8 & 7 : bit == 21 ? programmed >> 12 & 7 : levels[bit];
		if (l > level) {
			level = l;
		}
	}
	s->level = level;
	if (level) {
		// A wake-up event: the power control lets the processor run again, a sleeping PLL starts
		s->r[PCTLR] &= 0x7f;
		s->cpuOff = 0;
		if (!s->asleep) {
			s->sleepAt = 0;
		}
		if (s->asleep == 1) {
			s->asleep = 2;
			s->wakeTicks = (uint8_t[]) { 32, 48, 64, 96 }[s->r[PLLCR + 1] & 3];
		}
		if (!s->asleep) {
			s->r[PLLCR + 1] &= (uint8_t) ~8;
		}
	}
}

uint8_t dbVector(const struct DbState* s) { return s->vectorSet ? (uint8_t) ((s->r[IVR] & 0xf8) | s->level) : 0x0f; }

// --- The ports

// The pins a port drives: its outputs, where they are the port's and not another part's (the direction says nothing
// about those: the m515 leaves its pen interrupt's an output)
static uint8_t drives(const struct DbState* s, enum DbPort port) {
	const uint8_t* const p = s->r + PORTS + 8 * port;
	uint8_t const select = port == DB_PORT_A ? 0xff : port == DB_PORT_D ? (first(s) ? 0xff : p[SEL] | 0x0f) : p[SEL];
	return p[DIR] & select;
}

uint8_t dbOutputs(const struct DbState* s, enum DbPort port) {
	return (uint8_t) (s->r[PORTS + 8 * port + DATA] | ~drives(s, port));
}

uint8_t dbHighs(const struct DbState* s, enum DbPort port) {
	return s->r[PORTS + 8 * port + DATA] & drives(s, port);
}

// Every pin of a port: the chip's where it drives, else the board's
static uint8_t portPins(const struct DbState* s, const struct DbBoard* board, enum DbPort port) {
	uint8_t const driven = drives(s, port);
	return (uint8_t) ((s->r[PORTS + 8 * port + DATA] & driven) | (board->pins(board->context, port) & ~driven));
}

void dbPins(struct DbState* s, const struct DbBoard* board) {
	uint8_t was[DB_PORTS];
	memcpy(was, s->pins, sizeof(was));
	uint8_t const before = was[DB_PORT_D], now = portPins(s, board, DB_PORT_D);
	s->pins[DB_PORT_D] = now;
	s->pins[DB_PORT_M] = portPins(s, board, DB_PORT_M);
	s->pins[DB_PORT_F] = portPins(s, board, DB_PORT_F);
	uint8_t const pol = s->r[PDPOL], rose = (uint8_t) ((now ^ pol) & ~(before ^ pol));
	s->edges |= (uint32_t) (rose & s->r[PDIRQEN] & s->r[PDIRQEG] & (first(s) ? 0xff : 0x0f)) << 8;
	uint16_t const control = get(s, ICR);
	for (int i = 0; i < 4; i++) {
		unsigned const is = irqPin(s, s->pins, i);
		if (irqOn(s, i) && (control & 0x0800 >> i) && irqPin(s, was, i) != is && is == (control >> (15 - i) & 1u)) {
			s->edges |= INT_IRQ1 << i;
		}
	}
	interrupts(s);
}

// --- The chip selects

// The first DragonBall's: four groups of four, each group with its base, each of its four with its place in that. (Those of
// the first group are all a Palm's board needs here: its first is the ROM, its second the memory.)
static struct DbMap mapFirst(const struct DbState* s) {
	struct DbMap map;
	memset(&map, 0, sizeof(map));
	uint16_t const base = get(s, GRPBASEA);
	for (uint32_t i = 0; i < 2; i++) {
		uint16_t const place = get(s, CSA0 + 4 * i), low = get(s, CSA0 + 4 * i + 2);
		uint32_t const any = low >> 8;   // address lines 23 to 16 it doesn't look at
		struct DbWindow* const w = &map.a[i];
		w->size = ((any & ~(any + 1)) + 1) << 16;
		w->base = ((uint32_t) (base & 0xff00) << 16 | (uint32_t) (place & 0xff00) << 8) & ~(w->size - 1);
		w->on = base & 1;
		w->readOnly = low >> 3 & 1;
		w->wait = (low & 7) == 7 ? 0 : low & 7;
	}
	map.bootEverywhere = !map.a[0].on;
	return map;
}

struct DbMap dbMap(const struct DbState* s) {
	if (first(s)) {
		return mapFirst(s);
	}
	struct DbMap map;
	memset(&map, 0, sizeof(map));
	struct DbWindow* const windows[4] = { map.a, map.b, map.c, map.d };
	uint16_t const upper = get(s, CSUGBA), more = get(s, CSCTRL1);
	for (int i = 0; i < 4; i++) {
		uint16_t const select = get(s, CSA + 2 * (uint32_t) i);
		unsigned const code = select >> 1 & 7;
		uint32_t size = (i < 2 ? 0x20000u : 0x8000u) << code;
		if (i == 3 && (more & 0x0040) && (select & 0x0200) && code < 2) {
			size = 0x800000u << code;
		}
		uint32_t base = (uint32_t) (get(s, CSGBA + 2 * (uint32_t) i) & 0xfffe) << 13;
		if (upper & 0x8000) {
			base |= (uint32_t) (upper >> (12 - 4 * i) & 7) << 29;
		}
		unsigned const waits = select >> 4 & 7;
		for (int half = 0; half < 2; half++) {
			struct DbWindow* const w = &windows[i][half];
			// (The second is the other half of the block the first is in, whichever half that is: a Vx has a first of 4 MB
			// at an odd 4 MB)
			w->base = (base & ~(size - 1)) ^ ((uint32_t) half * size);
			w->size = size;
			w->on = select & 1;
			w->readOnly = select >> 15;
			w->wait = waits == 7 ? 0 : (uint8_t) (2 * waits + (more >> (8 + i) & 1));
		}
		if (i == 3 && (select & 0x0200)) {
			windows[i][0].wait = windows[i][1].wait = 0;   // the DRAM controller's to say
			if (select & 0x0400) {   // both windows are the first chip's
				windows[i][0].size *= 2;
				windows[i][1].on = false;
			}
		}
	}
	// From a reset until it is set up, the first select answers everywhere
	map.bootEverywhere = !(get(s, CSA) & 1);
	return map;
}

// The VZ's address lines that reach a synchronous DRAM of 128 Mbit, 16 bits wide and wired as the manual's table 7-4 has
// it (table 7-6 for what each field of the register chooses). A system tries settings to find the size of its memory: with
// one for a smaller chip a line is left out, and two places are the same one.
uint32_t dbDramLines(const struct DbState* s) {
	uint16_t const mc = get(s, DRAMMC);
	static const uint8_t row12[4] = { 10, 21, 23, 0 }, row0[4] = { 11, 22, 23, 0 };
	uint32_t const always = 0x0007f000 | 0x000001fe | 1u << 23;   // rows PA12 to 18, columns PA1 to 8, the second bank line
	return (always | 1u << row12[mc >> 14] | 1u << row0[mc >> 12 & 3] | 1u << (mc & 0x0800 ? 22 : 20) | 1u << (mc & 0x0400 ? 21 : 19) |
		1u << (mc & 0x0200 ? 19 : 9) | 1u << (mc & 0x0100 ? 20 : 10) | 1u << (mc & 0x0020 ? 1 : 9)) & ~1u;
}

// --- The screen controller

void dbDraw(const struct DbState* s, const uint8_t* ram, uint32_t ramSize, uint32_t* out, unsigned width, unsigned height, unsigned pitch) {
	// How dark each of the sixteen greys is, in sixteenths; the panel's white and black
	static const uint8_t density[16] = { 0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
	enum { WHITE = 0xd3dacb, BLACK = 0x1c241d };
	uint32_t greys[16];
	for (unsigned i = 0; i < 16; i++) {
		uint32_t c = 0;
		for (int shift = 0; shift < 24; shift += 8) {
			c |= (((WHITE >> shift & 0xff) * (16u - density[i]) + (BLACK >> shift & 0xff) * density[i] + 8) / 16) << shift;
		}
		greys[i] = c;
	}
	unsigned const depth = s->r[LPICF] & (first(s) ? 1 : 3), bits = depth == 1 ? 2 : depth == 2 ? 4 : 1;
	uint8_t const palette = s->r[LGPMR];
	uint32_t shades[16];   // of a dot's value
	for (unsigned i = 0; i < 16; i++) {
		unsigned const v = i & ((1u << bits) - 1);
		unsigned const grey = bits == 4 ? v : !v ? 0 : bits == 1 || v == 3 ? 15 : v == 1 ? palette & 15 : palette >> 4;
		shades[i] = greys[s->r[LPOLCF] & 1 ? 15 - grey : grey];
	}
	if (first(s) && bits == 2) {
		// Its greys are eight, in sixteenths; which of them a dot's value is, in the order the register has them
		static const uint8_t eight[8] = { 0, 4, 5, 8, 11, 12, 16, 16 }, places[4] = { 8, 12, 0, 4 };
		uint16_t const all = get(s, LGPMR_FIRST);
		for (unsigned i = 0; i < 4; i++) {
			unsigned const dark = eight[all >> places[s->r[LPOLCF] & 1 ? 3 - i : i] & 7];
			shades[i] = greys[dark ? dark - 1 : 0];
		}
		for (unsigned i = 4; i < 16; i++) {
			shades[i] = shades[i & 3];
		}
	}
	uint32_t const start = get32(s, LSSA) & 0x1ffffffe, line = s->r[LVPW] * 2u;
	unsigned const wide = first(s) ? (get(s, LXMAX) & 0x3ffu) + 1 : get(s, LXMAX) & 0x3f0u, high = (get(s, LYMAX) & 0x1ff) + 1u, offset = s->r[LPOSR] & (16 / bits - 1);
	bool const on = s->r[LCKCON] & 0x80;
	for (unsigned y = 0; y < height; y++) {
		for (unsigned x = 0; x < width; x++) {
			uint32_t const dot = (x + offset) * bits, at = start + y * line + dot / 8;
			out[y * pitch + x] = on && x < wide && y < high && at < ramSize ? shades[ram[at] >> (8 - bits - dot % 8) & ((1u << bits) - 1)] : greys[0];
		}
	}
}

// --- The timers

static void timerRun(struct DbState* s, int i) {
	struct DbTimer* const t = &s->timer[i];
	uint32_t const at = TCTL + (uint32_t) i * TIMER_SIZE;
	uint16_t const control = get(s, at);
	unsigned const source = control >> 1 & 7;
	uint64_t const now = source >= 4 ? s->tick : systemTime(s);
	uint64_t elapsed = now - t->at;
	t->at = now;
	if (!(control & 1) || source == 0 || source == 3) {
		return;
	}
	uint32_t const unit = (source == 2 ? 16u : 1u) * (s->r[at + 3] + 1u);
	elapsed += t->residue;
	uint64_t counts = elapsed / unit;
	t->residue = (uint32_t) (elapsed % unit);
	uint16_t const compare = get(s, at + 4);
	bool const restart = !(control & 0x0100);
	while (counts) {
		uint32_t const until = (uint16_t) (compare - t->count) ? (uint16_t) (compare - t->count) : 0x10000;
		if (counts < until) {
			t->count = (uint16_t) (t->count + counts);
			break;
		}
		counts -= until;
		t->status |= 1;
		t->count = restart ? 0 : compare;
		if (restart && compare && counts > 2u * compare) {
			counts %= compare;
		}
	}
}

// When a timer that goes by SYSCLK next reaches its compare value
static uint64_t timerNext(const struct DbState* s, int i) {
	const struct DbTimer* const t = &s->timer[i];
	uint32_t const at = TCTL + (uint32_t) i * TIMER_SIZE;
	uint16_t const control = get(s, at);
	unsigned const source = control >> 1 & 7;
	if (!(control & 1) || !(control & 0x0010) || (source != 1 && source != 2) || t->status) {
		return UINT64_MAX;
	}
	uint32_t const unit = (source == 2 ? 16u : 1u) * (s->r[at + 3] + 1u);
	uint16_t const left = (uint16_t) (get(s, at + 4) - t->count);
	return s->clock + (uint64_t) (left ? left : 0x10000) * unit - t->residue - (systemTime(s) - t->at);
}

// --- The sound: pulse-width modulator 1

static uint32_t pwmUnit(const struct DbState* s) {
	if (first(s)) {
		return 4u << (get(s, PWMC) & 7);
	}
	uint16_t const control = get(s, PWMC1);
	return ((control >> 8 & 0x7f) + 1u) * (2u << (control & 3)) * (control & 0x8000 ? s->tickClocks : 1u);
}

static uint32_t pwmPeriod(const struct DbState* s) {
	if (first(s)) {
		uint16_t const all = get(s, PWMP);
		return all ? all : 0x10000;
	}
	uint8_t const period = s->r[PWMP1];
	return (period == 0xff ? 0xfe : period) + 2u;
}

static void pwmBegin(struct DbState* s, uint64_t at) {
	if (first(s)) {
		uint32_t const unit = pwmUnit(s), period = pwmPeriod(s), width = get(s, PWMP) ? get(s, PWMW) : 0;
		s->pwmFall = at + (uint64_t) (width < period ? width : period) * unit;
		s->pwmAt = at + (uint64_t) period * unit;
		s->pwmIrq = 1;
		return;
	}
	if (s->pwmRepeat) {
		s->pwmRepeat--;
	} else if (s->fifoCount) {
		s->pwmSample = s->fifo[0];
		memmove(s->fifo, s->fifo + 1, sizeof(s->fifo) - 1);
		s->fifoCount--;
		s->pwmRepeat = (uint8_t) ((1 << (s->r[PWMC1 + 1] >> 2 & 3)) - 1);
	}
	if (s->fifoCount <= 1) {
		s->pwmIrq = 1;
	}
	uint32_t const unit = pwmUnit(s), period = pwmPeriod(s);
	s->pwmFall = at + (uint64_t) (s->pwmSample < period ? s->pwmSample : period) * unit;
	s->pwmAt = at + (uint64_t) period * unit;
}

// Its output, up to a time
static void pwmRun(struct DbState* s, uint64_t to) {
	while (s->pwmAt) {
		uint64_t const until = s->pwmAt < to ? s->pwmAt : to;
		if (s->pwmFrom < s->pwmFall) {
			s->high += (uint32_t) ((until < s->pwmFall ? until : s->pwmFall) - s->pwmFrom);
		}
		s->pwmFrom = until;
		if (s->pwmAt > to) {
			break;
		}
		pwmBegin(s, s->pwmAt);
	}
	s->pwmFrom = to;
}

// --- The crystal's ticks: the time of day and what goes with it

static void clockEvent(struct DbState* s, uint16_t bits) { set(s, RTCISR, get(s, RTCISR) | (first(s) ? bits & 0x001f : bits)); }

static void second(struct DbState* s) {
	uint8_t* const time = s->r + RTCTIME;   // the hour, the minute, nothing, the second
	uint16_t events = 0x0010;
	// (Not real time: a counter set past its end goes to 0 at its next count)
	bool minute = false, hour = false, day = false;
	minute = time[3] >= 59;
	time[3] = minute ? 0 : (uint8_t) (time[3] + 1);
	if (minute) {
		events |= 0x0002;
		hour = time[1] >= 59;
		time[1] = hour ? 0 : (uint8_t) (time[1] + 1);
		uint8_t const left = s->r[STPWCH + 1] & 0x3f;
		if (left == 0x3f || left == 0) {
			events |= 0x0001;
		}
		if (left != 0x3f) {
			s->r[STPWCH + 1] = (left - 1) & 0x3f;
		}
	}
	if (hour) {
		events |= 0x0020;
		day = time[0] >= 23;
		time[0] = day ? 0 : (uint8_t) (time[0] + 1);
	}
	if (day) {
		events |= 0x0008;
		set(s, DAYR, (get(s, DAYR) + 1) & 0x1ff);
	}
	if (get32(s, RTCTIME) == get32(s, RTCALRM) && (first(s) || get(s, DAYR) == get(s, DAYALRM))) {
		events |= 0x0004;
	}
	clockEvent(s, events);
	uint16_t const watchdog = get(s, WATCHDOG);
	if (!first(s) && (watchdog & 1)) {
		uint16_t const count = ((watchdog >> 8) + 1) & 3;
		set(s, WATCHDOG, (uint16_t) ((watchdog & 0x00ff) | count << 8));
		if (count == 2) {
			if (watchdog & 2) {
				s->r[WATCHDOG + 1] |= 0x80;
			} else {
				s->resetAsked = 1;
			}
		}
	}
}

// How many clocks the PLL's settings make of a tick
static uint32_t tickClocks(const struct DbState* s) {
	uint16_t const frequency = get(s, PLLFSR), control = get(s, PLLCR);
	uint32_t clocks = 2 * (14 * ((frequency & 0xffu) + 1) + (frequency >> 8 & 15) + 1);
	clocks >>= (control >> 7 & 1) + (control >> 5 & 1);
	if (!(control & 0x0400)) {
		clocks >>= 1 + (control >> 8 & 3);
	}
	return clocks ? clocks : 1;
}

static void tick(struct DbState* s, const struct DbBoard* board) {
	if (s->asleep) {
		s->high = 0;
	} else {
		pwmRun(s, s->tickAt);
	}
	board->tick(board->context, s->high, s->tickClocks);
	s->high = 0;
	s->tick++;
	if (s->asleep) {
		// (Only from when it fell asleep, which may have been within this tick)
		uint64_t const off = s->tickAt > s->sleepAt ? s->tickAt - s->sleepAt : 0;
		s->slept += off;
		s->sleepAt += off;
		if (s->pwmAt) {
			s->pwmAt += off;
			s->pwmFall += off;
		}
		s->pwmFrom = s->tickAt;
		if (s->asleep == 2 && !--s->wakeTicks) {
			s->asleep = 0;
			s->sleepAt = 0;
			s->r[PLLCR + 1] &= (uint8_t) ~8;
		}
	}
	// The power control's bursts: the processor has the clock for so many of every 31 ticks
	if (s->r[PCTLR] & 0x80) {
		s->burst = s->burst >= 30 ? 0 : s->burst + 1;
		s->cpuOff = s->burst >= (s->r[PCTLR] & 0x1f);
	}
	if (s->r[RTCCTL + 1] & 0x80) {
		s->second = (s->second + 1) & 0x7fff;
		if (!(s->second & 63)) {
			// 512 times a second, 256, and so on down to 4 (they set whether they are enabled or not: erratum 5)
			unsigned const n = s->second >> 6 ? (unsigned) __builtin_ctz(s->second >> 6) : 7;
			clockEvent(s, (uint16_t) (0xff00 << (7 - (n < 7 ? n : 7)) & 0xff00));
		}
		if (!s->second) {
			second(s);
		}
	}
	for (int i = 0; i < 2; i++) {
		timerRun(s, i);
	}
	s->tickClocks = tickClocks(s);
	s->tickAt += s->tickClocks;
}

// --- Its serial units. An exchange is made as it starts and shows as done when its bits have been shifted.

static void spi2Start(struct DbState* s, const struct DbBoard* board) {
	uint16_t const control = get(s, SPICONT2);
	unsigned const bits = (control & 15) + 1u;
	s->spi2In = board->spi2(board->context, get(s, SPIDATA2), bits);
	s->spi2At = s->clock + bits * (4ull << (control >> 13));
	dbPins(s, board);   // (a touch chip lets go of its interrupt as it converts)
}

static void spi1Start(struct DbState* s, const struct DbBoard* board) {
	uint16_t const control = get(s, SPICONT1);
	unsigned const bits = (control & 15) + 1u, words = s->spi1TxCount;
	for (unsigned i = 0; i < words; i++) {
		uint16_t const in = board->spi1(board->context, s->spi1Tx[i], bits);
		if (s->spi1RxCount < 8) {
			s->spi1Rx[s->spi1RxCount++] = in;
		} else {
			s->spi1Rx[7] = in;
			s->r[SPIINTCS + 1] |= 0x40;
		}
	}
	s->spi1At = s->clock + 1 + (uint64_t) words * bits * (4ull << (control >> 13));
}

// --- Running

static void schedule(struct DbState* s) {
	uint64_t next = s->tickAt;
	if (!s->asleep) {
		for (int i = 0; i < 2; i++) {
			uint64_t const at = timerNext(s, i);
			next = at < next ? at : next;
		}
		if (s->spi2At && s->spi2At < next) {
			next = s->spi2At;
		}
		if (s->spi1At && s->spi1At < next) {
			next = s->spi1At;
		}
		if (s->pwmAt && !s->pwmIrq && s->pwmAt < next) {
			next = s->pwmAt;
		}
		if (s->sleepAt && s->sleepAt < next) {
			next = s->sleepAt;
		}
	}
	s->next = next;
}

static void units(struct DbState* s) {
	if (s->asleep) {
		return;
	}
	for (int i = 0; i < 2; i++) {
		timerRun(s, i);
	}
	if (s->pwmAt && s->pwmAt <= s->clock) {
		pwmRun(s, s->clock < s->tickAt ? s->clock : s->tickAt);
	}
	if (s->spi2At && s->clock >= s->spi2At) {
		s->spi2At = 0;
		set(s, SPIDATA2, s->spi2In);
		set(s, SPICONT2, (get(s, SPICONT2) & ~0x0100) | 0x0080);
	}
	if (s->spi1At && s->clock >= s->spi1At) {
		s->spi1At = 0;
		s->spi1TxCount = 0;
		set(s, SPICONT1, get(s, SPICONT1) & ~0x0100);
	}
	if (s->sleepAt && s->clock >= s->sleepAt) {
		s->sleepAt = s->clock;
		s->asleep = 1;
	}
}

void dbRun(struct DbState* s, const struct DbBoard* board) {
	units(s);
	if (s->clock >= s->tickAt) {
		tick(s, board);   // (one at a time: a frame ends at one)
	}
	interrupts(s);
	schedule(s);
}

// --- The registers

void dbClockGet(const struct DbState* s, uint8_t clock[6]) {
	memcpy(clock, s->r + RTCTIME, 4);
	memcpy(clock + 4, s->r + DAYR, 2);
}

void dbClockSet(struct DbState* s, const uint8_t clock[6], uint64_t later) {
	uint64_t const all = (clock[0] & 0x1f) * 3600u + (clock[1] & 0x3f) * 60u + (clock[3] & 0x3f) + later;
	uint32_t const second = (uint32_t) (all % 86400);
	uint64_t const day = (clock[4] << 8 | clock[5]) + all / 86400;
	s->r[RTCTIME] = (uint8_t) (second / 3600);
	s->r[RTCTIME + 1] = (uint8_t) (second / 60 % 60);
	s->r[RTCTIME + 2] = 0;
	s->r[RTCTIME + 3] = (uint8_t) (second % 60);
	set(s, DAYR, (uint16_t) (day & 0x1ff));
}

// Where the first DragonBall's registers are kept: its second timer as the VZ's, its watchdog out of that one's way
static uint32_t place(const struct DbState* s, uint32_t offset) {
	offset &= DB_REGISTERS - 2;
	if (first(s)) {
		if (offset >= TIMER2_FIRST && offset < TIMER2_FIRST_END) {
			return offset - TIMER2_FIRST + TCTL + TIMER_SIZE;
		}
		if (offset >= WATCHDOG_FIRST && offset < WATCHDOG_FIRST_END) {
			return offset - WATCHDOG_FIRST + WATCHDOG_KEPT;
		}
	}
	return offset;
}

static uint16_t pwmReadFirst(struct DbState* s, uint32_t offset, bool upper) {
	if (offset == PWMCNT) {
		return s->pwmAt > s->clock ? (uint16_t) (pwmPeriod(s) - (s->pwmAt - s->clock) / pwmUnit(s)) : 0;
	}
	uint16_t value = get(s, offset);
	if (offset == PWMC) {
		value = (uint16_t) ((value & 0x7e7f) | (s->pwmIrq ? 0x8000 : 0) | (s->pwmAt && s->clock < s->pwmFall ? 0x0080 : 0));
		if (upper && s->pwmIrq) {
			s->pwmIrq = 0;   // read, it is answered
			interrupts(s);
			schedule(s);
		}
	}
	return value;
}

static void pwmWriteFirst(struct DbState* s, uint32_t offset, uint16_t merged) {
	if (offset == PWMCNT) {
		return;
	}
	if (offset == PWMC) {
		pwmRun(s, s->clock < s->tickAt ? s->clock : s->tickAt);   // (as it was set until now)
		set(s, PWMC, merged & 0x7e7f);
		s->pwmIrq |= merged >> 15;
		if (!(merged & 0x10)) {
			s->pwmAt = 0;
			s->pwmIrq = 0;
		} else if (!s->pwmAt || (merged & 0x0100)) {
			pwmBegin(s, s->clock);
		}
		return;
	}
	set(s, offset, merged);   // (the next period's)
}

uint16_t dbRead(struct DbState* s, const struct DbBoard* board, uint32_t offset, bool upper, bool lower) {
	offset = place(s, offset);
	if (offset >= 0x500 && offset < 0x900) {
		units(s);   // (those that have moved on since the last event)
	}
	if (offset >= PORTS && offset < PORTS_END) {
		enum DbPort const port = (enum DbPort) ((offset - PORTS) / 8);
		if (offset - PORTS == 8u * port) {
			uint8_t value = portPins(s, board, port);
			if (port == DB_PORT_D) {
				value ^= s->r[PDPOL] & (first(s) ? 0xff : 0x0f) & (uint8_t) ~s->r[offset];   // (inputs are inverted before they are read)
			}
			return (uint16_t) (s->r[offset] << 8 | value);
		}
		return get(s, offset);
	}
	if (first(s) && offset >= PWMC && offset <= PWMCNT) {
		return pwmReadFirst(s, offset, upper);
	}
	switch (offset) {
	case PLLFSR:
		// The crystal, high for the first half of its tick
		return (uint16_t) ((get(s, PLLFSR) & 0x7fff) | (s->clock + s->tickClocks / 2 < s->tickAt ? 0x8000 : 0));
	case ISR: return (uint16_t) ((pending(s) & ~get32(s, IMR)) >> 16);
	case ISR + 2: return (uint16_t) (pending(s) & ~get32(s, IMR));
	case IPR: return (uint16_t) (pending(s) >> 16);
	case IPR + 2: return (uint16_t) pending(s);
	case PWMC1: {
		uint16_t const value = (uint16_t) ((get(s, PWMC1) & ~0x00ac) | (s->pwmIrq ? 0x80 : 0) | (s->fifoCount < 5 ? 0x20 : 0));
		if (lower && s->pwmIrq) {
			s->pwmIrq = 0;   // read, it is answered
			interrupts(s);
			schedule(s);
		}
		return value;
	}
	case PWMP1: {
		uint32_t const left = s->pwmAt > s->clock ? (uint32_t) ((s->pwmAt - s->clock) / pwmUnit(s)) : 0;
		uint32_t const period = pwmPeriod(s);
		return (uint16_t) (s->r[PWMP1] << 8 | (s->pwmAt && left < period ? period - 1 - left : 0));
	}
	case TCN: return s->timer[0].count;
	case TCN + TIMER_SIZE: return s->timer[1].count;
	case TSTAT:
	case TSTAT + TIMER_SIZE: {
		struct DbTimer* const t = &s->timer[offset != TSTAT];
		if (lower) {
			t->looked |= t->status;
		}
		return t->status;
	}
	case SPIRXD: {
		if (!s->spi1RxCount) {
			return 0;
		}
		uint16_t const value = s->spi1Rx[0];
		memmove(s->spi1Rx, s->spi1Rx + 1, sizeof(s->spi1Rx) - 2);
		s->spi1RxCount--;
		s->r[SPIINTCS + 1] &= (uint8_t) ~0x40;
		interrupts(s);
		return value;
	}
	case SPIINTCS: return (uint16_t) (s->r[SPIINTCS] << 8 | spi1Status(s));
	case SPITEST: return (uint16_t) (s->spi1RxCount << 4 | s->spi1TxCount);
	case UART1 + URX:
	case UART2 + URX: return 0;
	case UART1 + UTX:
	case UART2 + UTX: return (uint16_t) ((get(s, offset) & 0x1800) | 0xe200);   // all of its FIFO free, and nobody asserting CTS
	default: return get(s, offset);
	}
}

static void put(struct DbState* s, uint32_t offset, uint16_t data, bool upper, bool lower) {
	if (upper) {
		s->r[offset] = (uint8_t) (data >> 8);
	}
	if (lower) {
		s->r[offset + 1] = (uint8_t) data;
	}
}

void dbWrite(struct DbState* s, const struct DbBoard* board, uint32_t offset, uint16_t data, bool upper, bool lower) {
	offset = place(s, offset);
	uint16_t const mask = (uint16_t) ((upper ? 0xff00 : 0) | (lower ? 0x00ff : 0)), old = get(s, offset);
	uint16_t const merged = (uint16_t) ((old & ~mask) | (data & mask));
	if (offset >= 0x500 && offset < 0x900) {
		units(s);
	}
	if (offset >= PORTS && offset < PORTS_END) {
		put(s, offset, data, upper, lower);
		if (offset == PORTS + 8 * DB_PORT_D && lower) {
			s->edges &= ~((uint32_t) (data & (first(s) ? 0xff : 0x0f)) << 8);   // an edge that INT0 to 3 (the first: 7) caught is let go of by a 1 to its pin
		}
		board->driven(board->context, (enum DbPort) ((offset - PORTS) / 8));
		dbPins(s, board);
		schedule(s);
		return;
	}
	if (first(s)) {
		if (offset >= GRPBASEA && offset < 0x150) {
			put(s, offset, data, upper, lower);
			board->mapped(board->context);
			return;
		}
		if (offset >= PWMC && offset <= PWMCNT) {
			pwmWriteFirst(s, offset, merged);
			interrupts(s);
			schedule(s);
			return;
		}
	}
	switch (offset) {
	case SCR:
		// Its three status bits are cleared by writing a 1
		put(s, offset, data, false, false);
		if (upper) {
			s->r[SCR] = (uint8_t) ((s->r[SCR] & 0xe0 & ~(data >> 8)) | (data >> 8 & 0x1d));
		}
		if (lower) {
			s->r[PCR] = data & 0x1f;
		}
		return;
	case IDR:
	case IDR + 2:
	case IPR:
	case IPR + 2:
	case TCN:
	case TCN + TIMER_SIZE:
	case TCR:
	case TCR + TIMER_SIZE:
	case SPIRXD:
	case UART1 + URX:
	case UART2 + URX: return;   // to read only
	case CSGBA: case CSGBB: case CSGBC: case CSGBD: case CSUGBA: case CSCTRL1: case CSCTRL2: case CSCTRL3:
	case CSA: case CSB: case CSC: case CSD: case DRAMMC:
		put(s, offset, data, upper, lower);
		board->mapped(board->context);
		return;
	case PLLCR:
		put(s, offset, data, upper, lower);
		if ((merged & 8) && !(old & 8) && !s->asleep) {
			s->sleepAt = s->clock + 30;
		} else if (!(merged & 8) && !s->asleep) {
			s->sleepAt = 0;
		}
		break;
	case PLLFSR:
		if (!(old & 0x4000)) {
			set(s, PLLFSR, merged & 0x7fff);
		}
		return;
	case PCTLR - 1:
		put(s, offset, data, upper, lower);
		if (lower) {
			s->burst = 0;
			s->cpuOff = (data & 0x80) && !(data & 0x1f);
		}
		break;
	case IVR:
		put(s, offset, data, upper, lower);
		s->vectorSet |= upper;
		return;
	case ICR:
		set(s, ICR, merged & 0xff80);
		break;
	case ISR:
	case ISR + 2:
		s->edges &= ~(offset == ISR ? (uint32_t) (data & mask) << 16 : (uint32_t) (data & mask));
		break;
	case PWMC1: {
		bool const on = merged & 0x10;
		set(s, PWMC1, merged & ~0x00a0);
		if (lower && (data & 0x80)) {
			s->pwmIrq = 1;
		}
		if (on && !s->pwmAt) {
			s->pwmRepeat = 0;
			s->pwmFrom = s->clock;
			pwmBegin(s, s->clock);
			s->pwmIrq = 1;
		} else if (!on) {
			pwmRun(s, s->clock < s->tickAt ? s->clock : s->tickAt);
			s->pwmAt = 0;
			s->fifoCount = s->pwmIrq = 0;
		}
		break;
	}
	case PWMS1:
		if (get(s, PWMC1) & 0x10) {
			if (upper && s->fifoCount < 5) {
				s->fifo[s->fifoCount++] = (uint8_t) (data >> 8);
			}
			if (lower && s->fifoCount < 5) {
				s->fifo[s->fifoCount++] = (uint8_t) data;
			}
			if (s->fifoCount > 1) {
				s->pwmIrq = 0;
			}
		}
		break;
	case PWMP1:
		put(s, offset, data, upper, false);
		return;
	case TCTL:
	case TCTL + TIMER_SIZE: {
		struct DbTimer* const t = &s->timer[offset != TCTL];
		put(s, offset, data, upper, lower);
		t->at = (merged & 8) ? s->tick : systemTime(s);
		if (!(merged & 1)) {
			t->residue = 0;
			t->count = 0;
		}
		break;
	}
	case TSTAT:
	case TSTAT + TIMER_SIZE: {
		// A bit is cleared by a 0, once it has been read as a 1
		struct DbTimer* const t = &s->timer[offset != TSTAT];
		if (lower) {
			t->status &= (uint8_t) ~(t->looked & ~data);
			t->looked = 0;
		}
		break;
	}
	case SPITXD:
		if ((get(s, SPICONT1) & 0x0200) && s->spi1TxCount < 8) {
			s->spi1Tx[s->spi1TxCount++] = merged;
			set(s, SPITXD, merged);
		}
		break;
	case SPICONT1:
		put(s, offset, data, upper, lower);
		if (!(merged & 0x0200)) {
			s->spi1RxCount = s->spi1TxCount = 0;
			s->spi1At = 0;
			set(s, SPICONT1, merged & ~0x0100);
		} else if ((merged & 0x0100) && !(old & 0x0100)) {
			spi1Start(s, board);
		}
		break;
	case SPIINTCS:
		put(s, offset, data, upper, false);
		break;
	case SPIDATA2:
		if ((get(s, SPICONT2) & 0x0300) == 0x0200) {
			put(s, offset, data, upper, lower);
		}
		return;
	case SPICONT2:
		put(s, offset, data, upper, lower);
		if (!(merged & 0x0200)) {
			s->spi2At = 0;
			set(s, SPICONT2, merged & ~0x0100);
		} else if ((merged & 0x0100) && !(old & 0x0100)) {
			spi2Start(s, board);
		}
		break;
	case RTCISR: set(s, RTCISR, old & ~(data & mask)); break;
	case WATCHDOG:
		// Any write starts its count again; its flag is cleared by a 1
		set(s, WATCHDOG, (uint16_t) ((merged & 0x0003) | (old & 0x0080 & ~(data & mask))));
		break;
	case RTCTIME: set(s, offset, merged & 0x1f3f); return;
	case RTCTIME + 2: set(s, offset, merged & 0x003f); return;
	case RTCALRM: set(s, offset, merged & 0x1f3f); return;
	case RTCALRM + 2: set(s, offset, merged & 0x003f); return;
	case DAYR:
	case DAYALRM: set(s, offset, merged & 0x01ff); return;
	default:
		put(s, offset, data, upper, lower);
		break;
	}
	interrupts(s);
	schedule(s);
}

void dbLoaded(struct DbState* s) {
	if (s->tickClocks < 1 || s->tickClocks > 8192) {
		s->tickClocks = 506;
	}
	if (s->clock > UINT64_MAX / 2 || s->slept > s->clock) {
		s->clock = s->slept = 0;
	}
	if (s->asleep && (s->sleepAt < s->slept || s->sleepAt > s->clock || s->clock - s->sleepAt > 65536)) {
		s->sleepAt = s->clock;   // (or a state from before it was kept)
	}
	if (s->tickAt > s->clock + s->tickClocks || s->tickAt + 65536 < s->clock) {
		s->tickAt = s->clock + s->tickClocks;
	}
	s->second &= 0x7fff;
	s->asleep = s->asleep > 2 ? 0 : s->asleep;
	s->wakeTicks = s->asleep == 2 && !s->wakeTicks ? 1 : s->wakeTicks;
	s->level &= 7;
	s->fifoCount = s->fifoCount > 5 ? 5 : s->fifoCount;
	s->spi1RxCount = s->spi1RxCount > 8 ? 8 : s->spi1RxCount;
	s->spi1TxCount = s->spi1TxCount > 8 ? 8 : s->spi1TxCount;
	uint64_t const system = systemTime(s);
	for (int i = 0; i < 2; i++) {
		struct DbTimer* const t = &s->timer[i];
		uint64_t const now = get(s, TCTL + (uint32_t) i * TIMER_SIZE) & 8 ? s->tick : system;
		if (t->at > now || now - t->at > 1u << 24) {
			t->at = now;
		}
		t->residue &= 0xffff;
	}
	if (s->pwmAt && (s->pwmAt > s->clock + (1ull << 40) || s->pwmAt + (1u << 24) < s->clock || s->pwmFrom > s->clock + (1u << 24) || s->pwmFrom + (1u << 24) < s->clock)) {
		s->pwmAt = 0;
	}
	if (s->next > s->tickAt) {
		s->next = s->clock;
	}
}
