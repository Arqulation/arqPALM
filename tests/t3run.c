/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
// Runs the Tungsten T3 without a screen: t3run <rom> <frames of a 60th> [picture.ppm]
//   LOG=n     prints the first n accesses to the chip (repeats of one from one place count once), and faults
//   LOGFROM=n from this instruction on
//   PCS=1     where it is at each second
#include "t3/t3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long logs;
static uint64_t logFrom;
static uint32_t seen[4096][3];

static void say(struct T3* t3, const char* what, uint32_t address, uint32_t value) {
	uint32_t const pc = t3->cpu.r[15];
	uint32_t* const s = seen[(address * 31 + pc * 7 + (uint8_t) *what) >> 2 & 4095];
	if (t3->instructions < logFrom || logs <= 0 || (s[0] == address && s[1] == pc && s[2] == (uint8_t) *what)) {
		return;
	}
	s[0] = address;
	s[1] = pc;
	s[2] = (uint8_t) *what;
	--logs;
	printf("%10llu pc %08x lr %08x %s %08x = %08x\n", (unsigned long long) t3->instructions, pc, t3->cpu.r[14], what, address, value);
}

int main(int argc, char** argv) {
	FILE* f = argc > 2 ? fopen(argv[1], "rb") : NULL;
	setvbuf(stdout, NULL, _IOLBF, 0);
	uint8_t* const rom = malloc(T3_ROM_SIZE);
	if (!f || fread(rom, 1, T3_ROM_SIZE, f) != T3_ROM_SIZE) {
		fprintf(stderr, "t3run <rom> <frames> [picture.ppm]\n");
		return 1;
	}
	fclose(f);
	struct T3* const t3 = t3Create(rom, T3_ROM_SIZE);
	logs = getenv("LOG") ? atol(getenv("LOG")) : 0;
	logFrom = getenv("LOGFROM") ? strtoull(getenv("LOGFROM"), NULL, 0) : 0;
	t3->log = logs ? say : NULL;
	int const frames = atoi(argv[2]);
	for (int i = 0; i < frames; ++i) {
		t3Run(t3, T3_CLOCK / 60);
		t3->chip.soundCount = 0;
		if (getenv("PCS") && i % 60 == 0) {
			printf("second %d pc %08x lr %08x cpsr %08x mmu %x%s%s\n", i / 60, t3->cpu.r[15], t3->cpu.r[14], t3->cpu.cpsr, t3->cp.control, t3->idle ? " idle" : "", t3->asleep ? " asleep" : "");
		}
	}
	printf("end pc %08x cpsr %08x table %08x instructions %llu pending %08x mask %08x lcd %08x\n", t3->cpu.r[15], t3->cpu.cpsr, t3->cp.table, (unsigned long long) t3->instructions,
		t3->chip.intPending, t3->chip.intMask, t3->chip.lcd[0]);
	for (int i = 0; i < 16; ++i) {
		printf("r%d %08x%c", i, t3->cpu.r[i], i % 8 == 7 ? '\n' : ' ');
	}
	t3Draw(t3);
	if (argc > 3 && (f = fopen(argv[3], "wb"))) {
		fprintf(f, "P6\n%d %d\n255\n", T3_WIDTH, T3_HEIGHT);
		for (int i = 0; i < T3_WIDTH * T3_HEIGHT; ++i) {
			uint16_t const p = t3->picture[i];
			fputc((p >> 11) * 255 / 31, f);
			fputc((p >> 5 & 63) * 255 / 63, f);
			fputc((p & 31) * 255 / 31, f);
		}
		fclose(f);
	}
	t3Destroy(t3);
	free(rom);
	return 0;
}
