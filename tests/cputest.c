/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "arm.h"
#include "t3/jit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// cputest [programs] [seed]: programs of random instructions, ARM's and Thumb's, run by the T3's interpreter, by the operations
// that stand in for a recompiler, and by the recompiler, side by side: registers must be the same after each stretch, and memory
// at the end. Loads and stores mostly reach a few KB, some of it the programs' own code; what goes astray faults alike

#define RAM 0xa0000000u
#define CODE 0x100000u
#define DATA 0x80000u
#define PROGRAM 512
#define WAYS 3
#define NO_CODE 0xe7f000f0u   // what is fetched where there is nothing
static const char* const ways[WAYS] = { "step", "0", "1" };

static uint32_t seed = 1;
static uint32_t any(void) {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}
static uint32_t below(uint32_t n) { return (any() >> 8) % n; }

// Registers: r8 to r10 are addresses of data most of the time
static uint32_t base(void) { return below(12) ? 8 + below(3) : below(16); }
static uint32_t reg(void) { return below(24) ? below(8) : below(16); }

static uint32_t armInstruction(void) {
	uint32_t const cond = (below(3) ? 14 : below(15)) << 28;
	// (what is done with r15 where the architecture doesn't say is left out)
	uint32_t const low = below(15) << 12, d = reg() << 12, n = reg() << 16, m = reg(), s = reg() << 8;
	switch (below(20)) {
	case 0:
		return cond | 0x00000090 | below(4) << 20 | below(15) << 16 | low | below(15) << 8 | below(15);   // MUL, MLA
	case 1:
		return cond | 0x00800090 | below(8) << 20 | below(15) << 16 | low | below(15) << 8 | below(15);   // the long ones
	case 2:
		return cond | 0x01000080 | below(4) << 21 | below(15) << 16 | low | below(15) << 8 | below(4) << 5 | below(15);   // the halfwords'
	case 3:
		return below(2) ? cond | 0x016f0f10 | low | below(15) : cond | 0x01000050 | below(4) << 21 | below(15) << 16 | low | below(15);   // CLZ, QADD
	case 4:
		return below(2) ? cond | 0x010f0000 | low : cond | (below(2) ? 0x0128f000 | below(15) : 0x0328f000 | below(4096));   // MRS, MSR
	case 5:
	case 6:
	case 7:
		// LDR, STR and the byte's, by a constant or a shifted register
		return cond | 0x04000000 | (below(2) ? below(256) : 0x02000000 | below(5) << 7 | below(4) << 5 | below(8)) | below(32) << 20 | base() << 16 | d;
	case 8:
	case 9:
		return cond | 0x00400090 | (1 + below(3)) << 5 | below(2) << 24 | below(2) << 23 | below(4) << 20 | base() << 16 | below(7) << 13 | below(16) << 8 | below(15);
	case 10:
	case 11:
		return cond | 0x08000000 | below(4) << 23 | below(4) << 20 | base() << 16 | (below(8) ? any() & 0x70ff : any() & 0xffff);
	case 14:
		return cond | 0x012fff10 | below(2) << 5 | (below(3) ? base() : reg());   // BX, BLX
	case 12:
		return cond | 0x01000090 | below(2) << 22 | below(15) << 16 | low | below(15);   // SWP
	case 13:
		return cond | 0x0a000000 | below(2) << 24 | ((below(3) ? below(12) : 0u - 3 - below(10)) & 0xffffff);   // B and BL, some back
	default: {
		uint32_t const how = below(3) == 0 ? 0x02000000 | below(4096) : below(4) ? below(32) << 7 | below(4) << 5 | m : s | 0x10 | below(4) << 5 | m;
		uint32_t op = below(16) << 21 | below(2) << 20;
		if ((op >> 23) == 2) {
			op |= 1u << 20;
		}
		return cond | how | op | n | d;
	}
	}
}

static uint16_t thumbInstruction(void) {
	switch (below(12)) {
	case 0:
		return (uint16_t) (0x4000 | below(16) << 6 | below(64));   // register operations
	case 1:
		return (uint16_t) (0x4400 | below(3) << 8 | below(256));   // with the high registers
	case 8:
		return (uint16_t) (below(3) ? below(0x4000) : 0x4700 | (below(256) & 0xf8));   // BX, BLX
	case 2:
		return (uint16_t) (0xd000 | below(14) << 8 | (below(4) ? below(12) : 253 - below(10)));   // conditional branches
	case 3:
		return (uint16_t) (0xc000 | below(2) << 11 | below(8) << 8 | below(256));   // LDMIA, STMIA
	case 4:
		return (uint16_t) (0xb400 | below(2) << 11 | below(256));   // PUSH, POP
	case 5:
	case 6:
		return (uint16_t) (0x5000 + below(0x5000));   // loads and stores
	case 7:
		return (uint16_t) (0xf000 | below(2) << 11 | below(16));   // the halves of BL
	default:
		return (uint16_t) below(0x4000);   // shifts, sums and constants
	}
}

static bool same(struct T3* const* t3, int program, int stretch, bool say) {
	for (int w = 1; w < WAYS; ++w) {
		const struct T3Cpu* const a = &t3[0]->cpu;
		const struct T3Cpu* const b = &t3[w]->cpu;
		if (memcmp(a->r, b->r, sizeof(a->r)) || memcmp(&t3[0]->cp, &t3[w]->cp, sizeof(t3[0]->cp)) || a->cpsr != b->cpsr || a->spsr != b->spsr || a->mode != b->mode || a->irqMasked != b->irqMasked || memcmp(a->prefetch, b->prefetch, sizeof(a->prefetch)) || t3[0]->instructions != t3[w]->instructions) {
			if (!say) {
				return false;
			}
			const struct T3Cpu* const c = &t3[WAYS - 1]->cpu;
			printf("program %d, stretch %d: not the same with PALM_JIT=%s. The registers with each of the ways:\n", program, stretch, ways[w]);
			for (int i = 0; i < 16; ++i) {
				printf("r%-2d %08x %08x %08x%s\n", i, (unsigned) a->r[i], (unsigned) t3[1]->cpu.r[i], (unsigned) c->r[i], a->r[i] != b->r[i] ? " *" : "");
			}
			printf("fault status %08x %08x %08x, address %08x %08x %08x\n", (unsigned) t3[0]->cp.faultStatus, (unsigned) t3[1]->cp.faultStatus, (unsigned) t3[2]->cp.faultStatus, (unsigned) t3[0]->cp.faultAddress, (unsigned) t3[1]->cp.faultAddress, (unsigned) t3[2]->cp.faultAddress);
			printf("cpsr %08x %08x %08x\n", (unsigned) a->cpsr, (unsigned) t3[1]->cpu.cpsr, (unsigned) c->cpsr);
			return false;
		}
	}
	return true;
}

static uint32_t control;   // as a program finds it

static void begin(struct T3* const* t3, bool flush, uint32_t at, const uint8_t* code, const uint32_t* regs, uint32_t cpsr) {
	for (int w = 0; w < WAYS; ++w) {
		struct T3* const t = t3[w];
		if (flush) {
			t3JitFlush(t);
		}
		if (t->cp.control != control) {   // (or what follows a program that turned translation on would only fault)
			t->cp.control = control;
			t3ForgetPages(t);
		}
		memcpy(t->ram + at, code, PROGRAM);
		if (t->codePages && t->codePages[at >> 12]) {
			t3JitWrote(t, at, PROGRAM);
		}
		memcpy(t->cpu.r, regs, 15 * sizeof(*regs));
		t->cpu.mode = cpsr & 0x1f;
		t->cpu.cpsr = cpsr;
		t->cpu.r[15] = RAM + at + (cpsr & PSR_T ? 2 : 4);
		t3Refetch(t);
	}
}

// The first instructions of a program that come out otherwise, one by one as the interpreter goes through them
static void narrow(struct T3* const* t3, uint32_t at, const uint8_t* code, const uint32_t* regs, uint32_t cpsr) {
	int count = 0;
	do {
		begin(t3, true, at, code, regs, cpsr);
		++count;
		for (int w = 0; w < WAYS; ++w) {
			t3CpuRun(t3[w], count);
		}
	} while (count < 400 && same(t3, 0, count, false));
	same(t3, 0, count, true);
	begin(t3, true, at, code, regs, cpsr);
	for (int i = 0; i < count; ++i) {
		const struct T3Cpu* const cpu = &t3[0]->cpu;
		bool const thumb = cpu->cpsr & PSR_T;
		printf("%08x %0*x cpsr %08x\n", (unsigned) (cpu->r[15] - (thumb ? 2 : 4)), thumb ? 4 : 8, (unsigned) cpu->prefetch[0], (unsigned) cpu->cpsr);
		t3CpuRun(t3[0], 1);
	}
}

// What ends a stretch early: a wait for an interrupt, sleep, and a new time for one of the timers, whose times are set to this
enum { NO_TIME = 0x5ca1ab1e };
static void settle(struct T3* t3) {
	t3->idle = t3->asleep = false;
	for (int i = 0; i < 4; ++i) {
		t3->chip.timerMatch[i] = NO_TIME;
	}
}
static bool ended(const struct T3* t3) {
	bool is = t3->idle || t3->asleep;
	for (int i = 0; i < 4; ++i) {
		is = is || t3->chip.timerMatch[i] != NO_TIME;
	}
	return is;
}

// Runs the interpreter, but no further than where one of the next two instructions, which it has fetched, isn't what memory has
// there: the program has changed it, which is for a flush to settle, and there is none here; or it wrote r15 in a way that the
// architecture leaves open, as with a load's moved base. (Where there is no memory t3Peek has 0.) One by one, so that what ends
// a stretch has to be looked for
static bool stepRuns(struct T3* t3, int32_t count) {
	for (int32_t i = 0; i < count && !ended(t3); ++i) {
		t3CpuRun(t3, 1);
		int const size = t3->cpu.cpsr & PSR_T ? 2 : 4;
		for (int k = 0; k < 2; ++k) {
			uint32_t const at = (t3->cpu.r[15] + (uint32_t) (k * size) - (uint32_t) size) & ~(uint32_t) (size - 1);
			if (t3->cpu.prefetch[k] != NO_CODE && t3Peek(t3, at, size) != t3->cpu.prefetch[k]) {
				return false;
			}
		}
	}
	return true;
}

int main(int argc, char** argv) {
	int const programs = argc > 1 ? atoi(argv[1]) : 6000;
	seed = argc > 2 ? (uint32_t) atoi(argv[2]) * 2654435761u | 1 : 1;
	uint8_t* const rom = calloc(1, T3_ROM_SIZE);
	struct T3* t3[WAYS];
	for (int w = 0; w < WAYS; ++w) {
		setenv("PALM_JIT", ways[w], 1);
		t3[w] = rom ? t3Create(rom, T3_ROM_SIZE) : NULL;
		if (!t3[w]) {
			puts("no memory");
			return 1;
		}
	}
	printf("%s\n", t3[1]->jit && t3[2]->jit ? "all three ways" : "not all ways are there");
	control = t3[0]->cp.control;
	uint8_t* const state = malloc(t3StateSize(t3[0]));
	if (!state) {
		puts("no memory");
		return 1;
	}
	int left = 0;
	for (int p = 0; p < programs; ++p) {
		bool const thumb = p & 1;
		uint8_t code[PROGRAM];
		for (int i = 0; i < PROGRAM; i += thumb ? 2 : 4) {
			uint32_t const it = thumb ? thumbInstruction() : armInstruction();
			memcpy(code + i, &it, thumb ? 2 : 4);
		}
		uint32_t regs[15];
		for (int i = 0; i < 15; ++i) {
			regs[i] = below(3) ? any() : below(64);
		}
		uint32_t const at = CODE + (uint32_t) p % 4096 * PROGRAM;
		for (int i = 8; i < 11; ++i) {
			regs[i] = RAM + (below(6) ? DATA + (below(4096) & ~3u) : at + (below(PROGRAM) & ~3u));
		}
		regs[13] = RAM + DATA + 0x2000 + (below(1024) & ~3u);
		if (thumb) {
			for (int i = 0; i < 4; ++i) {
				regs[i] = regs[8 + below(3)];
			}
		}
		uint32_t const cpsr = (any() & 0xf0000000u) | (p & 2 ? MODE_SYSTEM : MODE_USER) | PSR_I | PSR_F | (thumb ? PSR_T : 0);
		begin(t3, p % 4096 == 0, at, code, regs, cpsr);
		for (int s = 0; s < 6; ++s) {
			int32_t const count = 1 + (int32_t) below(60);
			for (int w = 0; w < WAYS; ++w) {
				settle(t3[w]);
			}
			if (!stepRuns(t3[0], count)) {
				++left;
				t3SaveState(t3[0], state);
				for (int w = 1; w < WAYS; ++w) {
					if (!t3LoadState(t3[w], state, t3StateSize(t3[0]))) {
						puts("a state didn't load");
						return 1;
					}
					t3JitFlush(t3[w]);
					t3[w]->instructions = t3[0]->instructions;
				}
				break;
			}
			for (int w = 1; w < WAYS; ++w) {
				t3CpuRun(t3[w], count);
				if (ended(t3[0])) {   // (compiled code counts a stretch that was cut short as a whole one)
					t3[w]->instructions = t3[0]->instructions;
				}
			}
			if (!same(t3, p, s, true)) {
				narrow(t3, at, code, regs, cpsr);
				return 1;
			}
		}
	}
	for (int w = 1; w < WAYS; ++w) {
		if (memcmp(t3[0]->ram, t3[w]->ram, T3_RAM_SIZE)) {
			printf("memory isn't the same with PALM_JIT=%s\n", ways[w]);
			return 1;
		}
	}
	printf("%d programs, all the same; %d of them left when what was already fetched wasn't what memory had\n", programs, left);
	for (int w = 0; w < WAYS; ++w) {
		t3Destroy(t3[w]);
	}
	free(state);
	free(rom);
	return 0;
}
