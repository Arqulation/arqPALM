/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#ifndef ARQ_PALM_T3_JIT_H
#define ARQ_PALM_T3_JIT_H

#include "t3.h"

// The recompiler, laid out as arqGBA's: blocks of instructions compiled once, linked to one another, and dropped when the
// memory they came from is written. It does what the interpreter (cpu.c) does, instruction for instruction: whatever isn't
// plain memory and registers (the chip, faults, changes of mode, writes to code) it leaves to that, one instruction at a time

// False without one: no memory, or PALM_JIT=step in the environment, for the interpreter alone. With PALM_JIT=0 blocks are
// operations for C to run, as on a host no code can be made for
bool t3JitCreate(struct T3*);
void t3JitDestroy(struct T3*);
// Runs compiled code from r15 on for up to t3->left instructions, counting them; returns how many the interpreter is to run
// before it is worth asking again
int32_t t3JitRun(struct T3*);
// Drops everything compiled
void t3JitFlush(struct T3*);
// The memory map may have changed: what was compiled stays if its code is still where it was
void t3JitRemap(struct T3*);
// Bytes of RAM in a page with compiled code (t3->codePages) changed
void t3JitWrote(struct T3*, uint32_t offset, uint32_t size);
// Whether any of them were compiled
bool t3JitHolds(const struct T3*, uint32_t offset, uint32_t size);

#endif
