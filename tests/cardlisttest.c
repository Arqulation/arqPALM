/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The list of memory cards behind the frontend's disk control, with no machine: a slot that only holds what is put in it.
// cardlisttest <an empty folder>: made-up cards and what is written to them go there

#include "cards.h"
#include "libretro.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct retro_disk_control_ext_callback disc;
static struct PalmDisk slot;
static const char* folder;
static int failed, told;

static void check(bool good, const char* what) {
	if (!good) {
		printf("FAIL: %s\n", what);
		++failed;
	}
}

static struct PalmDisk swap(struct PalmDisk card) {
	struct PalmDisk const before = slot;
	slot = card;
	return before;
}

static bool environment(unsigned command, void* data) {
	switch (command) {
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
		*(const char**) data = folder;
		return true;
	case RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION:
		*(unsigned*) data = 1;
		return true;
	case RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE:
		disc = *(const struct retro_disk_control_ext_callback*) data;
		return true;
	case RETRO_ENVIRONMENT_SET_MESSAGE:
	case RETRO_ENVIRONMENT_SET_MESSAGE_EXT:
		++told;
		return true;
	default:
		return false;
	}
}

static void logLine(enum retro_log_level level, const char* format, ...) { (void) level, (void) format; }

// A card of 1 MB with a partition table, and a byte that tells it from others
static const char* image(char name) {
	static char path[2][512];
	static int which;
	char* const p = path[which ^= 1];
	static uint8_t data[1 << 20];
	memset(data, 0, sizeof(data));
	data[446 + 4] = 1;
	data[446 + 8] = 1;
	data[446 + 12] = (uint8_t) (sizeof(data) / 512 - 1);
	data[446 + 13] = (uint8_t) ((sizeof(data) / 512 - 1) >> 8);
	data[510] = 0x55;
	data[511] = 0xaa;
	data[1000] = (uint8_t) name;
	snprintf(p, 512, "%s/%c.bin", folder, name);
	FILE* const f = fopen(p, "wb");
	if (!f || fwrite(data, 1, sizeof(data), f) != sizeof(data) || fclose(f)) {
		printf("can't write %s\n", p);
		exit(2);
	}
	return p;
}

static bool add(const char* path) {
	struct retro_game_info const info = { path, NULL, 0, NULL };
	disc.set_eject_state(true);
	unsigned const at = disc.get_num_images();
	bool const good = disc.add_image_index() && disc.replace_image_index(at, &info);
	if (good) {
		disc.set_image_index(at);
	} else {
		disc.replace_image_index(at, NULL);
	}
	disc.set_eject_state(false);
	return good;
}

static void second(void) {
	for (int i = 0; i < 60; ++i) {
		cardsFrame();
	}
}

static int at(uint32_t block) {
	const uint8_t* const data = slot.blocks ? palmDiskBlock(&slot, block) : NULL;
	return data ? data[0] : -1;
}

static void put(uint32_t block, uint8_t value) {
	uint8_t data[512] = { value };
	check(palmDiskWrite(&slot, block, data), "a write");
}

int main(int argc, char** argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: cardlisttest <an empty folder>\n");
		return 2;
	}
	folder = argv[1];
	// No card at first; one is put in, and seen after a while with the slot empty
	cardsOpen(environment, logLine, swap, &slot, NULL);
	check(!cardsWritten() && !disc.get_num_images(), "no card at first");
	check(add(image('a')), "a card taken");
	uint32_t const a = cardsComing().base;
	check(!slot.blocks && a, "the slot is empty for a while");
	second();
	check(slot.blocks && slot.base == a && !cardsComing().wait, "then it is in");
	put(5, 7);
	// Another, and what was written to each stays its own
	check(add(image('b')), "a second");
	second();
	uint32_t const b = slot.base;
	check(b != a && at(5) == 0, "it is another");
	put(5, 9);
	disc.set_eject_state(true);
	check(!slot.blocks, "out");
	disc.set_image_index(0);
	disc.set_eject_state(false);
	second();
	check(slot.base == a && at(5) == 7, "the first again, as it was left");
	// What isn't a card, and one that is there already, are refused
	char path[512];
	snprintf(path, sizeof(path), "%s/none.bin", folder);
	told = 0;
	check(!add(path) && !add(image('b')) && told && disc.get_num_images() == 2, "refused");
	second();
	check(slot.base == a, "and the old one is in again");
	// States: one with the other card in, with none, with one coming, and with one that isn't here
	check(cardsReturn(b, (struct CardsComing) { 0, 0 }) && slot.base == b && disc.get_image_index() == 1, "a state's card");
	check(cardsReturn(0, (struct CardsComing) { 0, 0 }) && !slot.blocks && disc.get_eject_state(), "a state without one");
	check(cardsReturn(0, (struct CardsComing) { a, 3 }) && !slot.blocks && !disc.get_eject_state(), "a state with one coming");
	cardsFrame(), cardsFrame();
	check(!slot.blocks, "not yet");
	cardsFrame();
	check(slot.base == a, "now");
	check(!cardsReturn(12345, (struct CardsComing) { 0, 0 }) && slot.base == a, "a state of an unknown one");
	// Taken off the list while it is in
	put(6, 8);
	check(disc.replace_image_index(0, NULL) && !slot.blocks && disc.get_num_images() == 1, "taken off the list");
	cardsClose();
	check(!slot.blocks, "closed");

	// Another time, in a game that is a card itself
	FILE* const f = fopen(image('c'), "rb");
	static uint8_t own[1 << 20];
	check(f && fread(own, 1, sizeof(own), f) == sizeof(own), "its own image");
	fclose(f);
	check(palmDiskOpen(&slot, own, sizeof(own)), "its own card");
	cardsOpen(environment, logLine, swap, &slot, "/games/c.bin");
	struct PalmWritten* const written = cardsWritten();
	put(5, 3);
	check(written && written->count == 1 && disc.get_num_images() == 1 && slot.blocks, "it is in from the start");
	check(!disc.replace_image_index(0, NULL), "and stays on the list");
	check(add(image('a')), "one from before");
	second();
	check(slot.base == a && at(5) == 7 && at(6) == 8, "has what was written to it");
	check(cardsWritten() == written && written->count == 1, "and the game's own its");
	check(add(image('b')), "the other");
	second();
	check(at(5) == 9 && at(6) == 0, "too");
	cardsClose();
	check(slot.blocks && slot.written == written && at(5) == 3, "the game's own is left in the slot");
	palmDiskClose(&slot);
	printf("%s\n", failed ? "FAILED" : "OK");
	return failed != 0;
}
