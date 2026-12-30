/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "../jit-compile.h"

#include <stddef.h>
#include <string.h>

// For hosts where no code can be made: blocks become rows of small operations that C runs, Arqulators' for every ARM recompiler

typedef const struct T3Page (*PageRows)[2];

static inline int coreNow(const struct T3* t3) { return (t3->cpu.cpsr & 0x1f) != MODE_USER; }

#define OPS_NAME(x) ops##x
#define OPS_MACHINE struct T3
#define OPS_JIT struct T3Jit
#define OPS_CPU_TYPE struct T3Cpu
#define OPS_CPU(t3) (&(t3)->cpu)
#define OPS_CORES 2
#define OPS_CORE(t3) coreNow(t3)
#define OPS_PAGE struct T3Page
#define OPS_ROW PageRows
#define OPS_ROWS(t3) ((t3)->pages->page[coreNow(t3)])
#define OPS_PLACE(rows, at, write) (&(rows)[(at) >> 12 & (T3_TLB - 1)][write])
#define OPS_LOAD t3JitLoad
#define OPS_STORE t3JitStore
#define OPS_PROBE t3JitProbe
#define OPS_SYSTEM t3JitSystem
#include "ops-backend.inc"
