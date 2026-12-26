/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The DragonBall by itself, without a system ROM: its registers are written as a program would, its clock is run, and what
// comes of it is held against what the MC68VZ328 User's Manual says (the section is named with each test).
#include "palm/dragonball.h"

#include <stdio.h>
#include <string.h>

enum { TICKS = 32768, CLOCKS = 506, SECOND = TICKS * CLOCKS };   // the crystal's in a second, and SYSCLK's to each after a reset

static struct DbState chip;
static uint64_t high, ticks;
static uint8_t portD;
static unsigned failed, checked;
static const char* part;

static uint8_t pins(void* context, enum DbPort port) { return port == DB_PORT_D ? portD : 0xff; }
static void port(void* context, enum DbPort which) {}
static uint16_t serial(void* context, uint16_t out, unsigned bits) { return (uint16_t) (out ^ 0x5a5a); }
static void mapped(void* context) {}
static void tick(void* context, uint32_t clocks, uint32_t of) { high += clocks; ticks++; }
static const struct DbBoard board = { .pins = pins, .driven = port, .spi2 = serial, .spi1 = serial, .mapped = mapped, .tick = tick };

static uint16_t rd(uint32_t at) { return dbRead(&chip, &board, at, true, true); }
static void wr(uint32_t at, uint16_t value) { dbWrite(&chip, &board, at, value, true, true); }
static void wrLow(uint32_t at, uint8_t value) { dbWrite(&chip, &board, at, value, false, true); }

static void run(uint64_t clocks) {
	uint64_t const end = chip.clock + clocks;
	while (chip.clock < end) {
		chip.clock = chip.next < end ? (chip.next > chip.clock ? chip.next : chip.clock) : end;
		dbRun(&chip, &board);
	}
}
static void seconds(unsigned n) { run((uint64_t) n * SECOND); }

static void is(const char* what, uint64_t got, uint64_t want) {
	checked++;
	if (got != want) {
		failed++;
		printf("%s: %s is %llx, not %llx\n", part, what, (unsigned long long) got, (unsigned long long) want);
	}
}

static void begin(const char* name) {
	part = name;
	portD = 0xff;
	memset(&chip, 0, sizeof(chip));
	dbReset(&chip, DB_VZ, true);
	dbPins(&chip, &board);
	wr(0xb0a, 0);   // the watchdog off: it is on after a reset
	high = ticks = 0;
}

static void clockTest(void) {
	begin("time of day (11.1.2)");
	wr(0xb00, 23 << 8 | 59);
	wr(0xb02, 58);
	wr(0xb1a, 511);
	seconds(1);
	is("the time", (uint32_t) rd(0xb00) << 16 | rd(0xb02), 0x173b003b);
	is("what has happened", rd(0xb0e) & 0x3f, 0x10);
	seconds(1);
	is("the time at midnight", (uint32_t) rd(0xb00) << 16 | rd(0xb02), 0);
	is("the day after the 511th", rd(0xb1a), 0);
	is("what has happened at midnight", rd(0xb0e) & 0x3b, 0x3b);   // (and a stopwatch at -1 says so every minute: 11.2.8)
	wr(0xb0e, 0x0010);
	is("what is left when 1HZ is cleared", rd(0xb0e) & 0x3b, 0x2b);
	wr(0xb0c, 0);
	seconds(2);
	is("the time with the clock off", rd(0xb02), 0);

	begin("alarm (11.2.3, 11.2.4)");
	wr(0x304, 0);
	wr(0x306, 0);
	wr(0xb00, 0);
	wr(0xb02, 0);
	wr(0xb1a, 7);
	wr(0xb04, 0);
	wr(0xb06, 3);
	wr(0xb1c, 8);
	wr(0xb10, 0x0004);
	seconds(5);
	is("the alarm on another day", rd(0xb0e) & 4, 0);
	is("the interrupt", chip.level, 0);
	wr(0xb02, 0);
	wr(0xb1c, 7);
	seconds(2);
	is("the alarm a second early", rd(0xb0e) & 4, 0);
	seconds(1);
	is("the alarm", rd(0xb0e) & 4, 4);
	is("the interrupt's level", chip.level, 4);
	is("the interrupt pending", rd(0x312), 0x10);
	wr(0xb0e, 4);
	is("the level once it is cleared", chip.level, 0);

	begin("stopwatch (11.2.9)");
	wr(0xb00, 0);
	wr(0xb02, 0);
	wrLow(0xb12, 2);
	seconds(120);
	is("the minutes left", rd(0xb12) & 0x3f, 0);
	is("its flag before it runs out", rd(0xb0e) & 1, 0);
	seconds(60);
	is("the minutes left after it ran out", rd(0xb12) & 0x3f, 0x3f);
	is("its flag", rd(0xb0e) & 1, 1);
	seconds(60);
	is("the minutes left after another", rd(0xb12) & 0x3f, 0x3f);

	begin("real-time interrupts (table 11-9)");
	unsigned count[8] = { 0 };
	for (unsigned i = 0; i < TICKS; i++) {
		run(CLOCKS);
		uint16_t const now = rd(0xb0e);
		wr(0xb0e, now);
		for (int bit = 0; bit < 8; bit++) {
			count[bit] += now >> (8 + bit) & 1;
		}
	}
	for (int bit = 0; bit < 8; bit++) {
		is("how often one comes in a second", count[bit], 4u << bit);
	}

	begin("watchdog (11.2.5)");
	wr(0xb0a, 3);
	seconds(1);
	is("it after a second", rd(0xb0a), 0x0103);
	wr(0xb0a, 3);
	seconds(1);
	is("it when it was written again", rd(0xb0a), 0x0103);
	seconds(1);
	is("its flag", rd(0xb0a) & 0x80, 0x80);
	is("a reset where an interrupt was chosen", chip.resetAsked, 0);
	wr(0xb0a, 0x83);
	is("its flag, cleared by a 1", rd(0xb0a), 3);
	wr(0xb0a, 1);
	seconds(2);
	is("a reset", chip.resetAsked, 1);
}

static void timerTest(void) {
	for (uint32_t t = 0x600; t < 0x620; t += 0x10) {
		begin(t == 0x600 ? "timer 1 (12.1.2)" : "timer 2 (12.1.2)");
		wr(0x314, 0x5555);
		wr(0x304, 0);
		wr(0x306, 0);
		wr(t + 2, 9);
		wr(t + 4, 100);
		wr(t, 0x0013);   // SYSCLK, its interrupt, on
		run(999);
		is("the counter just before", rd(t + 8), 99);
		is("its flag just before", rd(t + 10), 0);
		run(1);
		is("the counter at the compare value", rd(t + 8), 0);
		is("the interrupt's level", chip.level, t == 0x600 ? 6 : 5);
		wr(t + 10, 0);
		is("its flag, cleared without being read", rd(t + 10), 1);
		wr(t + 10, 0);
		is("its flag, cleared", rd(t + 10), 0);
		is("the level", chip.level, 0);
		run(1000);
		is("its flag, a period later", rd(t + 10), 1);

		wr(t, 0);
		wr(t, 0x0105);   // SYSCLK / 16, free-running
		run(160 * 150);
		is("the free-running counter", rd(t + 8), 150);
		is("nothing to interrupt with", chip.level, 0);

		wr(t, 0);
		is("the counter when it is off", rd(t + 8), 0);
		wr(t + 2, 0);
		wr(t + 4, 0xffff);
		wr(t, 0x0109);   // the crystal
		run(1234 * CLOCKS);
		is("the counter of the crystal's ticks", rd(t + 8), 1234);
	}
}

static void soundTest(void) {
	static const uint8_t repeats[4] = { 1, 2, 4, 8 };
	begin("pulse-width modulator 1 (15.3)");
	wr(0x304, 0);
	wr(0x306, 0);
	for (unsigned r = 0; r < 4; r++) {
		wr(0x500, 0);
		dbWrite(&chip, &board, 0x504, 0x6200, true, false);   // 98 + 2
		wr(0x500, (uint16_t) (0x0050 | r << 2));
		run(200 * repeats[r]);   // (what was in it from before)
		wr(0x502, 0x1932);
		wr(0x502, 0x4b00);
		is("its interrupt with a full FIFO", chip.level, 0);
		run(200 * repeats[r] * 2 + 200);
		is("its interrupt's level with a FIFO that wants more", chip.level, 6);
	}
	begin("pulse-width modulator 1's output (15.3.3)");
	dbWrite(&chip, &board, 0x504, 0x6200, true, false);
	wr(0x500, 0x0010);
	wr(0x502, 0x1919);   // high for 25 of every 100
	run(SECOND / 100);
	high = ticks = 0;
	run((uint64_t) CLOCKS * 1000);
	is("a quarter of the time, to within a period", high > 126500 - 200 && high < 126500 + 200, 1);
	wr(0x500, 0);
	run(CLOCKS);
	high = 0;
	run(CLOCKS * 10);
	is("its output when it is off", high, 0);
}

static void sleepTest(void) {
	begin("sleep (4.5)");
	wr(0x304, 0);
	wr(0x306, 0);
	wr(0x602, 0);
	wr(0x604, 0xffff);
	wr(0x600, 0x0103);
	wr(0xb00, 0);
	wr(0xb02, 0);
	wr(0xb06, 2);
	wr(0xb1c, rd(0xb1a));
	wr(0xb10, 4);
	wr(0x200, rd(0x200) | 8);
	run(CLOCKS * 2);
	is("the PLL", chip.asleep, 1);
	uint16_t const count = rd(0x608);
	seconds(1);
	is("SYSCLK's timer, asleep", rd(0x608), count);
	is("the time, asleep", rd(0xb02), 1);
	seconds(1);
	is("on its way back at the alarm", chip.asleep, 2);
	run(CLOCKS * 96);
	is("awake at the alarm", chip.asleep, 0);
	is("the PLL's bit", rd(0x200) & 8, 0);
}

static void serialTest(void) {
	begin("serial unit 2 (13.4)");
	wr(0x304, 0);
	wr(0x306, 0);
	wr(0x802, 0x4240);   // SYSCLK / 16, its interrupt, 1 bit
	wr(0x802, 0x424f);
	wr(0x800, 0x1234);
	wr(0x802, 0x434f);
	run(16 * 16 - 1);
	is("it is at work", rd(0x802) & 0x0180, 0x0100);
	run(1);
	is("it is done", rd(0x802) & 0x0180, 0x0080);
	is("what came in", rd(0x800), 0x1234 ^ 0x5a5a);
	is("the interrupt's level", chip.level, 4);

	begin("UARTs with nothing on them (14.4)");
	for (uint32_t u = 0x900; u < 0x920; u += 0x10) {
		wr(u, 0xe000);
		is("nothing came in", rd(u + 4) & 0xe000, 0);
		is("there is room to send", rd(u + 6) & 0xe000, 0xe000);
		wrLow(u + 6, 0x55);
		is("there still is", rd(u + 6) & 0xe000, 0xe000);
	}
}

static void portTest(void) {
	begin("port D's interrupts (10.4.5)");
	wr(0x304, 0);
	wr(0x306, 0);
	wr(0x418, 0x0000);   // all inputs
	wr(0x41c, 0x0f01);   // asked for by a 0, pin 0 only
	wr(0x41e, 0x0000);   // by its level
	is("the level at rest", chip.level, 0);
	portD = 0xfe;
	dbPins(&chip, &board);
	is("the level with pin 0 held", chip.level, 4);
	is("which it is", rd(0x312), 0x0100);
	portD = 0xff;
	dbPins(&chip, &board);
	is("the level once it is let go", chip.level, 0);
	wr(0x41e, 0x0001);   // by its edge
	portD = 0xfe;
	dbPins(&chip, &board);
	portD = 0xff;
	dbPins(&chip, &board);
	is("the level after an edge", chip.level, 4);
	wrLow(0x418, 1);
	is("the level once a 1 is written to the pin", chip.level, 0);
}

static void screenTest(void) {
	static const uint8_t ram[64] = { [2] = 0x1b, 0xe4, [10] = 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef };
	uint32_t out[16];
	begin("screen controller (8.3)");
	wr(0xa08, 16);
	wr(0xa0a, 0);
	wr(0xa00, 0);
	wr(0xa02, 2);
	wrLow(0xa04, 4);
	wrLow(0xa32, 0x73);
	wrLow(0xa26, 0x80);
	dbWrite(&chip, &board, 0xa20, 0x0100, true, true);   // 2 bits a dot
	dbDraw(&chip, ram, sizeof(ram), out, 16, 1, 16);
	is("0, 1, 2 and 3 get darker", out[0] > out[1] && out[1] > out[2] && out[2] > out[3], 1);
	is("the second byte's four are the first's turned round", out[4] == out[3] && out[5] == out[2] && out[6] == out[1] && out[7] == out[0], 1);
	uint32_t const white = out[0], black = out[3];
	dbWrite(&chip, &board, 0xa20, 0x0000, true, true);   // 1 bit
	dbDraw(&chip, ram, sizeof(ram), out, 16, 1, 16);
	is("a 0 is white and a 1 black", out[0] == white && out[2] == white && out[3] == black && out[4] == black, 1);
	dbWrite(&chip, &board, 0xa20, 0x0001, true, true);
	dbDraw(&chip, ram, sizeof(ram), out, 16, 1, 16);
	is("turned round by LPOLCF", out[0] == black && out[3] == white, 1);
	dbWrite(&chip, &board, 0xa20, 0x0200, true, true);   // 4 bits
	wr(0xa02, 10);
	dbDraw(&chip, ram, sizeof(ram), out, 16, 1, 16);
	bool darker = true;
	for (int i = 1; i < 16; i++) {
		darker &= out[i] < out[i - 1];
	}
	is("sixteen greys, each darker than the last", darker, 1);
}

static void memoryTest(void) {
	begin("address multiplexer (7.3.1)");
	wr(0xc00, 0x0f00);
	is("set for a chip of 128 Mbit all its lines are there", dbDramLines(&chip) & 0xfffffe, 0xfffffe);
	is("and no 24th", dbDramLines(&chip) >> 24, 0);
	wr(0xc00, 0x4020);
	is("set for one of 64 Mbit line 22 isn't", dbDramLines(&chip) & 0xfffffe & ~0x200u, 0xbffffe & ~0x200u);
}

int main(void) {
	clockTest();
	timerTest();
	soundTest();
	sleepTest();
	serialTest();
	portTest();
	screenTest();
	memoryTest();
	printf("%u of %u right\n", checked - failed, checked);
	return failed != 0;
}
