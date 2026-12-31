/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */

// The T3's memory card slot: a Winbond W86L488 on the chip's third memory bank, by what the system's driver does with it, and
// behind it an SD card in the SD specification's own mode, of four data lines. What the card holds is a PalmDisk; the Zodiac's
// slot has the same one (mx1.c).
#include "t3.h"

#include "palm/card.h"

#include <string.h>

// Its registers, of 16 bits
enum { COMMAND = 0, CONTROL = 2, DATA = 4, EVENTS = 6, PINS = 8, PIN_EVENTS = 10, INDEX = 12, INDEXED = 14 };
// Those behind the index
enum { SETUP = 0, MODE = 1, FIFO = 8, IDENTITY = 10, REGISTERS = 16 };
enum { CLOCK_ON = 0x10, RESETS = 0x60, HAS_ANSWER = 0x1000, WANTS_DATA = 0x4000 };
enum { TIMEOUT = 0x01, BLOCK_TAKEN = 0x08, DATA_DONE = 0x40, ANSWERED = 0x80 };   // (in the high half, and what lets them interrupt in the low one)
enum { CARD_IN = 0x0100, UNLOCKED = 0x0200 /* its switch lets it be written */, START_CLOCKS = 0x10 };
enum { FIFO_DATA = 0x8000 /* (or, for a block to the card, room for it) */, FIFO_DEPTH = 64 };

// The card's own states, as its status has them
enum { IDLE, READY, IDENTIFIED, STANDBY, TRANSFER, SENDING, TAKING };
enum { ILLEGAL = 1 << 22, FAILED = 1 << 19, BAD_LENGTH = 1 << 29, MISPLACED = 1 << 30, BEYOND = 1u << 31, FOR_DATA = 1 << 8, SPECIAL = 1 << 5 };
enum { CARD_ADDRESS = 1 };

static void cardReset(struct T3* t3) {
	struct T3Slot* const s = &t3->slot;
	s->cardState = IDLE;
	s->special = s->stream = false;
	s->errors = 0;
	s->blockLength = CARD_BLOCK;
	s->left = 0;
	palmDiskStop(&t3->card);
}

void t3SlotReset(struct T3* t3) {
	memset(&t3->slot, 0, sizeof(t3->slot));
	cardReset(t3);
}

struct PalmDisk t3Insert(struct T3* t3, struct PalmDisk card) {
	struct PalmDisk const before = t3->card;
	cardReset(t3);
	t3->card = card;
	cardReset(t3);
	return before;
}

void t3SlotLoaded(struct T3* t3) {
	struct T3Slot* const s = &t3->slot;
	unsigned char flags[2];
	memcpy(&flags[0], &s->special, 1);   // (whatever a made-up state has there)
	memcpy(&flags[1], &s->stream, 1);
	s->special = flags[0] != 0;
	s->stream = flags[1] != 0;
	s->written %= 3;
	s->answerSize = s->answerSize > sizeof(s->answer) ? sizeof(s->answer) : s->answerSize;
	s->answerAt = s->answerAt > s->answerSize ? s->answerSize : s->answerAt;
	s->blockLength = !s->blockLength || s->blockLength > CARD_BLOCK ? CARD_BLOCK : s->blockLength;
	s->registerSize = s->registerSize > sizeof(s->registers) ? sizeof(s->registers) : s->registerSize;
	s->left = s->left > CARD_BLOCK ? 0 : s->left;
}

static void answerWith(struct T3Slot* s, uint8_t first, uint32_t value) {
	uint8_t* const a = s->answer;
	a[0] = first;
	for (int i = 0; i < 4; ++i) {
		a[1 + i] = (uint8_t) (value >> (24 - 8 * i));
	}
	a[5] = palmCardCrc7(a, 5);
	s->answerSize = 6;
}

static void longAnswer(struct T3Slot* s, const uint8_t bytes[16]) {
	s->answer[0] = 0x3f;
	memcpy(s->answer + 1, bytes, 16);
	s->answerSize = 17;
}

static uint32_t cardStatus(struct T3Slot* s, unsigned state) {
	uint32_t const status = s->errors | state << 9 | FOR_DATA | (s->special ? SPECIAL : 0);
	s->errors = 0;
	return status;
}

static void sendRegister(struct T3Slot* s, const uint8_t* bytes, unsigned size) {
	memcpy(s->registers, bytes, size);
	s->registerSize = (uint8_t) size;
	s->left = (uint16_t) size;
	s->stream = false;
	s->cardState = SENDING;
}

// What the card does with a command, and its answer if it has one; whether it was one that has none
static bool obey(struct T3* t3, uint8_t number, uint32_t argument) {
	struct T3Slot* const s = &t3->slot;
	uint32_t const blocks = t3->card.blocks;
	unsigned const state = s->cardState;
	bool const special = s->special, mine = argument >> 16 == CARD_ADDRESS;
	uint8_t bytes[64] = { 0 };
	s->special = false;
	if (number == 0) {
		cardReset(t3);
		return true;
	}
	if (special && number == 41 && state <= READY) {
		if (argument & 0xffffff) {
			s->cardState = READY;
		}
		answerWith(s, 0x3f, 0x80ff8000);   // the voltages it takes, and that it has started
		s->answer[5] = 0xff;
		return false;
	}
	if (special && state == TRANSFER) {
		switch (number) {
		case 6:    // how many data lines
		case 42:   // the resistor on the last of them
			answerWith(s, number, cardStatus(s, state) | SPECIAL);
			return false;
		case 13:
			answerWith(s, number, cardStatus(s, state) | SPECIAL);
			sendRegister(s, bytes, 64);
			return false;
		case 22:   // how many blocks the last write got to it
			for (int i = 0; i < 4; ++i) {
				bytes[i] = (uint8_t) (t3->card.written->taken >> (24 - 8 * i));
			}
			answerWith(s, number, cardStatus(s, state) | SPECIAL);
			sendRegister(s, bytes, 4);
			return false;
		case 23:   // how many will come
			answerWith(s, number, cardStatus(s, state) | SPECIAL);
			return false;
		case 51:   // what of the specification it has
			bytes[1] = 0x25;
			answerWith(s, number, cardStatus(s, state) | SPECIAL);
			sendRegister(s, bytes, 8);
			return false;
		default:
			break;
		}
	}
	switch (number) {
	case 2:
		if (state != READY) {
			break;
		}
		palmCardIdentity(bytes);
		longAnswer(s, bytes);
		s->cardState = IDENTIFIED;
		return false;
	case 3:
		if (state != IDENTIFIED && state != STANDBY) {
			break;
		}
		answerWith(s, number, (uint32_t) CARD_ADDRESS << 16 | (cardStatus(s, state) & 0x1fff));
		s->cardState = STANDBY;
		return false;
	case 7:
		if (state < STANDBY) {
			break;
		}
		s->left = 0;
		if (!mine) {
			s->cardState = STANDBY;
			return true;
		}
		answerWith(s, number, cardStatus(s, state));
		s->cardState = TRANSFER;
		return false;
	case 9:
	case 10:
		if (state != STANDBY || !mine) {
			break;
		}
		if (number == 9) {
			palmCardSpecific(bytes, blocks);
		} else {
			palmCardIdentity(bytes);
		}
		longAnswer(s, bytes);
		return false;
	case 12:
		if (state < TRANSFER) {
			break;
		}
		answerWith(s, number, cardStatus(s, state));
		s->cardState = TRANSFER;
		s->left = 0;
		s->stream = false;
		palmDiskStop(&t3->card);
		return false;
	case 13:
		if (state < STANDBY || !mine) {
			break;
		}
		answerWith(s, number, cardStatus(s, state));
		return false;
	case 15:
		return true;
	case 16:
		if (state != TRANSFER) {
			break;
		}
		if (!argument || argument > CARD_BLOCK) {
			s->errors |= BAD_LENGTH;
		} else {
			s->blockLength = (uint16_t) argument;
		}
		answerWith(s, number, cardStatus(s, state));
		return false;
	case 17:
	case 18:
		if (state != TRANSFER) {
			break;
		}
		if (argument / CARD_BLOCK >= blocks) {
			s->errors |= BEYOND;
		} else if (argument % CARD_BLOCK + s->blockLength > CARD_BLOCK) {
			s->errors |= MISPLACED;
		} else {
			s->address = argument;
			s->registerSize = 0;
			s->left = s->blockLength;
			s->stream = number == 18;
			s->cardState = SENDING;
		}
		answerWith(s, number, cardStatus(s, state));
		return false;
	case 24:
	case 25:
		if (state != TRANSFER) {
			break;
		}
		if (argument / CARD_BLOCK >= blocks) {
			s->errors |= BEYOND;
		} else if (argument % CARD_BLOCK || s->blockLength != CARD_BLOCK) {
			s->errors |= MISPLACED;
		} else {
			palmDiskTake(&t3->card, argument, number == 24 ? DISK_ONE : DISK_MANY);
			s->cardState = TAKING;
		}
		answerWith(s, number, cardStatus(s, state));
		return false;
	case 32:
	case 33:
		if (state != TRANSFER) {
			break;
		}
		if (argument / CARD_BLOCK >= blocks) {
			s->errors |= BEYOND;
		} else {
			*(number == 32 ? &t3->card.written->eraseFrom : &t3->card.written->eraseTo) = argument / CARD_BLOCK;
		}
		answerWith(s, number, cardStatus(s, state));
		return false;
	case 38:
		if (state != TRANSFER) {
			break;
		}
		s->errors |= palmDiskErase(&t3->card, t3->card.written->eraseFrom, t3->card.written->eraseTo) ? 0 : FAILED;
		answerWith(s, number, cardStatus(s, state));
		return false;
	case 55:
		if (state > IDLE && state < STANDBY) {
			s->special = true;
			answerWith(s, number, cardStatus(s, state));
			return false;
		}
		if (state >= STANDBY && !mine) {
			break;
		}
		s->special = true;
		answerWith(s, number, cardStatus(s, state));
		return false;
	default:
		break;
	}
	s->errors |= ILLEGAL;
	return false;
}

bool t3CardCommand(struct T3* t3, uint8_t number, uint32_t argument) {
	struct T3Slot* const s = &t3->slot;
	bool silent = number == 0;
	s->answerSize = s->answerAt = 0;
	++t3->cardCommands;
	if (t3->card.blocks) {
		silent = obey(t3, number, argument);
	}
	if (t3->log) {
		t3->log(t3, "card command", number, argument);
	}
	return s->answerSize || silent;
}

static void command(struct T3* t3) {
	struct T3Slot* const s = &t3->slot;
	uint32_t const argument = (uint32_t) (s->command[0] & 0xff) << 24 | (uint32_t) s->command[1] << 8 | s->command[2] >> 8;
	s->events |= t3CardCommand(t3, s->command[0] >> 8 & 63, argument) ? ANSWERED : TIMEOUT;
}

const uint8_t* t3CardRun(struct T3* t3, uint32_t* size) {
	struct T3Slot* const s = &t3->slot;
	uint32_t const from = s->address + (s->blockLength - s->left), rest = CARD_BLOCK - from % CARD_BLOCK;
	const uint8_t* const data = s->left > 1 && !s->registerSize ? palmDiskBlock(&t3->card, from / CARD_BLOCK) : NULL;
	if (!data) {
		return NULL;
	}
	*size = *size < rest ? *size : rest;
	*size = *size < s->left - 1u ? *size : s->left - 1u;
	s->left = (uint16_t) (s->left - *size);
	return data + from % CARD_BLOCK;
}

uint8_t t3CardByte(struct T3* t3) {
	struct T3Slot* const s = &t3->slot;
	uint8_t byte = 0;
	if (!s->left) {
		return 0;
	}
	if (s->registerSize) {
		byte = s->registers[(uint8_t) (s->registerSize - s->left) & 63];
	} else {
		uint32_t const from = s->address + (s->blockLength - s->left);
		const uint8_t* const data = palmDiskBlock(&t3->card, from / CARD_BLOCK);
		byte = data ? data[from % CARD_BLOCK] : 0;
	}
	if (--s->left == 0) {
		s->events |= DATA_DONE;
		if (s->stream && !s->registerSize && ((uint64_t) s->address + s->blockLength) / CARD_BLOCK < t3->card.blocks) {
			s->address += s->blockLength;
			s->left = s->blockLength;
		} else if (!s->stream) {
			s->cardState = TRANSFER;
		}
	}
	return byte;
}

unsigned t3CardWaits(const struct T3* t3) {
	return t3->slot.cardState == TAKING && t3->card.blocks && t3->card.written->taking ? CARD_BLOCK - t3->card.written->got % CARD_BLOCK : 0;
}

void t3CardPut(struct T3* t3, uint8_t byte) {
	struct T3Slot* const s = &t3->slot;
	struct PalmWritten* const w = t3->card.written;
	if (!t3CardWaits(t3)) {
		return;
	}
	w->got %= CARD_BLOCK;
	w->block[w->got++] = byte;
	if (w->got < CARD_BLOCK) {
		return;
	}
	w->got = 0;
	if (palmDiskWrite(&t3->card, w->address / CARD_BLOCK, w->block)) {
		++w->taken;
	} else {
		s->errors |= w->address / CARD_BLOCK >= t3->card.blocks ? BEYOND : FAILED;
	}
	w->address += CARD_BLOCK;
	s->events |= BLOCK_TAKEN;
	if (w->taking == DISK_ONE) {
		palmDiskStop(&t3->card);
		s->cardState = TRANSFER;
	}
}

static void interrupts(struct T3* t3) {
	struct T3Slot* const s = &t3->slot;
	t3Pin(t3, T3_PIN_SLOT, !(s->events & s->lets));
}

uint16_t t3SlotRead(struct T3* t3, uint32_t at) {
	struct T3Slot* const s = &t3->slot;
	uint16_t value = 0;
	switch (at & 14) {
	case COMMAND:
		for (int i = 0; i < 2; ++i) {
			value = (uint16_t) (value << 8 | (s->answerAt < s->answerSize ? s->answer[s->answerAt++] : 0));
		}
		return value;
	case CONTROL:
		return s->control | (s->answerAt < s->answerSize ? HAS_ANSWER : 0) | (t3CardWaits(t3) ? WANTS_DATA : 0);
	case DATA:
		value = (uint16_t) (t3CardByte(t3) << 8);
		value |= t3CardByte(t3);
		interrupts(t3);
		return value;
	case EVENTS:
		return (uint16_t) (s->events << 8 | s->lets);
	case PINS:
		return (uint16_t) (s->pins | (t3->card.blocks ? CARD_IN | UNLOCKED : 0));
	case PIN_EVENTS:
		return s->pinLets;
	case INDEX:
		return s->index;
	case INDEXED:
		switch (s->index >> 1) {
		case FIFO: {
			if (t3CardWaits(t3)) {
				return FIFO_DATA | FIFO_DEPTH << 8;   // (it goes to the card at once, so all of it is free)
			}
			unsigned const count = (s->left + 1u) / 2;
			return count ? (uint16_t) (FIFO_DATA | (count > FIFO_DEPTH ? FIFO_DEPTH : count) << 8) : 0;
		}
		case IDENTITY:
			return 0x488c;
		case SETUP:
			return s->indexed[SETUP] & 0x0fbf;   // (the rest say that it is at work)
		default:
			return s->indexed[s->index >> 1];
		}
	default:
		return 0;
	}
}

void t3SlotWrite(struct T3* t3, uint32_t at, uint16_t value) {
	struct T3Slot* const s = &t3->slot;
	switch (at & 14) {
	case COMMAND:
		s->command[s->written++] = value;
		if (s->written == 3) {
			s->written = 0;
			command(t3);
		}
		break;
	case DATA:
		t3CardPut(t3, (uint8_t) (value >> 8));
		t3CardPut(t3, (uint8_t) value);
		break;
	case CONTROL:
		if (value & RESETS) {
			s->written = 0;
			s->answerSize = s->answerAt = 0;
		}
		s->control = value & 0x9f;
		break;
	case EVENTS:
		s->events &= (uint8_t) ~(value >> 8);
		s->lets = (uint8_t) value;
		break;
	case PINS:
		s->pins = value & 0xff;
		break;
	case PIN_EVENTS:
		s->pinLets = value & 0xff;
		break;
	case INDEX:
		s->index = value & 0x1e;
		break;
	case INDEXED:
		// (the clocks before a card's first command are done as soon as they are asked for)
		s->indexed[s->index >> 1] = s->index >> 1 == MODE ? value & (uint16_t) ~START_CLOCKS : value;
		break;
	default:
		break;
	}
	interrupts(t3);
}
