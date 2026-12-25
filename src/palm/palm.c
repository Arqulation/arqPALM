/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The machine: its models, memory map, frames and states.
#include "palm.h"
#include "crc32.h"

#include <string.h>

const struct PalmModel palmModels[PALM_MODELS] = {
	[PALM_M515] = { "m515", "Palm m515", 16 << 20, 0x10000000, 0xa2b895d5 },
	[PALM_M500] = { "m500", "Palm m500", 8 << 20, 0x10000000, 0x9261a5aa },
};

int palmRomModel(const uint8_t* data, size_t size) {
	if (size > PALM_ROM_SIZE) {
		return -1;
	}
	while (size && data[size - 1] == 0xff) {
		size--;
	}
	uint32_t const crc = arqCrc32(data, size);
	for (int i = 0; i < PALM_MODELS; i++) {
		if (palmModels[i].crc == crc) {
			return i;
		}
	}
	return -1;
}

// A machine's flash has a small program to start it in its first 64 KB and the system after that. Some dumps are of the
// system alone, which starts by itself too: its first two longs are a stack and where it begins, as the processor
// wants them, and what is there is a jump over the word "boot".
enum { SYSTEM_START = 0x10000 };

static bool systemAlone(const uint8_t* data, size_t size, uint32_t rom) {
	if (size < 8) {
		return false;
	}
	uint32_t const start = ((uint32_t) data[4] << 24 | (uint32_t) data[5] << 16 | (uint32_t) data[6] << 8 | data[7]) - rom - SYSTEM_START;
	return start < size && size - start >= 8 && !memcmp(data + start + 4, "boot", 4);
}

bool palmSetRom(struct Palm* palm, const uint8_t* data, size_t size) {
	int const model = palmRomModel(data, size);
	if (model < 0) {
		return false;
	}
	palm->model = (enum PalmModelId) model;
	memset(palm->rom, 0xff, sizeof(palm->rom));
	palm->romStart = systemAlone(data, size, palmModels[model].rom) ? SYSTEM_START : 0;
	if (size > PALM_ROM_SIZE - palm->romStart) {
		size = PALM_ROM_SIZE - palm->romStart;
	}
	memcpy(palm->rom + palm->romStart, data, size);
	return true;
}

// --- The bus. The memory map is each model's own until the chip selects are in.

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

static __attribute__((noinline)) uint16_t readElsewhere(struct Palm* palm, uint32_t address, bool upper, bool lower) {
	uint16_t const data = address >= REGISTERS ? word(palm->m.registers + (address - REGISTERS)) : 0;
	if (palm->seen) {
		palm->seen(address, data, upper, lower, false);
	}
	return data;
}

uint16_t palmRead(struct Palm* palm, uint32_t address, bool upper, bool lower) {
	uint32_t const rom = palmModels[palm->model].rom;
	if (address - rom < PALM_ROM_SIZE) {
		return word(palm->rom + (address - rom));
	}
	if (__builtin_expect(palm->m.romAtZero, 0) && address < REGISTERS) {
		return word(palm->rom + (palm->romStart + address) % PALM_ROM_SIZE);
	}
	if (address < palmModels[palm->model].ramSize) {
		return word(palm->ram + address);
	}
	return readElsewhere(palm, address, upper, lower);
}

void palmWrite(struct Palm* palm, uint32_t address, uint16_t data, bool upper, bool lower) {
	if (address < palmModels[palm->model].ramSize) {
		put(palm->ram + address, data, upper, lower);
		return;
	}
	if (address >= REGISTERS) {
		palm->m.romAtZero = false;
		put(palm->m.registers + (address - REGISTERS), data, upper, lower);
	}
	if (palm->seen) {
		palm->seen(address, data, upper, lower, true);
	}
}

// --- Running

static void resetChips(struct Palm* palm) {
	memset(&palm->m, 0, sizeof(palm->m));
	palm->m.tickClocks = 506;   // 16.58 MHz
	palm->m.romAtZero = true;
}

void palmPower(struct Palm* palm) {
	memset(palm->ram, 0, sizeof(palm->ram));
	resetChips(palm);
	palmCpuPower(palm);
}

void palmReset(struct Palm* palm) {
	resetChips(palm);
	palmCpuReset();
}

void palmRunFrame(struct Palm* palm) {
	palm->m.frameEnd += (uint64_t) palm->m.tickClocks * PALM_FRAME_TICKS;
	palmCpuRun();
	memset(palm->samples, 0, sizeof(palm->samples));
	memset(palm->picture, 0, sizeof(palm->picture));
}

// --- States: a header, the machine, the processor and the memory the model has

enum { STATE_MAGIC = 0x4d4c4150, STATE_VERSION = 1, HEADER = 3 * sizeof(uint32_t) };

size_t palmStateSize(const struct Palm* palm) {
	return HEADER + sizeof(palm->m) + palmCpuStateSize() + palmModels[palm->model].ramSize;
}

void palmSaveState(const struct Palm* palm, uint8_t* out) {
	uint32_t const header[3] = { STATE_MAGIC, STATE_VERSION, palm->model };
	memcpy(out, header, HEADER);
	out += HEADER;
	memcpy(out, &palm->m, sizeof(palm->m));
	out += sizeof(palm->m);
	palmCpuStateSave(out);
	memcpy(out + palmCpuStateSize(), palm->ram, palmModels[palm->model].ramSize);
}

bool palmLoadState(struct Palm* palm, const uint8_t* in, size_t size) {
	uint32_t header[3];
	if (size < palmStateSize(palm)) {
		return false;
	}
	memcpy(header, in, HEADER);
	if (header[0] != STATE_MAGIC || header[1] != STATE_VERSION || header[2] != palm->model) {
		return false;
	}
	in += HEADER;
	struct PalmState* const m = &palm->m;
	memcpy(m, in, sizeof(*m));
	in += sizeof(*m);
	// (A made-up one: no more than a frame to run, and a clock that could be the machine's)
	unsigned char flag;
	memcpy(&flag, &m->romAtZero, 1);
	m->romAtZero = flag != 0;
	if (m->tickClocks < 1 || m->tickClocks > 4096) {
		m->tickClocks = 506;
	}
	if (m->clock > UINT64_MAX / 2 || m->frameEnd > m->clock + 4096u * PALM_FRAME_TICKS || m->frameEnd + 4096 < m->clock) {
		m->frameEnd = m->clock = 0;
	}
	palmCpuStateLoad(in);
	memcpy(palm->ram, in + palmCpuStateSize(), palmModels[palm->model].ramSize);
	return true;
}
