/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_DRAGONBALL_H
#define ARQ_PALM_DRAGONBALL_H

// The DragonBall VZ (Motorola's MC68VZ328): what is on the chip around its 68000. Written from the MC68VZ328 User's
// Manual, its addendum and its list of errata. The DragonBall EZ (MC68EZ328, from its own manual) is the same chip with
// less on it: one timer, one UART, one sound output and one serial unit for its peripherals, each where the VZ has them.
// The first DragonBall (MC68328, from its own manual too) has the same crystal, sleep, ports and serial unit, and its own
// chip selects, interrupts, sound output and greys.
//
// Two clocks run it. CLK32 is the 32.768 kHz crystal, always there: the time of day, the real-time interrupts and the
// watchdog count its ticks. SYSCLK is made from it by the PLL, a whole number of clocks to a tick, and stops while the
// chip sleeps: the processor, the serial units and the sound go by that one.

#include <stdbool.h>
#include <stdint.h>

enum { DB_REGISTERS = 0x1000 };
enum DbChip { DB_VZ, DB_EZ, DB_FIRST };

// The ports, in the order of their registers
enum DbPort { DB_PORT_A, DB_PORT_B, DB_PORT_C, DB_PORT_D, DB_PORT_E, DB_PORT_F, DB_PORT_G, DB_PORT_J, DB_PORT_K, DB_PORT_M, DB_PORTS };

struct DbTimer {
	uint64_t at;       // up to when it has counted, in its source's clocks
	uint32_t residue;  // of those, since its last count
	uint16_t count;
	uint8_t status, looked;   // bit 0 a compare, bit 1 a capture; and which the program has read
};

struct DbState {
	uint8_t chip;
	uint8_t r[DB_REGISTERS];   // the registers, as they were written, big-endian
	uint64_t clock;       // clocks since power-on, at SYSCLK's rate even while that is stopped
	uint64_t slept;       // of those, how many it was stopped for
	uint64_t tickAt;      // when the crystal next ticks
	uint64_t next;        // when something next happens
	uint32_t tick;        // ticks since power-on
	uint32_t tickClocks;  // clocks to a tick
	uint32_t second;      // ticks into the second
	uint64_t sleepAt;     // the PLL told to stop: when it does (0: it wasn't); once asleep, up to when that is in slept
	uint8_t asleep;       // 1 the PLL is off, 2 it is on its way back
	uint8_t wakeTicks;
	uint8_t burst;        // the power control's place in its 31 ticks
	uint8_t cpuOff;       // the processor has no clock
	uint8_t level;        // the interrupt asked of the processor
	uint8_t vectorSet;
	uint8_t resetAsked;   // the watchdog ran out
	uint8_t pins[DB_PORTS];   // what the board drove onto each port, last looked at
	uint32_t edges;       // external interrupts caught by their edge, by their bits in ISR
	struct DbTimer timer[2];
	uint64_t spi2At;      // when its exchange ends (0: none)
	uint16_t spi2In;
	uint64_t spi1At;
	uint16_t spi1Rx[8], spi1Tx[8];
	uint8_t spi1RxCount, spi1TxCount;
	// Pulse-width modulator 1
	uint64_t pwmAt;       // when its period ends (0: it is off)
	uint64_t pwmFrom;     // up to when the sound was made
	uint64_t pwmFall;     // when its output falls in this period
	uint8_t fifo[5], fifoCount, pwmSample, pwmRepeat;
	uint8_t pwmIrq;
	uint32_t high;        // clocks its output was high, in this tick
};

// The machine around it
struct DbBoard {
	void* context;
	uint8_t (*pins)(void* context, enum DbPort port);   // what the board drives onto a port's inputs (1 where nothing does)
	void (*driven)(void* context, enum DbPort port);    // a port's outputs may have changed
	uint16_t (*spi2)(void* context, uint16_t out, unsigned bits);
	uint16_t (*spi1)(void* context, uint16_t out, unsigned bits);
	void (*mapped)(void* context);                      // the chip selects changed
	void (*tick)(void* context, uint32_t high, uint32_t clocks);   // a tick of the crystal; how long the sound output was high in it
};

// A chip select's window: what it answers to, and the clocks it adds to each access
struct DbWindow { uint32_t base, size; uint8_t wait; bool on, readOnly; };
struct DbMap { struct DbWindow a[2], b[2], c[2], d[2]; bool bootEverywhere; };

void dbReset(struct DbState* s, enum DbChip chip, bool power);
// What its own screen controller shows of the memory, for a panel of greys
void dbDraw(const struct DbState* s, const uint8_t* ram, uint32_t ramSize, uint32_t* out, unsigned width, unsigned height, unsigned pitch);
// The clock, which goes on while the rest is off: hours, minutes, seconds as the chip has them, and its count of days
void dbClockGet(const struct DbState* s, uint8_t clock[6]);
// ... as it is this many seconds later
void dbClockSet(struct DbState* s, const uint8_t clock[6], uint64_t later);
uint16_t dbRead(struct DbState* s, const struct DbBoard* board, uint32_t offset, bool upper, bool lower);
void dbWrite(struct DbState* s, const struct DbBoard* board, uint32_t offset, uint16_t data, bool upper, bool lower);
// Everything due by now
void dbRun(struct DbState* s, const struct DbBoard* board);
// The board's inputs may have changed
void dbPins(struct DbState* s, const struct DbBoard* board);
// A port's outputs as the board sees them: 1 where it isn't driven
uint8_t dbOutputs(const struct DbState* s, enum DbPort port);
// Those it drives high itself
uint8_t dbHighs(const struct DbState*, enum DbPort);
uint8_t dbVector(const struct DbState* s);
struct DbMap dbMap(const struct DbState* s);
// The address lines its DRAM controller hands to a chip of 16 MB, a bit for each
uint32_t dbDramLines(const struct DbState* s);
// A state that was loaded, which may be a made-up one: put in range
void dbLoaded(struct DbState* s);

#endif
