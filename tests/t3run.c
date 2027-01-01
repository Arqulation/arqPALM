/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
// Runs the Tungsten T3 without a screen: t3run <rom> <frames of a 60th> [picture.ppm]
//   LOG=n     prints the first n accesses to the chip (repeats of one from one place count once), and faults
//   ONLY=call  prints all of one kind instead, or of several: call is what the system was asked while a game is put in
//   LOGFROM=n from this instruction on
//   KEEP=file its memory, as the core keeps it: gone on from when it is there, and written at the end after leaving the game
//   SOUND=file what it plays, 48,000 stereo pairs a second
//   CARDOUT=file the card made for a Zodiac's game
//   SLOT1=1   the card goes in the Zodiac's first slot
//   PCS=1     where it is at each second
//   SPEED=1   what each second took, and its last picture
#include "palm/files.h"
#include "palm/keep.h"
#include "t3/t3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

static long logs;
static bool everything;   // also what was the same the last time
static uint64_t logFrom;
static uint32_t seen[4096][3];

static void save(struct T3* t3, const char* name) {
	FILE* const f = fopen(name, "wb");
	if (!f) {
		return;
	}
	t3Draw(t3, true);
	fprintf(f, "P6\n%d %d\n255\n", t3->width ? t3->width : T3_WIDTH, t3->height ? t3->height : T3_HEIGHT);
	for (int i = 0; i < T3_WIDTH * T3_HEIGHT; ++i) {
		uint16_t const p = t3->picture[i];
		fputc((p >> 11) * 255 / 31, f);
		fputc((p >> 5 & 63) * 255 / 63, f);
		fputc((p & 31) * 255 / 31, f);
	}
	fclose(f);
}

static const char* only;

// CALLED=n: what a routine of the system is given each time, by its place in the ROM (hex): its 68000's stack
static uint32_t calledAt;
static uint8_t calledWas[4];
static bool calledBack;
static void called(struct T3* t3, bool first) {
	if (first) {
		uint32_t const stack = t3Peek(t3, t3->cpu.r[0] + 0x40, 4);
		printf("called:");
		for (int i = 0; i < 16; i += 4) {
			uint32_t const at = __builtin_bswap32(t3Peek(t3, stack + (uint32_t) i, 4));
			printf(" %08x (%08x)", at, at < T3_RAM_SIZE ? __builtin_bswap32(t3Peek(t3, at, 4)) : 0);
		}
		printf("\n");
	}
	memcpy(t3->rom + calledAt, calledWas, 4);
	calledBack = true;
}

static void say(struct T3* t3, const char* what, uint32_t address, uint32_t value) {
	if (only) {
		if (strstr(only, what)) {
			printf("%s %x = %08x\n", what, address, value);
			// (with the registers and what they lead to, for a load or store that wasn't let through)
			for (int i = 0; i < 16 && !strcmp(what, "data fault"); ++i) {
				uint32_t const r = t3->cpu.r[i];
				printf("  r%d %08x:", i, r);
				for (uint32_t k = 0; k < (i == 13 ? 160u : 8u); ++k) {
					printf(" %08x", t3Peek(t3, (r & ~3u) + k * 4, 4));
				}
				putchar('\n');
			}
		}
		return;
	}
	uint32_t const pc = t3->cpu.r[15];
	uint32_t* const s = seen[(address * 31 + pc * 7 + (uint8_t) *what) >> 2 & 4095];
	if (t3->instructions < logFrom || logs <= 0 || (!everything && s[0] == address && s[1] == pc && s[2] == (uint8_t) *what)) {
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
	size_t const romSize = f ? fread(rom, 1, T3_ROM_SIZE, f) : 0;
	if (romSize != T3_ROM_SIZE && romSize != ZODIAC_ROM_SIZE) {
		fprintf(stderr, "t3run <rom> <frames> [picture.ppm]\n");
		return 1;
	}
	fclose(f);
	struct T3* const t3 = t3Create(rom, romSize);
	only = getenv("ONLY");
	everything = getenv("EVERYTHING") != NULL;
	logs = getenv("LOG") ? atol(getenv("LOG")) : 0;
	logFrom = getenv("LOGFROM") ? strtoull(getenv("LOGFROM"), NULL, 0) : 0;
	t3->log = logs || only ? say : NULL;
	if (getenv("BATTERY")) {
		t3->chip.codec.battery = (uint16_t) strtoul(getenv("BATTERY"), NULL, 0);
	}
	if (getenv("AUX")) {
		t3->chip.codec.aux = (uint16_t) strtoul(getenv("AUX"), NULL, 0);
	}
	int const flip = getenv("FLIP") ? atoi(getenv("FLIP")) : 0;
	// LOAD=file starts from a state, SAVE=file keeps one at the end (its empty parts take no room on the disk)
	uint8_t* const state = malloc(t3StateSize(t3));
	if (getenv("LOAD") && (!(f = fopen(getenv("LOAD"), "rb")) || !state || !t3LoadState(t3, state, fread(state, 1, t3StateSize(t3), f)))) {
		fprintf(stderr, "no state\n");
		return 1;
	}
	if (getenv("UNSIGNED")) {
		t3TakeUnsigned(t3);
	}
	bool resumed = false;
	if (getenv("KEEP") && (f = fopen(getenv("KEEP"), "rb"))) {
		size_t const most = 80 << 20;
		uint8_t* const kept = malloc(most);
		size_t const size = kept ? fread(kept, 1, most, f) : 0;
		resumed = t3KeepRead(t3, kept, size, 1000 + (getenv("LATER") ? strtoull(getenv("LATER"), NULL, 0) : 0));
		printf("kept: %zu bytes, %s\n", size, resumed ? "gone on from" : "refused");
		free(kept);
		fclose(f);
	}
	t3->restless = getenv("RESTLESS") != NULL;
	t3->cardFirst = getenv("SLOT1") != NULL;
	if (getenv("CLOCK")) {   // the processor's speed, in percent
		t3Speed(t3, atoi(getenv("CLOCK")));
	}
	// CARD=file is the image of a memory card, in a zip or not
	static struct PalmFiles inserted;
	struct PalmDisk held = { 0 };
	if (getenv("CARD") && (f = fopen(getenv("CARD"), "rb"))) {
		fseek(f, 0, SEEK_END);
		size_t const cardSize = (size_t) ftell(f);
		rewind(f);
		uint8_t* const card = malloc(cardSize);
		if (card && fread(card, 1, cardSize, f) == cardSize && palmFilesRead(&inserted, card, cardSize)) {
			palmDiskOpen(&t3->card, inserted.card, inserted.cardSize);
		}
		free(card);
		fclose(f);
		printf("card: %zu bytes\n", t3->card.size);
		if (getenv("CARDOFF")) {   // (it waits for a +i)
			held = t3Insert(t3, held);
		}
	}
	FILE* const sound = getenv("SOUND") ? fopen(getenv("SOUND"), "wb") : NULL;
	// GAME=file puts its programs in and starts it
	if (getenv("GAME") && (f = fopen(getenv("GAME"), "rb"))) {
		static struct PalmFiles files;
		fseek(f, 0, SEEK_END);
		size_t const gameSize = (size_t) ftell(f);
		rewind(f);
		uint8_t* const game = malloc(gameSize);
		bool const some = game && fread(game, 1, gameSize, f) == gameSize && palmFilesRead(&files, game, gameSize);
		fclose(f);
		// DATA=file has the rest of the game
		if (getenv("DATA") && (f = fopen(getenv("DATA"), "rb"))) {
			fseek(f, 0, SEEK_END);
			size_t const more = (size_t) ftell(f);
			rewind(f);
			uint8_t* const data = malloc(more);
			if (data && fread(data, 1, more, f) == more) {
				palmFilesAdd(&files, data, more);
			}
			free(data);
			fclose(f);
		}
		if (t3->zodiac && !t3->card.blocks) {
			palmFilesMakeCard(&files);
			palmDiskOpen(&t3->card, files.card, files.cardSize);
			for (int i = 0; t3->card.blocks && getenv("LOAD") && i < 240; ++i) {   // (a card that goes in ends what runs)
				t3Run(t3, T3_FRAME);
			}
			if (files.card && getenv("CARDOUT") && (f = fopen(getenv("CARDOUT"), "wb"))) {
				fwrite(files.card, 1, files.cardSize, f);
				fclose(f);
			}
		}
		printf("game: %d databases, program %d, refused %d\n", files.count, files.program, some ? getenv("LOAD") || resumed ? t3Start(t3, &files) : t3Install(t3, &files, getenv("TIME") ? (uint32_t) strtoul(getenv("TIME"), NULL, 0) : 0) : -2);
	}
	// START=1 without a game: as the core starts one
	if (getenv("START")) {
		static const struct PalmFiles none = { .program = -1 };
		printf("started: %d\n", resumed ? t3Start(t3, &none) : t3Install(t3, &none, 3881008470));
	}
	calledAt = getenv("CALLED") ? (uint32_t) strtoul(getenv("CALLED"), NULL, 16) : 0;
	const char* input = getenv("INPUT");
	int const frames = atoi(argv[2]);
	// How long the frames took: all, and the longest second of them
	uint64_t run = 0;
	double all = 0, second = 0, longest = 0;
	// RESUME=file: goes on from a state of the same game and card, taken after FIRST frames
	int first = 0;
	if (getenv("RESUME") && (f = fopen(getenv("RESUME"), "rb"))) {
		printf("resumed %d\n", state && t3LoadState(t3, state, fread(state, 1, t3StateSize(t3), f)));
		fclose(f);
		first = getenv("FIRST") ? atoi(getenv("FIRST")) : 0;
		while (input && *input && atoi(input) < first) {
			input += strcspn(input, " ");
			input += strspn(input, " ");
		}
	}
	for (int i = first; i < frames; ++i) {
		// INPUT: "300+p80,120 308-p 400+k11 410-k11": at a frame, the pen down or up, a button (b) held or let go, a pin (k) low or high, the power button (o), the reset button (r), the card in or out (i), or a picture saved (+s)
		// FLIP=1 mirrors the pen left to right, 2 top to bottom
		while (input && *input && atoi(input) <= i) {
			const char* const what = input + strspn(input, "0123456789");
			bool const down = *what == '+';
			if (what[1] == 'b') {
				t3Buttons(t3, down ? 1u << atoi(what + 2) : 0);
			} else if (what[1] == 's') {
				char name[256];
				snprintf(name, sizeof(name), "%.200s-%d.ppm", argc > 3 ? argv[3] : "shot", i);
				save(t3, name);
			} else if (what[1] == 'i') {   // the card in or out
				if (down == !t3->card.blocks) {
					held = t3Insert(t3, held);
				}
				printf("card %s at %d: pins let %x events %x let %x\n", t3->card.blocks ? "in" : "out", i, t3->slot.pinLets, t3->slot.events, t3->slot.lets);
			} else if (what[1] == 'r') {
				t3Button(t3);
			} else if (what[1] == 'o') {
				t3PowerButton(t3, down);
			} else if (what[1] == 'j') {   // the Zodiac's stick, as its converter reads it
				int x = 512, y = 512;
				sscanf(what + 2, "%d,%d", &x, &y);
				t3->w4200.stickX = (uint16_t) x;
				t3->w4200.stickY = (uint16_t) y;
			} else if (what[1] == 'k') {
				if (t3->zodiac) {   // 32 times the port, and which of it
					mx1Pin(t3, atoi(what + 2) >> 5 & 3, atoi(what + 2) & 31, !down);
				} else {
					t3Pin(t3, atoi(what + 2), !down);
				}
			} else {
				int x = 0, y = 0;
				sscanf(what + 2, "%d,%d", &x, &y);
				t3Pen(t3, down, flip & 1 ? T3_WIDTH - 1 - x : x, flip & 2 ? T3_HEIGHT - 1 - y : y);
			}
			input = what + strcspn(what, " ");
			input += strspn(input, " ");
		}
		if (calledAt && (calledBack || !t3->hook)) {
			memcpy(calledWas, t3->rom + calledAt, 4);
			memcpy(t3->rom + calledAt, "\xf0\0\xf0", 4);
			t3->hookAt = 0x20000000 + calledAt;
			t3->hook = called;
			calledBack = false;
		}
		struct timespec from, to;
		clock_gettime(CLOCK_MONOTONIC, &from);
		uint64_t const before = t3->instructions;
		t3Run(t3, T3_FRAME);
		clock_gettime(CLOCK_MONOTONIC, &to);
		double const took = (double) (to.tv_sec - from.tv_sec) * 1e3 + (double) (to.tv_nsec - from.tv_nsec) / 1e6;
		all += took;
		second = i % 60 ? second + took : took;
		longest = second > longest ? second : longest;
		run += t3->instructions - before;
		static int16_t heard[4], pairs[T3_PAIRS * 2];
		t3Sound(t3, heard, pairs);
		if (sound) {
			fwrite(pairs, sizeof(pairs), 1, sound);
		}
		if (getenv("SPEED") && i % 60 == 59) {
			static uint64_t runBefore;
			t3Draw(t3, true);
			printf("second %d: %.2f ms a frame, %.1f million instructions, picture %08lx\n", i / 60, second / 60, (double) (run - runBefore) / 1e6, crc32(0, (const Bytef*) t3->picture, sizeof(t3->picture)));
			runBefore = run;
		}
		if (getenv("PCS") && i % 60 == 0) {
			printf("second %d pc %08x lr %08x cpsr %08x mmu %x%s%s\n", i / 60, t3->cpu.r[15], t3->cpu.r[14], t3->cpu.cpsr, t3->cp.control, t3->idle ? " idle" : "", t3->asleep ? " asleep" : "");
		}
	}
	for (int i = 0; i < 3; ++i) {
		printf("pins %d: levels in %08x out %08x direction %08x rising %08x falling %08x edges %08x\n", i, t3->chip.pinIn[i], t3->chip.pinOut[i], t3->chip.pinDirection[i], t3->chip.pinRising[i], t3->chip.pinFalling[i], t3->chip.pinEdge[i]);
	}
	printf("end pc %08x cpsr %08x table %08x instructions %llu pending %08x mask %08x lcd %08x\n", t3->cpu.r[15], t3->cpu.cpsr, t3->cp.table, (unsigned long long) t3->instructions,
		t3->chip.intPending, t3->chip.intMask, t3->chip.lcd[0]);
	for (int i = 0; i < 16; ++i) {
		printf("r%d %08x%c", i, t3->cpu.r[i], i % 8 == 7 ? '\n' : ' ');
	}
	if (frames) {
		printf("took %.2f ms a frame, %.2f in the longest second, %.1f million instructions a second of the T3's\n", all / (frames - first), longest / (frames < 60 ? frames : 60), (double) run / 1e6 * 60 / (frames - first));
	}
	if (sound) {
		fclose(sound);
	}
	if (t3->card.blocks) {
		uint64_t mark = 0xcbf29ce484222325ull;
		for (uint32_t b = 0; b < t3->card.blocks; ++b) {
			const uint8_t* const block = palmDiskBlock(&t3->card, b);
			for (int k = 0; k < 512; ++k) {
				mark = (mark ^ (block ? block[k] : 0)) * 0x100000001b3ull;
			}
		}
		printf("card at the end: %u blocks, %u commands, %016llx\n", t3->card.blocks, t3->cardCommands, (unsigned long long) mark);
	}
	if (getenv("KEEP")) {
		static struct PalmKeep keep;
		t3Leave(t3);
		if (argc > 3) {
			char name[256];
			snprintf(name, sizeof(name), "%.200s-left.ppm", argv[3]);
			save(t3, name);
		}
		struct PalmKept const all = t3Kept(t3);
		palmKeepAll(&keep, &all);
		size_t size = 0;
		uint8_t* const data = palmKeepFile(&keep, &all, 1000, &size);
		f = fopen(getenv("KEEP"), "wb");
		if (data && f && fwrite(data, 1, size, f) == size) {
			printf("kept: %zu bytes written\n", size);
		}
		fclose(f);
	}
	if (getenv("SAVE") && state && (f = fopen(getenv("SAVE"), "wb"))) {
		static const uint8_t nothing[4096];
		t3SaveState(t3, state);
		size_t const size = t3StateSize(t3);
		for (size_t at = 0; at < size; at += 4096) {
			size_t const part = size - at < 4096 ? size - at : 4096;
			if (part == 4096 && !memcmp(state + at, nothing, part)) {
				fseek(f, (long) (at + part), SEEK_SET);
			} else {
				fwrite(state + at, 1, part, f);
			}
		}
		fclose(f);
	}
	for (int i = 0; t3->zodiac && i < 4; ++i) {
		const struct Mx1Port* const p = &t3->mx1.port[i];
		printf("port %d: out %08x direction %08x mask %08x sense %08x%08x status %08x\n", i, p->data, p->direction, p->mask, p->sense[1], p->sense[0], p->status);
	}
	if (t3->zodiac) {
		printf("interrupts %016llx, on %016llx, now %016llx\n", (unsigned long long) t3->mx1.enabled, (unsigned long long) t3->mx1.source, (unsigned long long) (t3->mx1.enabled & t3->mx1.source));
	}
	// PEEK="10009014,25 ...": words of the system's memory at the end
	for (const char* p = getenv("PEEK"); p && *p; p += strcspn(p, " "), p += strspn(p, " ")) {
		uint32_t const from = (uint32_t) strtoul(p, NULL, 16);
		const char* const comma = strchr(p, ',');
		for (int i = 0, n = comma ? atoi(comma + 1) : 1; i < n; ++i) {
			printf(i % 8 ? " %08x" : "\npeek %08x: %08x", i % 8 ? t3Peek(t3, from + (uint32_t) i * 4, 4) : from + (uint32_t) i * 4, t3Peek(t3, from + (uint32_t) i * 4, 4));
		}
		putchar('\n');
	}
	free(state);
	uint64_t sum = 0;
	for (size_t i = 0; i < T3_RAM_SIZE; i += 8) {
		uint64_t v;
		memcpy(&v, t3->ram + i, 8);
		sum = (sum ^ v) * 0x100000001b3 + (sum >> 47);
	}
	printf("ram %016llx\n", (unsigned long long) sum);
	if (argc > 3) {
		save(t3, argv[3]);
	}
	t3Destroy(t3);
	free(rom);
	return 0;
}
