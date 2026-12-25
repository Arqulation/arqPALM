/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_S1D13706_H
#define ARQ_PALM_S1D13706_H

// Epson's S1D13706 (SED1376), the colour machines' screen controller, with 80 KB of its own memory. Written from its
// Hardware Functional Specification. On a big-endian bus, as here, an even address is the upper byte.

#include <stdbool.h>
#include <stdint.h>

enum { S1D_MEMORY = 80 << 10, S1D_SELECT = 0x20000 /* the address line between its registers and its memory */ };

struct S1dState {
	uint8_t r[0x100];
	uint8_t lut[256][3];   // red, green, blue, as written: 6 bits, at the top
	uint8_t memory[S1D_MEMORY];
};

void s1dReset(struct S1dState* s);
uint8_t s1dReadRegister(const struct S1dState* s, uint8_t at, bool blanking);
void s1dWriteRegister(struct S1dState* s, uint8_t at, uint8_t data);
// The picture, XRGB8888
void s1dDraw(const struct S1dState* s, uint32_t* out, int width, int height, int pitch);

#endif
