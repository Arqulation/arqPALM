/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_MEDIAQ_H
#define ARQ_PALM_MEDIAQ_H

// MediaQ's screen controller of the Palm m130: 256 KB of memory, registers of 32 bits, and an engine that fills, copies and
// draws lines. There is no document of it here: this is what the m130's own system does with it, and no more.

#include <stdbool.h>
#include <stdint.h>

enum { MQ_MEMORY = 0x40000, MQ_REGISTERS = 0x2000, MQ_WINDOW = MQ_MEMORY + MQ_REGISTERS, MQ_SIZE = MQ_WINDOW + 16 };

// All of these have it as MQ_SIZE bytes: the memory as the processor has it, the registers low byte first, and how far the
// engine is with what the processor hands it. Cleared but for the memory, it is as after a reset.
uint16_t mqRead(const uint8_t* mq, uint32_t at);
void mqWrite(uint8_t* mq, uint32_t at, uint16_t data, bool upper, bool lower);

// The picture, XRGB8888
void mqDraw(const uint8_t* mq, uint32_t* out, int width, int height, int pitch);

#endif
