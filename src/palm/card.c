/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The card, from the SD specification's part on SPI mode: a command of six bytes, a byte of nothing, the answer, and for
// a read a token, the block and its checksum. For a write those come the other way, and then a byte that says what became
// of the block.
#include "card.h"

#include "disk.h"

#include <string.h>

enum { IDLE = 0x01, ILLEGAL = 0x04, MISPLACED = 0x20, BEYOND = 0x40 };
enum { GAP = 2, TOKEN = 0xfe, AROUND = GAP + 1 + 2 };   // round a block: a wait, a token, and a checksum after it

static uint32_t little(const uint8_t* p) { return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }

uint32_t palmCardBlocks(const uint8_t* data, size_t size) {
	if (size < 64 * 1024 || size > 1u << 30 || data[510] != 0x55 || data[511] != 0xaa) {
		return 0;
	}
	uint32_t blocks = (uint32_t) ((size + CARD_BLOCK - 1) / CARD_BLOCK);
	if (!memcmp(data + 0x36, "FAT", 3)) {
		return blocks;
	}
	// A partition table, whose partitions may go on past what a trimmed image has
	bool some = false;
	for (int i = 0; i < 4; i++) {
		const uint8_t* const p = data + 0x1be + 16 * i;
		uint32_t const start = little(p + 8), length = little(p + 12);
		if ((p[4] == 1 || p[4] == 4 || p[4] == 6 || p[4] == 11 || p[4] == 12 || p[4] == 14) && start && start < blocks && length && length <= 1u << 21) {
			some = true;
			blocks = start + length > blocks ? start + length : blocks;
		}
	}
	return some ? blocks : 0;
}

uint8_t palmCardCrc7(const uint8_t* p, int bytes) {
	uint8_t crc = 0;
	while (bytes--) {
		uint8_t in = *p++;
		for (int i = 0; i < 8; i++, in = (uint8_t) (in << 1)) {
			crc = (uint8_t) (crc << 1 ^ ((crc ^ in) & 0x80 ? 0x12 : 0));
		}
	}
	return (uint8_t) (crc | 1);
}

static uint16_t crc16(uint16_t crc, uint8_t in) {
	crc = (uint16_t) (crc ^ in << 8);
	for (int i = 0; i < 8; i++) {
		crc = (uint16_t) (crc << 1 ^ (crc & 0x8000 ? 0x1021 : 0));
	}
	return crc;
}

void palmCardReset(struct PalmCard* card, struct PalmDisk* disk) {
	palmDiskStop(disk);
	bool const in = card->in;
	memset(card, 0, sizeof(*card));
	card->in = in;
	card->out = 0xff;
	card->blockLength = CARD_BLOCK;
}

void palmCardDeselect(struct PalmCard* card, struct PalmDisk* disk) {
	palmDiskStop(disk);
	card->bits = card->got = card->length = card->at = 0;
	card->left = 0;
	card->stream = false;
	card->out = 0xff;
}

void palmCardLoaded(struct PalmCard* card) {
	unsigned char flags[4];
	memcpy(flags, card, sizeof(flags));   // (in, ready, special and stream, whatever a made-up state has there)
	card->in = flags[0] != 0;
	card->ready = flags[1] != 0;
	card->special = flags[2] != 0;
	card->stream = flags[3] != 0;
	card->bits &= 7;
	card->got = card->got > 5 ? 0 : card->got;
	card->length = card->length > CARD_REPLY ? CARD_REPLY : card->length;
	card->at = card->at > card->length ? card->length : card->at;
	card->blockLength = !card->blockLength || card->blockLength > CARD_BLOCK ? CARD_BLOCK : card->blockLength;
	card->left = card->left > card->blockLength + AROUND ? 0 : card->left;
}

static void answer(struct PalmCard* card, uint8_t flags) {
	card->reply[0] = 0xff;
	card->reply[1] = (uint8_t) (flags | (card->ready ? 0 : IDLE));
	card->length = 2;
	card->at = 0;
}

static void more(struct PalmCard* card, uint8_t byte) { card->reply[card->length++] = byte; }

// A register, as a block of its own
static void block(struct PalmCard* card, const uint8_t* data, int bytes) {
	uint16_t crc = 0;
	for (int i = 0; i < GAP; i++) {
		more(card, 0xff);
	}
	more(card, TOKEN);
	for (int i = 0; i < bytes; i++) {
		more(card, data[i]);
		crc = crc16(crc, data[i]);
	}
	more(card, (uint8_t) (crc >> 8));
	more(card, (uint8_t) crc);
}

void palmCardSpecific(uint8_t csd[16], uint32_t blocks) {
	// Its size: a number of up to twelve bits, times 4 to 512 blocks
	unsigned times = 0;
	while (times < 7 && blocks > 4096u << (times + 2)) {
		times++;
	}
	uint32_t size = (blocks + (4u << times) - 1) >> (times + 2);
	size = (size > 4096 ? 4096 : size) - 1;
	static const uint8_t usual[16] = { 0x00, 0x26, 0x00, 0x32, 0x5f, 0x59, 0x80, 0, 0x1b, 0x6c, 0x4f, 0x80, 0x0a, 0x40, 0 };
	memcpy(csd, usual, 16);
	csd[6] |= (uint8_t) (size >> 10);
	csd[7] = (uint8_t) (size >> 2);
	csd[8] |= (uint8_t) (size << 6);
	csd[9] |= (uint8_t) (times >> 1);
	csd[10] |= (uint8_t) (times << 7);
	csd[15] = palmCardCrc7(csd, 15);
}

void palmCardIdentity(uint8_t cid[16]) {
	memcpy(cid, "\0PDCARDS\x10\0\0\0\1\0\x15", 15);   // no maker's; May 2001
	cid[15] = palmCardCrc7(cid, 15);
}

static void obey(struct PalmCard* card, struct PalmDisk* disk) {
	uint32_t const blocks = disk->blocks;
	uint8_t const number = card->command[0] & 0x3f;
	uint32_t const argument = (uint32_t) card->command[1] << 24 | (uint32_t) card->command[2] << 16 | (uint32_t) card->command[3] << 8 | card->command[4];
	bool const special = card->special;
	uint8_t registers[64] = { 0 };
	card->special = false;
	card->left = 0;
	card->stream = false;
	palmDiskStop(disk);
	if (special && number == 41) {   // its start
		card->ready = true;
		answer(card, 0);
		return;
	}
	if (special && number == 51 && card->ready) {   // what of the specification it has
		registers[1] = 0x25;
		answer(card, 0);
		block(card, registers, 8);
		return;
	}
	if (special && number == 13 && card->ready) {
		answer(card, 0);
		more(card, 0);
		block(card, registers, 64);
		return;
	}
	if (special && number == 22 && card->ready) {   // how many blocks the last write got to it
		for (int i = 0; i < 4; i++) {
			registers[i] = (uint8_t) (disk->written->taken >> (24 - 8 * i));
		}
		answer(card, 0);
		block(card, registers, 4);
		return;
	}
	if (special && (number == 23 || number == 42) && card->ready) {   // (how many will come, and a resistor)
		answer(card, 0);
		return;
	}
	switch (number) {
	case 0:
		palmCardReset(card, disk);
		answer(card, 0);
		return;
	case 1:
		card->ready = true;
		answer(card, 0);
		return;
	case 55:
		answer(card, 0);
		card->special = true;
		return;
	case 58:   // the voltages it takes
		answer(card, 0);
		more(card, card->ready ? 0x80 : 0);
		more(card, 0xff);
		more(card, 0x80);
		more(card, 0);
		return;
	case 59:
		answer(card, 0);
		return;
	}
	if (!card->ready) {
		answer(card, ILLEGAL);
		return;
	}
	switch (number) {
	case 9:
		palmCardSpecific(registers, blocks);
		answer(card, 0);
		block(card, registers, 16);
		return;
	case 10:
		palmCardIdentity(registers);
		answer(card, 0);
		block(card, registers, 16);
		return;
	case 12:
		answer(card, 0);
		return;
	case 13:
		answer(card, 0);
		more(card, 0);
		return;
	case 16:
		if (!argument || argument > CARD_BLOCK) {
			answer(card, BEYOND);
			return;
		}
		card->blockLength = (uint16_t) argument;
		answer(card, 0);
		return;
	case 17:
	case 18:
		if (argument / CARD_BLOCK >= blocks) {
			answer(card, BEYOND);
			return;
		}
		if (argument % CARD_BLOCK + card->blockLength > CARD_BLOCK) {
			answer(card, MISPLACED);
			return;
		}
		answer(card, 0);
		card->address = argument;
		card->stream = number == 18;
		card->left = card->blockLength + AROUND;
		return;
	case 24:
	case 25:
		if (argument / CARD_BLOCK >= blocks) {
			answer(card, BEYOND);
			return;
		}
		if (argument % CARD_BLOCK || card->blockLength != CARD_BLOCK) {
			answer(card, MISPLACED);
			return;
		}
		answer(card, 0);
		palmDiskTake(disk, argument, number == 24 ? DISK_ONE : DISK_MANY);
		return;
	case 32:
	case 33:
		if (argument / CARD_BLOCK >= blocks) {
			answer(card, BEYOND);
			return;
		}
		*(number == 32 ? &disk->written->eraseFrom : &disk->written->eraseTo) = argument / CARD_BLOCK;
		answer(card, 0);
		return;
	case 38:
		answer(card, palmDiskErase(disk, disk->written->eraseFrom, disk->written->eraseTo) ? 0 : BEYOND);
		return;
	default:
		answer(card, ILLEGAL);
		return;
	}
}

// The next byte it has to say
static uint8_t say(struct PalmCard* card, const struct PalmDisk* disk) {
	if (card->at < card->length) {
		return card->reply[card->at++];
	}
	if (!card->left) {
		return 0xff;
	}
	unsigned const at = card->blockLength + AROUND - card->left--;
	if (at < GAP) {
		return 0xff;
	}
	if (at == GAP) {
		card->crc = 0;
		return TOKEN;
	}
	if (at <= GAP + (unsigned) card->blockLength) {
		uint32_t const from = card->address + (at - GAP - 1);
		const uint8_t* const data = palmDiskBlock(disk, from / CARD_BLOCK);
		uint8_t const byte = data ? data[from % CARD_BLOCK] : 0;
		card->crc = crc16(card->crc, byte);
		return byte;
	}
	if (card->left) {
		return (uint8_t) (card->crc >> 8);
	}
	if (card->stream && ((uint64_t) card->address + card->blockLength) / CARD_BLOCK < disk->blocks) {
		card->address += card->blockLength;
		card->left = card->blockLength + AROUND;
	}
	return (uint8_t) card->crc;
}

// A byte of what is to be written; false when it is none, and may be a command's
static bool take(struct PalmCard* card, struct PalmDisk* disk, uint8_t byte) {
	enum { TOKEN_MANY = 0xfc, TOKEN_END = 0xfd, TAKEN = 0xe5, NOT_WRITTEN = 0xed };
	struct PalmWritten* const w = disk->written;
	if (!w->taking || card->at < card->length) {
		return false;
	}
	if (!w->begun) {
		if (byte == (w->taking == DISK_ONE ? TOKEN : TOKEN_MANY)) {
			w->begun = 1;
			w->got = 0;
		} else if (byte == TOKEN_END && w->taking == DISK_MANY) {
			w->taking = DISK_IDLE;
			card->length = card->at = 0;
			more(card, 0xff);
			more(card, 0);   // (busy for a moment)
		} else {
			return false;
		}
		return true;
	}
	if (w->got < CARD_BLOCK) {
		w->block[w->got] = byte;
	}
	if (++w->got < CARD_BLOCK + 2) {   // (its checksum isn't looked at in this mode)
		return true;
	}
	bool const good = palmDiskWrite(disk, w->address / CARD_BLOCK, w->block);
	card->length = card->at = 0;
	more(card, good ? TAKEN : NOT_WRITTEN);
	more(card, 0);
	w->begun = 0;
	w->taken += good;
	w->address += CARD_BLOCK;
	w->taking = w->taking == DISK_ONE ? DISK_IDLE : w->taking;
	return true;
}

uint16_t palmCardExchange(struct PalmCard* card, struct PalmDisk* disk, uint16_t out, unsigned bits) {
	uint16_t in = 0;
	while (bits--) {
		in = (uint16_t) (in << 1 | card->out >> 7);
		card->out = (uint8_t) (card->out << 1 | 1);
		card->shift = (uint8_t) (card->shift << 1 | (out >> bits & 1));
		if (++card->bits < 8) {
			continue;
		}
		card->bits = 0;
		if (!card->got && take(card, disk, card->shift)) {
			// (it was)
		} else if (card->got || (card->shift & 0xc0) == 0x40) {
			card->command[card->got++] = card->shift;
			if (card->got == 6) {
				card->got = 0;
				obey(card, disk);
			}
		}
		card->out = say(card, disk);
	}
	return in;
}
