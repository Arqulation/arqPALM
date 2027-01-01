/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "t3.h"

#include "jit.h"
#include "large.h"
#include "jit-internal.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#if T3_FLAT
#include <sys/mman.h>
#endif

// The processor: Arqulators' ARM core as an ARMv5TE, with the XScale's memory management unit and coprocessors. Every
// instruction takes one step of time; the caches hold nothing that memory doesn't, so cleaning them does nothing

// (No page: compiled code compares a page and the low bits an address of a word must not have, so no 1, 2 or 3)
enum { PAGE = 4096, NO_PAGE = 0xfff };
enum { CONTROL_MMU = 1, CONTROL_ALIGN = 2, CONTROL_SYSTEM = 1 << 8, CONTROL_ROM = 1 << 9, CONTROL_VECTORS = 1 << 13 };
// Stands in the pipeline for code that couldn't be fetched: it faults if it is reached
enum { NO_CODE = 0xe7f000f0 };
// The timers' count
enum { TIMER = 0x40a00010, ZODIAC_TIMER1 = 0x00202010, ZODIAC_TIMER2 = 0x00203010 };

// Registers read over and over where the system or a game waits: they are the same for the whole slice, and reading them
// changes nothing
static bool standsStill(const struct T3* t3, uint32_t physical) {
	return t3->zodiac ? physical == ZODIAC_TIMER1 || physical == ZODIAC_TIMER2 || mx1StandsStill(physical) || (physical - W4200_AT < W4200_WINDOW && w4200StandsStill(physical - W4200_AT)) : physical == TIMER;
}

// Output pins set and cleared: the T3's system does this thousands of times a frame while it waits
enum { PINS = 0x40e00000 };

static bool isPins(const struct T3* t3, uint32_t physical) {
	return !t3->zodiac && physical - (PINS + 0x18) < 0x18;
}

// The places of a set in one row: page[], then second[]
enum { FIRST_PLACES = 4 * T3_TLB, ALL_PLACES = 2 * FIRST_PLACES };

static uint8_t** flatPlace(const struct T3* t3, const struct T3Pages* set, unsigned index, uint32_t address) {
	size_t const table = (size_t) (set - t3->pageSets) * 4 + (index & 2 * T3_TLB ? 2 : 0) + (index & 1);
	return &t3->flatAll[table * T3_FLAT_PAGES + (address >> 12)];
}

// The page in one place of a set is no longer known
static inline void drop(const struct T3* t3, struct T3Pages* set, unsigned index) {
	struct T3Page* const page = &set->page[0][0][0] + index;
	if (T3_FLAT && page->tag != NO_PAGE) {
		*flatPlace(t3, set, index, (uint32_t) page->tag) = NULL;
	}
	page->tag = NO_PAGE;
}

static void usePages(struct T3* t3, int set) {
	t3->stillAt = NO_STILL;
	t3->pages = &t3->pageSets[set];
	t3->flat = T3_FLAT ? t3->flatAll + (size_t) set * 4 * T3_FLAT_PAGES : NULL;
}

static void forgetSet(struct T3* t3, struct T3Pages* set) {
	if (set->takenCount <= T3_TAKEN) {
		for (unsigned i = 0; i < set->takenCount; ++i) {
			drop(t3, set, set->taken[i]);
		}
	} else {
		for (unsigned i = 0; i < ALL_PLACES; ++i) {
			drop(t3, set, i);
		}
	}
	set->takenCount = 0;
	set->still[0].tag = set->still[1].tag = NO_PAGE;
	set->pins[0].tag = set->pins[1].tag = NO_PAGE;
	set->domains = t3->cp.domains;
}

void t3ForgetPages(struct T3* t3) {
	for (int i = 0; i < T3_PAGE_SETS; ++i) {
		forgetSet(t3, &t3->pageSets[i]);
	}
	usePages(t3, 0);
	t3->code.tag = NO_PAGE;
	t3JitRemap(t3);
}

// The domain register was written: its set, or the one longest there
static void useDomains(struct T3* t3) {
	t3->code.tag = NO_PAGE;
	for (int i = 0; i < T3_PAGE_SETS; ++i) {
		if (t3->pageSets[i].domains == t3->cp.domains) {
			usePages(t3, i);
			return;
		}
	}
	t3->nextSet = (t3->nextSet + 1) % T3_PAGE_SETS;
	usePages(t3, t3->nextSet);
	forgetSet(t3, t3->pages);
	t3->pages->checked = 0;
}

void t3ForgetAllWrites(struct T3* t3) {
	for (int s = 0; s < T3_PAGE_SETS; ++s) {
		struct T3Pages* const set = &t3->pageSets[s];
		if (set->takenCount > T3_TAKEN) {
			for (unsigned i = 1; i < ALL_PLACES; i += 2) {
				drop(t3, set, i);
			}
			continue;
		}
		unsigned kept = 0;
		for (unsigned i = 0; i < set->takenCount; ++i) {
			if (set->taken[i] & 1) {
				drop(t3, set, set->taken[i]);
			} else {
				set->taken[kept++] = set->taken[i];
			}
		}
		set->takenCount = kept;
	}
}

void t3WatchScreen(struct T3* t3, uint32_t at, uint32_t size) {
	uint32_t const from = at & ~(PAGE - 1u);
	t3->rest.screen = at;
	t3->rest.drawn = false;
	for (int s = 0; s < T3_PAGE_SETS; ++s) {
		struct T3Pages* const set = &t3->pageSets[s];
		const struct T3Page* const pages = &set->page[0][0][0];
		bool const all = set->takenCount > T3_TAKEN;
		unsigned const count = all ? ALL_PLACES : set->takenCount;
		unsigned kept = 0;
		for (unsigned i = 0; i < count; ++i) {
			unsigned const at = all ? i : set->taken[i];
			const struct T3Page* const page = &pages[at];
			if ((at & 1) && page->tag != NO_PAGE && (uint32_t) (page->host + page->tag - t3->ram) - from < size) {
				drop(t3, set, at);
			} else if (!all) {
				set->taken[kept++] = (uint16_t) at;
			}
		}
		if (!all) {
			set->takenCount = kept;
		}
	}
}

void t3ForgetWrites(struct T3* t3, const uint8_t* host) {
	for (int s = 0; s < T3_PAGE_SETS; ++s) {
		struct T3Pages* const set = &t3->pageSets[s];
		struct T3Page* const pages = &set->page[0][0][0];
		bool const all = set->takenCount > T3_TAKEN;
		unsigned const count = all ? ALL_PLACES : set->takenCount;
		for (unsigned i = 0; i < count; ++i) {
			unsigned const at = all ? i : set->taken[i];
			struct T3Page* const page = &pages[at];
			if ((at & 1) && page->tag != NO_PAGE && page->host + page->tag == host) {
				drop(t3, set, at);   // (still among those taken: it may be there twice then, which does no harm)
			}
		}
	}
}

// What stands at a physical address: memory, or NULL for the chip's registers and what isn't there
uint8_t* t3Memory(struct T3* t3, uint32_t physical, bool write) {
	if (t3->zodiac) {
		return mx1Memory(t3, physical, write);
	}
	if (physical < 0x04000000) {
		return write ? NULL : t3->rom + (physical & (T3_ROM_SIZE - 1));
	}
	if (physical >= 0xa0000000 && physical < 0xa0000000 + T3_RAM_SIZE) {
		return t3->ram + (physical - 0xa0000000);
	}
	return NULL;
}

static uint32_t tableWord(struct T3* t3, uint32_t physical) {
	const uint8_t* const p = t3Memory(t3, physical & ~3u, false);
	uint32_t value = 0;
	if (p) {
		memcpy(&value, p, 4);
	}
	return value;
}

// Walks the tables. On failure, what the fault status register is to say
bool t3Translate(struct T3* t3, uint32_t address, bool write, bool privileged, uint32_t* physical, uint32_t* status) {
	if (address < 0x02000000) {
		address |= t3->cp.process & 0xfe000000;
	}
	if (!(t3->cp.control & CONTROL_MMU)) {
		*physical = address;
		return true;
	}
	uint32_t const first = tableWord(t3, (t3->cp.table & ~0x3fffu) | address >> 20 << 2);
	unsigned const domain = first >> 5 & 15;
	unsigned const rights = t3->cp.domains >> domain * 2 & 3;
	unsigned permission;
	bool const section = (first & 3) == 2;
	if (!(first & 3)) {
		*status = 5;
		return false;
	}
	if (section) {
		*physical = (first & 0xfff00000) | (address & 0xfffff);
		permission = first >> 10 & 3;
	} else {
		uint32_t const second = (first & 3) == 1 ? tableWord(t3, (first & ~0x3ffu) | (address >> 12 & 0xff) << 2) : tableWord(t3, (first & ~0xfffu) | (address >> 10 & 0x3ff) << 2);
		switch (second & 3) {
		case 1:
			*physical = (second & 0xffff0000) | (address & 0xffff);
			permission = second >> (4 + (address >> 14 & 3) * 2) & 3;
			break;
		case 2:
			*physical = (second & ~0xfffu) | (address & 0xfff);
			permission = second >> (4 + (address >> 10 & 3) * 2) & 3;
			break;
		case 3:
			// The XScale's extended small page in a coarse table, a tiny one in a fine
			*physical = (first & 3) == 1 ? (second & ~0xfffu) | (address & 0xfff) : (second & ~0x3ffu) | (address & 0x3ff);
			permission = second >> 4 & 3;
			break;
		default:
			*status = domain << 4 | 7;
			return false;
		}
	}
	if (rights == 3) {
		return true;
	}
	if (rights != 1) {
		*status = domain << 4 | (section ? 9 : 11);
		return false;
	}
	bool allowed;
	switch (permission) {
	case 0:
		// The control register's two bits make it readable
		allowed = !write && ((t3->cp.control & CONTROL_ROM) || ((t3->cp.control & CONTROL_SYSTEM) && privileged));
		break;
	case 1:
		allowed = privileged;
		break;
	case 2:
		allowed = privileged || !write;
		break;
	default:
		allowed = true;
		break;
	}
	*status = domain << 4 | (section ? 13 : 15);
	return allowed;
}

static bool privileged(const struct T3* t3) { return (t3->cpu.cpsr & 0x1f) != 0x10; }

static __attribute__((noreturn, cold)) void dataFault(struct T3* t3, uint32_t address, uint32_t status) {
	t3->cp.faultStatus = status;
	t3->cp.faultAddress = address;
	longjmp(*(jmp_buf*) t3->fault, 1);
}

uint8_t* t3WholePage(struct T3* t3, uint32_t address, bool write, bool privileged) {
	uint32_t physical, other, status;
	uint32_t const page = address & ~(PAGE - 1u);
	if (!t3Translate(t3, page, write, privileged, &physical, &status)) {
		return NULL;
	}
	// Quarters of a page may have rights of their own
	for (uint32_t q = 1024; q < PAGE; q += 1024) {
		if (!t3Translate(t3, page + q, write, privileged, &other, &status) || (other ^ physical) >> 12) {
			return NULL;
		}
	}
	return t3Memory(t3, physical & ~(PAGE - 1u), write);
}

static bool inRam(const struct T3* t3, const uint8_t* host) { return host >= t3->ram && host < t3->ram + T3_RAM_SIZE; }

// Whether writes to a page of memory have to be looked at, as there is compiled code from it
static bool watched(const struct T3* t3, const uint8_t* host) { return t3->codePages && inRam(t3, host) && t3->codePages[(host - t3->ram) >> 12]; }

// Notes a page as last used, if all of it can be used alike
enum { SCREEN_SIZE = (T3_WIDTH * T3_HEIGHT * 2 + 2 * PAGE - 1) & ~(PAGE - 1) };
// A place that was empty is taken
static void take(struct T3Pages* set, unsigned index) {
	if (set->takenCount < T3_TAKEN) {
		set->taken[set->takenCount] = (uint16_t) index;
	}
	if (set->takenCount <= T3_TAKEN) {
		++set->takenCount;
	}
}

// The page that an address is in when it was put out of its place last: it has it again, and the one there is second. Or NULL
static const struct T3Page* secondPage(struct T3* t3, uint32_t address, bool write) {
	struct T3Pages* const set = t3->pages;
	struct T3Page* const at = &set->page[privileged(t3)][T3_PLACE(address)][write];
	struct T3Page* const second = at + FIRST_PLACES;
	if (second->tag != (address & ~(PAGE - 1u))) {
		return NULL;
	}
	if (at->tag == NO_PAGE) {
		take(set, (unsigned) (at - &set->page[0][0][0]));
	}
	struct T3Page const page = *second;
	*second = *at;
	*at = page;
	return at;
}

static void keepPage(struct T3* t3, uint32_t address, bool write, bool privileged) {
	uint8_t* const host = t3WholePage(t3, address, write, privileged);
	if (!host || (write && watched(t3, host))) {
		return;
	}
	if (write) {
		t3->touched[(host - t3->ram) >> 12] = 0xff;
		if ((uint32_t) (host - t3->ram) - (t3->rest.screen & ~(PAGE - 1u)) < SCREEN_SIZE) {
			t3->rest.drawn = true;
		}
	}
	uint32_t const page = address & ~(PAGE - 1u);
	struct T3Pages* const set = t3->pages;
	struct T3Page* const at = &set->page[privileged][T3_PLACE(page)][write];
	unsigned const index = (unsigned) (at - &set->page[0][0][0]);
	struct T3Page* const second = at + FIRST_PLACES;
	if (second->tag == page) {
		drop(t3, set, index + FIRST_PLACES);
	}
	if (at->tag == NO_PAGE) {
		take(set, index);
	} else if (at->tag != page) {
		if (second->tag == NO_PAGE) {
			take(set, index + FIRST_PLACES);
		}
		drop(t3, set, index + FIRST_PLACES);
		*second = *at;
	}
	if (T3_FLAT) {
		*flatPlace(t3, set, index, page) = host - page;
	}
	*at = (struct T3Page) { page, host - page };
}

// The page an address is in, or NULL when it is no plain memory: then *physical has where it is
static uint8_t* findPage(struct T3* t3, uint32_t address, bool write, uint32_t* physical) {
	bool const p = privileged(t3);
	const struct T3Page* const kept = secondPage(t3, address, write);
	if (kept) {
		return kept->host + (address & ~(PAGE - 1u));
	}
	uint32_t status;
	if (!t3Translate(t3, address, write, p, physical, &status)) {
		dataFault(t3, address, status);
	}
	uint8_t* const host = t3Memory(t3, *physical & ~(PAGE - 1u), write);
	if (host) {
		keepPage(t3, address, write, p);
	}
	return host;
}

static inline uint32_t loadHost(const uint8_t* p, int size) {
	if (size == 4) {
		uint32_t v;
		memcpy(&v, p, 4);
		return v;
	}
	if (size == 2) {
		uint16_t v;
		memcpy(&v, p, 2);
		return v;
	}
	return *p;
}

static inline void checkAligned(struct T3* t3, uint32_t address, int size) {
	if ((t3->cp.control & CONTROL_ALIGN) && (address & (size - 1))) {
		dataFault(t3, address, 1);
	}
}

static inline uint32_t cpuRead(struct T3* t3, uint32_t address, int size, bool seq) {
	checkAligned(t3, address, size);
	address &= ~(size - 1u);
	const struct T3Page* const page = &t3->pages->page[privileged(t3)][T3_PLACE(address)][0];
	if (page->tag != (address & ~(PAGE - 1u))) {
		uint32_t physical;
		const uint8_t* const host = findPage(t3, address, false, &physical);
		return host ? loadHost(host + (address & (PAGE - 1)), size) : t3ChipRead(t3, physical, size);
	}
	return loadHost(page->host + address, size);
}

static inline void cpuWrite(struct T3* t3, uint32_t address, uint32_t value, int size, bool seq) {
	checkAligned(t3, address, size);
	address &= ~(size - 1u);
	const struct T3Page* const page = &t3->pages->page[privileged(t3)][T3_PLACE(address)][1];
	if (page->tag != (address & ~(PAGE - 1u))) {
		uint32_t physical;
		uint8_t* const host = findPage(t3, address, true, &physical);
		if (!host) {
			t3ChipWrite(t3, physical, value, size);
			return;
		}
		memcpy(host + (address & (PAGE - 1)), &value, size);
		t3->touched[(host - t3->ram) >> 12] = 0xff;
		if (watched(t3, host)) {
			t3JitWrote(t3, (uint32_t) (host - t3->ram) + (address & (PAGE - 1)), (uint32_t) size);
		}
		return;
	}
	memcpy(page->host + address, &value, size);
}

static inline uint32_t extended(uint32_t value, uint32_t size, uint32_t isSigned) {
	return !isSigned ? value : size == 1 ? (uint32_t) (int8_t) value : (uint32_t) (int16_t) value;
}

static uint32_t readStill(struct T3* t3, uint32_t address, bool p, uint32_t physical) {
	uint32_t const value = t3ChipRead(t3, physical, 4);
	t3->stillAt = (uint64_t) p << 32 | address;
	t3->stillValue = value;
	return value;
}

uint64_t t3JitLoad(struct T3* t3, uint32_t address, uint32_t size, uint32_t isSigned) {
	uint32_t physical, status;
	if (address & (size - 1)) {
		return 0;
	}
	bool const p = privileged(t3);
	if (t3->stillAt == ((uint64_t) p << 32 | address) && size == 4) {
		return 1ull << 32 | t3->stillValue;
	}
	const struct T3Page* const kept = secondPage(t3, address, false);
	if (kept) {
		return 1ull << 32 | extended(loadHost(kept->host + address, (int) size), size, isSigned);
	}
	if (size == 4 && t3->pages->still[p].tag == (address & ~1023u)) {
		physical = t3->pages->still[p].physical | (address & 1023);
		if (standsStill(t3, physical)) {
			return 1ull << 32 | readStill(t3, address, p, physical);
		}
	}
	if (!t3Translate(t3, address, false, p, &physical, &status)) {
		return 0;
	}
	if (size == 4 && standsStill(t3, physical)) {
		t3->pages->still[p].tag = address & ~1023u;   // (rights are for a KB at least)
		t3->pages->still[p].physical = physical & ~1023u;
		return 1ull << 32 | readStill(t3, address, p, physical);
	}
	const uint8_t* const host = t3Memory(t3, physical, false);
	if (!host) {
		return 0;
	}
	keepPage(t3, address, false, p);
	return 1ull << 32 | extended(loadHost(host, (int) size), size, isSigned);
}

uint32_t t3JitStore(struct T3* t3, uint32_t address, uint32_t value, uint32_t size) {
	uint32_t physical, status;
	uint8_t* host;
	bool const p = privileged(t3);
	if (address & (size - 1)) {
		return 0;
	}
	const struct T3Page* const kept = secondPage(t3, address, true);
	if (kept) {
		memcpy(kept->host + address, &value, size);
		return 1;
	}
	if (size == 4 && t3->pages->pins[p].tag == (address & ~1023u) && isPins(t3, PINS | (address & 1023))) {
		return t3ChipPins(t3, PINS | (address & 1023), value);
	}
	if (!t3Translate(t3, address, true, p, &physical, &status)) {
		return 0;
	}
	if (size == 4 && isPins(t3, physical)) {
		t3->pages->pins[p].tag = address & ~1023u;
		return t3ChipPins(t3, physical, value);
	}
	if (!(host = t3Memory(t3, physical, true))) {
		return 0;
	}
	if (watched(t3, host)) {
		if (t3JitHolds(t3, (uint32_t) (host - t3->ram), size)) {
			return 0;
		}
	} else {
		keepPage(t3, address, true, privileged(t3));
	}
	memcpy(host, &value, size);
	t3->touched[(host - t3->ram) >> 12] = 0xff;
	return 1;
}

uint8_t* t3JitProbe(struct T3* t3, uint32_t address, uint32_t write) {
	keepPage(t3, address, write, privileged(t3));
	const struct T3Page* const page = &t3->pages->page[privileged(t3)][T3_PLACE(address)][write];
	return page->tag == (address & ~(PAGE - 1u)) ? page->host : NULL;
}

// Code, or NO_CODE where there is none
static inline uint32_t codeAt(struct T3* t3, uint32_t address, int size) {
	address &= ~(size - 1u);
	if (t3->code.tag != (address & ~(PAGE - 1u)) || t3->codePrivileged != privileged(t3)) {
		uint32_t physical, status;
		bool const p = privileged(t3);
		const struct T3Page* page = &t3->pages->page[p][T3_PLACE(address)][0];
		if (page->tag == (address & ~(PAGE - 1u)) || (page = secondPage(t3, address, false))) {
			t3->code = (struct T3Page) { address & ~(PAGE - 1u), page->host + (address & ~(PAGE - 1u)) };
			t3->codePrivileged = p;
			return loadHost(page->host + address, size);
		}
		t3->code.tag = NO_PAGE;
		if (!t3Translate(t3, address, false, privileged(t3), &physical, &status)) {
			return NO_CODE;
		}
		uint8_t* const host = t3Memory(t3, physical & ~(PAGE - 1u), false);
		if (!host) {
			return NO_CODE;
		}
		t3->code = (struct T3Page) { address & ~(PAGE - 1u), host };
		t3->codePrivileged = privileged(t3);
		keepPage(t3, address, false, p);
	}
	return loadHost(t3->code.host + (address & (PAGE - 1)), size);
}

static bool cpRead(struct T3* t3, uint32_t opcode, uint32_t* value) {
	struct T3Control* const cp = &t3->cp;
	unsigned const number = opcode >> 8 & 15, n = opcode >> 16 & 15, m = opcode & 15, two = opcode >> 5 & 7;
	*value = 0;
	if (number == 14 && privileged(t3)) {
		// Performance counters, power and clock modes, and debugging
		*value = n == 1 && m == 0 ? (uint32_t) t3->instructions : 0;
		return true;
	}
	if (number != 15 || !privileged(t3)) {
		return false;
	}
	switch (n) {
	case 0:
		*value = t3->zodiac ? (two == 1 ? 0x0d172172 : 0x41129200) : two == 1 ? 0x0b1aa1aa : 0x69052d06;
		break;
	case 1:
		*value = two == 1 ? cp->auxiliary : cp->control;
		break;
	case 2:
		*value = cp->table;
		break;
	case 3:
		*value = cp->domains;
		break;
	case 5:
		*value = cp->faultStatus;
		break;
	case 6:
		*value = cp->faultAddress;
		break;
	case 13:
		*value = cp->process;
		break;
	case 15:
		*value = cp->access;
		break;
	default:
		break;
	}
	return true;
}

static bool cpWrite(struct T3* t3, uint32_t opcode, uint32_t value) {
	struct T3Control* const cp = &t3->cp;
	unsigned const number = opcode >> 8 & 15, n = opcode >> 16 & 15, two = opcode >> 5 & 7;
	if (number == 0 && (opcode >> 21 & 7) == 1) {
		// The XScale's multiply into its 40-bit accumulator: MIA, MIAPH, MIAxy. Rs is where MCR has its register
		int32_t const a = (int32_t) t3->cpu.r[opcode & 15], b = (int32_t) value;
		int64_t sum = (int64_t) cp->accumulator;
		if (n == 0) {
			sum += (int64_t) a * b;
		} else if (n == 8) {
			sum += (int64_t) (int16_t) a * (int16_t) b + (int64_t) (a >> 16) * (b >> 16);
		} else if (n >= 12) {
			sum += (int64_t) (n & 2 ? a >> 16 : (int16_t) a) * (n & 1 ? b >> 16 : (int16_t) b);
		} else {
			return false;
		}
		cp->accumulator = (uint64_t) sum & 0xffffffffffull;
		return true;
	}
	if (number == 14 && privileged(t3)) {
		if (n == 15) {   // (no such register: our own routine in the system's place)
			(opcode & 15 ? t3Answered : t3Asks)(t3, value);
		} else if (n == 7) {
			if (t3->log) {
				t3->log(t3, "power mode", 7, value);
			}
			if ((value & 3) == 1) {
				t3->idle = true;
				t3->left = 0;
			} else if ((value & 3) == 3) {
				t3->asleep = true;
				t3->left = 0;
			}
		}
		return true;
	}
	if (number != 15 || !privileged(t3)) {
		return false;
	}
	switch (n) {
	case 1:
		if (two == 1) {
			cp->auxiliary = value;
		} else {
			// The rest is of the caches and the clock, which the Zodiac's system changes around every wait
			bool const maps = (value ^ cp->control) & (CONTROL_MMU | CONTROL_ALIGN | CONTROL_SYSTEM | CONTROL_ROM | CONTROL_VECTORS);
			cp->control = value;
			if (maps) {
				t3ForgetPages(t3);
			}
		}
		break;
	case 2:
		cp->table = value;
		t3ForgetPages(t3);
		break;
	case 3:
		cp->domains = value;
		useDomains(t3);
		break;
	case 5:
		cp->faultStatus = value;
		break;
	case 6:
		cp->faultAddress = value;
		break;
	case 7:
		t3->code.tag = NO_PAGE;
		if (t3->zodiac && (opcode & 15) == 0 && two == 4) {   // waits for an interrupt
			t3->idle = true;
			t3->left = 0;
		}
		break;
	case 8:
		t3ForgetPages(t3);
		break;
	case 13:
		cp->process = value;
		t3ForgetPages(t3);
		break;
	case 15:
		cp->access = value;
		break;
	default:
		break;
	}
	return true;
}

static struct Inst* decodedAt(struct T3* t3, uint32_t address);

#define ARM(name) t3_##name
#define ARM_V5TE 1
#define ARM_COPROCESSOR 1
#define ARM_CTX struct T3*
#define ARM_CPU_TYPE struct T3Cpu
#define ARM_CPU(t3) (&(t3)->cpu)
#define ARM_READ cpuRead
#define ARM_WRITE cpuWrite
#define ARM_FETCH(t3, address, thumb) codeAt(t3, address, (thumb) ? 2 : 4)
#define ARM_IDLE(t3) ((void) 0)
#define ARM_CODE16(t3, address) codeAt(t3, address, 2)
#define ARM_CODE32(t3, address) codeAt(t3, address, 4)
#define ARM_JUMPED(t3, pc) ((void) 0)
#define ARM_FETCH_NEEDED(t3, pc, thumb) true
#define ARM_BLOCK_ADDRESS(t3, address) ((address) & ~3u)
#define ARM_IRQ_TAKEN(t3, pc) ((void) 0)
#define ARM_VECTOR_BASE(t3) (((t3)->cp.control & CONTROL_VECTORS) ? 0xffff0000u : 0)
#define ARM_CP_READ cpRead
#define ARM_CP_WRITE cpWrite
#include "arm-psr.inc"
#include "arm-flags.inc"
#include "arm-decode.inc"
#include "arm-step.inc"

// Thumb's LDMIA keeps the value it loads into its base register. The shared core writes the moved base over it unless
// the base is the list's last register, as ARM's LDM does on the ARM9.
void t3Decode(struct Inst* in, uint32_t address, uint32_t opcode, bool thumb) {
	if (!thumb) {
		t3_decodeArm(in, address, opcode);
		return;
	}
	t3_decodeThumb(in, address, (uint16_t) opcode);
	if (in->kind == I_BLOCK && in->load && (in->list & (1u << in->rn))) {
		in->writeback = false;
	}
}

static struct Inst* decodedAt(struct T3* t3, uint32_t address) { return &t3->decoded[(address >> 1) & (T3_DECODED - 1)]; }

static void step(struct T3* t3, uint32_t* before) {
	struct T3Cpu* const cpu = &t3->cpu;
	if (t3Fast(t3) && !(cpu->cpsr & PSR_F)) {
		int const width = cpu->cpsr & PSR_T ? 2 : 4;
		t3_stepException(t3, MODE_FIQ, 0x1c, cpu->r[15] - width + 4);
		cpu->cpsr |= PSR_F;
	} else if (t3Irq(t3) && !cpu->irqMasked) {
		t3_stepTakeIrq(t3);
	}
	bool const thumb = cpu->cpsr & PSR_T;
	int const width = thumb ? 2 : 4;
	uint32_t const opcode = cpu->prefetch[0];
	uint32_t const address = cpu->r[15] - width;
	cpu->irqMasked = cpu->cpsr & PSR_I;
	cpu->prefetch[0] = cpu->prefetch[1];
	cpu->r[15] += width;
	cpu->prefetch[1] = codeAt(t3, cpu->r[15], width);
	if (__builtin_expect(opcode == (thumb ? NO_CODE & 0xffff : NO_CODE) || (thumb && opcode == (uint32_t) NO_CODE), 0)) {
		uint32_t physical, status;
		if (t3->hook && (address == t3->hookAt || address == t3->hookAt + 2)) {
			// (as it was before this was come to)
			cpu->r[15] = address + (uint32_t) width;
			t3->hook(t3, address == t3->hookAt);
			t3_stepRefetch(t3);
			return;
		}
		bool const there = t3Translate(t3, address, false, privileged(t3), &physical, &status);
		if (!there || !t3Memory(t3, physical, false)) {
			// Nothing answers there: the XScale's manual has 0b10110 for it, whose highest bit is the register's tenth
			t3->cp.faultStatus = !there ? status : t3->zodiac ? 8 : 0x406;
			if (t3->log) {
				t3->log(t3, "no code", address, cpu->r[14]);
			}
			t3_stepException(t3, MODE_ABORT, 0x0c, address + 4);
			return;
		}
	}
	struct Inst* const in = decodedAt(t3, address);
	if (in->address != address || in->opcode != opcode || in->thumb != thumb) {
		t3Decode(in, address, opcode, thumb);
	}
	if (in->cond != COND_AL && !t3_passes(cpu->cpsr, in->cond)) {
		return;
	}
	if (in->kind == I_MEM || in->kind == I_BLOCK || in->kind == I_SWP) {
		memcpy(before, cpu->r, sizeof(cpu->r));
	} else if (in->kind == I_STUB && !thumb && (opcode & 0x0fe00ff8) == 0x0c400000) {
		// MAR and MRA: the accumulator from two registers, and to them
		uint32_t* const low = &cpu->r[opcode >> 12 & 15];
		uint32_t* const high = &cpu->r[opcode >> 16 & 15];
		if (opcode & 0x00100000) {
			*low = (uint32_t) t3->cp.accumulator;
			*high = (uint32_t) ((int64_t) (t3->cp.accumulator << 24) >> 56);
		} else {
			t3->cp.accumulator = *low | (uint64_t) (*high & 0xff) << 32;
		}
		return;
	} else if (in->kind == I_BX && thumb && in->rm == 15) {
		// BX PC from an address that isn't a word's: the chip leaves out the low bits, and games' code needs that
		cpu->r[15] &= ~3u;
	}
	t3_stepExecute(t3, in);
}

// For compiled code: the instruction at an address, one of the system's (systemCall), done as step does it, with the CPU whole.
// False, and nothing done, when an interrupt waits: which instruction it comes at is step's to say
bool t3JitSystemStep(struct T3* t3, uint32_t address, uint32_t what) {
	if (t3Irq(t3) || t3Fast(t3)) {
		return false;
	}
	struct T3Cpu* const cpu = &t3->cpu;
	bool const thumb = cpu->cpsr & PSR_T;
	int const width = thumb ? 2 : 4;
	uint32_t* const at = &cpu->r[what >> 4 & 15];
	// (what is ahead is fetched when compiled code is left)
	uint32_t next = address + (uint32_t) width;
	bool const masked = cpu->cpsr & PSR_I;
	switch (what & 15) {
	case SYSTEM_MSR: {
		uint32_t const mask = (what & 0x100 ? 0xffu : 0) | (what & 0x800 ? 0xff000000u : 0);
		if (*at & mask & PSR_T) {
			break;
		}
		t3_cpuMsr(t3, *at, mask);
		cpu->irqMasked = masked;
		cpu->r[15] = next + 4;
		return true;
	}
	case SYSTEM_MSR_SPSR:
		t3_cpuMsr(t3, *at, 0x100 | (what & 0x100 ? 0xffu : 0) | (what & 0x800 ? 0xff000000u : 0));
		cpu->irqMasked = masked;
		cpu->r[15] = next + 4;
		return true;
	case SYSTEM_DOMAINS_READ:
		*at = t3->cp.domains;
		cpu->irqMasked = masked;
		cpu->r[15] = next + 4;
		return true;
	case SYSTEM_DOMAINS:
		t3->cp.domains = *at;
		useDomains(t3);
		cpu->irqMasked = masked;
		cpu->r[15] = next + 4;
		return true;
	case SYSTEM_RETURN:
		if (!t3_cpuModeHasSpsr(cpu->cpsr & 0x1f)) {
			break;
		}
		next = *at & ~1u;
		t3_cpuWriteCpsr(t3, cpu->spsr);
		cpu->irqMasked = cpu->cpsr & PSR_I;
		cpu->r[15] = next + (cpu->cpsr & PSR_T ? 2 : 4);
		return true;
	case SYSTEM_SWI: {
		uint32_t const cpsr = cpu->cpsr;
		t3_cpuSetPrivilegeMode(t3, MODE_SUPERVISOR);
		cpu->cpsr = (cpsr & ~(0x1fu | PSR_T)) | MODE_SUPERVISOR | PSR_I;
		cpu->spsr = cpsr;
		cpu->r[14] = next;
		cpu->r[15] = ARM_VECTOR_BASE(t3) + 0x08 + 4;
		cpu->irqMasked = true;
		return true;
	}
	default:
		break;
	}
	uint32_t const opcode = codeAt(t3, address, width);
	struct Inst* const in = decodedAt(t3, address);
	if (in->address != address || in->opcode != opcode || in->thumb != thumb) {
		t3Decode(in, address, opcode, thumb);
	}
	cpu->r[15] = address + 2 * (uint32_t) width;
	cpu->irqMasked = cpu->cpsr & PSR_I;
	t3_stepExecute(t3, in);
	return true;
}

void t3CpuRun(struct T3* t3, int32_t instructions) {
	jmp_buf fault;
	uint32_t before[16];
	int32_t volatile steps = 0;
	t3->fault = &fault;
	t3->stillAt = NO_STILL;
	t3->left = instructions;
	if (setjmp(fault)) {
		// A load or store that wasn't let through: its registers are as they were
		memcpy(t3->cpu.r, before, sizeof(before));
		uint32_t const address = t3->cpu.r[15] - (t3->cpu.cpsr & PSR_T ? 4 : 8);
		if (t3->log) {
			t3->log(t3, "data fault", t3->cp.faultAddress, address);
		}
		t3_stepException(t3, MODE_ABORT, 0x10, address + 8);
	}
	while (t3->left > 0) {
		// Compiled code while no interrupt is to be taken: none will be before the interpreter has run something
		if (t3->jit && steps <= 0 && t3->cpu.irqMasked == !!(t3->cpu.cpsr & PSR_I) && !(t3Fast(t3) && !(t3->cpu.cpsr & PSR_F)) && !(t3Irq(t3) && !t3->cpu.irqMasked)) {
			int32_t const was = t3->left;
			steps = t3JitRun(t3);
			t3->instructions += (uint32_t) (was - t3->left);
			if (t3->left <= 0) {
				break;
			}
		}
		--steps;
		--t3->left;
		++t3->instructions;
		step(t3, before);
	}
	t3->fault = NULL;
}

void t3Refetch(struct T3* t3) {
	t3_stepRefetch(t3);
	t3->cpu.irqMasked = t3->cpu.cpsr & PSR_I;
	t3->cpu.fetchSeq = false;
}

void t3CpuReset(struct T3* t3) {
	memset(&t3->cpu, 0, sizeof(t3->cpu));
	memset(&t3->cp, 0, sizeof(t3->cp));
	t3->cpu.cpsr = MODE_SUPERVISOR | PSR_I | PSR_F;
	t3->cpu.mode = MODE_SUPERVISOR;
	t3->cp.control = 0x78;
	t3ForgetPages(t3);
	t3->cpu.r[15] = 4;
	t3_stepRefetch(t3);
	t3->cpu.fetchSeq = true;
	t3->cpu.irqMasked = true;
}

uint32_t t3Peek(struct T3* t3, uint32_t address, int size) {
	uint32_t physical, status;
	const uint8_t* p;
	return t3Translate(t3, address, false, true, &physical, &status) && (p = t3Memory(t3, physical, false)) ? loadHost(p, size) : 0;
}

#if T3_FLAT
static const size_t FLAT_SIZE = (size_t) T3_PAGE_SETS * 4 * T3_FLAT_PAGES * sizeof(uint8_t*);
#endif

struct T3* t3Create(const uint8_t* rom, size_t size) {
	struct T3* const t3 = t3LargeNew(sizeof(*t3), false);
	if (!t3 || (size != T3_ROM_SIZE && size != ZODIAC_ROM_SIZE)) {
		t3LargeFree(t3, sizeof(*t3));
		return NULL;
	}
	t3->rom = t3LargeNew(T3_ROM_SIZE, false);
	t3->ram = t3LargeNew(T3_RAM_SIZE, false);
	t3->decoded = calloc(T3_DECODED, sizeof(struct Inst));
#if T3_FLAT
	t3->flatAll = mmap(NULL, FLAT_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (t3->flatAll == MAP_FAILED) {
		t3->flatAll = NULL;
		t3Destroy(t3);
		return NULL;
	}
#endif
	if (!t3->rom || !t3->ram || !t3->decoded) {
		t3Destroy(t3);
		return NULL;
	}
	memset(t3->rom, 0xff, T3_ROM_SIZE);
	memcpy(t3->rom, rom, size);
	t3->zodiac = size == ZODIAC_ROM_SIZE;
	if (!t3->zodiac) {
		t3PrepareRom(t3);
	} else {
		mx1NewMemory(t3);
		t3PrepareRom(t3);
	}
	for (int i = 0; i < T3_DECODED; ++i) {
		t3->decoded[i].address = NO_PAGE;
	}
	for (int i = 0; i < T3_PAGE_SETS; ++i) {
		t3->pageSets[i].takenCount = T3_TAKEN + 1;
	}
	t3->pace = T3_PACE;
	t3Reset(t3);
	t3JitCreate(t3);
	return t3;
}

void t3Destroy(struct T3* t3) {
	if (t3) {
		palmDiskClose(&t3->card);
		t3JitDestroy(t3);
		t3LargeFree(t3->rom, T3_ROM_SIZE);
		t3LargeFree(t3->ram, T3_RAM_SIZE);
		free(t3->decoded);
#if T3_FLAT
		if (t3->flatAll) {
			munmap(t3->flatAll, FLAT_SIZE);
		}
#endif
		t3LargeFree(t3, sizeof(*t3));
	}
}

void t3Reset(struct T3* t3) {
	t3JitFlush(t3);
	t3->idle = t3->asleep = false;
	memset(&t3->rest, 0, sizeof(t3->rest));
	t3ChipReset(t3);
	t3CpuReset(t3);
}

void t3Button(struct T3* t3) {
	uint32_t const rtc = t3->chip.rtc, clock = t3->mx1.rtc;
	uint8_t power[sizeof(t3->chip.wire.power)];
	memcpy(power, t3->chip.wire.power, sizeof(power));
	t3Reset(t3);
	t3->chip.rtc = rtc;
	t3->mx1.rtc = clock;
	// The power chip isn't on the button
	memcpy(t3->chip.wire.power, power, sizeof(power));
	// (its pin for that was pulled, says the chip)
	t3->chip.resetStatus = 8;
}

void t3Speed(struct T3* t3, int percent) {
	int const pace = (T3_PACE * percent + 50) / 100;
	t3->pace = pace < 1 ? 1 : pace > 4 * T3_PACE ? 4 * T3_PACE : pace;
}

void t3Run(struct T3* t3, uint32_t ticks) {
	t3->due = 0;
	while (ticks) {
		if (t3->idle || t3->asleep || t3->rest.left) {
			t3ChipCatchUp(t3);
			t3->due = 0;
		}
		if (!t3->due) {
			t3->due = t3NextEvent(t3);
			t3->end = t3NextEnd(t3);
		}
		uint32_t slice = t3->due - t3->owed;
		if (slice > ticks) {
			slice = ticks;
		}
		if ((t3->idle || t3->rest.left) && (t3->chip.intPending & t3->chip.intMask)) {
			t3->idle = false;
			t3->rest.left = 0;
		}
		if (t3->rest.left) {
			slice = slice < t3->rest.left ? slice : t3->rest.left;
			t3->rest.left -= slice;
		} else if (!t3->idle && !t3->asleep) {
			// An interrupt or a timer's new target is seen after at most this much
			if (slice > 64) {
				slice = 64;
			}
			t3CpuRun(t3, (int32_t) slice * t3->pace);
		}
		ticks -= slice;
		t3->owed += slice;
		if (t3->owed >= t3->due || t3->owed >= t3->end || !ticks) {
			t3ChipCatchUp(t3);
			t3->due = 0;
		}
	}
}
