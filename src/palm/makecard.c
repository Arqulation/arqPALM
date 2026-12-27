/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */

// A memory card made for a Zodiac's game that has files of its own beside its program. Tapwave's library looks for them in
// /PALM/Programs/<the program's name>-<its mark>/, so they go there, or in the folder the program has written in it, on a card
// with one partition of FAT16
#include "files.h"

#include "card.h"

#include <stdlib.h>
#include <string.h>

enum { PARTITION = 64, ROOT_BLOCKS = 32, CLUSTER_BLOCKS = 32, CLUSTER = CLUSTER_BLOCKS * CARD_BLOCK, CLUSTERS_LEAST = 4200, CLUSTERS_MOST = 60000 };
enum { ENTRY = 32, LONG_PART = 13, NAME_MOST = 255, IS_FOLDER = 0x10, IS_LABEL = 0x08, IS_LONG = 0x0f, LAST_LONG = 0x40, DATE = (2005 - 1980) << 9 | 1 << 5 | 1 };

struct Node {
	const char* name;      // (not ended)
	unsigned length;
	const uint8_t* data;   // NULL for a folder
	uint32_t size;         // a folder's: of its entries
	int parent;            // -1 in the root
	uint32_t cluster, clusters;
};

struct Tree {
	struct Node* of;
	int count, room;
};

static void put(uint8_t* p, uint32_t value, int bytes) {
	for (int i = 0; i < bytes; ++i) {
		p[i] = (uint8_t) (value >> 8 * i);
	}
}

static uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t) (c + 32) : c; }

static bool sameName(const struct Node* n, const char* name, unsigned length) {
	bool same = n->length == length;
	for (unsigned i = 0; same && i < length; ++i) {
		same = lower((uint8_t) n->name[i]) == lower((uint8_t) name[i]);
	}
	return same;
}

// The one of that name in a folder, a new one if there is none; -1 without memory
static int node(struct Tree* t, int parent, const char* name, unsigned length) {
	for (int i = 0; i < t->count; ++i) {
		if (t->of[i].parent == parent && sameName(&t->of[i], name, length)) {
			return i;
		}
	}
	if (t->count == t->room) {
		int const room = t->room ? t->room * 2 : 64;
		struct Node* const more = realloc(t->of, (size_t) room * sizeof(*more));
		if (!more) {
			return -1;
		}
		t->of = more;
		t->room = room;
	}
	t->of[t->count] = (struct Node) { name, length, NULL, 0, parent, 0, 0 };
	return t->count++;
}

// A path's last part, and the folders before it
static int nodeAt(struct Tree* t, int parent, const char* path, unsigned length) {
	int at = parent;
	for (unsigned from = 0; from < length;) {
		unsigned to = from;
		while (to < length && path[to] != '/') {
			++to;
		}
		unsigned const part = to - from;
		bool const nothing = !part || (path[from] == '.' && (part == 1 || (part == 2 && path[from + 1] == '.')));
		if (part > NAME_MOST || (at >= 0 && t->of[at].data)) {
			return -1;
		}
		if (!nothing && (at = node(t, at, path + from, part)) < 0) {
			return -1;
		}
		from = to + 1;
	}
	return at;
}

static unsigned entriesOf(const struct Node* n) { return 1 + (n->length + LONG_PART - 1) / LONG_PART; }

// Its entries: the parts of its whole name, last part first, then the one with a short name, which is only a number to tell it by
static uint8_t* writeEntries(uint8_t* at, const struct Node* n, int number) {
	static const uint8_t places[LONG_PART] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
	uint8_t brief[11];
	memset(brief, ' ', sizeof(brief));
	brief[0] = 'F';
	brief[1] = '~';
	for (int i = 6; i > 1; --i, number /= 10) {
		brief[i] = (uint8_t) ('0' + number % 10);
	}
	uint8_t sum = 0;
	for (int i = 0; i < 11; ++i) {
		sum = (uint8_t) ((sum << 7 | sum >> 1) + brief[i]);
	}
	int const parts = (int) entriesOf(n) - 1;
	for (int part = parts; part; --part, at += ENTRY) {
		at[0] = (uint8_t) (part | (part == parts ? LAST_LONG : 0));
		at[11] = IS_LONG;
		at[13] = sum;
		for (unsigned i = 0; i < LONG_PART; ++i) {
			unsigned const from = (unsigned) (part - 1) * LONG_PART + i;
			put(at + places[i], from < n->length ? (uint8_t) n->name[from] : from == n->length ? 0 : 0xffff, 2);
		}
	}
	memcpy(at, brief, sizeof(brief));
	at[11] = n->data ? 0 : IS_FOLDER;
	put(at + 24, DATE, 2);
	put(at + 26, n->cluster, 2);
	put(at + 28, n->data ? n->size : 0, 4);
	return at + ENTRY;
}

static uint8_t* image(struct Tree* t, size_t* size) {
	uint32_t next = 2;
	for (int i = 0; i < t->count; ++i) {
		struct Node* const n = &t->of[i];
		if (!n->data) {
			n->size = 2 * ENTRY;
			for (int j = 0; j < t->count; ++j) {
				n->size += t->of[j].parent == i ? entriesOf(&t->of[j]) * ENTRY : 0;
			}
		}
		n->cluster = next;
		n->clusters = (n->size + CLUSTER - 1) / CLUSTER;
		if (n->clusters > CLUSTERS_MOST || (next += n->clusters) > CLUSTERS_MOST) {
			return NULL;
		}
	}
	uint32_t const clusters = next < CLUSTERS_LEAST ? CLUSTERS_LEAST : next;
	uint32_t const table = ((clusters + 2) * 2 + CARD_BLOCK - 1) / CARD_BLOCK, root = 1 + 2 * table, first = root + ROOT_BLOCKS;
	uint32_t const blocks = first + clusters * CLUSTER_BLOCKS;
	*size = (size_t) (PARTITION + first + (next - 2) * CLUSTER_BLOCKS) * CARD_BLOCK;   // what is empty at its end is left out
	uint8_t* const card = calloc(1, *size);
	if (!card) {
		return NULL;
	}
	uint8_t* const entry = card + 0x1be;
	entry[4] = blocks < 65536 ? 4 : 6;
	put(entry + 8, PARTITION, 4);
	put(entry + 12, blocks, 4);
	put(card + 510, 0xaa55, 2);

	uint8_t* const boot = card + PARTITION * CARD_BLOCK;
	memcpy(boot, "\xeb\x3c\x90" "ARQ     ", 11);
	put(boot + 11, CARD_BLOCK, 2);
	boot[13] = CLUSTER_BLOCKS;
	put(boot + 14, 1, 2);
	boot[16] = 2;
	put(boot + 17, ROOT_BLOCKS * CARD_BLOCK / ENTRY, 2);
	put(boot + (blocks < 65536 ? 19 : 32), blocks, blocks < 65536 ? 2 : 4);
	boot[21] = 0xf8;
	put(boot + 22, table, 2);
	put(boot + 24, 32, 2);
	put(boot + 26, 8, 2);
	put(boot + 28, PARTITION, 4);
	boot[36] = 0x80;
	boot[38] = 0x29;
	put(boot + 39, 1, 4);
	memcpy(boot + 43, "GAME CARD  FAT16   ", 19);
	put(boot + 510, 0xaa55, 2);

	uint8_t* const map = boot + CARD_BLOCK;
	put(map, 0xfff8, 2);
	put(map + 2, 0xffff, 2);
	uint8_t* at = boot + (size_t) root * CARD_BLOCK;
	memcpy(at, "GAME CARD  ", 11);
	at[11] = IS_LABEL;
	put(at + 24, DATE, 2);
	at += ENTRY;
	for (int i = 0; i < t->count; ++i) {
		if (t->of[i].parent < 0) {
			at = writeEntries(at, &t->of[i], i);
		}
	}
	for (int i = 0; i < t->count; ++i) {
		const struct Node* const n = &t->of[i];
		uint8_t* const to = boot + ((size_t) first + (size_t) (n->cluster - 2) * CLUSTER_BLOCKS) * CARD_BLOCK;
		for (uint32_t c = 0; c < n->clusters; ++c) {
			put(map + (size_t) (n->cluster + c) * 2, c + 1 < n->clusters ? n->cluster + c + 1 : 0xffff, 2);
		}
		if (n->data) {
			memcpy(to, n->data, n->size);
			continue;
		}
		at = to;
		for (int dots = 1; dots < 3; ++dots, at += ENTRY) {
			memset(at, ' ', 11);
			memset(at, '.', (size_t) dots);
			at[11] = IS_FOLDER;
			put(at + 24, DATE, 2);
			put(at + 26, dots == 1 ? n->cluster : n->parent < 0 ? 0 : t->of[n->parent].cluster, 2);
		}
		for (int j = 0; j < t->count; ++j) {
			if (t->of[j].parent == i) {
				at = writeEntries(at, &t->of[j], j);
			}
		}
	}
	memcpy(map + (size_t) table * CARD_BLOCK, map, (size_t) table * CARD_BLOCK);
	return card;
}

// The folder a program names itself, "/PALM/Programs/<name>/" somewhere in it; NULL when there is none
static const char* ownFolder(const struct PalmDatabase* d, unsigned* length) {
	static const char start[] = "/palm/programs/";
	enum { START = sizeof(start) - 1 };
	for (size_t at = 0; at + START < d->size; ++at) {
		unsigned same = 0;
		while (same < START && lower(d->data[at + same]) == (uint8_t) start[same]) {
			++same;
		}
		if (same < START) {
			continue;
		}
		const uint8_t* const name = d->data + at + START;
		size_t const most = d->size - at - START;
		unsigned n = 0;
		while (n < most && n <= NAME_MOST && name[n] >= ' ' && name[n] < 0x7f && name[n] != '/' && name[n] != '%') {
			++n;
		}
		if (n && n < most && n <= NAME_MOST && name[n] == '/') {
			*length = n;
			return (const char*) name;
		}
	}
	return NULL;
}

void palmFilesMakeCard(struct PalmFiles* files) {
	static const char programs[] = "PALM/Programs";
	struct Tree tree = { NULL, 0, 0 };
	if (files->card || !files->looseCount || files->program < 0) {
		return;
	}
	// The program's name, less its ending if it has one, and with its mark once
	const struct PalmDatabase* const d = &files->of[files->program];
	const char* const name = (const char*) d->data;
	enum { NAME = 32, CREATOR = 64 };
	unsigned length = (unsigned) strnlen(name, NAME);
	length -= length > 4 && !memcmp(name + length - 4, ".prc", 4) ? 4 : 0;
	length -= length > 5 && name[length - 5] == '-' && !memcmp(name + length - 4, d->data + CREATOR, 4) ? 5 : 0;
	char named[NAME + 5];
	memcpy(named, name, length);
	named[length] = '-';
	memcpy(named + length + 1, d->data + CREATOR, 4);
	unsigned ownLength = 0;
	const char* const own = ownFolder(d, &ownLength);
	int folder = nodeAt(&tree, -1, programs, sizeof(programs) - 1);
	folder = folder < 0 ? -1 : node(&tree, folder, own ? own : named, own ? ownLength : length + 5);
	bool good = folder >= 0;
	for (int i = 0; good && i < files->looseCount; ++i) {
		const struct PalmLoose* const l = &files->loose[i];
		int const at = nodeAt(&tree, folder, l->name, (unsigned) strlen(l->name));
		if (at > folder) {
			tree.of[at].data = l->data;
			tree.of[at].size = l->size;
		}
	}
	if (good) {
		files->card = image(&tree, &files->cardSize);
	}
	free(tree.of);
	palmFilesDropLoose(files);
}
