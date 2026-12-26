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
	WINDOW = PALM_WINDOW, COUNT = 0x100, RESULT = 0x104, POINTER = 0x108, ARGUMENTS = 0x110, NAME = 0x200, NUMBERS = 0x240,
	CALL = 0x20, ONWARD = 0x34,
	TABLE = 0x122,          // where the system keeps the address of its calls' table
	EVT_GET_EVENT = 0xa11d,
	SYS_HANDLE_EVENT = 0xa0a9,
	FILTER = 0x300,
	LONGEST = 3000,         // frames, for a system to start, or to do one thing it was asked
};

enum {
	MemHandleToLocalID = 0xa020, MemHandleLock = 0xa021, MemHandleUnlock = 0xa022, DmCreateDatabase = 0xa041, DmFindDatabase = 0xa045,
	DmSetDatabaseInfo = 0xa047, DmOpenDatabase = 0xa049, DmCloseDatabase = 0xa04a, DmSetRecordInfo = 0xa051, DmNewRecord = 0xa055,
	DmNewHandle = 0xa059, DmReleaseRecord = 0xa05e, DmFindResource = 0xa065, DmRemoveResource = 0xa06d, DmReleaseResource = 0xa061, DmNewResource = 0xa06c, SysReset = 0xa08c, SysUIAppSwitch = 0xa0a7,
	DlkGetSyncInfo = 0xa2a9, PrefOpenPreferenceDBV10 = 0xa22b, PrefOpenPreferenceDB = 0xa2e0,
	SysSetAutoOffTime = 0xa0c0, TimSetSeconds = 0xa0f6, TimHandleInterrupt = 0xa0fb, PenCalibrate = 0xa271,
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

// The next call, its arguments as C has them: b a byte, w a word, l a long
static void call(struct PalmLoader* l, uint16_t number, const char* kinds, const uint32_t* v) {
	uint8_t* out = l->window + ARGUMENTS;
	for (size_t i = strlen(kinds); i--;) {   // the last is pushed first
		if (kinds[i] == 'l') {
			half(out, v[i]);
			half(out + 2, v[i] >> 16);
			out += 4;
		} else {
			half(out, kinds[i] == 'b' ? v[i] << 8 : v[i]);
			out += 2;
		}
	}
	half(l->window + CALL, number);
	half(l->window + COUNT, (uint32_t) (out - l->window - ARGUMENTS) / 2);
}
#define CALL_(number, kinds, ...) call(l, number, kinds, (const uint32_t[]) { __VA_ARGS__ })

enum Step {
	START, SET_CLOCK, KEEP_DATE, CALIBRATE, USER, USER_KNOWN, USER_OPENED, USER_FOUND, USER_REMOVED, USER_MADE, USER_LOCKED, USER_UNLOCKED, USER_RELEASED, FIND, FOUND, CREATED, KNOWN, OPENED, INFO_MADE, INFO_LOCKED, INFO_UNLOCKED, INFO_KNOWN, ITEM, ITEM_MADE, ITEM_LOCKED, ITEM_UNLOCKED,
	ITEM_SET, CLOSED, ALL, LAUNCHER, STARTED, OVER,
};

static bool copyIn(struct Palm* palm, uint32_t to, const struct PalmItem* item) {
	uint32_t const ramSize = palmModels[palm->model].ramSize;
	if (palmModels[palm->model].chip == DB_FIRST && to - palm->map.a[1].base < ramSize) {
		to -= palm->map.a[1].base;   // (what it hands out isn't at 0 on these)
	}
	if (to >= ramSize || ramSize - to < item->size) {
		return false;
	}
	memcpy(palm->ram + to, item->data, item->size);
	return true;
}

// The system's record of its user, in its preferences: a version, when it last met a desktop, and at the end the lengths
// of the name and of what was said then, and both. The first system's is shorter
enum { USER_TYPE = 0x70737973 /* psys */, USER_ID = 4 };
static bool firstSystem(const struct Palm* palm) { return palm->model == PALM_PILOT; }
static struct PalmItem userRecord(bool first) {
	static const uint8_t old[30] = { [21] = 5, [23] = 1, [24] = 'P', 'a', 'l', 'm' };
	static const uint8_t later[48] = { [0] = 1, 2, [38] = 5, [41] = 1, [42] = 'P', 'a', 'l', 'm' };
	return (struct PalmItem) { .data = first ? old : later, .size = first ? sizeof(old) : sizeof(later) };
}

// The system has done the last call: what it answered, and the next one
static void advance(struct Palm* palm) {
	struct PalmLoader* const l = palm->loader;
	const struct PalmFiles* const files = l->files;
	uint8_t* const w = l->window;
	uint32_t const result = palmLong(w + RESULT), pointer = palmLong(w + POINTER);
	for (;;) {
		const struct PalmDatabase* const d = l->file < files->count ? &files->of[l->file] : NULL;
		switch ((enum Step) l->step) {
		case START:
			l->step = SET_CLOCK;
			CALL_(SysSetAutoOffTime, "b", 0);   // (it would go to sleep in the middle of a game played with few buttons)
			return;
		case SET_CLOCK:
			// Before any game is there: every program is told of a new time, and some start playing whatever they are told
			if (!palm->time || l->start) {
				l->step = l->start ? USER : CALIBRATE;
				break;
			}
			l->step = KEEP_DATE;
			CALL_(TimSetSeconds, "l", palm->time);
			return;
		case KEEP_DATE:
			// The clock's chip has no years: the system writes the day down where a reset leaves it, but only now and then
			l->step = CALIBRATE;
			CALL_(TimHandleInterrupt, "b", 1);
			return;
		case CALIBRATE:
			// The digitiser set up, or the system asks for that before anything else: two touched points and where they were
			// meant to be, the same ones, chosen to leave the numbers the system has (palm.c) as they are
			half(w + NUMBERS, 0);
			half(w + NUMBERS + 2, 0);
			half(w + NUMBERS + 4, 185);
			half(w + NUMBERS + 6, 252);
			l->step = FIND;
			CALL_(PenCalibrate, "llll", WINDOW + NUMBERS, WINDOW + NUMBERS + 4, WINDOW + NUMBERS, WINDOW + NUMBERS + 4);
			return;
		case USER:
			// Whose Palm it is: the desktop's HotSync gives it that name before a first program is put in, so programs count on
			// one, and some hang without. It is asked for, which also makes the system's record of it if there is none
			memset(w + NAME, 0, 64);
			l->step = USER_KNOWN;
			CALL_(DlkGetSyncInfo, "llllll", 0, 0, 0, WINDOW + NAME, 0, 0);
			return;
		case USER_KNOWN:
			if (w[NAME]) {
				l->step = FIND;
				break;
			}
			l->step = USER_OPENED;
			if (firstSystem(palm)) {
				CALL_(PrefOpenPreferenceDBV10, "", 0);
			} else {
				CALL_(PrefOpenPreferenceDB, "b", 0);
			}
			return;
		case USER_OPENED:
			l->database = pointer;
			if (!pointer) {
				l->step = FIND;
				break;
			}
			l->step = USER_FOUND;
			CALL_(DmFindResource, "llwl", l->database, USER_TYPE, USER_ID, 0);
			return;
		case USER_FOUND:
			l->step = USER_REMOVED;
			if ((result & 0xffff) != 0xffff) {
				CALL_(DmRemoveResource, "lw", l->database, result & 0xffff);
				return;
			}
			break;
		case USER_REMOVED:
			l->now = userRecord(firstSystem(palm));
			l->step = USER_MADE;
			CALL_(DmNewResource, "llwl", l->database, USER_TYPE, USER_ID, l->now.size);
			return;
		case USER_MADE:
			l->handle = pointer;
			if (!pointer) {
				l->step = USER_RELEASED;
				break;
			}
			l->step = USER_LOCKED;
			CALL_(MemHandleLock, "l", l->handle);
			return;
		case USER_LOCKED:
			copyIn(palm, pointer, &l->now);
			l->step = USER_UNLOCKED;
			CALL_(MemHandleUnlock, "l", l->handle);
			return;
		case USER_UNLOCKED:
			l->step = USER_RELEASED;
			CALL_(DmReleaseResource, "l", l->handle);
			return;
		case USER_RELEASED:
			l->step = FIND;
			CALL_(DmCloseDatabase, "l", l->database);
			return;
		case FIND:
			if (!d) {
				l->step = ALL;
				break;
			}
			memcpy(w + NAME, d->data, 32);
			w[NAME + 31] = 0;
			l->step = FOUND;
			CALL_(DmFindDatabase, "wl", 0, WINDOW + NAME);
			return;
		case FOUND:
			if (result) {   // it is there, with what was done to it since
				l->ids[l->file++] = result;
				l->step = FIND;
				break;
			}
			l->step = CREATED;
			CALL_(DmCreateDatabase, "wlllb", 0, WINDOW + NAME, palmLong(d->data + 64), palmLong(d->data + 60), d->resources);
			return;
		case CREATED:
			l->step = KNOWN;
			CALL_(DmFindDatabase, "wl", 0, WINDOW + NAME);
			return;
		case KNOWN:
			if (!result) {
				l->failed++;
				l->file++;
				l->step = FIND;
				break;
			}
			l->ids[l->file] = result;
			l->step = OPENED;
			CALL_(DmOpenDatabase, "wlw", 0, result, 3);
			return;
		case OPENED:
			l->database = pointer;
			if (!pointer) {
				l->failed++;
				l->file++;
				l->step = FIND;
				break;
			}
			l->info = 0;
			l->item = l->record = 0;
			l->now = palmDatabaseInfo(d);
			if (l->now.size) {
				l->step = INFO_MADE;
				CALL_(DmNewHandle, "ll", l->database, l->now.size);
				return;
			}
			l->step = ITEM;
			break;
		case INFO_MADE:
			l->handle = pointer;
			if (!pointer) {
				l->failed++;
				l->step = ITEM;
				break;
			}
			l->step = INFO_LOCKED;
			CALL_(MemHandleLock, "l", l->handle);
			return;
		case INFO_LOCKED:
			l->failed += !copyIn(palm, pointer, &l->now);
			l->step = INFO_UNLOCKED;
			CALL_(MemHandleUnlock, "l", l->handle);
			return;
		case INFO_UNLOCKED:
			l->step = INFO_KNOWN;
			CALL_(MemHandleToLocalID, "l", l->handle);
			return;
		case INFO_KNOWN:
			l->info = result;
			l->step = ITEM;
			break;
		case ITEM:
			if (!palmDatabaseItem(d, l->item, &l->now)) {
				// Everything the header says of it: 1 is set by its being made, the top bit is for while it is open
				memcpy(w + NUMBERS, d->data + 32, 36);
				half(w + NUMBERS, palmHalf(d->data + 32) & 0x7fff);
				whole(w + NUMBERS + 20, l->info);
				l->step = CLOSED;
				CALL_(DmSetDatabaseInfo, "wllllllllllll", 0, l->ids[l->file], 0, WINDOW + NUMBERS, WINDOW + NUMBERS + 2, WINDOW + NUMBERS + 4,
					WINDOW + NUMBERS + 8, WINDOW + NUMBERS + 12, WINDOW + NUMBERS + 16, l->info ? WINDOW + NUMBERS + 20 : 0, 0, WINDOW + NUMBERS + 28,
					WINDOW + NUMBERS + 32);
				return;
			}
			l->item++;
			if (!l->now.size) {
				break;   // a deleted record
			}
			l->step = ITEM_MADE;
			if (d->resources) {
				CALL_(DmNewResource, "llwl", l->database, l->now.type, l->now.id, l->now.size);
			} else {
				half(w + NUMBERS, 0xffff);   // at the end
				CALL_(DmNewRecord, "lll", l->database, WINDOW + NUMBERS, l->now.size);
			}
			return;
		case ITEM_MADE:
			l->handle = pointer;
			if (!pointer) {
				l->failed++;
				l->step = ITEM;
				break;
			}
			l->record = palmHalf(w + NUMBERS);
			l->step = ITEM_LOCKED;
			CALL_(MemHandleLock, "l", l->handle);
			return;
		case ITEM_LOCKED:
			l->failed += !copyIn(palm, pointer, &l->now);
			l->step = ITEM_UNLOCKED;
			CALL_(MemHandleUnlock, "l", l->handle);
			return;
		case ITEM_UNLOCKED:
			if (d->resources) {
				l->step = ITEM;
				CALL_(DmReleaseResource, "l", l->handle);
				return;
			}
			whole(w + NUMBERS + 4, l->now.unique);
			half(w + NUMBERS, l->now.attributes);
			l->step = ITEM_SET;
			CALL_(DmSetRecordInfo, "lwll", l->database, l->record, WINDOW + NUMBERS, WINDOW + NUMBERS + 4);
			return;
		case ITEM_SET:
			l->step = ITEM;
			CALL_(DmReleaseRecord, "lwb", l->database, l->record, 0);
			return;
		case CLOSED:
			l->file++;
			l->step = FIND;
			CALL_(DmCloseDatabase, "l", l->database);
			return;
		case ALL:
			l->step = STARTED;
			if (!l->start) {
				l->step = OVER;
				CALL_(SysReset, "", 0);
				return;
			}
			if (files->program >= 0 && l->ids[files->program]) {
				CALL_(SysUIAppSwitch, "wlwl", 0, l->ids[files->program], 0, 0);
				return;
			}
			if (files->card) {
				// Not the introduction of a new machine: the launcher, which shows a card's programs
				l->step = LAUNCHER;
				memcpy(w + NAME, "Launcher", 9);
				CALL_(DmFindDatabase, "wl", 0, WINDOW + NAME);
				return;
			}
			break;
		case LAUNCHER:
			l->step = STARTED;
			if (result) {
				CALL_(SysUIAppSwitch, "wlwl", 0, result, 0, 0);
				return;
			}
			break;
		case STARTED:
		case OVER:
			l->step = OVER;
			half(w + COUNT, 0xffff);
			return;
		}
	}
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
		advance(palm);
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
	for (size_t i = 0; i < sizeof(code) / sizeof(*code); i++) {
		half(l.window + 2 * i, code[i]);
	}
	palm->loader = &l;
	uint32_t entry = 0;
	unsigned done = 0;
	for (int frame = 0; frame < LONGEST && l.step != OVER; frame++) {
		if (l.calls != done) {   // it is getting on, if slowly: a big reference work has many thousand records
			done = l.calls;
			frame = 0;
		}
		palmRunFrame(palm);
		// Its table is made as it starts, and may be made anew: whatever call is there is led here
		uint32_t const table = palmLong(palm->ram + TABLE);
		if (l.step == START && table && !(table & 1) && table < ramSize - 0x4000) {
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
	return l.step == OVER ? l.failed : -1;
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
