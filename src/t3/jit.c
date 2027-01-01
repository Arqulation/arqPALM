/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "jit-internal.h"
#include "large.h"
#include "codemem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Blocks: from an address to the first instruction that leaves it, or that the interpreter always runs, and never past the
// end of a 4K page, so each is in one page of memory. A backend (a64/backend.c) compiles them; without one, or
// where the host lets nobody make code, they become operations that C runs (ops/backend.c)

void t3Decode(struct Inst*, uint32_t address, uint32_t opcode, bool thumb);
bool t3_instEndsBlock(const struct Inst*);

static FILE* perfMap;

void jitNameCode(const void* start, const void* end, const char* name) {
	if (perfMap && end > start) {
		fprintf(perfMap, "%lx %lx %s\n", (unsigned long) (uintptr_t) start, (unsigned long) ((const uint8_t*) end - (const uint8_t*) start), name);
		fflush(perfMap);
	}
}

static bool compileBlock(struct T3Jit* j, int core, struct Block* b, const struct Inst* insts, struct JitLink* links, int* linkCount) {
#ifdef T3_NATIVE
	if (j->native) {
		codeMemWrite();
		bool const ok = backendCompile(j, core, b, insts, links, linkCount);
		codeMemRun();
		return ok;
	}
#endif
	return opsCompile(j, core, b, insts, links, linkCount);
}

static void patchJump(const struct T3Jit* j, uint8_t* site, const void* target) {
#ifdef T3_NATIVE
	if (j->native) {
		codeMemWrite();
		backendPatchJump(site, target);
		codeMemRun();
		return;
	}
#endif
	opsPatchJump(site, target);
}

static void freeCode(struct T3Jit* j) {
#ifdef T3_NATIVE
	if (j->native) {
		t3LargeFree(j->code, CODE_SIZE);
		j->code = NULL;
	}
#endif
	free(j->code);
	j->code = NULL;
	j->native = false;
}

enum { ENTRIES_SIZE = 2 * sizeof(struct JitEntry) << JIT_TABLE_BITS };   // both cores'

// The memory for code, and a backend that can use it
static bool startCode(struct T3Jit* j, bool native) {
#ifdef T3_NATIVE
	if (native) {
		void* const code = t3LargeNew(CODE_SIZE, true);
		if (code) {
			j->code = code;
			j->codeEnd = j->code + CODE_SIZE;
			j->native = true;
			codeMemWrite();
			bool const ok = backendInit(j);
			codeMemRun();
			if (ok) {
				return true;
			}
			freeCode(j);
		}
	}
#endif
	j->code = calloc(1, CODE_SIZE);
	j->codeEnd = j->code + CODE_SIZE;
	return j->code && opsInit(j);
}

bool t3JitCreate(struct T3* t3) {
	const char* const env = getenv("PALM_JIT");
	if (env && !strcmp(env, "step")) {
		return false;
	}
	struct T3Jit* const j = calloc(1, sizeof(*j));
	t3->jit = j;
	t3->codePages = calloc(RAM_PAGES, 1);
	if (!j || !t3->codePages) {
		t3JitDestroy(t3);
		return false;
	}
	bool all = (j->sites = calloc(MAX_SITES, sizeof(*j->sites))) != NULL;
	for (int i = 0; i < 2; ++i) {
		struct JitCore* const c = &j->core[i];
		c->blocks = calloc(MAX_BLOCKS, sizeof(*c->blocks));
		c->links = calloc(1u << JIT_TABLE_BITS, sizeof(*c->links));
		c->entries = i ? j->core[0].entries + (1u << JIT_TABLE_BITS) : t3LargeNew(ENTRIES_SIZE, false);
		all = all && c->blocks && c->links && j->core[0].entries;
	}
	const char* const wanted = getenv("PALM_PERFMAP");
	if (wanted && !perfMap) {
		char name[256];
		if (strchr(wanted, '.')) {   // a file of its own
			snprintf(name, sizeof(name), "%s", wanted);
		} else {
			snprintf(name, sizeof(name), "/tmp/perf-%d.map", (int) getpid());
		}
		perfMap = fopen(name, "w");
	}
	if (!all || !startCode(j, !env || atoi(env))) {
		t3JitDestroy(t3);
		return false;
	}
	t3JitFlush(t3);
	return true;
}

void t3JitDestroy(struct T3* t3) {
	struct T3Jit* const j = t3->jit;
	free(t3->codePages);
	t3->codePages = NULL;
	t3->jit = NULL;
	if (!j) {
		return;
	}
	freeCode(j);
	for (int i = 0; i < 2; ++i) {
		struct JitCore* const c = &j->core[i];
		for (uint32_t k = 0; c->links && k < (1u << JIT_TABLE_BITS); ++k) {
			free(c->links[k].sites);
		}
		free(c->blocks);
		free(c->links);
	}
	for (int p = 0; p < RAM_PAGES; ++p) {
		free(j->pages[p].list);
	}
	t3LargeFree(j->core[0].entries, ENTRIES_SIZE);
	free(j->sites);
	free(j->maps);
	free(j);
}

void t3JitFlush(struct T3* t3) {
	struct T3Jit* const j = t3->jit;
	if (!j) {
		return;
	}
	for (int i = 0; i < 2; ++i) {
		struct JitCore* const c = &j->core[i];
		c->blockCount = 0;
		c->linksUsed = 0;
		memset(c->table, 0, sizeof(c->table));
		for (uint32_t k = 0; k < (1u << JIT_TABLE_BITS); ++k) {
			c->entries[k] = (struct JitEntry) { .key = noKey(k) };
			c->links[k].used = false;
			c->links[k].count = 0;
		}
	}
	for (int p = 0; p < RAM_PAGES; ++p) {
		j->pages[p].count = 0;
	}
	memset(t3->codePages, 0, RAM_PAGES);
	j->siteCount = 0;
	memset(j->siteCache, 0, sizeof(j->siteCache));
	j->mapCount = 0;
	++j->mapsAt;
	j->codeNext = j->codeStart;
	j->coldNext = NULL;
}

void t3JitRemap(struct T3* t3) {
	if (t3->jit) {
		++t3->jit->mapsAt;
	}
}

// Looks at those not looked at since with the domain register as it is
static void checkMaps(struct T3* t3) {
	struct T3Jit* const j = t3->jit;
	struct T3Pages* const set = t3->pages;
	if (set->checkedAt != j->mapsAt) {
		set->checked = 0;
	}
	for (; set->checked < j->mapCount; ++set->checked) {
		const struct CodeMap* const m = &j->maps[set->checked];
		if (t3WholePage(t3, m->address, false, m->privileged) != m->host) {
			t3JitFlush(t3);
			set->checked = 0;
		}
	}
	set->checkedAt = j->mapsAt;
}

static bool addMap(struct T3Jit* j, uint32_t address, bool privileged, const uint8_t* host) {
	for (uint32_t i = j->mapCount; i--;) {
		if (j->maps[i].address == address && j->maps[i].privileged == privileged) {
			return true;
		}
	}
	if (j->mapCount == j->mapCapacity) {
		uint32_t const capacity = j->mapCapacity ? j->mapCapacity * 2 : 256;
		struct CodeMap* const maps = realloc(j->maps, capacity * sizeof(*maps));
		if (!maps) {
			return false;
		}
		j->maps = maps;
		j->mapCapacity = capacity;
	}
	j->maps[j->mapCount++] = (struct CodeMap) { address, privileged, host };
	return true;
}

void jitAddSite(struct T3Jit* j, const uint8_t* at, uint32_t pc, unsigned before) {
	if (j->siteCount < MAX_SITES) {
		j->sites[j->siteCount++] = (struct JitSite) { (uint32_t) (at - j->code), pc, before };
	}
}

// (Device registers are read and written this way, from few places and very often: those are kept at hand)
static const struct JitSite* findSite(struct T3Jit* j, uint32_t at) {
	const struct JitSite** const cached = &j->siteCache[at / 4 % SITE_CACHE_SIZE];
	if (*cached && (*cached)->at == at) {
		return *cached;
	}
	uint32_t low = 0, high = j->siteCount;
	while (high - low > 1) {
		uint32_t const middle = (low + high) / 2;
		if (j->sites[middle].at <= at) {
			low = middle;
		} else {
			high = middle;
		}
	}
	return *cached = &j->sites[low];
}

static struct LinkSites* linkSites(struct JitCore* c, uint32_t key, bool add) {
	for (uint32_t i = jitSlot(key);; i = (i + 1) & ((1u << JIT_TABLE_BITS) - 1)) {
		struct LinkSites* const l = &c->links[i];
		if (l->used && l->key == key) {
			return l;
		}
		if (!l->used) {
			if (!add) {
				return NULL;
			}
			l->used = true;
			l->key = key;
			l->count = 0;
			++c->linksUsed;
			return l;
		}
	}
}

static void addSite(struct LinkSites* l, uint8_t* site) {
	if (l->count == l->capacity) {
		uint32_t const capacity = l->capacity ? l->capacity * 2 : 4;
		uint8_t** const sites = realloc(l->sites, capacity * sizeof(*sites));
		if (!sites) {
			return;
		}
		l->sites = sites;
		l->capacity = capacity;
	}
	l->sites[l->count++] = site;
}

// The valid block for a key. Blocks no longer valid leave the chain as it is walked
static struct Block* lookup(struct JitCore* c, uint32_t key) {
	uint32_t* link = &c->table[jitSlot(key)];
	for (uint32_t index = *link; index; index = *link) {
		struct Block* const b = &c->blocks[index - 1];
		if (!b->valid) {
			*link = b->next;
		} else if (b->key == key) {
			return b;
		} else {
			link = &b->next;
		}
	}
	return NULL;
}

static bool addToPage(struct T3* t3, const struct Block* b, uint32_t entry) {
	struct PageBlocks* const p = &t3->jit->pages[b->page];
	if (p->count == p->capacity) {
		uint32_t const capacity = p->capacity ? p->capacity * 2 : 16;
		uint32_t* const list = realloc(p->list, capacity * sizeof(*list));
		if (!list) {
			return false;
		}
		p->list = list;
		p->capacity = capacity;
	}
	if (!p->count || b->start < p->start) {
		p->start = b->start;
	}
	if (!p->count || b->end > p->end) {
		p->end = b->end;
	}
	p->list[p->count++] = entry;
	if (!t3->codePages[b->page]) {
		t3->codePages[b->page] = 1;
		// Writes there are looked at from now on
		t3ForgetWrites(t3, t3->ram + ((size_t) b->page << 12));
	}
	return true;
}

static struct Block* blockOf(struct T3Jit* j, uint32_t entry) { return &j->core[entry >> 31].blocks[entry & 0x7fffffff]; }

bool t3JitHolds(const struct T3* t3, uint32_t offset, uint32_t size) {
	const struct PageBlocks* const p = &t3->jit->pages[offset >> 12];
	uint32_t const at = offset & 0xfff;
	if (at >= p->end || at + size <= p->start) {
		return false;
	}
	for (uint32_t i = 0; i < p->count; ++i) {
		const struct Block* const b = blockOf(t3->jit, p->list[i]);
		if (at < b->end && at + size > b->start) {
			return true;
		}
	}
	return false;
}

void t3JitWrote(struct T3* t3, uint32_t offset, uint32_t size) {
	struct T3Jit* const j = t3->jit;
	struct PageBlocks* const p = &j->pages[offset >> 12];
	uint32_t const at = offset & 0xfff;
	if (at >= p->end || at + size <= p->start) {
		return;
	}
	for (uint32_t i = 0; i < p->count;) {
		uint32_t const entry = p->list[i];
		struct Block* const b = blockOf(j, entry);
		if (at < b->end && at + size > b->start) {
			b->valid = false;
			struct JitEntry* const fast = &j->core[entry >> 31].entries[jitSlot(b->key)];
			if (fast->key == b->key) {
				fast->key = noKey(jitSlot(b->key));
			}
			patchJump(j, b->guard, b->leave);
			p->list[i] = p->list[--p->count];
		} else {
			++i;
		}
	}
	if (!p->count) {
		t3->codePages[offset >> 12] = 0;
	}
}

// Whether a block is a reading loop, and which registers it writes
static bool readingLoop(const struct Inst* insts, int count, uint32_t address, uint32_t* written) {
	const struct Inst* const last = &insts[count - 1];
	if (last->kind != I_B || last->link || (last->target & ~1u) != address) {
		return false;
	}
	uint32_t w = 0;
	bool loads = false;
	for (int i = 0; i < count - 1; ++i) {
		const struct Inst* const in = &insts[i];
		if (in->rd == 15) {
			return false;
		}
		switch (in->kind) {
		case I_ALU:
			if (in->op < ALU_TST || in->op > ALU_CMN) {
				w |= 1u << in->rd;
			}
			break;
		case I_MEM:
			if (!in->load || in->writeback || in->size == 8) {
				return false;
			}
			w |= 1u << in->rd;
			loads = true;
			break;
		case I_MUL:
			w |= 1u << in->rd;
			break;
		default:
			return false;
		}
		if (in->setFlags) {
			w |= 1u << 16;
		}
	}
	*written = w;
	return loads;
}

// Whether another block fits in the code memory; goes on to the next chunk of it where there are chunks
static bool room(struct T3Jit* j) {
#if defined(T3_NATIVE) && defined(__aarch64__)
	if (j->native) {
		if (!j->coldNext || j->codeNext + BLOCK_ROOM / 2 > j->coldStart || j->coldNext + COLD_ROOM > j->coldEnd) {
			uint8_t* const chunk = j->coldNext ? j->coldEnd : j->code;
			if (chunk + CHUNK_SIZE > j->codeEnd) {
				return false;
			}
			if (j->coldNext) {
				j->codeNext = chunk;
			}
			j->coldEnd = chunk + CHUNK_SIZE;
			j->coldStart = j->coldNext = j->coldEnd - COLD_SIZE;
		}
		return true;
	}
#endif
	return j->codeNext + BLOCK_ROOM <= j->codeEnd;
}

static bool full(struct T3Jit* j, const struct JitCore* c) {
	return c->blockCount == MAX_BLOCKS || !room(j) || c->linksUsed > (1u << JIT_TABLE_BITS) / 2 || j->siteCount + 8 * MAX_INSTS > MAX_SITES;
}

// NULL where code isn't in plain memory
static struct Block* compile(struct T3* t3, int core, uint32_t address, bool thumb) {
	struct T3Jit* const j = t3->jit;
	struct JitCore* const c = &j->core[core];
	uint8_t* const host = t3WholePage(t3, address, false, core);
	if (!host) {
		return NULL;
	}
	if (full(j, c)) {
		t3JitFlush(t3);
		room(j);
	}
	if (!addMap(j, address & ~0xfffu, core, host)) {
		return NULL;
	}
	uint32_t const width = thumb ? 2 : 4;
	struct Inst insts[MAX_INSTS];
	uint32_t at = address;
	int count = 0;
	do {
		struct Inst* const in = &insts[count++];
		memset(in, 0, sizeof(*in));
		if (thumb) {
			uint16_t opcode;
			memcpy(&opcode, host + (at & 0xfff), 2);
			t3Decode(in, at, opcode, true);
			if (opcode == T3_NO_CODE) {
				in->kind = I_UNDEFINED;
			}
		} else {
			uint32_t opcode;
			memcpy(&opcode, host + (at & 0xfff), 4);
			t3Decode(in, at, opcode, false);
		}
		at += width;
	} while ((!t3_instEndsBlock(&insts[count - 1]) || insts[count - 1].kind == I_MSR || insts[count - 1].kind == I_COPROC) && (at & 0xfff) && count < MAX_INSTS);
	uint32_t const index = c->blockCount;
	struct Block* const b = &c->blocks[index];
	*b = (struct Block) {
		.key = address | thumb,
		.page = host >= t3->ram && host < t3->ram + T3_RAM_SIZE ? (int) ((size_t) (host - t3->ram) >> 12) : PAGE_FIXED,
		.start = (uint16_t) (address & 0xfff),
		.end = (uint16_t) (((at - 1) & 0xfff) + 1),
		.count = (uint16_t) count,
		.valid = true,
		.host = host,
	};
	b->isIdle = readingLoop(insts, count, address, &b->idle.written);
	struct JitLink links[MAX_LINKS];
	int linkCount = 0;
	uint8_t* const start = j->codeNext;
	if (!compileBlock(j, core, b, insts, links, &linkCount) || (b->page >= 0 && !addToPage(t3, b, (uint32_t) core << 31 | index))) {
		return NULL;
	}
	++c->blockCount;
	if (perfMap) {
		char name[32];
		snprintf(name, sizeof(name), "%c%c_%08x", thumb ? 't' : 'a', core ? 'p' : 'u', address);
		jitNameCode(start, j->codeNext, name);
	}
	for (int i = 0; i < linkCount; ++i) {
		const struct Block* const to = links[i].key == b->key ? b : lookup(c, links[i].key);
		if (to) {
			patchJump(j, links[i].site, to->entry);
		}
		addSite(linkSites(c, links[i].key, true), links[i].site);
	}
	const struct LinkSites* const l = linkSites(c, b->key, false);
	for (uint32_t i = 0; l && i < l->count; ++i) {
		patchJump(j, l->sites[i], b->entry);
	}
	b->next = c->table[jitSlot(b->key)];
	c->table[jitSlot(b->key)] = index + 1;
	return b;
}

const uint8_t* t3JitSystem(struct T3* t3, uint32_t address, uint32_t count) {
	struct T3Jit* const j = t3->jit;
	const struct JitCore* const c = &j->core[1];
	// The interrupt mask is looked at one instruction late, so one must follow in this slice
	uint32_t const what = count >> 8;
	count &= 255;
	if (t3->left <= (int32_t) count || !t3JitSystemStep(t3, address, what)) {
		return NULL;
	}
	t3->left -= (int32_t) count;
	if ((t3->cpu.cpsr & 0x1f) == MODE_USER || t3->pages->checked != j->mapCount || t3->pages->checkedAt != j->mapsAt) {
		return c->look;
	}
	bool const thumb = t3->cpu.cpsr & PSR_T;
	uint32_t const key = (t3->cpu.r[15] - (thumb ? 2 : 4)) | thumb;
	const struct JitEntry* const fast = &c->entries[jitSlot(key)];
	return fast->key == key ? fast->entry : c->look;
}

int32_t t3JitRun(struct T3* t3) {
	struct T3Jit* const j = t3->jit;
	int const core = (t3->cpu.cpsr & 0x1f) != MODE_USER;
	struct JitCore* const c = &j->core[core];
	bool ran = false;
	int32_t steps = 1;
	while (t3->left > 0) {
		if (t3->pages->checked != j->mapCount || t3->pages->checkedAt != j->mapsAt) {
			checkMaps(t3);
		}
		bool const thumb = t3->cpu.cpsr & PSR_T;
		uint32_t const address = t3->cpu.r[15] - (thumb ? 2 : 4);
		if (!thumb && (address & 3)) {
			break;
		}
		uint32_t const key = address | thumb;
		struct JitEntry* const fast = &c->entries[jitSlot(key)];
		if (fast->key != key) {
			const struct Block* b = lookup(c, key);
			if (!b) {
				b = compile(t3, core, address, thumb);
				checkMaps(t3);
				if (!b) {
					break;
				}
			}
			*fast = (struct JitEntry) { .key = key, .entry = b->entry };
		}
		ran = true;
		uint32_t const why = j->enter(t3, fast->entry);
		if (why == EXIT_REST) {
			steps = t3->left;
			break;
		}
		if (why == EXIT_SITE) {
			const struct JitSite* const site = findSite(j, (uint32_t) (t3->jitSite - (uintptr_t) j->code));
			t3->cpu.r[15] = site->pc + ((t3->cpu.cpsr & PSR_T) ? 2 : 4);
			t3->left -= (int32_t) site->before;
			break;
		}
	}
	if (ran) {
		t3Refetch(t3);
		// (as the last instruction found it: one that changes it is never a slice's last here)
		if (t3->left <= 0) {
			t3->cpu.irqMasked = t3->cpu.cpsr & PSR_I;
		}
	}
	return steps;
}
