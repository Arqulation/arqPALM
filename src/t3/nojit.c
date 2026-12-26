/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#include "jit.h"

// For hosts no backend is written for: the interpreter runs everything

bool t3JitCreate(struct T3* t3) { return false; }
void t3JitDestroy(struct T3* t3) {}
int32_t t3JitRun(struct T3* t3) { return t3->left; }
void t3JitFlush(struct T3* t3) {}
void t3JitRemap(struct T3* t3) {}
void t3JitWrote(struct T3* t3, uint32_t offset, uint32_t size) {}
bool t3JitHolds(const struct T3* t3, uint32_t offset, uint32_t size) { return false; }
