/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_SED1375_H
#define ARQ_PALM_SED1375_H

// Epson's SED1375, the Palm IIIc's screen controller: the S1D13706's forerunner, with as much memory, 32 registers at
// the end of its 128 KB and 4 bits for each of a colour's parts

#include "s1d13706.h"

enum { SED_SIZE = 0x20000, SED_REGISTERS = SED_SIZE - 0x20 };

void sedReset(struct S1dState* s);
uint8_t sedRead(struct S1dState* s, uint32_t at, bool blanking);
void sedWrite(struct S1dState* s, uint32_t at, uint8_t data);
// The picture, XRGB8888
void sedDraw(const struct S1dState* s, uint32_t* out, int width, int height, int pitch);

#endif
