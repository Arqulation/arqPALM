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
//   STATES=1    saves and loads a state every 10 frames, through a machine filled with other bytes
#include "palm/palm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static struct Palm palm;
static long seenLeft;
static uint32_t seenBefore[1 << 16];

static void seen(uint32_t address, uint16_t data, bool upper, bool lower, bool write) {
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
		struct PalmFiles files;
		bool const some = palmFilesRead(&files, game, gameSize);
		if (getenv("DATA") && (f = fopen(getenv("DATA"), "rb"))) {
			size_t const more = fread(game, 1, sizeof(game), f);
			fclose(f);
			palmFilesAdd(&files, game, more);
		}
		palm.time = getenv("TIME") ? (uint32_t) strtoul(getenv("TIME"), NULL, 0) : 0;
		int const refused = some ? palmInstall(&palm, &files) : -2;
		printf("%d databases, program %d, refused %d, tick %llu\n", files.count, files.program, refused, (unsigned long long) palm.m.db.tick);
		palmFilesFree(&files);
	}
	uint8_t* const state = malloc(palmStateSize(&palm));
	uLong pictures = crc32(0, NULL, 0), sound = pictures, last = 0;
	int const frames = atoi(argv[2]);
	for (int frame = 0; frame < frames; frame++) {
		giveInput(getenv("INPUT"), frame);
		if (seenLeft > 0 && frame == (getenv("SEENFROM") ? atoi(getenv("SEENFROM")) : 0)) {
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
		palmRunFrame(&palm);
		peek(getenv("PEEK"), frame);
		last = crc32(crc32(0, NULL, 0), (const Bytef*) palm.picture, sizeof(palm.picture));
		pictures = crc32(pictures, (const Bytef*) &last, sizeof(last));
		sound = crc32(sound, (const Bytef*) palm.samples, sizeof(palm.samples));
	}
	if (getenv("CPU")) {
		palmCpuShow();
		showCalls();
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
	free(state);
	return 0;
}
