/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQ_PALM_PALM_H
#define ARQ_PALM_PALM_H

// A Palm OS handheld: a DragonBall (a 68000 with its peripherals on the chip), a system ROM, memory that keeps
// everything the player has, a screen with a digitiser over it and eight or so buttons.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "card.h"
#include "disk.h"
#include "dragonball.h"
#include "files.h"
#include "loader.h"
#include "mediaq.h"
#include "sed1375.h"

enum {
	// The machine's 32.768 kHz crystal is what it tells time by, and the system clock is a whole multiple of it, so a
	// frame here is a whole number of its ticks: 546, which is 60.015 frames a second
	PALM_CRYSTAL = 32768, PALM_FRAME_TICKS = 546,
	PALM_WIDTH = 160, PALM_HEIGHT = 160,   // the screen
	PALM_SILK = 60,                        // the printed strip under it: the handwriting area and its buttons
	PALM_ROM_SIZE = 4 << 20, PALM_RAM_SIZE = 16 << 20,   // the most any has
};

enum PalmModelId { PALM_M515, PALM_M505, PALM_VX, PALM_V, PALM_M100, PALM_M130, PALM_VISOR, PALM_IIIC, PALM_III, PALM_PRO, PALM_PERSONAL, PALM_PILOT, PALM_MODELS };

enum PalmScreen { PALM_GREY /* the DragonBall itself */, PALM_S1D13706, PALM_SED1375, PALM_MEDIAQ };

struct PalmModel {
	const char* key;    // as the core's option has it
	const char* name;
	uint32_t ramSize;
	uint32_t rom, romSize;   // where its ROM is
	uint32_t system;    // where in that the system starts, after the program that starts the machine
	uint8_t chip;       // its DragonBall
	uint8_t rowPorts[3], rows[3];   // the buttons' three rows: each one's port, and its pin
	uint8_t keys[3][4];         // what is in them
	uint8_t id;         // what the buttons' pins say instead while port G's third is low (0: nothing)
	uint16_t charge;    // what it reads of a full one, by the scale the machine's systems have for it
	uint8_t screen;     // what works its screen
};
extern const struct PalmModel palmModels[PALM_MODELS];

// The system ROMs known, a model's usual one first
struct PalmRom {
	uint32_t crc;       // CRC-32, without the blank flash (FF) a dump may end with
	enum PalmModelId model;
	uint8_t version;    // which of the model's: memory and states go with the ROM they were made with
	uint8_t os;         // its Palm OS, 41 for 4.1
	char language[3];   // "en", "de", "fr", "es", "ja" or "zh"
	const char* file;   // what it is usually called
	bool plain;         // it starts with plain numbers for the digitiser, not ones measured for it
};
enum { PALM_ROMS = 29 };
extern const struct PalmRom palmRoms[PALM_ROMS];

// The buttons
enum {
	PALM_UP = 1 << 0, PALM_DOWN = 1 << 1, PALM_APP1 = 1 << 2, PALM_APP2 = 1 << 3, PALM_APP3 = 1 << 4, PALM_APP4 = 1 << 5,
	PALM_POWER = 1 << 6,
};

struct PalmInput {
	uint8_t buttons;
	bool pen;           // the stylus is down, at
	int16_t penX, penY; // these dots of the screen and the strip under it
};

// The touch chip, an ADS7846: a command goes in a bit at a time, and what it asked for comes out after it
struct PalmTouch {
	uint8_t command, bits;   // of the command, so far
	uint8_t asleepAfter;     // the last command lets it ask for an interrupt when touched
	uint16_t out;
};

// What a save state holds, with the memory and the processor's registers
struct PalmState {
	struct DbState db;
	struct S1dState lcd;
	struct PalmTouch touch;
	struct PalmInput input;
	struct PalmCard card;
	uint32_t frameEnd;     // the crystal's tick a frame ends at
	uint32_t handleEvent;  // the system's SysHandleEvent, once a game is in and its events are looked at first (loader.c)
	int32_t hum;           // the sound's average, which a speaker doesn't give
};

// Putting a game into the running system (loader.c)
enum { PALM_WINDOW = 0x60000000 };

enum { PALM_TOUCH = 12, PALM_PLACES = 8 };   // pages of 4 KB

struct Palm {
	enum PalmModelId model;
	bool wantsGrey;     // a program set up the chip's own screen controller, which a colour machine's screen isn't on
	bool plain;         // (its ROM's)
	uint8_t version;     // its ROM, as palmRoms has it
	struct PalmInput input;
	struct PalmState m;
	uint32_t memory;     // how much is there to be had at once from 0: all of it, or none while it is being set up
	struct DbMap map;    // made from the chip selects
	struct DbBoard board;
	struct PalmDisk card;   // what the one for its slot holds, the caller's to open and close
	struct PalmLoader* loader;   // only while a game is put in
	int sample;          // of this frame, the next
	bool unseen;         // the frames to come are shown to nobody: they aren't drawn
	uint32_t picture[PALM_WIDTH * (PALM_HEIGHT + PALM_SILK)];   // XRGB8888
	int16_t samples[PALM_FRAME_TICKS * 2];   // a stereo pair for each tick of the crystal
	uint32_t time;       // for its clock as a game is put in: seconds since the start of 1904; 0 leaves the clock be
	// For states taken again and again: a bit for each of the last places one went, on when what the page has may not be there
	uint8_t touched[PALM_RAM_SIZE >> PALM_TOUCH];
	struct { const uint8_t* at; uint32_t mark; } places[PALM_PLACES];
	uint32_t marks;
	uint32_t romStart;   // where in the ROM it starts from a reset
	uint8_t rom[PALM_ROM_SIZE], ram[PALM_RAM_SIZE];   // big-endian, as the bus has them
	// For the runner: told of each access to a register or to nothing at all
	void (*seen)(uint32_t address, uint16_t data, bool upper, bool lower, bool write);
};

// Which of palmRoms this is, by its contents; -1 when it isn't a known one
int palmRomFind(const uint8_t* data, size_t size);
// Whether the machine has a slot for a memory card; and the one in palm->card put into it, or taken out
bool palmHasSlot(const struct Palm* palm);
void palmInsert(struct Palm* palm, bool in);
// Another in its place, or with an empty one none: what was in it is the caller's again
struct PalmDisk palmSwapCard(struct Palm* palm, struct PalmDisk card);
bool palmSetRom(struct Palm* palm, const uint8_t* data, size_t size);
// Its memory cleared and everything reset
void palmPower(struct Palm* palm);
// The reset button on its back: the memory stays
void palmReset(struct Palm* palm);
void palmRunFrame(struct Palm* palm);
// From power on: the system starts, takes the game's databases and starts its program. The number of things it refused,
// -1 when it never got that far
int palmInstall(struct Palm* palm, const struct PalmFiles* files);
// The same after a reset, with its memory as it was: only what isn't there yet is put in
int palmStart(struct Palm* palm, const struct PalmFiles* files);
uint16_t palmWindowRead(struct Palm* palm, uint32_t address);
void palmWindowWrite(struct Palm* palm, uint32_t address, uint16_t data, bool upper, bool lower);
// The printed strip under the screen, PALM_SILK lines (strip.c)
void palmDrawStrip(uint32_t* strip);

size_t palmStateSize(const struct Palm* palm);
void palmSaveState(const struct Palm* palm, uint8_t* out);
// The same, for running ahead: into a place that has one of these before, only the memory changed since is copied, and as it
// is loaded only what changed after it. The state is a whole one, but for a number in it that others have as 0.
void palmSaveQuick(struct Palm* palm, uint8_t* out);
// (false for another card's: the one in it, by its base, is to be in, or none)
bool palmLoadState(struct Palm* palm, const uint8_t* in, size_t size);
uint32_t palmStateCard(const struct Palm* palm, const uint8_t* in, size_t size);
// The memory was changed by other than the machine
void palmForgetPlaces(struct Palm* palm);

// The bus, a word at a time; upper and lower say which bytes of it
uint16_t palmRead(struct Palm* palm, uint32_t address, bool upper, bool lower);
void palmWrite(struct Palm* palm, uint32_t address, uint16_t data, bool upper, bool lower);

// The processor (cpu.c)
void palmCpuPower(struct Palm* palm);
void palmCpuReset(void);
void palmCpuRun(void);
uint32_t palmCpuPc(void);
uint32_t palmCpuStack(void);
void palmCpuShow(void);   // its registers, printed
size_t palmCpuStateSize(void);
void palmCpuStateSave(uint8_t* out);
void palmCpuStateLoad(const uint8_t* in);

#endif
