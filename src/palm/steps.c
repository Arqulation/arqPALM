/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "loader.h"

#include <string.h>

enum { COUNT = PALM_COUNT, RESULT = PALM_RESULT, POINTER = PALM_POINTER, ARGUMENTS = PALM_ARGUMENTS, NAME = 0x200, NUMBERS = 0x240, CALL = PALM_CALL };

enum {
	MemHandleToLocalID = 0xa020, MemHandleLock = 0xa021, MemHandleUnlock = 0xa022, DmCreateDatabase = 0xa041, DmFindDatabase = 0xa045,
	DmSetDatabaseInfo = 0xa047, DmOpenDatabase = 0xa049, DmCloseDatabase = 0xa04a, DmSetRecordInfo = 0xa051, DmNewRecord = 0xa055,
	DmNewHandle = 0xa059, DmReleaseRecord = 0xa05e, DmFindResource = 0xa065, DmRemoveResource = 0xa06d, DmReleaseResource = 0xa061, DmNewResource = 0xa06c, SysReset = 0xa08c, SysUIAppSwitch = 0xa0a7,
	DlkGetSyncInfo = 0xa2a9, PrefOpenPreferenceDBV10 = 0xa22b, PrefOpenPreferenceDB = 0xa2e0,
	SysSetAutoOffTime = 0xa0c0, TimSetSeconds = 0xa0f6, TimHandleInterrupt = 0xa0fb, PenCalibrate = 0xa271, PrefSetAppPreferences = 0xa2d4,
};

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
	START, SET_CLOCK, KEEP_DATE, CALIBRATE, INTRODUCED, TOUCHED, USER, USER_KNOWN, USER_OPENED, USER_FOUND, USER_REMOVED, USER_MADE, USER_LOCKED, USER_UNLOCKED, USER_RELEASED, FIND, FOUND, CREATED, KNOWN, OPENED, INFO_MADE, INFO_LOCKED, INFO_UNLOCKED, INFO_KNOWN, ITEM, ITEM_MADE, ITEM_LOCKED, ITEM_UNLOCKED,
	ITEM_SET, CLOSED, ALL, LAUNCHER, STARTED, OVER,
};

static bool copyIn(struct PalmLoader* l, uint32_t to, const struct PalmItem* item) {
	if (l->put) {
		return l->put(l->machine, to, item->data, item->size);
	}
	if (to >= l->ramBase) {
		to -= l->ramBase;
	}
	if (to >= l->ramSize || l->ramSize - to < item->size) {
		return false;
	}
	memcpy(l->ram + to, item->data, item->size);
	return true;
}

// The system's record of its user, in its preferences: a version, when it last met a desktop, and at the end the lengths
// of the name and of what was said then, and both. The first system's is shorter; an ARM one's
// has its numbers the other way round, and a gap after the version
enum { INTRODUCTION = 0x73657470 /* setp, Palm OS 5's program for it */ };
enum { USER_TYPE = 0x70737973 /* psys */, USER_ID = 4 };
static struct PalmItem userRecord(const struct PalmLoader* l) {
	static const uint8_t old[30] = { [21] = 5, [23] = 1, [24] = 'P', 'a', 'l', 'm' };
	static const uint8_t later[48] = { [0] = 1, 2, [38] = 5, [41] = 1, [42] = 'P', 'a', 'l', 'm' };
	static const uint8_t arm[52] = { [0] = 2, 1, [40] = 5, [42] = 1, [44] = 'P', 'a', 'l', 'm' };
	return (struct PalmItem) { .data = l->first ? old : l->arm ? arm : later, .size = l->first ? sizeof(old) : l->arm ? sizeof(arm) : sizeof(later) };
}

// The system has done the last call: what it answered, and the next one
void palmLoaderNext(struct PalmLoader* l) {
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
			if (!l->time || l->start) {
				// (Palm OS 5 forgets its digitiser's numbers at a reset, and would ask for them)
				l->step = l->start && !l->pen ? USER : CALIBRATE;
				break;
			}
			l->step = KEEP_DATE;
			CALL_(TimSetSeconds, "l", l->time);
			return;
		case KEEP_DATE:
			// The clock's chip has no years: the system writes the day down where a reset leaves it, but only now and then
			l->step = CALIBRATE;
			CALL_(TimHandleInterrupt, "b", 1);
			return;
		case CALIBRATE:
			// The digitiser set up, or the system asks for that before anything else: two touched points and where they were
			// meant to be, the same ones, chosen to leave the numbers the system has (palm.c) as they are
			if (l->pen) {
				for (int i = 0; i < 8; i++) {
					half(w + NUMBERS + i * 2, l->pen[i]);
				}
				l->step = INTRODUCED;
				CALL_(PenCalibrate, "llll", l->at + NUMBERS, l->at + NUMBERS + 4, l->at + NUMBERS + 8, l->at + NUMBERS + 12);
				return;
			}
			half(w + NUMBERS, 0);
			half(w + NUMBERS + 2, 0);
			half(w + NUMBERS + 4, 185);
			half(w + NUMBERS + 6, 252);
			l->step = FIND;
			CALL_(PenCalibrate, "llll", l->at + NUMBERS, l->at + NUMBERS + 4, l->at + NUMBERS, l->at + NUMBERS + 4);
			return;
		case INTRODUCED:
			// How far its introduction has come: to the end
			memcpy(w + NUMBERS, (const uint8_t[]) { 1, 1, 0, 0, 4, 1, 0, 4 }, 8);
			l->step = TOUCHED;
			CALL_(PrefSetAppPreferences, "lwwlwb", INTRODUCTION, 1, 1, l->at + NUMBERS, 8, 0);
			return;
		case TOUCHED:
			// And what the digitiser's chip read at those two points, which it has from the touches themselves: it kept
			// what it reads of no touch, and goes by that after a later reset. (On the Zodiac, the stick's reach.)
			memcpy(w + NUMBERS, l->setting.data, sizeof(l->setting.data));
			l->step = l->start ? USER : FIND;
			CALL_(PrefSetAppPreferences, "lwwlwb", l->setting.creator, l->setting.id, 1, l->at + NUMBERS, l->setting.size, l->setting.saved);
			return;
		case USER:
			// Whose Palm it is: the desktop's HotSync gives it that name before a first program is put in, so programs count on
			// one, and some hang without. It is asked for, which also makes the system's record of it if there is none
			memset(w + NAME, 0, 64);
			l->step = USER_KNOWN;
			CALL_(DlkGetSyncInfo, "llllll", 0, 0, 0, l->at + NAME, 0, 0);
			return;
		case USER_KNOWN:
			if (w[NAME]) {
				l->step = FIND;
				break;
			}
			l->step = USER_OPENED;
			if (l->first) {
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
			l->now = userRecord(l);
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
			copyIn(l, pointer, &l->now);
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
			CALL_(DmFindDatabase, "wl", 0, l->at + NAME);
			return;
		case FOUND:
			if (result) {   // it is there, with what was done to it since
				l->ids[l->file++] = result;
				l->step = FIND;
				break;
			}
			l->step = CREATED;
			CALL_(DmCreateDatabase, "wlllb", 0, l->at + NAME, palmLong(d->data + 64), palmLong(d->data + 60), d->resources);
			return;
		case CREATED:
			l->step = KNOWN;
			CALL_(DmFindDatabase, "wl", 0, l->at + NAME);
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
			l->failed += !copyIn(l, pointer, &l->now);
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
				CALL_(DmSetDatabaseInfo, "wllllllllllll", 0, l->ids[l->file], 0, l->at + NUMBERS, l->at + NUMBERS + 2, l->at + NUMBERS + 4,
					l->at + NUMBERS + 8, l->at + NUMBERS + 12, l->at + NUMBERS + 16, l->info ? l->at + NUMBERS + 20 : 0, 0, l->at + NUMBERS + 28,
					l->at + NUMBERS + 32);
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
				CALL_(DmNewRecord, "lll", l->database, l->at + NUMBERS, l->now.size);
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
			l->failed += !copyIn(l, pointer, &l->now);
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
			CALL_(DmSetRecordInfo, "lwll", l->database, l->record, l->at + NUMBERS, l->at + NUMBERS + 4);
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
			if (files->card || l->arm) {
				// Not the introduction of a new machine: the launcher, which shows a card's programs
				l->step = LAUNCHER;
				strcpy((char*) w + NAME, l->launcher ? l->launcher : "Launcher");
				CALL_(DmFindDatabase, "wl", 0, l->at + NAME);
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

bool palmLoaderBegun(const struct PalmLoader* l) { return l->step != START; }
bool palmLoaderOver(const struct PalmLoader* l) { return l->step == OVER; }
