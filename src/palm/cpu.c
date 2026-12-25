/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The DragonBall's processor: a 68EC000 with all 32 of its address lines brought out (its chip selects compare the
// top ones), Arqulators' core on the Palm's bus.
#define M68K_FAULTS
#include "m68k.h"
#include "palm.h"

#include <setjmp.h>
#include <stdio.h>
#include <string.h>

static struct M68000 cpu;
static struct Palm* machine;
static jmp_buf faultJump;

#define m68k cpu
#define M68K_ADDRESS_MASK 0xffffffffu
#define M68K_IDLE(clocks) (machine->m.clock += (clocks))
#define M68K_WAIT(clocks) (machine->m.clock += (clocks))
#define M68K_READ(upper, lower, address, data) palmRead(machine, (address), (upper), (lower))
#define M68K_WRITE(upper, lower, address, data) palmWrite(machine, (address), (data), (upper), (lower))
#define M68K_LOCKABLE 1
#define M68K_ADDRESS_ERROR() longjmp(faultJump, 1)
#define M68K_SPLIT
#include "m68k.inc"

void palmCpuReset(void) {
	cpu.r.s = 1;
	cpu.r.t = 0;
	cpu.r.i = 7;
	cpu.r.stop = cpu.r.fault = cpu.r.faulting = cpu.r.halt = false;
	cpu.r.a[7] = (uint32_t) palmRead(machine, 0, 1, 1) << 16 | palmRead(machine, 2, 1, 1);
	cpu.r.pc = (uint32_t) palmRead(machine, 4, 1, 1) << 16 | palmRead(machine, 6, 1, 1);
	if (setjmp(faultJump)) {
		return;  // an odd reset vector: its address error is taken before the first instruction
	}
	m_prefetch();
	m_prefetch();
}

void palmCpuPower(struct Palm* palm) {
	machine = palm;
	memset(&cpu, 0, sizeof(cpu));
	m68kPower();
	palmCpuReset();
}

void palmCpuRun(void) {
	// An address error longjmps back here, its exception due before the next instruction
	setjmp(faultJump);
	while (machine->m.clock < machine->m.frameEnd) {
		if (cpu.r.stop || cpu.r.halt) {
			machine->m.clock = machine->m.frameEnd;   // (nothing can wake it yet)
		} else {
			m68kInstruction();
		}
	}
}

uint32_t palmCpuPc(void) { return cpu.r.pc - 4; }

void palmCpuShow(void) {
	for (int i = 0; i < 8; i++) {
		printf("d%d %08x%c", i, (unsigned) cpu.r.d[i], i == 7 ? '\n' : ' ');
	}
	for (int i = 0; i < 8; i++) {
		printf("a%d %08x%c", i, (unsigned) cpu.r.a[i], i == 7 ? '\n' : ' ');
	}
	printf("pc %08x sr %04x%s%s\n", (unsigned) palmCpuPc(), m_readSR(), cpu.r.stop ? " stopped" : "", cpu.r.halt ? " halted" : "");
}

size_t palmCpuStateSize(void) { return sizeof(cpu.r); }
void palmCpuStateSave(uint8_t* out) { memcpy(out, &cpu.r, sizeof(cpu.r)); }
void palmCpuStateLoad(const uint8_t* in) {
	memcpy(&cpu.r, in, sizeof(cpu.r));
	m68kLoaded();
}
