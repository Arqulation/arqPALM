/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Palm OS 5 runs its older programs in a 68000 of its own, and gives each of the system's calls they make to a routine
// by its number, from a table. The routine finds that 68000's registers in one block, its arguments on that one's
// stack, and leaves its answers in D0 and A0. So a game goes in here as it does on the older machines, by the same
// calls: when a program asks for its next event, the routines for ours are run first, one after another, in its place.
#include "t3.h"

#include "palm/loader.h"

#include <string.h>

enum {
	EVT_GET_EVENT = 0x11d, CALLS = 0x400,
	EVT_ROUTINE = 0xe428a8,      // where in the ROM the routine for it is
	ROM_AT = 0x20000000,
	D0 = 0x04, A0 = 0x24, A7 = 0x40, REGISTERS = 0x44,   // in the 68000's block
	BELOW = 0x80,                // room left under its stack before the window
	LONGEST = 1800,              // frames without another call
};

struct T3Install {
	struct PalmLoader l;
	struct T3Cpu cpu;            // as it was when it asked for an event
	uint8_t registers[REGISTERS];
	uint32_t block, table, stack;
	uint8_t was[4];              // the ROM's own code where the hook is
	bool failed;
};

static uint32_t word(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24; }
static void setWord(uint8_t* p, uint32_t v) {
	for (int i = 0; i < 4; ++i) {
		p[i] = (uint8_t) (v >> i * 8);
	}
}

// The table: found by what it has for this call, and by its others being in the ROM as well
static uint32_t findTable(const struct T3* t3) {
	for (uint32_t at = EVT_GET_EVENT * 4; at < T3_RAM_SIZE - CALLS * 4; at += 4) {
		if (word(t3->ram + at) == ROM_AT + EVT_ROUTINE + 1) {
			uint32_t const table = at - EVT_GET_EVENT * 4;
			int others = 0;
			for (int i = 0; i < CALLS; ++i) {
				others += word(t3->ram + table + i * 4) - ROM_AT < T3_ROM_SIZE;
			}
			if (others == CALLS) {
				return table;
			}
		}
	}
	return 0;
}

static void hookOff(struct T3* t3) {
	memcpy(t3->rom + EVT_ROUTINE, t3->install->was, 4);
	t3->hook = NULL;
}

static void hooked(struct T3* t3, bool first) {
	struct T3Install* const in = t3->install;
	struct PalmLoader* const l = &in->l;
	uint8_t* const w = l->window;
	if (first) {
		in->cpu = t3->cpu;
		in->block = t3->cpu.r[0];
		in->table = findTable(t3);
		if (!in->table || in->block > T3_RAM_SIZE - REGISTERS) {
			in->failed = true;
			hookOff(t3);
			return;
		}
		memcpy(in->registers, t3->ram + in->block, REGISTERS);
		// The window, under what is on the 68000's stack
		in->stack = word(in->registers + A7);
		if (in->stack < PALM_WINDOW_SIZE * 2 || in->stack > T3_RAM_SIZE) {
			in->failed = true;
			hookOff(t3);
			return;
		}
		l->at = (in->stack - BELOW - PALM_WINDOW_SIZE) & ~3u;
	} else {
		// A call's answers, as a 68000 would write them
		memcpy(w, t3->ram + l->at, PALM_WINDOW_SIZE);
		uint32_t const d0 = word(t3->ram + in->block + D0), a0 = word(t3->ram + in->block + A0);
		for (int i = 0; i < 4; ++i) {
			w[PALM_RESULT + i] = (uint8_t) (d0 >> (24 - i * 8));
			w[PALM_POINTER + i] = (uint8_t) (a0 >> (24 - i * 8));
		}
	}
	if (t3->log && !first) {
		t3->log(t3, "call", palmHalf(w + PALM_CALL), palmLong(w + PALM_RESULT));
		t3->log(t3, "call", palmHalf(w + PALM_CALL), palmLong(w + PALM_POINTER));
	}
	++l->calls;
	palmLoaderNext(l);
	memcpy(t3->ram + in->block, in->registers, REGISTERS);
	t3->cpu = in->cpu;
	unsigned const count = palmHalf(w + PALM_COUNT);
	if (count == 0xffff) {
		hookOff(t3);
		return;
	}
	memcpy(t3->ram + l->at, w, PALM_WINDOW_SIZE);
	uint32_t stack = l->at;
	for (unsigned i = 0; i < count; ++i) {
		stack -= 2;
		memcpy(t3->ram + stack, w + PALM_ARGUMENTS + i * 2, 2);
	}
	setWord(t3->ram + in->block + A7, stack);
	unsigned const number = palmHalf(w + PALM_CALL) & 0xfff;
	uint32_t const routine = word(t3->ram + in->table + number * 4);
	t3->cpu.r[1] = number;
	t3->cpu.r[14] = (t3->hookAt + 2) | 1;
	// (past the first of it, as the processor has it while that is run)
	t3->cpu.r[15] = (routine & ~1u) + (routine & 1 ? 2 : 4);
	t3->cpu.cpsr = (t3->cpu.cpsr & ~0x20u) | (routine & 1) << 5;
}

// One start of the system with the hook in its way
static int pass(struct T3* t3, const struct PalmFiles* files, uint32_t time, bool start) {
	// Its pen read at two of the targets of its own calibration, by the numbers it starts with
	static const uint16_t pen[8] = { 9, 11, 146, 140, 14, 14, 146, 146 };
	static const uint16_t touches[8] = { 3516, 3611, 19, 23, 585, 1657, 293, 281 };
	struct T3Install in;
	memset(&in, 0, sizeof(in));
	in.l.files = files;
	in.l.start = start;
	in.l.time = time;
	in.l.pen = pen;
	in.l.touches = touches;
	in.l.arm = true;
	in.l.ram = t3->ram;
	in.l.ramSize = T3_RAM_SIZE;
	memcpy(in.was, t3->rom + EVT_ROUTINE, 4);
	setWord(t3->rom + EVT_ROUTINE, T3_NO_CODE | T3_NO_CODE << 16);
	t3->install = &in;
	t3->hookAt = ROM_AT + EVT_ROUTINE;
	t3->hook = hooked;
	unsigned done = 0;
	for (int frame = 0; frame < LONGEST && t3->hook && !palmLoaderOver(&in.l); ++frame) {
		if (in.l.calls != done) {
			done = in.l.calls;
			frame = 0;
		}
		t3Run(t3, T3_FRAME);
		t3->chip.soundCount = 0;
	}
	if (t3->hook) {
		hookOff(t3);
	}
	t3->install = NULL;
	return palmLoaderOver(&in.l) && !in.failed ? in.l.failed : -1;
}

int t3Start(struct T3* t3, const struct PalmFiles* files) { return pass(t3, files, 0, true); }

int t3Install(struct T3* t3, const struct PalmFiles* files, uint32_t time) {
	// A new one goes through its introduction first, and after a reset it isn't new any more
	int const refused = pass(t3, files, time, false);
	if (refused < 0) {
		return refused;
	}
	t3Button(t3);
	int const again = pass(t3, files, 0, true);
	return again < 0 ? again : refused;
}
