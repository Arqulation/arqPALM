/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The machine: its models, memory map, frames and states.
#include "palm.h"
#include "crc32.h"

#include <string.h>

#define M500_KEYS { { PALM_APP1, PALM_APP2, PALM_APP3, PALM_APP4 }, { PALM_UP, PALM_DOWN }, { PALM_POWER } }

const struct PalmModel palmModels[PALM_MODELS] = {
	[PALM_M515] = { "m515", "Palm m515", 16 << 20, 0x10000000, 4 << 20, 0x10000, DB_VZ, { DB_PORT_K, DB_PORT_K, DB_PORT_K }, { 0x20, 0x40, 0x80 }, M500_KEYS, 0, 1680, PALM_S1D13706 },
	[PALM_M505] = { "m505", "Palm m505", 8 << 20, 0x10000000, 4 << 20, 0x10000, DB_VZ, { DB_PORT_K, DB_PORT_K, DB_PORT_K }, { 0x20, 0x40, 0x80 }, M500_KEYS, 0, 1680, PALM_S1D13706 },
	[PALM_VX] = { "vx", "Palm Vx", 8 << 20, 0x10c00000, 2 << 20, 0x8000, DB_EZ, { DB_PORT_F, DB_PORT_F, DB_PORT_F }, { 0x10, 0x20, 0x40 }, M500_KEYS, 0, 3840, PALM_GREY },
	[PALM_V] = { "v", "Palm V", 2 << 20, 0x10c00000, 2 << 20, 0x8000, DB_EZ, { DB_PORT_F, DB_PORT_F, DB_PORT_F }, { 0x10, 0x20, 0x40 }, M500_KEYS, 0, 3840, PALM_GREY },
	[PALM_M100] = { "m100", "Palm m100", 2 << 20, 0x10c00000, 2 << 20, 0x8000, DB_EZ, { DB_PORT_B, DB_PORT_B, DB_PORT_B }, { 0x01, 0x08, 0x40 },
		{ { PALM_APP1, PALM_APP2, PALM_APP3, PALM_APP4 }, { 0, PALM_DOWN }, { PALM_POWER, PALM_UP } }, 0x05, 4016, PALM_GREY },
	[PALM_M130] = { "m130", "Palm m130", 8 << 20, 0x10000000, 4 << 20, 0x10000, DB_VZ, { DB_PORT_K, DB_PORT_K, DB_PORT_K }, { 0x20, 0x40, 0x80 }, { { PALM_APP1, PALM_APP2, PALM_APP3, PALM_APP4 }, { 0, PALM_DOWN }, { PALM_POWER, PALM_UP } }, 0, 1680, PALM_MEDIAQ },
	[PALM_VISOR] = { "visor", "Handspring Visor", 8 << 20, 0x10000000, 2 << 20, 0x8000, DB_EZ, { DB_PORT_D, DB_PORT_G, DB_PORT_G }, { 0x08, 0x10, 0x08 },
		{ { PALM_POWER, PALM_APP4 }, { PALM_UP, PALM_DOWN }, { PALM_APP1, PALM_APP2, PALM_APP3 } }, 0, 3840, PALM_GREY },
	[PALM_IIIC] = { "iiic", "Palm IIIc", 8 << 20, 0x10c00000, 2 << 20, 0x8000, DB_EZ, { DB_PORT_C, DB_PORT_C, DB_PORT_C }, { 0x01, 0x02, 0x04 },
		{ { PALM_APP1, PALM_APP2, PALM_APP3, PALM_APP4 }, { PALM_UP, PALM_DOWN }, { PALM_POWER } }, 0x09, 3840, PALM_SED1375 },
	// (The first DragonBall's have their buttons straight on port D's pins, and a converter with no channels: port F's pins
	// put across the screen what it is to measure)
	[PALM_III] = { "iii", "Palm III", 2 << 20, 0x10c00000, 2 << 20, 0x8000, DB_FIRST, { 0 }, { 0 }, { { 0 } }, 0, 240, PALM_GREY },
	[PALM_PRO] = { "professional", "PalmPilot Professional", 1 << 20, 0x10c00000, 1 << 20, 0, DB_FIRST, { 0 }, { 0 }, { { 0 } }, 0, 240, PALM_GREY },
	[PALM_PERSONAL] = { "personal", "PalmPilot Personal", 512 << 10, 0x10c00000, 1 << 20, 0, DB_FIRST, { 0 }, { 0 }, { { 0 } }, 0, 240, PALM_GREY },
	[PALM_PILOT] = { "pilot", "Pilot 1000 and 5000", 512 << 10, 0x10c00000, 512 << 10, 0, DB_FIRST, { 0 }, { 0 }, { { 0 } }, 0, 240, PALM_GREY },
};

const struct PalmRom palmRoms[PALM_ROMS] = {
	{ 0xa2b895d5, PALM_M515, 0, 41, "en", "palmos41-en-m515.rom", false },
	{ 0xb294a6ae, PALM_M515, 1, 41, "en", "palmos41-en-m515.rom", false },
	// (Called an m500's, but it is the first part of the m505's, and works a colour screen, which the m500 hasn't)
	{ 0x9261a5aa, PALM_M505, 0, 40, "en", "palmos40-en-m500.rom", false },
	{ 0x822a4679, PALM_M505, 1, 40, "en", "palmos40-en-m505.rom", false },
	{ 0xd248202a, PALM_M505, 2, 41, "en", "palmos41-en-m505.rom", false },
	{ 0xe59f4dff, PALM_VX, 0, 41, "en", "palmvx41-en.rom", false },
	{ 0x488e4638, PALM_VX, 1, 40, "en", "palmvx40-en.rom", false },
	{ 0x3fc0cc6d, PALM_VX, 2, 33, "en", "palmvx33-en.rom", false },
	{ 0xcaced2bd, PALM_V, 0, 31, "en", "palmv31-en-2.rom", true },
	{ 0x4656b2ae, PALM_V, 1, 31, "en", "palmv31-en.rom", false },
	{ 0xc786db12, PALM_V, 2, 31, "ja", "palmv31-jp.rom", false },
	{ 0xa9631dcf, PALM_V, 3, 31, "de", "palmv31-de.rom", false },
	{ 0x0d933a1c, PALM_V, 4, 31, "fr", "palmv31-fr.rom", false },
	{ 0xcc46ca1f, PALM_V, 5, 31, "es", "palmv31-sp.rom", false },
	{ 0xae8dda60, PALM_M100, 0, 35, "en", "palmm100-351-en.rom", false },
	{ 0x58046b7e, PALM_M130, 0, 40, "en", "palmm130-40-en.rom", true },
	{ 0xc9e55271, PALM_VISOR, 0, 35, "en", "visor-352-en.rom", false },
	{ 0x6b2a5ad2, PALM_IIIC, 0, 40, "en", "palmiiic40-en.rom", false },
	{ 0xa9779f3a, PALM_IIIC, 1, 35, "zh", "palmiiic350-ch.rom", false },
	{ 0x1eae0253, PALM_III, 0, 33, "en", "palmos33-en-iii.rom", false },
	{ 0x6f461f3d, PALM_III, 1, 30, "en", "palmos30-en.rom", false },
	{ 0xa5a99c45, PALM_III, 2, 33, "de", "palmos33-de-iii.rom", false },
	{ 0xd7894f5f, PALM_III, 3, 33, "fr", "palmos33-fr-iii.rom", false },
	{ 0xb991d6c3, PALM_III, 4, 30, "de", "palmos30-de.rom", false },
	{ 0xa2a9ff6c, PALM_III, 5, 30, "fr", "palmos30-fr.rom", false },
	{ 0x63a595be, PALM_III, 6, 30, "es", "palmos30-sp.rom", false },
	{ 0x3afac7a5, PALM_PRO, 0, 20, "en", "palmos20-en-pro.rom", false },
	{ 0x353b32d7, PALM_PERSONAL, 0, 20, "en", "palmos20-en-pers.rom", false },
	{ 0x82030062, PALM_PILOT, 0, 10, "en", "palmos10-en.rom", false },
};

int palmRomFind(const uint8_t* data, size_t size) {
	if (size > PALM_ROM_SIZE) {
		return -1;
	}
	while (size && data[size - 1] == 0xff) {
		size--;
	}
	uint32_t const crc = arqCrc32(data, size);
	for (int i = 0; i < PALM_ROMS; i++) {
		if (palmRoms[i].crc == crc) {
			return i;
		}
	}
	return -1;
}

// A machine's flash has a small program to start it in its first 32 or 64 KB and the system after that. Some dumps are of the
// system alone, which starts by itself too: its first two longs are a stack and where it begins, as the processor
// wants them, and what is there is a jump over the word "boot".
static bool systemAlone(const uint8_t* data, size_t size, const struct PalmModel* model) {
	if (size < 8) {
		return false;
	}
	uint32_t const start = ((uint32_t) data[4] << 24 | (uint32_t) data[5] << 16 | (uint32_t) data[6] << 8 | data[7]) - model->rom - model->system;
	return start < size && size - start >= 8 && !memcmp(data + start + 4, "boot", 4);
}

bool palmSetRom(struct Palm* palm, const uint8_t* data, size_t size) {
	int const known = palmRomFind(data, size);
	if (known < 0) {
		return false;
	}
	palm->model = palmRoms[known].model;
	palm->version = palmRoms[known].version;
	palm->plain = palmRoms[known].plain;
	memset(palm->rom, 0xff, sizeof(palm->rom));
	palm->romStart = systemAlone(data, size, &palmModels[palm->model]) ? palmModels[palm->model].system : 0;
	uint32_t const romSize = palmModels[palm->model].romSize;
	if (size > romSize - palm->romStart) {
		size = romSize - palm->romStart;
	}
	memcpy(palm->rom + palm->romStart, data, size);
	return true;
}

// --- The bus

enum { REGISTERS = 0xfffff000 };

static inline uint16_t word(const uint8_t* p) { return (uint16_t) (p[0] << 8 | p[1]); }

static inline void put(uint8_t* p, uint16_t data, bool upper, bool lower) {
	if (upper) {
		p[0] = (uint8_t) (data >> 8);
	}
	if (lower) {
		p[1] = (uint8_t) data;
	}
}

static inline bool in(const struct DbWindow* w, uint32_t address) { return w->on && address - w->base < w->size; }

// The m130's screen controller has its memory and registers after the machine's own memory: no other model needs as much
static uint8_t* mediaQ(struct Palm* palm) { return palm->ram + palmModels[palm->model].ramSize; }

static enum PalmScreen screenOf(const struct Palm* palm) { return (enum PalmScreen) palmModels[palm->model].screen; }

// The screen controller says when it is between pictures; one takes the time of a frame here, its last eighth blank
static bool blanking(const struct Palm* palm) { return palm->m.db.tick % PALM_FRAME_TICKS >= PALM_FRAME_TICKS * 7 / 8; }

// The first DragonBall's machines have their memory where its second chip select is, over and over in that, and what is
// first of it at 0 too
static inline bool memoryAgain(const struct Palm* palm, uint32_t address) {
	return (palmModels[palm->model].chip == DB_FIRST && in(&palm->map.a[1], address)) ||
		(palmModels[palm->model].ramSize == 16 << 20 && (in(&palm->map.d[0], address) || in(&palm->map.d[1], address)));
}

// Where that is in the memory. One of 16 MB has it over and over too, and in fewer places while its controller is set up
// for a smaller chip, which is how the m515's system finds out what it has
static inline uint32_t memoryPlace(const struct Palm* palm, uint32_t address) {
	address &= palmModels[palm->model].ramSize - 1;
	return palm->memory ? address : address & dbDramLines(&palm->m.db);
}

static __attribute__((noinline)) uint16_t readElsewhere(struct Palm* palm, uint32_t address, bool upper, bool lower) {
	uint16_t data = 0;
	if (memoryAgain(palm, address)) {
		return word(palm->ram + memoryPlace(palm, address));
	}
	if (address - PALM_WINDOW < PALM_WINDOW_SIZE && (palm->loader || palm->m.handleEvent)) {
		return palmWindowRead(palm, address);
	}
	if (address >= REGISTERS) {
		data = dbRead(&palm->m.db, &palm->board, address - REGISTERS, upper, lower);
	} else if (screenOf(palm) == PALM_MEDIAQ && in(&palm->map.b[0], address)) {
		uint32_t const at = address - palm->map.b[0].base;
		data = at < MQ_WINDOW ? mqRead(mediaQ(palm), at) : 0;
	} else if (screenOf(palm) == PALM_SED1375 && in(&palm->map.b[0], address)) {
		uint32_t const at = (address - palm->map.b[0].base) & (SED_SIZE - 2);
		data = upper ? (uint16_t) (sedRead(&palm->m.lcd, at, blanking(palm)) << 8) : 0;
		data |= lower ? sedRead(&palm->m.lcd, at | 1, blanking(palm)) : 0;
	} else if (screenOf(palm) == PALM_S1D13706 && in(&palm->map.b[0], address)) {
		uint32_t const at = address - palm->map.b[0].base;
		if (at & S1D_SELECT) {
			uint32_t const byte = at & (S1D_SELECT - 2);
			return byte < S1D_MEMORY ? word(palm->m.lcd.memory + byte) : 0;
		}
		bool const between = blanking(palm);
		data = (uint16_t) (s1dReadRegister(&palm->m.lcd, at & 0xfe, between) << 8 | s1dReadRegister(&palm->m.lcd, (at & 0xfe) | 1, between));
	}
	if (palm->seen) {
		palm->seen(address, data, upper, lower, false);
	}
	return data;
}

uint16_t palmRead(struct Palm* palm, uint32_t address, bool upper, bool lower) {
	if (__builtin_expect(palm->map.bootEverywhere, 0) && address < REGISTERS) {
		// (The reset vectors: without the boot program they are the system's own)
		return word(palm->rom + ((address < 8 ? palm->romStart + address : address) & (palmModels[palm->model].romSize - 1)));
	}
	if (address < palm->memory) {
		return word(palm->ram + address);
	}
	if (in(&palm->map.a[0], address)) {
		palm->m.db.clock += palm->map.a[0].wait;
		return word(palm->rom + ((address - palm->map.a[0].base) & (palmModels[palm->model].romSize - 1)));
	}
	return readElsewhere(palm, address, upper, lower);
}

void palmWrite(struct Palm* palm, uint32_t address, uint16_t data, bool upper, bool lower) {
	if (address < palm->memory) {
		palm->touched[address >> PALM_TOUCH] = 0xff;
		put(palm->ram + address, data, upper, lower);
		return;
	}
	if (memoryAgain(palm, address)) {
		address = memoryPlace(palm, address);
		palm->touched[address >> PALM_TOUCH] = 0xff;
		put(palm->ram + address, data, upper, lower);
		return;
	}
	if (address - PALM_WINDOW < PALM_WINDOW_SIZE && palm->loader) {
		palmWindowWrite(palm, address, data, upper, lower);
		return;
	}
	if (address < REGISTERS && screenOf(palm) == PALM_MEDIAQ && in(&palm->map.b[0], address)) {
		uint32_t const at = address - palm->map.b[0].base;
		if (at < MQ_WINDOW) {
			mqWrite(mediaQ(palm), at, data, upper, lower);
		}
		if (at < MQ_MEMORY) {
			return;
		}
	} else if (address < REGISTERS && screenOf(palm) == PALM_SED1375 && in(&palm->map.b[0], address)) {
		uint32_t const at = (address - palm->map.b[0].base) & (SED_SIZE - 2);
		if (upper) {
			sedWrite(&palm->m.lcd, at, (uint8_t) (data >> 8));
		}
		if (lower) {
			sedWrite(&palm->m.lcd, at | 1, (uint8_t) data);
		}
		if (at < SED_REGISTERS) {
			return;
		}
	} else if (address < REGISTERS && screenOf(palm) == PALM_S1D13706 && in(&palm->map.b[0], address)) {
		uint32_t const at = address - palm->map.b[0].base;
		if (at & S1D_SELECT) {
			uint32_t const byte = at & (S1D_SELECT - 2);
			if (byte < S1D_MEMORY) {
				put(palm->m.lcd.memory + byte, data, upper, lower);
			}
			return;
		}
		if (upper) {
			s1dWriteRegister(&palm->m.lcd, at & 0xfe, (uint8_t) (data >> 8));
		}
		if (lower) {
			s1dWriteRegister(&palm->m.lcd, (at & 0xfe) | 1, (uint8_t) data);
		}
	}
	if (palm->seen) {
		palm->seen(address, data, upper, lower, true);
	}
	// Where in the memory the chip's own picture starts: a program sets it, or draws at what it says, which is nowhere when a
	// colour machine's system has set it
	enum { LSSA = 0xfffffa00, PICTURE = PALM_WIDTH * PALM_HEIGHT };
	const uint8_t* const start = palm->m.db.r + (LSSA - REGISTERS);
	bool const draws = address < REGISTERS && address - ((uint32_t) start[0] << 24 | (uint32_t) start[1] << 16 | (uint32_t) start[2] << 8 | start[3]) < PICTURE;
	if ((draws || address - LSSA < 4) && screenOf(palm) != PALM_GREY && palmCpuPc() - palmModels[palm->model].rom >= palmModels[palm->model].romSize) {
		palm->wantsGrey = true;
	}
	if (address >= REGISTERS) {
		dbWrite(&palm->m.db, &palm->board, address - REGISTERS, data, upper, lower);
	}
}

// --- The board: what is on the chip's pins

// Where the screen is touched, as its digitiser has it (0 to 255): exactly what the system's own numbers for one not yet
// set up (an offset of 18 and 20, a scale of 252 and 185 in 256; or none, in the plain ones) turn into that dot, so nobody
// has to set it up
struct Touched { int32_t across, down; };
static struct Touched touched(const struct Palm* palm) {
	const struct PalmInput* const input = &palm->m.input;
	return (struct Touched) {
		256 - (palm->plain ? input->penX : 20 + (input->penX * 256 + 128) / 185),
		256 - (palm->plain ? input->penY : 18 + (input->penY * 256 + 128) / 252),
	};
}

// The touch chip's twelve-bit answers
static uint16_t touchValue(const struct Palm* palm, unsigned channel) {
	struct Touched const at = touched(palm);
	switch (channel) {
	case 1: return palm->m.input.pen ? (uint16_t) (at.down > 255 ? 4095 : at.down << 4 | 8) : 0;
	case 5: return palm->m.input.pen ? (uint16_t) (at.across > 255 ? 4095 : at.across << 4 | 8) : 0;
	case 2: return palmModels[palm->model].charge;
	case 6: return 0;   // what it stands in: nothing
	default: return 2048;
	}
}

// The first machines' converter, of eight bits: port F puts a voltage across the panel one way or the other, port G's
// fifth pin the battery on it
static uint16_t plainConverter(const struct Palm* palm) {
	uint8_t const f = dbOutputs(&palm->m.db, DB_PORT_F);
	struct Touched const at = touched(palm);
	int32_t value = 0;
	if (!(dbOutputs(&palm->m.db, DB_PORT_G) & 0x10)) {
		value = palmModels[palm->model].charge;
	} else if (palm->m.input.pen) {
		value = (f & 6) == 6 ? at.across : (f & 9) == 9 ? at.down : 0;
	}
	return (uint16_t) ((value > 255 ? 255 : value) << 1);
}

static uint16_t touchExchange(void* context, uint16_t out, unsigned bits) {
	struct Palm* const palm = context;
	struct PalmTouch* const t = &palm->m.touch;
	uint16_t in = 0;
	if (palmModels[palm->model].chip == DB_FIRST) {
		return plainConverter(palm);
	}
	while (bits--) {
		in = (uint16_t) (in << 1 | t->out >> 15);
		t->out = (uint16_t) (t->out << 1);
		unsigned const bit = out >> bits & 1;
		if (t->bits || bit) {   // (a command starts at its first 1)
			t->command = (uint8_t) (t->command << 1 | bit);
			if (++t->bits == 8) {
				uint16_t value = touchValue(palm, t->command >> 4 & 7);
				if (t->command & 8) {
					value &= 0xff0;
				}
				t->out = (uint16_t) (value << 3);
				t->asleepAfter = !(t->command & 1);
				t->bits = 0;
			}
		}
	}
	return in;
}

// The card's slot, as the m515's system works it: port E's fourth pin switches its power on when low, port J's fourth
// chooses it, and its being there joins port D's sixth pin (IRQ2) to port E's eighth: the system takes a card to be in when the
// two are the same. It drives the latter low while the slot is off and lets go of it while it is on, and still has to see the
// two differ without a card, and the former change when one goes: so the board holds that line low, weakly.
// Port F's seventh is its write protection's switch, high when that is on.
enum { CARD_LOCKED = 0x40, CARD_POWER = 0x08, CARD_SELECT = 0x08, CARD_THERE = 0x20, CARD_LINE = 0x80 };

bool palmHasSlot(const struct Palm* palm) { return palmModels[palm->model].chip == DB_VZ; }

static bool cardPowered(const struct Palm* palm) {
	return palm->m.card.in && palm->card.blocks && !(dbOutputs(&palm->m.db, DB_PORT_E) & CARD_POWER);
}

void palmInsert(struct Palm* palm, bool in) {
	palm->m.card.in = in && palm->card.blocks && palmHasSlot(palm);
	palmCardReset(&palm->m.card, &palm->card);
	dbPins(&palm->m.db, &palm->board);
}

struct PalmDisk palmSwapCard(struct Palm* palm, struct PalmDisk card) {
	struct PalmDisk const before = palm->card;
	palmInsert(palm, false);
	palm->card = card;
	palmInsert(palm, true);
	return before;
}

static uint16_t cardExchange(void* context, uint16_t out, unsigned bits) {
	struct Palm* const palm = context;
	if (!cardPowered(palm) || (dbOutputs(&palm->m.db, DB_PORT_J) & CARD_SELECT)) {
		return (uint16_t) ((1u << bits) - 1);
	}
	return palmCardExchange(&palm->m.card, &palm->card, out, bits);
}

// The buttons, in three rows of four: a row is chosen by pulling its pin low, and its buttons pull port D's low then
static uint8_t keys(const struct Palm* palm) {
	const struct PalmModel* const model = &palmModels[palm->model];
	if (model->chip == DB_FIRST) {
		static const uint8_t order[7] = { PALM_POWER, PALM_UP, PALM_DOWN, PALM_APP1, PALM_APP2, PALM_APP3, PALM_APP4 };
		uint8_t down = 0;
		for (int i = 0; i < 7; i++) {
			down |= (uint8_t) ((palm->m.input.buttons & order[i] ? 1 : 0) << i);
		}
		return (uint8_t) ~down;
	}
	if (model->id && !(dbOutputs(&palm->m.db, DB_PORT_G) & 4)) {
		return (uint8_t) ~model->id;
	}
	uint8_t p = 0xff;
	for (int row = 0; row < 3; row++) {
		bool const chosen = !(dbOutputs(&palm->m.db, (enum DbPort) model->rowPorts[row]) & model->rows[row]);
		for (int i = 0; i < 4 && chosen; i++) {
			if (palm->m.input.buttons & model->keys[row][i]) {
				p &= (uint8_t) ~(1 << i);
			}
		}
	}
	return p;
}

static uint8_t pins(void* context, enum DbPort port) {
	const struct Palm* const palm = context;
	uint8_t p = port == DB_PORT_D ? keys(palm) : 0xff;
	if (port == DB_PORT_M && palm->m.input.pen && palmModels[palm->model].chip == DB_FIRST) {
		p &= (uint8_t) ~0x40;
	}
	if (port == DB_PORT_D && palm->m.card.in && !(dbHighs(&palm->m.db, DB_PORT_E) & CARD_LINE)) {
		p &= (uint8_t) ~CARD_THERE;
	}
	if (port == DB_PORT_E && palmHasSlot(palm)) {
		p &= (uint8_t) ~CARD_LINE;
	}
	if (port == DB_PORT_F && palm->m.card.in) {
		p &= (uint8_t) ~CARD_LOCKED;
	}
	if (port == DB_PORT_F && palm->m.input.pen && palm->m.touch.asleepAfter && palmModels[palm->model].chip != DB_FIRST) {
		p &= (uint8_t) ~2;   // the touch chip's interrupt
	}
	return p;
}

static void driven(void* context, enum DbPort port) {
	struct Palm* const palm = context;   // (dbPins follows, which looks at the buttons again)
	if (palm->m.card.in && port == DB_PORT_E && !cardPowered(palm)) {
		palmCardReset(&palm->m.card, &palm->card);
	} else if (palm->m.card.in && port == DB_PORT_J && (dbOutputs(&palm->m.db, DB_PORT_J) & CARD_SELECT)) {
		palmCardDeselect(&palm->m.card, &palm->card);
	}
}

static void mapped(void* context) {
	struct Palm* const palm = context;
	palm->map = dbMap(&palm->m.db);
	uint32_t const size = palmModels[palm->model].ramSize;
	palm->memory = size == 16 << 20 && (dbDramLines(&palm->m.db) & (size - 2)) != size - 2 ? 0 : size;
}

static void ticked(void* context, uint32_t high, uint32_t clocks) {
	struct Palm* const palm = context;
	if (palm->sample < PALM_FRAME_TICKS) {
		// How long the pin was high, less its average, as the speaker's capacitor takes it away
		int32_t const level = (int32_t) ((uint64_t) (high < clocks ? high : clocks) * 0x4000 / clocks);
		palm->m.hum += ((level << 12) - palm->m.hum) >> 9;
		int32_t const out = level - (palm->m.hum >> 12);
		palm->samples[palm->sample * 2] = palm->samples[palm->sample * 2 + 1] = (int16_t) out;
		palm->sample++;
	}
}

// --- Running

static void resetChips(struct Palm* palm, bool power) {
	dbReset(&palm->m.db, (enum DbChip) palmModels[palm->model].chip, power);
	(screenOf(palm) == PALM_SED1375 ? sedReset : s1dReset)(&palm->m.lcd);
	if (screenOf(palm) == PALM_MEDIAQ) {
		memset(mediaQ(palm) + MQ_MEMORY, 0, MQ_SIZE - MQ_MEMORY);
	}
	memset(&palm->m.touch, 0, sizeof(palm->m.touch));
	palm->m.touch.asleepAfter = 1;
	palmCardReset(&palm->m.card, &palm->card);
	mapped(palm);
}

void palmPower(struct Palm* palm) {
	memset(palm->ram, 0, sizeof(palm->ram));
	palmForgetPlaces(palm);
	memset(&palm->m, 0, sizeof(palm->m));
	palm->board = (struct DbBoard) { palm, pins, driven, touchExchange, cardExchange, mapped, ticked };
	resetChips(palm, true);
	palmCpuPower(palm);
	palmDrawStrip(palm->picture + PALM_WIDTH * PALM_HEIGHT);
}

void palmReset(struct Palm* palm) {
	resetChips(palm, false);
	palmCpuReset();
}

static void draw(struct Palm* palm) {
	if (screenOf(palm) == PALM_S1D13706) {
		s1dDraw(&palm->m.lcd, palm->picture, PALM_WIDTH, PALM_HEIGHT, PALM_WIDTH);
	} else if (screenOf(palm) == PALM_MEDIAQ) {
		mqDraw(mediaQ(palm), palm->picture, PALM_WIDTH, PALM_HEIGHT, PALM_WIDTH);
	} else if (screenOf(palm) == PALM_SED1375) {
		sedDraw(&palm->m.lcd, palm->picture, PALM_WIDTH, PALM_HEIGHT, PALM_WIDTH);
	} else {
		dbDraw(&palm->m.db, palm->ram, palmModels[palm->model].ramSize, palm->picture, PALM_WIDTH, PALM_HEIGHT, PALM_WIDTH);
	}
}

void palmRunFrame(struct Palm* palm) {
	palm->m.input = palm->input;
	dbPins(&palm->m.db, &palm->board);
	palm->sample = 0;
	palm->m.frameEnd = palm->m.db.tick + PALM_FRAME_TICKS;
	palmCpuRun();
	if (!palm->unseen) {
		draw(palm);
	}
}

// --- States: a header, the machine, the processor and the memory the model has

enum { STATE_MAGIC = 0x4d4c4150, STATE_VERSION = 7, HEADER = 4 * sizeof(uint32_t), MARK = 3 * sizeof(uint32_t), TAIL = sizeof(uint32_t) };

static size_t memorySize(const struct Palm* palm) { return palmModels[palm->model].ramSize + (screenOf(palm) == PALM_MEDIAQ ? MQ_SIZE : 0); }
static size_t memoryAt(const struct Palm* palm) { return HEADER + sizeof(palm->m) + palmCpuStateSize(); }
static size_t diskAt(const struct Palm* palm) { return memoryAt(palm) + memorySize(palm); }

size_t palmStateSize(const struct Palm* palm) { return memoryAt(palm) + memorySize(palm) + (palmHasSlot(palm) ? DISK_KEPT : 0) + TAIL; }

// One from before a card could be put in at any time has nothing of it when none was in
static bool hasDisk(const struct Palm* palm, size_t size) { return palmHasSlot(palm) && size >= palmStateSize(palm); }
uint32_t palmStateCard(const struct Palm* palm, const uint8_t* in, size_t size) { return hasDisk(palm, size) ? palmDiskOf(in + diskAt(palm)) : 0; }

static void saveChips(const struct Palm* palm, uint8_t* out, uint32_t mark) {
	uint32_t const header[4] = { STATE_MAGIC, STATE_VERSION, palm->model | (uint32_t) palm->version << 8, mark };
	memcpy(out, header, HEADER);
	memcpy(out + HEADER, &palm->m, sizeof(palm->m));
	palmCpuStateSave(out + HEADER + sizeof(palm->m));
	memcpy(out + palmStateSize(palm) - TAIL, &mark, TAIL);
}

void palmSaveState(const struct Palm* palm, uint8_t* out) {
	saveChips(palm, out, 0);
	memcpy(out + memoryAt(palm), palm->ram, memorySize(palm));
	if (palmHasSlot(palm)) {
		palmDiskSave(&palm->card, out + diskAt(palm), false);
	}
}

void palmForgetPlaces(struct Palm* palm) { memset(palm->places, 0, sizeof(palm->places)); }

// Which of the places this is, if it still has at both its ends the mark it was given
static int placeOf(const struct Palm* palm, const uint8_t* at) {
	uint32_t first, last;
	for (int i = 0; i < PALM_PLACES; i++) {
		if (palm->places[i].at == at) {
			memcpy(&first, at + MARK, sizeof(first));
			memcpy(&last, at + palmStateSize(palm) - TAIL, sizeof(last));
			return first == palm->places[i].mark && last == first && first ? i : -1;
		}
	}
	return -1;
}

void palmSaveQuick(struct Palm* palm, uint8_t* out) {
	uint32_t const ramSize = palmModels[palm->model].ramSize, page = 1u << PALM_TOUCH;
	int place = placeOf(palm, out);
	uint8_t* const memory = out + memoryAt(palm);
	bool const known = place >= 0;
	if (!known) {
		place = (int) (palm->marks % PALM_PLACES);
		for (int i = 0; i < PALM_PLACES; i++) {
			if (palm->places[i].at == out) {
				place = i;
			}
		}
	}
	uint8_t const bit = (uint8_t) (1u << place);
	for (uint32_t n = 0; n < ramSize >> PALM_TOUCH; n++) {
		if (!known || (palm->touched[n] & bit)) {
			memcpy(memory + n * page, palm->ram + n * page, page);
			palm->touched[n] &= (uint8_t) ~bit;
		}
	}
	memcpy(memory + ramSize, palm->ram + ramSize, memorySize(palm) - ramSize);
	if (palmHasSlot(palm)) {
		palmDiskSave(&palm->card, out + diskAt(palm), true);
	}
	palm->marks = palm->marks + 1 ? palm->marks + 1 : 1;
	palm->places[place].at = out;
	palm->places[place].mark = palm->marks;
	saveChips(palm, out, palm->marks);
}

static void loadMemory(struct Palm* palm, const uint8_t* in, bool ours) {
	uint32_t const ramSize = palmModels[palm->model].ramSize, page = 1u << PALM_TOUCH;
	int const place = ours ? placeOf(palm, in) : -1;   // (a shorter one has no mark at its end)
	const uint8_t* const memory = in + memoryAt(palm);
	if (place < 0) {
		memcpy(palm->ram, memory, memorySize(palm));
		palmForgetPlaces(palm);
		return;
	}
	uint8_t const bit = (uint8_t) (1u << place);
	for (uint32_t n = 0; n < ramSize >> PALM_TOUCH; n++) {
		if (palm->touched[n] & bit) {
			memcpy(palm->ram + n * page, memory + n * page, page);
			palm->touched[n] = (uint8_t) ~bit;   // (the other places may have it as it was)
		}
	}
	memcpy(palm->ram + ramSize, memory + ramSize, memorySize(palm) - ramSize);
}

bool palmLoadState(struct Palm* palm, const uint8_t* in, size_t size) {
	uint32_t header[4];
	const uint8_t* const whole = in;
	if (size < palmStateSize(palm) && (!palmHasSlot(palm) || size < palmStateSize(palm) - DISK_KEPT)) {
		return false;
	}
	memcpy(header, in, HEADER);
	if (header[0] != STATE_MAGIC || header[1] != STATE_VERSION || header[2] != (palm->model | (uint32_t) palm->version << 8) || palmStateCard(palm, in, size) != palm->card.base) {
		return false;
	}
	in += HEADER;
	struct PalmState* const m = &palm->m;
	memcpy(m, in, sizeof(*m));
	in += sizeof(*m);
	// (A made-up one: what is made from its numbers is made in range)
	unsigned char flag;
	memcpy(&flag, &m->input.pen, 1);
	m->input.pen = flag != 0;
	m->touch.bits &= 7;
	palmCardLoaded(&m->card);
	m->card.in = m->card.in && palm->card.blocks;
	m->db.chip = palmModels[palm->model].chip;
	dbLoaded(&m->db);
	mapped(palm);
	palmCpuStateLoad(in);
	loadMemory(palm, whole, size >= palmStateSize(palm));
	if (hasDisk(palm, size)) {
		palmDiskLoad(&palm->card, whole + diskAt(palm));
	}
	return true;
}
