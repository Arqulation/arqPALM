/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Palm OS 5 runs its older programs in a 68000 of its own, and gives each of the system's calls they make to a routine
// by its number, from a table. The routine finds that 68000's registers in one block, its arguments on that one's
// stack, and leaves its answers in D0 and A0. So a game goes in here as it does on the older machines, by the same
// calls: when a program asks for its next event, the routines for ours are run first, one after another, in its place.
#include "t3.h"

#include "jit.h"

#include "palm/loader.h"

#include <string.h>

enum {
	EVT_GET_EVENT = 0x11d, CALLS = 0x400,
	ROM_AT = 0x20000000,
	SYS_HANDLE_EVENT = 0x0a9,
	D0 = 0x04, A0 = 0x24, A7 = 0x40, REGISTERS = 0x44,   // in the 68000's block
	BELOW = 0x80,                // room left under its stack before the window
	LONGEST = 1800,              // frames without another call
	EVENT = 0x40, EVENT_WAIT = 10,           // in the window: an event of the system's; and how many hundredths of a second it may take
	CARD_QUIET = 8, CARD_LONGEST = 60,       // how many of those without a command to a card there are when it is mounted, and at most
};

// Where things are in each machine's ROM, and what its introduction asks for
static const struct Place {
	uint32_t event, handle;      // the two calls' routines
	uint32_t filter, poll;       // blank parts
	uint32_t copy, copied;       // the first of the ROM is run from memory: where in that, and how much
	uint16_t pen[8];             // two of the targets of its own calibration, by the numbers it starts with
	struct PalmSetting setting;
} places[2] = {
	{
		.event = 0xe428a8, .handle = 0xe5435e, .filter = 0x3ff00, .poll = 0x3fe00,
		.pen = { 9, 11, 146, 140, 14, 14, 146, 146 },
		// Its touch chip's readings there, x and y, and those as the system has them before that
#define HALF(v) (v) & 0xff, (v) >> 8
		.setting = { 0x7064616c /* pdal */, 1, true, 16, { HALF(3516), HALF(3611), HALF(19), HALF(23), HALF(585), HALF(1657), HALF(293), HALF(281) } },
	}, {
		.event = 0x151810, .handle = 0x163296, .filter = 0x1f000, .poll = 0x1f100, .copy = 0x30000, .copied = 0x1d0000,
		.pen = { 222, 29, 34, 226, 10, 10, 230, 150 },
		// The stick across and along, as its calibration has it when that is moved 400 either way from 512: the middle, and
		// three numbers for its scale
#define WHOLE(v) (uint8_t) ((uint32_t) (v) >> 24), (uint8_t) ((uint32_t) (v) >> 16), (uint8_t) ((uint32_t) (v) >> 8), (uint8_t) (v)
		.setting = { 0x54707776 /* Tpwv */, 2, false, 32, { 0x01, 0xfc, WHOLE(-94), WHOLE(-253), WHOLE(355), 0, 0, 0x01, 0xfc, WHOLE(-95), WHOLE(-253), WHOLE(349) } },
	},
};
static const struct Place* place(const struct T3* t3) { return &places[t3->zodiac]; }

// Under a game the four program buttons are the game's, as on the older machines (palm/loader.c): the system's
// SysHandleEvent isn't given those the game leaves. This stands in a blank part of the ROM, and the table leads to it.
static const uint32_t filter[] = {
	0xe590c040,   // ldr ip, [r0, #64]          (its stack: the event's address, high byte first)
	0xe5dc2000,   // ldrb r2, [ip]
	0xe5dc3001,   // ldrb r3, [ip, #1]
	0xe1832402,   // orr r2, r3, r2, lsl #8
	0xe5dc3002,   // ldrb r3, [ip, #2]
	0xe1832402,   // orr r2, r3, r2, lsl #8
	0xe5dc3003,   // ldrb r3, [ip, #3]
	0xe183c402,   // orr ip, r3, r2, lsl #8
	0xe5dc2000,   // ldrb r2, [ip]              (the event: its kind)
	0xe5dc3001,   // ldrb r3, [ip, #1]
	0xe1832402,   // orr r2, r3, r2, lsl #8
	0xe3520004,   // cmp r2, #4                 (keyDownEvent?)
	0x05dc2008,   // ldrbeq r2, [ip, #8]        (hard1Chr to hard4Chr, 0x204 to 0x207)
	0x03520002,   // cmpeq r2, #2
	0x1a000008,   // bne onward
	0xe5dc2009,   // ldrb r2, [ip, #9]
	0xe2422004,   // sub r2, r2, #4
	0xe3520003,   // cmp r2, #3
	0x8a000004,   // bhi onward
	0xe5dc200d,   // ldrb r2, [ip, #13]         (a button, not a character)
	0xe3120008,   // tst r2, #8
	0x13a02001,   // movne r2, #1               (done with)
	0x15802004,   // strne r2, [r0, #4]
	0x112fff1e,   // bxne lr
	0xe51ff004,   // ldr pc, [pc, #-4]          (onward: the system's own)
	0,            // (its address)
};

// ... and its EvtGetEvent has this around it, so that a program that only waits is seen (t3.h)
static const uint32_t poll[] = {
	0xe92d4001,   // push {r0, lr}
	0xee0f0e10,   // mcr p14, 0, r0, c15, c0
	0xe59fc014,   // ldr ip, [pc, #20]          (the system's own)
	0xe1a0e00f,   // mov lr, pc
	0xe12fff1c,   // bx ip
	0xe59d1000,   // ldr r1, [sp]
	0xee0f1e11,   // mcr p14, 0, r1, c15, c1
	0xe28dd004,   // add sp, sp, #4
	0xe49df004,   // pop {pc}
	0,            // (its address)
};

static uint32_t big(struct T3* t3, uint32_t at) { return __builtin_bswap32(t3Peek(t3, at, 4)); }

void t3Asks(struct T3* t3, uint32_t block) {
	struct T3Rest* const r = &t3->rest;
	uint32_t const pass = (uint32_t) (t3->instructions - r->asked), before = r->pass, slack = before / 16 + 2000;
	bool const same = r->asks && !r->drawn && pass < T3_REST_WORK && pass + slack > before && pass < before + slack;
	r->asks = !t3->restless && !big(t3, t3Peek(t3, block + A7, 4) + 4);
	r->asked = t3->instructions;
	r->pass = pass;
	if (!same || !r->asks) {
		r->times = 0;
	} else if (r->times < T3_REST_AFTER) {
		++r->times;
	} else {
		r->left = T3_REST;
		t3->left = 0;
	}
}

void t3Answered(struct T3* t3, uint32_t block) {
	struct T3Rest* const r = &t3->rest;
	if (!r->asks) {
		return;
	}
	uint32_t const event = big(t3, t3Peek(t3, block + A7, 4));
	if (t3Peek(t3, event & ~3u, 4) >> (event & 2) * 8 & 0xffff) {
		r->times = 0;
	}
	uint32_t size, at = t3Screen(t3, &size);
	if (r->drawn || at != r->screen) {
		t3WatchScreen(t3, at, size);
	}
}

struct T3Install {
	struct PalmLoader l;
	struct T3Cpu cpu;            // as it was when it asked for an event
	uint8_t registers[REGISTERS];
	uint32_t block, table, stack;
	uint8_t was[4];              // the ROM's own code where the hook is
	bool failed;
	// While the system finds the card that is in
	bool mounting;
	unsigned events, quiet;
	uint32_t commands;
};

static uint32_t word(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24; }
static void setWord(uint8_t* p, uint32_t v) {
	for (int i = 0; i < 4; ++i) {
		p[i] = (uint8_t) (v >> i * 8);
	}
}

void t3PrepareRom(struct T3* t3) {
	unsigned const words = sizeof(filter) / sizeof(*filter);
	for (unsigned i = 0; i < words; ++i) {
		setWord(t3->rom + place(t3)->filter + i * 4, i < words - 1 ? filter[i] : ROM_AT + place(t3)->handle + 1);
	}
	unsigned const others = sizeof(poll) / sizeof(*poll);
	for (unsigned i = 0; i < others; ++i) {
		setWord(t3->rom + place(t3)->poll + i * 4, i < others - 1 ? poll[i] : ROM_AT + place(t3)->event + 1);
	}
}

// Copies to or from where the system has something, by its own tables
static bool move(struct T3* t3, uint32_t at, uint8_t* data, uint32_t size, bool write) {
	while (size) {
		uint32_t const here = size < 0x400 - (at & 0x3ff) ? size : 0x400 - (at & 0x3ff);
		uint32_t physical, status = 0;
		t3Translate(t3, at, false, true, &physical, &status);   // (what it may not write now is no matter)
		uint8_t* const p = status && (status & 13) != 13 ? NULL : t3Memory(t3, physical, true);
		if (!p || p < t3->ram || p >= t3->ram + T3_RAM_SIZE) {
			return false;
		}
		if (write) {
			memcpy(p, data, here);
			t3->touched[(p - t3->ram) >> 12] = 0xff;
		} else {
			memcpy(data, p, here);
		}
		at += here;
		data += here;
		size -= here;
	}
	return true;
}
static bool put(void* machine, uint32_t to, const void* data, uint32_t size) { return move(machine, to, (uint8_t*) data, size, true); }

// The start of the event routine: in the ROM, and in memory once it was copied there
// (and where the system has copied it to)
static void setCode(struct T3* t3, uint32_t offset, const void* was, const void* now, size_t size) {
	const struct Place* const at = place(t3);
	memcpy(t3->rom + offset, now, size);
	if (offset < at->copied && !memcmp(t3->ram + at->copy + offset, was, size)) {
		memcpy(t3->ram + at->copy + offset, now, size);
		t3->touched[(at->copy + offset) >> 12] = 0xff;
	}
	t3JitFlush(t3);
}

static void setRoutine(struct T3* t3, const uint8_t* was, const uint8_t* now) { setCode(t3, place(t3)->event, was, now, 4); }

// The Zodiac's system has one routine that says whether a program's signature is good, and one for whoever calls Tapwave's
// own functions: the code that does lies in a program with a good one, or has one of its own when it runs from memory. With
// these both say yes, and the second still gives its caller the answer it checks
void t3TakeUnsigned(struct T3* t3) {
	static const struct { uint32_t at; uint8_t now[8]; } places[] = {
		{ 0xa3fa8, { 0x01, 0x00, 0xa0, 0xe3, 0x1e, 0xff, 0x2f, 0xe1 } },   // mov r0, #1; bx lr
		{ 0xa503c, { 0x01, 0x40, 0xa0, 0xe3, 0x84, 0x00, 0x00, 0xea } },   // mov r4, #1; b its end
	};
	for (unsigned i = 0; t3->zodiac && i < sizeof(places) / sizeof(*places); ++i) {
		uint8_t was[8];
		memcpy(was, t3->rom + places[i].at, sizeof(was));
		setCode(t3, places[i].at, was, places[i].now, sizeof(was));
	}
}
static const uint8_t noCode[4] = { T3_NO_CODE & 0xff, T3_NO_CODE >> 8, T3_NO_CODE & 0xff, T3_NO_CODE >> 8 };

// The table's place in the memory: found by what it has for this call, and by its others being in the ROM as well
static uint32_t findTable(const struct T3* t3) {
	for (uint32_t at = EVT_GET_EVENT * 4; at < T3_RAM_SIZE - CALLS * 4; at += 4) {
		if (word(t3->ram + at) == ROM_AT + place(t3)->event + 1 || word(t3->ram + at) == ROM_AT + place(t3)->poll) {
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
	setRoutine(t3, noCode, t3->install->was);
	t3->hook = NULL;
	t3ForgetPlaces(t3);
}

// The call in the window, as a program would make it
static void makeCall(struct T3* t3) {
	struct T3Install* const in = t3->install;
	const uint8_t* const w = in->l.window;
	uint32_t stack = in->l.at;
	move(t3, in->block, in->registers, REGISTERS, true);
	t3->cpu = in->cpu;
	move(t3, in->l.at, in->l.window, PALM_WINDOW_SIZE, true);
	for (unsigned i = 0; i < palmHalf(w + PALM_COUNT); ++i) {
		stack -= 2;
		move(t3, stack, in->l.window + PALM_ARGUMENTS + i * 2, 2, true);
	}
	uint8_t top[4];
	setWord(top, stack);
	move(t3, in->block + A7, top, 4, true);
	unsigned const number = palmHalf(w + PALM_CALL) & 0xfff;
	uint32_t const routine = word(t3->ram + in->table + number * 4);
	t3->cpu.r[1] = number;
	t3->cpu.r[14] = (t3->hookAt + 2) | 1;
	// (past the first of it, as the processor has it while that is run)
	t3->cpu.r[15] = (routine & ~1u) + (routine & 1 ? 2 : 4);
	t3->cpu.cpsr = (t3->cpu.cpsr & ~0x20u) | (routine & 1) << 5;
}

// The Zodiac finds a card that is in some time after its start, and then leaves what runs for its launcher. So before a game is
// started the system's events are taken here, by its own routine, until it has mounted the card; the one that says to leave is
// among them. Its answers come to a blank part of the ROM
static void mount(struct T3* t3, bool on) {
	struct T3Install* const in = t3->install;
	uint32_t const blank = place(t3)->filter + sizeof(filter);
	static const uint8_t nothing[4] = { 0xff, 0xff, 0xff, 0xff };
	in->mounting = on;
	setRoutine(t3, on ? noCode : in->was, on ? in->was : noCode);
	setCode(t3, blank, on ? nothing : noCode, on ? noCode : nothing, 4);
	t3->hookAt = ROM_AT + (on ? blank : place(t3)->event);
}

static void nextEvent(struct T3* t3) {
	uint8_t* const w = t3->install->l.window;
	uint32_t const event = t3->install->l.at + EVENT;
	uint16_t const words[4] = { EVENT_WAIT, 0, event & 0xffff, event >> 16 };   // (the last is pushed first)
	memset(w, 0, PALM_WINDOW_SIZE);
	for (int i = 0; i < 4; ++i) {
		w[PALM_ARGUMENTS + i * 2] = (uint8_t) (words[i] >> 8);
		w[PALM_ARGUMENTS + i * 2 + 1] = (uint8_t) words[i];
	}
	w[PALM_COUNT + 1] = 4;
	w[PALM_CALL] = 0xa0 | EVT_GET_EVENT >> 8;
	w[PALM_CALL + 1] = EVT_GET_EVENT & 0xff;
	makeCall(t3);
}

static bool mounted(struct T3* t3) {
	struct T3Install* const in = t3->install;
	in->quiet = t3->cardCommands == in->commands ? in->quiet + 1 : 0;
	in->commands = t3->cardCommands;
	return (in->commands && in->quiet >= CARD_QUIET) || ++in->events >= CARD_LONGEST;
}

static void hooked(struct T3* t3, bool first) {
	struct T3Install* const in = t3->install;
	struct PalmLoader* const l = &in->l;
	uint8_t* const w = l->window;
	if (first) {
		in->cpu = t3->cpu;
		in->block = t3->cpu.r[0];
		in->table = findTable(t3);
		if (!in->table || !move(t3, in->block, in->registers, REGISTERS, false)) {
			in->failed = true;
			hookOff(t3);
			return;
		}
		// The window, under what is on the 68000's stack
		in->stack = word(in->registers + A7);
		if (in->stack < PALM_WINDOW_SIZE * 2 || !move(t3, in->stack - PALM_WINDOW_SIZE * 2, w, PALM_WINDOW_SIZE, false)) {
			in->failed = true;
			hookOff(t3);
			return;
		}
		memset(w, 0, PALM_WINDOW_SIZE);
		l->at = (in->stack - BELOW - PALM_WINDOW_SIZE) & ~3u;
		if (l->start && t3->zodiac && t3->card.blocks) {
			mount(t3, true);
			nextEvent(t3);
			return;
		}
	} else if (in->mounting) {
		++l->calls;
		if (!mounted(t3)) {
			nextEvent(t3);
			return;
		}
		mount(t3, false);
		memset(w, 0, PALM_WINDOW_SIZE);
	} else {
		// A call's answers, as a 68000 would write them
		uint8_t now[REGISTERS];
		move(t3, l->at, w, PALM_WINDOW_SIZE, false);
		move(t3, in->block, now, REGISTERS, false);
		uint32_t const d0 = word(now + D0), a0 = word(now + A0);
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
	if (palmHalf(w + PALM_COUNT) != 0xffff) {
		makeCall(t3);
		return;
	}
	move(t3, in->block, in->registers, REGISTERS, true);
	t3->cpu = in->cpu;
	if (l->start && (l->files->program >= 0 || l->files->card)) {
		setWord(t3->ram + in->table + SYS_HANDLE_EVENT * 4, ROM_AT + place(t3)->filter);
		setWord(t3->ram + in->table + EVT_GET_EVENT * 4, ROM_AT + place(t3)->poll);
	}
	hookOff(t3);
}

// One start of the system with the hook in its way
static int pass(struct T3* t3, const struct PalmFiles* files, uint32_t time, bool start) {
	struct T3Install in;
	memset(&in, 0, sizeof(in));
	in.l.files = files;
	in.l.start = start;
	in.l.time = time;
	in.l.pen = place(t3)->pen;
	in.l.setting = place(t3)->setting;
	in.l.arm = true;
	in.l.launcher = t3->zodiac ? "Canaveral" : NULL;
	in.l.put = put;
	in.l.machine = t3;
	t3->cardCommands = 0;
	memcpy(in.was, t3->rom + place(t3)->event, 4);
	setRoutine(t3, in.was, noCode);
	t3->install = &in;
	t3->hookAt = ROM_AT + place(t3)->event;
	t3->hook = hooked;
	unsigned done = 0;
	for (int frame = 0; frame < LONGEST && t3->hook && !palmLoaderOver(&in.l); ++frame) {
		if (in.l.calls != done) {
			done = in.l.calls;
			frame = 0;
		}
		t3Run(t3, T3_FRAME);
		t3->chip.soundCount = 0;
		ma2Drop(t3);
	}
	if (in.mounting) {
		mount(t3, false);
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
