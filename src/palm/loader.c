/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Puts a game's databases into the running system, and starts it, by the system's own calls. A few words of 68000 code
// stand at an address nothing on the board answers; the system's EvtGetEvent leads to them once, so they run in
// a program's place and on its stack. They make the calls asked for here, one after another, and go on to the real
// EvtGetEvent. That happens while the machine starts, before its first picture is shown: nothing of it is in a state.
#include "palm.h"

#include <string.h>

enum {
	WINDOW = PALM_WINDOW, COUNT = PALM_COUNT, RESULT = PALM_RESULT, POINTER = PALM_POINTER, ARGUMENTS = PALM_ARGUMENTS, ONWARD = 0x34,
	TABLE = 0x122,          // where the system keeps the address of its calls' table
	EVT_GET_EVENT = 0xa11d,
	SYS_HANDLE_EVENT = 0xa0a9,
	FILTER = 0x300,
	LONGEST = 3000,         // frames, for a system to start, or to do one thing it was asked
};

static const uint16_t code[] = {
	0x48e7, 0xfffe,           //       movem.l d0-d7/a0-a6,-(sp)
	0x45f9, PALM_WINDOW >> 16, PALM_WINDOW & 0xffff,   // lea WINDOW,a2
	0x264f,                   //       movea.l sp,a3
	0x362a, COUNT,            // next: move.w COUNT(a2),d3    (the read that asks for the next call)
	0x6b1c,                   //       bmi.s done
	0x49ea, ARGUMENTS,        //       lea ARGUMENTS(a2),a4
	0x6002,                   //       bra.s 2f
	0x3f1c,                   // 1:    move.w (a4)+,-(sp)
	0x51cb, 0xfffc,           // 2:    dbf d3,1b
	0x4e4f, 0,                //       trap #15, and the call's number
	0x2540, RESULT,           //       move.l d0,RESULT(a2)
	0x2548, POINTER,          //       move.l a0,POINTER(a2)
	0x2e4b,                   //       movea.l a3,sp
	0x60de,                   //       bra.s next
	0x4cdf, 0x7fff,           // done: movem.l (sp)+,d0-d7/a0-a6
	0x4ef9, 0, 0,             //       jmp ONWARD
};

// Under a game a pad's buttons are the game's. One of the four it has no use for would start the date book, say, and the
// game would be gone. So the system's SysHandleEvent, which programs give the events they leave, doesn't get those.
static const uint16_t filter[] = {
	0x206f, 4,                //       movea.l 4(sp),a0        (the event)
	0x0c50, 4,                //       cmpi.w #keyDownEvent,(a0)
	0x661a,                   //       bne.s onward
	0x3028, 8,                //       move.w 8(a0),d0         (which key)
	0x0440, 0x0204,           //       subi.w #hard1Chr,d0
	0x0c40, 3,                //       cmpi.w #3,d0
	0x620c,                   //       bhi.s onward
	0x0828, 3, 13,            //       btst #3,13(a0)          (a button, not a character)
	0x6704,                   //       beq.s onward
	0x7001,                   //       moveq #1,d0             (done with)
	0x4e75,                   //       rts
	0x4ef9,                   // onward: jmp the system's own
};
enum { FILTER_WORDS = sizeof(filter) / sizeof(*filter) };

static void half(uint8_t* p, uint32_t v) {
	p[0] = (uint8_t) (v >> 8);
	p[1] = (uint8_t) v;
}
static void whole(uint8_t* p, uint32_t v) {
	half(p, v >> 16);
	half(p + 2, v);
}

uint16_t palmWindowRead(struct Palm* palm, uint32_t address) {
	if (address >= WINDOW + FILTER) {
		uint32_t const n = (address - WINDOW - FILTER) / 2;
		return n < FILTER_WORDS ? filter[n] : n == FILTER_WORDS ? (uint16_t) (palm->m.handleEvent >> 16) : n == FILTER_WORDS + 1 ? (uint16_t) palm->m.handleEvent : 0;
	}
	if (!palm->loader) {
		return 0;
	}
	if (address == WINDOW + COUNT) {
		palm->loader->calls++;
		// (what these hand out isn't at 0)
		palm->loader->ramBase = palmModels[palm->model].chip == DB_FIRST ? palm->map.a[1].base : 0;
		palmLoaderNext(palm->loader);
	}
	return palmHalf(palm->loader->window + (address & (PALM_WINDOW_SIZE - 2)));
}

void palmWindowWrite(struct Palm* palm, uint32_t address, uint16_t data, bool upper, bool lower) {
	uint32_t const at = address & (PALM_WINDOW_SIZE - 2);
	if (at < COUNT) {
		return;
	}
	if (upper) {
		palm->loader->window[at] = (uint8_t) (data >> 8);
	}
	if (lower) {
		palm->loader->window[at + 1] = (uint8_t) data;
	}
}

// One start of the system with the code in its way; the number of things it refused, -1 when it never asked for an event
static int pass(struct Palm* palm, const struct PalmFiles* files, bool start) {
	uint32_t const ramSize = palmModels[palm->model].ramSize;
	struct PalmLoader l;
	memset(&l, 0, sizeof(l));
	l.files = files;
	l.start = start;
	l.at = WINDOW;
	l.ram = palm->ram;
	l.ramSize = ramSize;
	l.time = palm->time;
	l.first = palm->model == PALM_PILOT;
	for (size_t i = 0; i < sizeof(code) / sizeof(*code); i++) {
		half(l.window + 2 * i, code[i]);
	}
	palm->loader = &l;
	uint32_t entry = 0;
	unsigned done = 0;
	for (int frame = 0; frame < LONGEST && !palmLoaderOver(&l); frame++) {
		if (l.calls != done) {   // it is getting on, if slowly: a big reference work has many thousand records
			done = l.calls;
			frame = 0;
		}
		palmRunFrame(palm);
		// Its table is made as it starts, and may be made anew: whatever call is there is led here
		uint32_t const table = palmLong(palm->ram + TABLE);
		if (!palmLoaderBegun(&l) && table && !(table & 1) && table < ramSize - 0x4000) {
			entry = table + (EVT_GET_EVENT & 0xfff) * 4;
			uint32_t const now = palmLong(palm->ram + entry);
			if (now && now != WINDOW) {
				whole(l.window + ONWARD, now);
				whole(palm->ram + entry, WINDOW);
			}
		}
	}
	if (entry && start && (files->program >= 0 || files->card)) {
		uint8_t* const at = palm->ram + entry + ((SYS_HANDLE_EVENT & 0xfff) - (EVT_GET_EVENT & 0xfff)) * 4;
		palm->m.handleEvent = palmLong(at);
		whole(at, WINDOW + FILTER);
	}
	if (entry && palmLong(palm->ram + entry) == WINDOW) {
		memcpy(palm->ram + entry, l.window + ONWARD, 4);
	}
	// The code is left before what it is read from goes
	for (int frame = 0; frame < 10 && palmCpuPc() - WINDOW < PALM_WINDOW_SIZE; frame++) {
		palmRunFrame(palm);
	}
	palm->loader = NULL;
	palmForgetPlaces(palm);
	return palmLoaderOver(&l) ? l.failed : -1;
}

int palmStart(struct Palm* palm, const struct PalmFiles* files) {
	return pass(palm, files, true);
}

int palmInstall(struct Palm* palm, const struct PalmFiles* files) {
	// With its memory just cleared the system starts its introduction, which isn't left until all of it is gone through.
	// After a reset it isn't new any more, and starts its launcher.
	int const refused = pass(palm, files, false);
	if (refused < 0) {
		return refused;
	}
	int const again = pass(palm, files, true);
	return again < 0 ? again : refused;
}
