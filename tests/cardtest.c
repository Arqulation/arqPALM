/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The memory card against the SD specification: its start, registers, reads, refusals and checksums. Needs no files.
#include "palm/card.h"
#include "palm/disk.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCKS = 8192 };
static uint8_t image[BLOCKS * CARD_BLOCK];
static struct PalmCard card;
static struct PalmDisk disk;
static int right, wrong;

static void check(bool good, const char* what) {
	right += good;
	wrong += !good;
	if (!good) {
		printf("WRONG: %s\n", what);
	}
}

static uint8_t byte(uint8_t out) { return (uint8_t) palmCardExchange(&card, &disk, out, 8); }

// A command, and the first byte of its answer; how many bytes it took to come is in waited
static int waited;
static uint8_t command(uint8_t number, uint32_t argument) {
	uint8_t const c[6] = { (uint8_t) (0x40 | number), (uint8_t) (argument >> 24), (uint8_t) (argument >> 16), (uint8_t) (argument >> 8), (uint8_t) argument, 0x95 };
	for (int i = 0; i < 6; i++) {
		byte(c[i]);
	}
	uint8_t in = 0xff;
	for (waited = 0; waited < 8 && in & 0x80; waited++) {
		in = byte(0xff);
	}
	return in;
}

static uint16_t sum(const uint8_t* p, int n) {
	uint16_t crc = 0;
	while (n--) {
		crc = (uint16_t) (crc ^ *p++ << 8);
		for (int i = 0; i < 8; i++) {
			crc = (uint16_t) (crc << 1 ^ (crc & 0x8000 ? 0x1021 : 0));
		}
	}
	return crc;
}

static bool block(uint8_t* to, int n) {
	uint8_t in = 0xff;
	for (int i = 0; i < 100 && in == 0xff; i++) {
		in = byte(0xff);
	}
	for (int i = 0; i < n; i++) {
		to[i] = byte(0xff);
	}
	uint16_t crc = (uint16_t) (byte(0xff) << 8);
	crc |= byte(0xff);
	return in == 0xfe && crc == sum(to, n);
}

// A block to it after a token; what it says to that
static uint8_t give(uint8_t token, const uint8_t* from) {
	byte(0xff);
	byte(token);
	for (int i = 0; i < CARD_BLOCK; i++) {
		byte(from[i]);
	}
	byte(0);   // (its checksum)
	byte(0);
	return byte(0xff);
}

// Busy no more
static bool settled(void) {
	for (int i = 0; i < 8; i++) {
		if (byte(0xff) == 0xff) {
			return true;
		}
	}
	return false;
}

int main(void) {
	uint8_t got[CARD_BLOCK];
	for (size_t i = 0; i < sizeof(image); i++) {
		image[i] = (uint8_t) (i * 7 + i / 512);
	}
	check(!palmCardBlocks(image, sizeof(image)), "not a card without its mark");
	memset(image, 0, 512);
	image[510] = 0x55;
	image[511] = 0xaa;
	check(!palmCardBlocks(image, sizeof(image)), "nor without a partition");
	image[0x1c2] = 1;
	image[0x1c6] = 32;
	image[0x1ca] = (uint8_t) ((BLOCKS - 32) & 0xff);
	image[0x1cb] = (BLOCKS - 32) >> 8;
	check(palmCardBlocks(image, sizeof(image)) == BLOCKS, "a card with one");
	check(palmCardBlocks(image, sizeof(image) / 4) == BLOCKS, "a trimmed one is as large");

	check(palmDiskOpen(&disk, image, sizeof(image)), "opened");
	card.in = true;
	palmCardReset(&card, &disk);
	check(byte(0xff) == 0xff, "nothing to say");
	check(command(0, 0) == 0x01, "a reset leaves it idle");
	check(waited == 2, "a byte before the answer");
	check(command(17, 0) == 0x05, "no reading while idle");
	check(command(5, 0) == 0x05, "not an SDIO card");
	check(command(55, 0) == 0x01 && command(41, 0) == 0x00, "started as an SD card");
	check(command(41, 0) == 0x04, "41 is nothing by itself");
	check(command(58, 0) == 0x00 && byte(0xff) == 0x80 && byte(0xff) == 0xff && byte(0xff) == 0x80 && byte(0xff) == 0x00, "its voltages");

	check(command(9, 0) == 0x00 && block(got, 16), "its CSD");
	uint32_t const size = (uint32_t) (got[6] & 3) << 10 | (uint32_t) got[7] << 2 | got[8] >> 6, times = (uint32_t) (got[9] & 3) << 1 | got[10] >> 7;
	check((got[5] & 15) == 9 && (size + 1) << (times + 2) == BLOCKS, "its size there");
	check(!(got[14] & 0x30), "not write-protected there");
	check(command(10, 0) == 0x00 && block(got, 16) && (got[15] & 1), "its CID");
	check(command(55, 0) == 0x00 && command(51, 0) == 0x00 && block(got, 8), "its SCR");
	check(command(55, 0) == 0x00 && command(13, 0) == 0x00 && byte(0xff) == 0 && block(got, 64), "its SD status");
	check(command(13, 0) == 0x00 && byte(0xff) == 0, "its status");

	check(command(17, 5 * 512) == 0x00 && block(got, 512) && !memcmp(got, image + 5 * 512, 512), "a block");
	check(byte(0xff) == 0xff && byte(0xff) == 0xff, "and no other");
	check(command(17, BLOCKS * 512u) == 0x40, "none past the end");
	check(command(17, 100) == 0x20, "none across two");
	check(command(16, 16) == 0x00 && command(17, 5 * 512 + 32) == 0x00 && block(got, 16) && !memcmp(got, image + 5 * 512 + 32, 16), "a short one");
	check(command(16, 1024) == 0x40 && command(16, 512) == 0x00, "a length it hasn't");
	check(command(18, 9 * 512) == 0x00 && block(got, 512) && block(got, 512) && !memcmp(got, image + 10 * 512, 512), "blocks after one another");
	check(command(12, 0) == 0x00 && byte(0xff) == 0xff && byte(0xff) == 0xff, "stopped");
	// Writing: one block, then some after one another, and what became of them
	uint8_t mine[3][CARD_BLOCK];
	for (int i = 0; i < 3 * CARD_BLOCK; i++) {
		mine[i / CARD_BLOCK][i % CARD_BLOCK] = (uint8_t) (i * 5 + 3);
	}
	uint8_t const was = image[20 * 512];
	check(command(24, 20 * 512) == 0x00 && give(0xfe, mine[0]) == 0xe5 && settled(), "a block written");
	check(command(17, 20 * 512) == 0x00 && block(got, 512) && !memcmp(got, mine[0], 512), "and read again");
	check(image[20 * 512] == was, "with the image as it was");
	check(command(25, 30 * 512) == 0x00 && give(0xfc, mine[0]) == 0xe5 && settled() && give(0xfc, mine[1]) == 0xe5 && settled() && give(0xfc, mine[2]) == 0xe5 && settled(), "some written");
	byte(0xfd);
	byte(0xff);
	check(settled() && command(55, 0) == 0 && command(22, 0) == 0 && block(got, 4) && got[3] == 3, "how many of them");
	check(command(17, 32 * 512) == 0x00 && block(got, 512) && !memcmp(got, mine[2], 512), "the last of them read again");
	check(command(24, BLOCKS * 512u) == 0x40 && command(24, 100) == 0x20, "none past the end or across two");
	check(command(32, 30 * 512) == 0 && command(33, 31 * 512) == 0 && command(38, 0) == 0 && command(17, 31 * 512) == 0 && block(got, 512) && !got[0] && !memcmp(got, got + 1, 511), "erased");
	check(command(17, 32 * 512) == 0x00 && block(got, 512) && !memcmp(got, mine[2], 512), "and no more than that");
	// Its state, a quick one too, over another
	static uint8_t whole[DISK_KEPT], again[DISK_KEPT];
	check(palmDiskStateSize(&disk) == DISK_KEPT && disk.written->count == 4, "its state's size");
	palmDiskSave(&disk, whole, false);
	palmDiskSave(&disk, again, true);
	check(command(24, 40 * 512) == 0x00 && give(0xfe, mine[1]) == 0xe5 && settled() && disk.written->count == 5, "another");
	check(palmDiskFits(&disk, again), "of this card");
	palmDiskLoad(&disk, again);
	palmDiskSave(&disk, again, false);
	check(!memcmp(whole, again, DISK_KEPT), "a state put back");
	check(command(17, 40 * 512) == 0x00 && block(got, 512) && !memcmp(got, image + 40 * 512, 512), "without what came after it");
	command(17, 0);
	palmCardDeselect(&card, &disk);
	check(byte(0xff) == 0xff && command(13, 0) == 0x00, "let go in the middle");

	// Two bytes at a time, as the system also takes them
	command(17, 6 * 512);
	uint8_t in = 0;
	while ((in = byte(0xff)) == 0xff) {
	}
	bool same = in == 0xfe;
	for (int i = 0; i < 512; i += 2) {
		same &= palmCardExchange(&card, &disk, 0xffff, 16) == (image[6 * 512 + i] << 8 | image[6 * 512 + i + 1]);
	}
	check(same, "sixteen bits at a time");
	// The specification's own example of its checksum: 512 bytes of FF have 7FA1
	memset(image + 7 * 512, 0xff, 512);
	command(17, 7 * 512);
	while (byte(0xff) == 0xff) {
	}
	for (int i = 0; i < 512; i++) {
		byte(0xff);
	}
	check(byte(0xff) == 0x7f && byte(0xff) == 0xa1, "the checksum");
	// A made-up state does no harm
	srand(1);
	for (int n = 0; n < 2000; n++) {
		unsigned char any[sizeof(card)];
		for (size_t i = 0; i < sizeof(any); i++) {
			any[i] = (unsigned char) rand();
		}
		memcpy(&card, any, sizeof(card));
		palmCardLoaded(&card);
		for (int i = 0; i < DISK_HEAD; i++) {
			((uint8_t*) disk.written)[i] = (uint8_t) rand();
		}
		disk.written->count = (uint32_t) rand() % 20000;
		disk.written->base = disk.base;
		for (int i = 0; i < 50; i++) {
			disk.written->number[i] = (uint32_t) rand() % (BLOCKS * 2);
		}
		palmDiskKept(&disk);
		check(!disk.lost, "taken");
		palmDiskTake(&disk, (uint32_t) rand(), (enum PalmTaking) (rand() % 3));
		for (int i = 0; i < 700; i++) {
			byte((uint8_t) (i % 50 < 6 ? rand() : 0xff));
		}
	}
	printf("%d right, %d wrong\n", right, wrong);
	return wrong != 0;
}
