/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cards.h"

#include "files.h"
#include "options.h"
#include "palm/files.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

// A frontend takes one card out and puts another in between two frames; the system has to see the slot empty for a while
enum { CARDS_MOST = 16, NONE = -1, EMPTY_FRAMES = 60 };

static struct Card {
	char path[4096];
	uint8_t* image;         // (the game's own is the caller's)
	struct PalmDisk disk;   // while it isn't in the slot
	uint32_t base;          // 0 for one that has no image yet
	uint32_t kept;          // a sum of what its file has
} cards[CARDS_MOST];
static unsigned count, chosen;
static bool out, own;       // own: the first is the game
static int in = NONE;       // which is in the slot
static uint32_t wait;
static struct PalmWritten* ownWritten;
static retro_environment_t environ_cb;
static retro_log_printf_t logger;
static struct PalmDisk (*swapCard)(struct PalmDisk);

static const char* nameOf(const char* path) {
	const char* const slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

// --- What is written to an added card

static const char magic[] = { 'a', 'r', 'q', 'C', 'A', 'R', 'D', '1' };

static bool filePath(const struct Card* card, char* path, size_t size) {
	const char* folder = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) || !folder || !*folder) {
		return false;
	}
	const char* const name = nameOf(card->path);
	const char* const dot = strrchr(name, '.');
	int const length = dot && dot != name ? (int) (dot - name) : (int) strlen(name);
	return snprintf(path, size, "%s/%.*s.%08" PRIx32 ".card", folder, length, name, card->base) < (int) size;
}

static uint32_t sumOf(const struct PalmWritten* w) {
	uLong const sum = crc32(crc32(0, NULL, 0), (const Bytef*) w->number, (uInt) (w->count * sizeof(w->number[0])));
	return w->count ? (uint32_t) crc32(sum, w->data[0], (uInt) (w->count * DISK_BLOCK)) : 0;
}

static void keep(struct Card* card) {
	char path[4200], other[4210];
	const struct PalmWritten* const w = card->disk.written;
	if (!w || (own && card == cards)) {
		return;
	}
	uint32_t const sum = sumOf(w);
	if (sum == card->kept || !filePath(card, path, sizeof(path))) {
		return;
	}
	uLongf size = compressBound(DISK_KEPT);
	uint8_t* const packed = malloc(size);
	snprintf(other, sizeof(other), "%s.new", path);
	FILE* const f = packed && compress2(packed, &size, (const Bytef*) w, DISK_KEPT, 1) == Z_OK ? fopen(other, "wb") : NULL;
	// (Whole or not at all: the old one stays until the new one is written)
	bool good = f && fwrite(magic, 1, sizeof(magic), f) == sizeof(magic) && fwrite(packed, 1, size, f) == size;
	good = f && !fclose(f) && good && !rename(other, path);
	free(packed);
	if (good) {
		card->kept = sum;
	} else {
		if (f) {
			remove(other);
		}
		arqLoadError(environ_cb, logger, "arqPALM", "what was written to the memory card can't be saved in the save folder");
	}
}

static void bringBack(struct Card* card) {
	char path[4200];
	size_t size = 0;
	uint8_t* const data = filePath(card, path, sizeof(path)) ? arqReadFile(path, &size) : NULL;
	uLongf length = DISK_KEPT;
	if (data && size > sizeof(magic) && !memcmp(data, magic, sizeof(magic)) &&
		uncompress((Bytef*) card->disk.written, &length, data + sizeof(magic), (uLong) (size - sizeof(magic))) == Z_OK && length == DISK_KEPT) {
		palmDiskKept(&card->disk);
	} else if (data) {
		memset(card->disk.written, 0, DISK_KEPT);
		card->disk.written->base = card->base;
		arqLoadError(environ_cb, logger, "arqPALM", "what was written to this memory card can't be read: it is as it was at first");
	}
	free(data);
	card->kept = sumOf(card->disk.written);
}

// --- The slot

static void takeOut(void) {
	if (in != NONE) {
		cards[in].disk = swapCard((struct PalmDisk) { 0 });
		in = NONE;
	}
}

static void putIn(unsigned index) {
	takeOut();
	swapCard(cards[index].disk);
	cards[index].disk = (struct PalmDisk) { 0 };
	in = (int) index;
}

static void settle(void) {
	bool const wanted = !out && chosen < count && cards[chosen].base;
	if (wanted && in == (int) chosen) {
		return;
	}
	int const before = in;
	takeOut();
	if (before != NONE) {
		keep(&cards[before]);
	}
	wait = wanted ? EMPTY_FRAMES : 0;
}

void cardsFrame(void) {
	if (wait && !--wait) {
		putIn(chosen);
	}
}

struct CardsComing cardsComing(void) {
	return (struct CardsComing) { wait ? cards[chosen].base : 0, wait };
}

static int find(uint32_t base) {
	for (unsigned i = 0; i < count; ++i) {
		if (base && cards[i].base == base) {
			return (int) i;
		}
	}
	return NONE;
}

bool cardsReturn(uint32_t base, struct CardsComing coming) {
	int const now = find(base), next = find(coming.base);
	if (base && now == NONE) {
		return false;
	}
	bool const waits = !base && next != NONE && coming.wait;
	if (now != in) {
		takeOut();
		if (now != NONE) {
			putIn((unsigned) now);
		}
	}
	wait = waits ? coming.wait > EMPTY_FRAMES ? EMPTY_FRAMES : coming.wait : 0;
	if (now != NONE || waits) {
		chosen = (unsigned) (waits ? next : now);
		out = false;
	} else {
		out = out || (chosen < count && cards[chosen].base);
	}
	return true;
}

struct PalmWritten* cardsWritten(void) { return ownWritten; }

// --- Disk control

static bool setEject(bool ejected) {
	out = ejected;
	settle();
	return true;
}

static bool getEject(void) { return out; }
static unsigned getIndex(void) { return chosen; }
static unsigned getCount(void) { return count; }

static bool setIndex(unsigned index) {
	chosen = index < count ? index : count;
	settle();
	return true;
}

static bool add(void) {
	if (count == CARDS_MOST) {
		return false;
	}
	memset(&cards[count++], 0, sizeof(*cards));
	return true;
}

static void drop(unsigned index) {
	if (in == (int) index) {
		takeOut();
	}
	keep(&cards[index]);
	palmDiskClose(&cards[index].disk);
	free(cards[index].image);
	memset(&cards[index], 0, sizeof(*cards));
}

static bool replace(unsigned index, const struct retro_game_info* info) {
	if (index >= count || (own && !index)) {
		return false;   // (the game's own stays)
	}
	if (!info) {
		drop(index);
		memmove(&cards[index], &cards[index + 1], (count - index - 1) * sizeof(*cards));
		memset(&cards[--count], 0, sizeof(*cards));
		in -= in > (int) index;
		chosen -= chosen > index;
		settle();
		return true;
	}
	size_t size = info->size;
	uint8_t* const read = !info->data && info->path ? arqReadFile(info->path, &size) : NULL;
	const uint8_t* const data = info->data ? info->data : read;
	static struct PalmFiles files;
	struct PalmDisk disk = { 0 };
	bool good = data && palmFilesRead(&files, data, size) && palmDiskOpen(&disk, files.card, files.cardSize);
	free(read);
	int const same = good ? find(disk.base) : NONE;
	if (!good || (same != NONE && same != (int) index)) {
		arqLoadError(environ_cb, logger, "arqPALM", good ? "this memory card is in the list already" : "it isn't an image of a memory card");
		palmDiskClose(&disk);
		palmFilesFree(&files);
		return false;
	}
	drop(index);
	struct Card* const card = &cards[index];
	snprintf(card->path, sizeof(card->path), "%s", info->path ? info->path : "Card");
	card->image = files.card;
	files.card = NULL;
	palmFilesFree(&files);
	card->disk = disk;
	card->base = disk.base;
	bringBack(card);
	settle();
	return true;
}

static bool setInitial(unsigned index, const char* path) {
	(void) index, (void) path;   // (the game's own is what it starts with)
	return true;
}

static bool copy(unsigned index, char* to, size_t length, bool label) {
	if (index >= count || !cards[index].path[0] || !length) {
		return false;
	}
	snprintf(to, length, "%s", label ? nameOf(cards[index].path) : cards[index].path);
	return true;
}
static bool getPath(unsigned index, char* path, size_t length) { return copy(index, path, length, false); }
static bool getLabel(unsigned index, char* label, size_t length) { return copy(index, label, length, true); }

void cardsOpen(retro_environment_t environment, retro_log_printf_t log, struct PalmDisk (*swap)(struct PalmDisk), const char* first) {
	static struct retro_disk_control_ext_callback ext = { setEject, getEject, getIndex, setIndex, getCount, replace, add, setInitial, getPath, getLabel };
	static struct retro_disk_control_callback basic = { setEject, getEject, getIndex, setIndex, getCount, replace, add };
	environ_cb = environment;
	logger = log;
	swapCard = swap;
	memset(cards, 0, sizeof(cards));
	count = chosen = wait = 0;
	out = false;
	in = NONE;
	own = first != NULL;
	ownWritten = NULL;
	if (own) {
		// (Out and in again, to know which it is)
		snprintf(cards[0].path, sizeof(cards[0].path), "%s", first);
		cards[0].disk = swap((struct PalmDisk) { 0 });
		cards[0].base = cards[0].disk.base;
		ownWritten = cards[0].disk.written;
		count = 1;
		putIn(0);
	}
	unsigned version = 0;
	if (environ_cb(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &version) && version >= 1) {
		environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &ext);
	} else {
		environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &basic);
	}
}

void cardsClose(void) {
	if (own && in != 0) {
		putIn(0);   // (it is closed with the machine)
	}
	while (count > own) {
		drop(count - 1);
		--count;
	}
	count = 0;
	own = false;
	ownWritten = NULL;
}
