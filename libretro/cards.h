/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_CARDS_H
#define ARQ_PALM_CARDS_H

// The memory cards of a machine with a slot, for the frontend's disk control: the game's own when it is one, and those added
// while it runs. (Arqulators' disks.h does this for floppies: a card differs in that what was written to it is in the
// machine's states already, only one is in, and the game's own has its written blocks in the memory's file.)
//
// What is written to an added card is kept as <save folder>/<its name>.<which it is>.card, for whatever game it is put in with.

#include "libretro.h"
#include "palm/disk.h"

// Offers disk control. swap puts a card in the slot, or with an empty one takes it out, and gives back what was in it. When
// the game is a card, which is in the slot by now, first is its path and slot what is in.
void cardsOpen(retro_environment_t environment, retro_log_printf_t log, struct PalmDisk (*swap)(struct PalmDisk), const struct PalmDisk* slot, const char* first);
// Keeps what was written to those added, and closes all but the one in the slot
void cardsClose(void);
// Every frame, before it runs
void cardsFrame(void);
// What was written to the game's own card, wherever that is; NULL when the game isn't one
struct PalmWritten* cardsWritten(void);

// For a state: a card that is about to go in. The one that is in is in the machine's own part
struct CardsComing {
	uint32_t base, wait;
};
struct CardsComing cardsComing(void);
// Puts in the card a state was made with, before it is loaded (0 for none). False when there is no such card here
bool cardsReturn(uint32_t base, struct CardsComing coming);

#endif
