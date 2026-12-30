/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Headless runner: palmrun <system ROM> <frames> [picture.ppm]
// Runs a Palm for a number of frames and prints a line: the CRC-32s of the last picture, of every picture, the
// sound and the memory, and the processor's PC. In the environment:
//   SEEN=n      the first n different accesses to registers, or to an address nothing answers, and where the program was;
//   SEENFROM=n  from frame n on
//   CPU=1       the processor's registers, at the end
//   DUMP=file   the memory, at the end
//   INPUT="300+b4 310-b4 400+p80,90 420-p"  buttons (their bits, in hexadecimal) and the stylus, pressed and let go,
//               and at which frame
//   PEEK="253,1 *16c+a,18"  memory to print after each frame that changed it: address,bytes, or an offset from the
//               address held at *address (all in hexadecimal); up to eight
//   GAME=file   a .prc, a .pdb or a .zip of them, put in and started before the first frame
//   DATA=file   another file of the same game
//   TIME=n      what its clock is set to with a game: seconds since the start of 1904
//   CALLS=n     the first n calls the program itself makes of the system: the tick, the call, where from, and the words
//               on the stack (from frame CALLSFROM on; a run of the same call from the same place once)
//   KEEP=file   its memory: gone on from when it is there, and written at the end, once the program was left
//   LATER=n     how many seconds have passed since
//   SPEED=1     how long a frame took: all of them, and in the longest second
//   STATES=1    saves and loads a state every 10 frames, through a machine filled with other bytes
#include "palm/keep.h"
#include "palm/palm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

static struct Palm palm;
static long seenLeft;
static uint32_t seenBefore[1 << 16];

static long callsLeft;
static uint32_t lastCall;

enum { CALLS_STUB = 0xd0, NOTHING = PALM_WINDOW + PALM_WINDOW_SIZE };   // the first is among the vectors the 68000 keeps for later

static uint16_t ramWord(uint32_t at) { return (uint16_t) palmRead(&palm, at, true, true); }

static bool alerts;
static uint32_t lastText;

// What the system tells the user: a fatal alert's text, or what a program puts into an alert of its own
static void tell(uint16_t number, uint32_t sp) {
	enum { FATAL = 0xa084, ALERT = 0xa192, CUSTOM = 0xa194 };
	if (number != FATAL && number != ALERT && number != CUSTOM) {
		return;
	}
	uint32_t const first = (uint32_t) ramWord(sp + 6) << 16 | ramWord(sp + 8);
	if ((first ^ sp) == lastText) {
		return;   // (the vector is read a word at a time)
	}
	lastText = first ^ sp;
	printf(number == FATAL ? "FATAL" : "ALERT %u", ramWord(sp + 6));
	for (uint32_t at = sp + 6 + (number == FATAL ? 0 : 2); number != ALERT && at < sp + 6 + (number == FATAL ? 4 : 14); at += 4) {
		uint32_t text = (uint32_t) ramWord(at) << 16 | ramWord(at + 2);
		printf(" \"");
		for (int i = 0; text && i < 120; i++, text++) {
			uint8_t const c = (uint8_t) (palmRead(&palm, text & ~1u, true, true) >> (text & 1 ? 0 : 8));
			if (!c) {
				break;
			}
			putchar(c < 32 || c > 126 || c == '|' ? ' ' : c);
		}
		putchar('"');
	}
	putchar('\n');
}

static void called(void) {
	uint32_t const sp = palmCpuStack(), from = (uint32_t) ramWord(sp + 2) << 16 | ramWord(sp + 4);
	if (alerts) {
		tell((uint16_t) palmRead(&palm, from, true, true), sp);
	}
	if (from - palmModels[palm.model].rom < palmModels[palm.model].romSize || callsLeft <= 0) {
		return;
	}
	uint16_t const number = (uint16_t) palmRead(&palm, from, true, true);
	if ((from ^ (uint32_t) number << 12) == lastCall) {
		return;
	}
	lastCall = from ^ (uint32_t) number << 12;
	callsLeft--;
	printf("%llu call %04x from %06x:", (unsigned long long) palm.m.db.tick, number, (unsigned) from - 2);
	for (int i = 0; i < 10; i++) {
		printf(" %04x", ramWord(sp + 6 + 2 * (uint32_t) i));
	}
	putchar('\n');
}

// The vector of trap #15 leads over a few words that read an address nothing answers, which is told
static void watchCalls(void) {
	uint8_t* const v = palm.ram + 15 * 4 + 0x80;
	uint8_t const stub[8] = { 0x4a, 0x79, NOTHING >> 24, (NOTHING >> 16) & 0xff, (NOTHING >> 8) & 0xff, NOTHING & 0xff, 0x4e, 0xf9 };
	memcpy(palm.ram + CALLS_STUB, stub, 8);
	memcpy(palm.ram + CALLS_STUB + 8, v, 4);
	memcpy(v, (uint8_t[4]) { 0, 0, 0, CALLS_STUB }, 4);
}

static void seen(uint32_t address, uint16_t data, bool upper, bool lower, bool write) {
	if (address == NOTHING) {
		called();
		return;
	}
	// (Each once: the same place doing the same again is a loop)
	uint32_t const what = (palmCpuPc() * 31 + address) * 0x9e3779b1u ^ data * 0x85ebca6bu ^ write;
	if (seenLeft <= 0 || seenBefore[what >> 16] == what) {
		return;
	}
	seenBefore[what >> 16] = what;
	if (seenLeft-- > 0) {
		printf("%08x %s %08x%s ", (unsigned) palmCpuPc(), write ? "write" : "read ", (unsigned) address + !upper, upper && lower ? ".w" : ".b");
		printf(upper && lower ? "%04x\n" : "%02x\n", upper && lower ? data : upper ? data >> 8 : data & 0xff);
	}
}

static void giveInput(const char* p, int frame) {
	int at, used;
	char sign, what;
	while (p && sscanf(p, " %d%c%c%n", &at, &sign, &what, &used) == 3) {
		p += used;
		int x = 0, y = 0;
		if (what == 'b') {
			sscanf(p, "%x%n", (unsigned*) &x, &used);
			p += used;
		} else if (sign == '+' && sscanf(p, "%d,%d%n", &x, &y, &used) == 2) {
			p += used;
		}
		if (at != frame) {
			continue;
		}
		if (what == 'b') {
			palm.input.buttons = (uint8_t) (sign == '+' ? palm.input.buttons | x : palm.input.buttons & ~x);
		} else {
			palm.input.pen = sign == '+';
			if (palm.input.pen) {
				palm.input.penX = (int16_t) x;
				palm.input.penY = (int16_t) y;
			}
		}
	}
}

static uint8_t ramByte(uint32_t address) {
	return address < palmModels[palm.model].ramSize ? palmRead(&palm, address & ~1u, true, true) >> (address & 1 ? 0 : 8) & 0xff : 0;
}

// The system's calls being made, by the addresses on the stack they return to: the innermost first
static void showCalls(void) {
	uint32_t const top = palmCpuStack();
	for (uint32_t at = top; at < top + 0x400 && at + 4 < palmModels[palm.model].ramSize; at += 2) {
		uint32_t back = 0;
		for (uint32_t i = 0; i < 4; i++) {
			back = back << 8 | ramByte(at + i);
		}
		uint32_t const rom = palmModels[palm.model].rom, where = back - 4;
		if ((back & 1) || back < 0x100 || (back >= palmModels[palm.model].ramSize && back - rom >= PALM_ROM_SIZE)) {
			continue;
		}
		if (palmRead(&palm, where, true, true) == 0x4e4f) {
			printf("called %04x from %08x\n", palmRead(&palm, where + 2, true, true), (unsigned) where);
		}
	}
}

static void peek(const char* p, int frame) {
	static uint32_t before[8];
	for (int n = 0, used; n < 8 && p && *p; n++) {
		unsigned at, offset = 0, bytes;
		bool const pointer = *p == '*';
		if ((pointer ? sscanf(p, "*%x+%x,%x %n", &at, &offset, &bytes, &used) != 3 : sscanf(p, "%x,%x %n", &at, &bytes, &used) != 2)) {
			return;
		}
		p += used;
		if (pointer) {
			at = ((uint32_t) ramByte(at) << 24 | (uint32_t) ramByte(at + 1) << 16 | (uint32_t) ramByte(at + 2) << 8 | ramByte(at + 3)) + offset;
		}
		uint32_t sum = 1;
		for (unsigned i = 0; i < bytes; i++) {
			sum = sum * 0x01000193u ^ ramByte(at + i);
		}
		if (sum != before[n]) {
			before[n] = sum;
			printf("%d: %06x", frame, at);
			for (unsigned i = 0; i < bytes; i++) {
				printf("%s%02x", i & 1 ? "" : " ", ramByte(at + i));
			}
			putchar('\n');
		}
	}
}

int main(int argc, char** argv) {
	if (argc < 3) {
		fprintf(stderr, "palmrun <system ROM> <frames> [picture.ppm]\n");
		return 2;
	}
	static uint8_t file[PALM_ROM_SIZE + 1];
	FILE* f = fopen(argv[1], "rb");
	size_t const size = f ? fread(file, 1, sizeof(file), f) : 0;
	if (f) {
		fclose(f);
	}
	if (!palmSetRom(&palm, file, size)) {
		fprintf(stderr, "not a system ROM it knows\n");
		return 1;
	}
	if (getenv("SEEN")) {
		seenLeft = atol(getenv("SEEN"));
	}
	palmPower(&palm);
	if (getenv("GAME") && (f = fopen(getenv("GAME"), "rb"))) {
		static uint8_t game[64 << 20];
		size_t const gameSize = fread(game, 1, sizeof(game), f);
		fclose(f);
		static struct PalmFiles files;
		bool const some = palmFilesRead(&files, game, gameSize);
		if (getenv("DATA") && (f = fopen(getenv("DATA"), "rb"))) {
			size_t const more = fread(game, 1, sizeof(game), f);
			fclose(f);
			palmFilesAdd(&files, game, more);
		}
		palm.time = getenv("TIME") ? (uint32_t) strtoul(getenv("TIME"), NULL, 0) : 0;
		palmDiskOpen(&palm.card, files.card, files.cardSize);   // (its files stay, for the card)
		size_t kept = 0;
		static uint8_t memory[32 << 20];
		if (getenv("KEEP") && (f = fopen(getenv("KEEP"), "rb"))) {
			kept = fread(memory, 1, sizeof(memory), f);
			fclose(f);
		}
		bool const resumed = kept && palmKeepRead(&palm, memory, kept, 1000 + (uint64_t) (getenv("LATER") ? atoll(getenv("LATER")) : 0));
		if (kept) {
			printf("memory of %zu bytes %s\n", kept, resumed ? "gone on from" : "refused");
		}
		int const refused = resumed ? palmStart(&palm, &files) : some ? palmInstall(&palm, &files) : -2;
		printf("%d databases, program %d, refused %d, tick %llu\n", files.count, files.program, refused, (unsigned long long) palm.m.db.tick);
		palmInsert(&palm, true);
	}
	uint8_t* const state = malloc(palmStateSize(&palm));
	uLong pictures = crc32(0, NULL, 0), sound = pictures, last = 0;
	int const frames = atoi(argv[2]);
	double all = 0, second = 0, longest = 0;
	int slowest = 0;
	for (int frame = 0; frame < frames; frame++) {
		giveInput(getenv("INPUT"), frame);
		if (seenLeft > 0 && frame == (getenv("SEENFROM") ? atoi(getenv("SEENFROM")) : 0)) {
			palm.seen = seen;
		}
		if (getenv("ALERTS") && frame == 0) {
			alerts = true;
			palm.seen = seen;
			watchCalls();
		}
		if (getenv("CALLS") && frame == (getenv("CALLSFROM") ? atoi(getenv("CALLSFROM")) : 0)) {
			callsLeft = atol(getenv("CALLS"));
			watchCalls();
			palm.seen = seen;
		}
		if (getenv("STATES") && frame % 10 == 9) {
			palmSaveState(&palm, state);
			memset(&palm.m, 0xa5, sizeof(palm.m));
			memset(palm.ram, 0xa5, sizeof(palm.ram));
			if (!palmLoadState(&palm, state, palmStateSize(&palm))) {
				printf("state refused\n");
				return 1;
			}
		}
		if (getenv("QUICK")) {   // as with preemptive frames: that many states kept, the oldest gone back to and run up to now
			static uint8_t* kept[8];
			static struct PalmInput given[8];
			static uint8_t* whole;
			int const n = atoi(getenv("QUICK")) & 7;
			struct PalmInput const input = palm.input;
			whole = whole ? whole : malloc(palmStateSize(&palm));
			if (frame >= n && frame % 3 == 0) {
				for (int back = n; back > 0; back--) {
					int const slot = (frame - back) % n;
					if (back == n && !palmLoadState(&palm, kept[slot], palmStateSize(&palm))) {
						printf("quick state refused\n");
						return 1;
					}
					palm.input = given[slot];
					palmSaveQuick(&palm, kept[slot]);
					palmRunFrame(&palm);
				}
				palm.input = input;
			}
			int const slot = frame % n;
			kept[slot] = kept[slot] ? kept[slot] : malloc(palmStateSize(&palm));
			given[slot] = input;
			palmSaveQuick(&palm, kept[slot]);
			// It has all of the memory, whatever was left as it was
			palmSaveState(&palm, whole);
			size_t const from = 16, length = palmStateSize(&palm) - 20;
			if (memcmp(whole + from, kept[slot] + from, length)) {
				printf("QUICK STATE DIFFERS at frame %d\n", frame);
				return 1;
			}
		}
		struct timespec from, to;
		clock_gettime(CLOCK_MONOTONIC, &from);
		palmRunFrame(&palm);
		clock_gettime(CLOCK_MONOTONIC, &to);
		double const took = (double) (to.tv_sec - from.tv_sec) * 1e3 + (double) (to.tv_nsec - from.tv_nsec) / 1e6;
		all += took;
		second = frame % 60 ? second + took : took;
		if (second > longest) {
			longest = second;
			slowest = frame / 60;
		}
		peek(getenv("PEEK"), frame);
		last = crc32(crc32(0, NULL, 0), (const Bytef*) palm.picture, sizeof(palm.picture));
		pictures = crc32(pictures, (const Bytef*) &last, sizeof(last));
		sound = crc32(sound, (const Bytef*) palm.samples, sizeof(palm.samples));
	}
	if (getenv("SPEED")) {
		printf("took %.2f ms a frame, %.2f in second %d\n", all / (frames ? frames : 1), longest / 60, slowest);
	}
	if (getenv("CPU")) {
		palmCpuShow();
		printf("CSC %04x CSD %04x DRAMMC %04x\n", palmRead(&palm, 0xfffff114, true, true), palmRead(&palm, 0xfffff116, true, true),
			palmRead(&palm, 0xfffffc00, true, true));
		showCalls();
	}
	if (palm.wantsGrey) {
		printf("it draws on a grey machine's screen\n");
	}
	uint32_t const ramSize = palmModels[palm.model].ramSize;
	if (getenv("DUMP") && (f = fopen(getenv("DUMP"), "wb"))) {
		fwrite(palm.ram, 1, ramSize, f);
		fclose(f);
	}
	printf("%s picture %08lx all %08lx sound %08lx memory %08lx pc %08x\n", palmModels[palm.model].key, last, pictures, sound,
		crc32(crc32(0, NULL, 0), palm.ram, ramSize), (unsigned) palmCpuPc());
	if (argc > 3 && (f = fopen(argv[3], "wb"))) {
		fprintf(f, "P6\n%d %d\n255\n", PALM_WIDTH, PALM_HEIGHT + PALM_SILK);
		for (int i = 0; i < PALM_WIDTH * (PALM_HEIGHT + PALM_SILK); i++) {
			uint32_t const c = palm.picture[i];
			uint8_t const rgb[3] = { (uint8_t) (c >> 16), (uint8_t) (c >> 8), (uint8_t) c };
			fwrite(rgb, 1, 3, f);
		}
		fclose(f);
	}
	if (getenv("KEEP")) {
		static struct PalmKeep keep;
		size_t kept = 0;
		palmLeave(&palm);
		struct PalmKept const all = palmKept(&palm);
		palmKeepAll(&keep, &all);
		uint8_t* const memory = palmKeepFile(&keep, &all, 1000, &kept);
		if (memory && (f = fopen(getenv("KEEP"), "wb"))) {
			fwrite(memory, 1, kept, f);
			fclose(f);
		}
		free(memory);
		palmKeepFree(&keep);
	}
	free(state);
	return 0;
}
