/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Licensed under the GNU General Public License, version 2 or (at your option) any later version: see LICENSE. */
#ifndef ARQ_PALM_T3_H
#define ARQ_PALM_T3_H

#include "palm/disk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// A Palm OS 5 machine: the Tungsten T3, on Intel's PXA26x, an ARMv5TE with a memory management unit

enum {
	T3_ROM_SIZE = 16 << 20,
	ZODIAC_ROM_SIZE = 8192000,
	T3_RAM_SIZE = 64 << 20,
	T3_WIDTH = 320,
	T3_HEIGHT = 480,
	// The crystal the chip's timers count, and how many instructions pass in one of its ticks: about 100 million a second
	T3_CLOCK = 3686400,
	T3_FRAME = T3_CLOCK / 60,
	T3_PACE = 27,
	T3_TLB = 2048,
	T3_DECODED = 1 << 14,
	T3_SOUND = 2048,
	T3_ROWS = 5,
	T3_COLUMNS = 3,
	T3_NO_CODE = 0xf0,   // the low half of what is fetched where there is nothing
};

struct T3Cpu {
	uint32_t r[16], cpsr, spsr;
	uint32_t bank[6][7];
	uint32_t bankSpsr[6];
	uint32_t prefetch[2];
	uint32_t mode;
	bool irqMasked;
	bool fetchSeq;
};

// The system control coprocessor, and the XScale's own
struct T3Control {
	uint32_t control, auxiliary, table, domains, faultStatus, faultAddress, process, access;
	uint64_t accumulator;
};

// The chip's interrupts, by their bits
enum {
	T3_INT_GPIO0 = 8, T3_INT_GPIO1 = 9, T3_INT_GPIO = 10, T3_INT_USB = 11, T3_INT_I2S = 13, T3_INT_LCD = 17, T3_INT_I2C = 18, T3_INT_STUART = 20,
	T3_INT_BTUART = 21, T3_INT_FFUART = 22, T3_INT_MMC = 23, T3_INT_SSP = 24, T3_INT_DMA = 25, T3_INT_TIMER0 = 26, T3_INT_RTC_SECOND = 30, T3_INT_RTC_ALARM = 31,
};

struct T3DmaChannel {
	uint32_t status, descriptor, source, target, command;
	bool going;
};

// The touch and sound chip
struct T3Codec {
	uint16_t page[4][64];
	uint16_t command;
	bool selected, commanded, down;
	uint16_t x, y, battery, aux;
};

// The chip's first serial port, and the two-wire bus with the power chip on it
struct T3Serial {
	uint32_t control[2], status;
	uint16_t in[16];
	uint8_t count;
};
struct T3Wire {
	uint32_t data, control, status, own;
	uint8_t address, at;
	bool named;
	uint8_t power[32];
	bool held;   // the power button, on the power chip
	uint8_t leaving;   // for so many slices yet it is busy, with the end of a transfer
};

struct T3Chip {
	struct T3Codec codec;
	struct T3Serial serial;
	struct T3Wire wire;
	// One bit for each T3Button held
	uint32_t buttons;
	// Interrupt controller: what is asked for, let through, and sent to the fast interrupt
	uint32_t intPending, intMask, intFast, intIdle;
	// Pins: three registers of 32 each
	uint32_t pinIn[3], pinOut[3], pinDirection[3], pinRising[3], pinFalling[3], pinEdge[3], pinFunction[6];
	uint32_t timerMatch[4], timer, timerStatus, timerEnable, watchdog;
	uint32_t rtc, rtcAlarm, rtcStatus, rtcTrim, rtcPart;
	uint32_t power[16], resetStatus;
	uint32_t clocks[3];
	struct T3DmaChannel dma[16];
	uint32_t dmaRequest[40];
	uint32_t lcd[4], lcdFrame[2], lcdStatus, lcdBranch[2];
	uint16_t palette[256];
	// Sound since it was last taken: left in the low half
	uint32_t sound[T3_SOUND], soundCount, soundPart;
	struct { uint32_t descriptor, source, id, command; } lcdDma[2];
	uint32_t memory[32];
	// The units that only keep what is written, by their page
	uint32_t plain[32][64];
};

// The Zodiac's chip instead, Motorola's MC9328MX1 (mx1.c)
enum { MX1_RAM_SIZE = 32 << 20 };
struct Mx1Timer {
	uint32_t control, prescale, compare, count, part;
	uint32_t status, seen;
};
struct Mx1Port {
	uint32_t direction, data, in, sense[2], mask, status;
	uint32_t other[32];
};
struct Mx1 {
	uint64_t source, force, enabled, fast;
	uint32_t interruptControl, level, priority[8];
	struct Mx1Timer timer[2];
	struct Mx1Port port[4];
	uint32_t rtc, rtcAlarm, rtcStatus, rtcEnabled, samples, samplePart;
	uint32_t clocks[9];
	// The pen: where it is, and how many of its samples have been read
	struct {
		uint32_t control, enabled, status;
		uint16_t x, y;
		uint8_t down, read;
	} pen;
	// The two-wire bus and the small memory on it, which holds what each Zodiac was given in the factory
	struct {
		uint32_t control, status;
		uint8_t data, phase, answered, at, memory[256];
	} bus;
	// Memory moved without the processor: 11 channels, each with its eight registers and what it has started with
	struct {
		uint32_t control, status, mask, others[29];
		struct Mx1Channel { uint32_t registers[16], from, to, done; } channel[11];
	} dma;
	// The units that only keep what is written, by their page
	uint32_t plain[64][64];
};

// Its graphics chip (w4200.c), with memory of its own that is here in the machine's
enum { W4200_AT = 0x16000000, W4200_WINDOW = 0x1000000, W4200_MEMORY_AT = 40 << 20, W4200_MEMORY_SIZE = 8 << 20 };
struct W4200 {
	uint32_t settings[64];
	uint32_t registers[4096];
	uint32_t samples[2];   // of its converter, the last to be read first
	uint16_t stickX, stickY;
	uint8_t sampleCount;
	uint16_t converting;   // ticks until they are there
	uint32_t card[128];   // the first card slot's controller
	uint32_t beam;   // how far into its picture
};

// Its music chip (ma2.c)
enum { MA2_AT = 0x15000000, MA2_OPERATORS = 32, MA2_PAIRS = 800 };
struct Ma2Operator {
	uint32_t phase, step;      // 10.10 bits fixed point, and what it moves by a sample
	int16_t output, prior;     // the last two samples of a voice's first
	uint16_t envelope, level, sustain;   // 0 loudest to 1023, 3/32 dB each
	uint8_t state, rates[4], unused;
};
struct Ma2 {
	struct Ma2Operator operator[MA2_OPERATORS];
	uint8_t registers[512], index, queued, queue[64];
	bool sounding;
	uint8_t unused;
	uint32_t waited, clock;    // ticks of the queue's first wait, and samples
	uint32_t between, mixed;
	uint64_t part;
	int32_t last[2], next[2], mix[MA2_PAIRS][2];
};

// The memory card's slot (slot.c): its chip, and what the card is at
struct T3Slot {
	uint16_t command[3], control, pins, pinLets, index;
	uint16_t indexed[16];
	uint8_t written, events, lets;
	uint8_t answer[17], answerAt, answerSize;
	uint8_t cardState, registerSize;
	bool special, stream;
	uint8_t registers[64];
	uint16_t blockLength, left;   // of the block it sends
	uint32_t address, errors;
};

// A page last used: its address (another number for none), and where it is in the host's memory less that address
struct T3Page {
	uint64_t tag;
	uint8_t* host;
};

enum { T3_PAGE_SETS = 4, T3_TAKEN = 256, T3_PLACES = 8 };
// Where a page goes in these: the machine's memories lie 256 MB apart, so the address's upper bits count too
#define T3_PLACE(address) (((address) ^ (address) >> 8) >> 12 & (T3_TLB - 1))
// ARM64's compiled code has them a second time, as host less address or NULL, in tables with a place for every page there is:
// [privileged][writing][its number]. Most of that is never touched, so it takes no memory
#if defined(T3_NATIVE) && defined(__aarch64__)
#define T3_FLAT 1
#else
#define T3_FLAT 0
#endif
enum { T3_FLAT_PAGES = 1 << 20 };
struct T3Pages {
	// [privileged][by the address][writing]. (The system uses pages 2 MB apart by turns: they need places of their own)
	struct T3Page page[2][T3_TLB][2];
	// The page last put out of each of those places: two that share one may both be in use, and take turns then
	struct T3Page second[2][T3_TLB][2];
	// Which of them are taken, to forget them all; more than fit when all may be
	uint16_t taken[T3_TAKEN];
	unsigned takenCount;
	uint32_t domains;
	// [privileged]: where a register that stands still for a slice was last read (cpu.c), the KB it is in and that KB's place
	struct { uint32_t tag, physical; } still[2];
	// ... and where the T3's output pins were last set or cleared
	struct { uint32_t tag; } pins[2];
	// How many of the pages with compiled code were found where they were, and when (jit.c)
	uint32_t checked, checkedAt;
};

// A program that asks for its next event without a wait, again and again, uses all of the processor's time only to be told that
// there is none. When it draws nothing and each pass is as long as the one before, nothing it sees changes until an interrupt or
// the system's next tick, a 100th of a second long. So it rests for a quarter of one between two times it asks (install.c).
// One that draws or works something out goes on at its full speed
enum { T3_REST = 9216, T3_REST_AFTER = 3, T3_REST_WORK = 400000 };
struct T3Rest {
	uint64_t asked;      // when it asked last, in instructions
	uint32_t pass;       // how many it was since the time before
	uint32_t times;      // how many such passes there were in a row
	uint32_t left;       // ticks still to rest
	uint32_t screen;     // where in the memory the picture lies whose changes are looked for
	bool asks;           // it does so without a wait
	bool drawn;          // the picture was written to since `screen` was last looked over
};

#define NO_STILL UINT64_MAX
struct T3 {
	// What compiled code uses comes first, in reach of its loads and stores
	struct T3Cpu cpu;
	// Instructions left in this slice
	int32_t left;
	// Where compiled code left for the interpreter
	uintptr_t jitSite;
	// The set of pages last used that goes with the domain register as it is: the system changes that thousands of times a
	// second, among a few values
	struct T3Pages* pages;
	// The same pages by their number alone, for ARM64's compiled code: its set's part of flatAll (cpu.c)
	uint8_t** flat;
	struct T3Control cp;
	struct T3Chip chip;
	struct T3Slot slot;
	// Which machine it is, by its ROM: the Zodiac or the Tungsten T3
	bool zodiac;
	struct Mx1 mx1;
	struct W4200 w4200;
	struct Ma2 ma2;
	uint64_t instructions;
	// The chips' time: how many ticks they are behind the processor, and how far from where they are the next event is and what
	// t3NextEnd says. They catch up when they are looked at too, so nobody sees them late
	uint32_t owed, due, end;
	bool idle;
	bool asleep;
	struct T3Rest rest;
	bool restless;   // it is never let rest
	int32_t pace;    // instructions in a tick: T3_PACE, or what t3Speed says
	uint8_t* rom;
	uint8_t* ram;
	struct T3Pages pageSets[T3_PAGE_SETS];
	int nextSet;
	uint8_t** flatAll;
	// The register that stands still (cpu.c) read last in this slice, its address and rights in one, and what it was.
	// Any other access to a register forgets it
	uint64_t stillAt;
	uint32_t stillValue;
	struct T3Page code;
	bool codePrivileged;
	void* fault;
	struct Inst* decoded;
	// The recompiler (jit.h), and which pages of RAM it has code from; NULL without
	struct T3Jit* jit;
	uint8_t* codePages;
	// For states taken again and again: for each page of RAM a bit for each of the last places one went, on when what the page
	// has may not be there
	uint8_t touched[T3_RAM_SIZE >> 12];
	struct { const uint8_t* at; uint32_t mark; } places[T3_PLACES];
	uint32_t marks;
	// While a game is put in: told when the code at an address of the ROM is come to, or the one after it (install.c)
	void (*hook)(struct T3*, bool first);
	uint32_t hookAt;
	struct T3Install* install;
	// What the card in its slot holds; t3Destroy closes it
	struct PalmDisk card;
	bool cardFirst;   // it is in the Zodiac's first slot, not the second
	uint32_t cardCommands;   // how many it was given
	void (*log)(struct T3*, const char* what, uint32_t address, uint32_t value);
	uint16_t picture[T3_WIDTH * T3_HEIGHT];
	int width, height;   // of the picture: the Zodiac's lies on its side
};

struct T3* t3Create(const uint8_t* rom, size_t size);
void t3Destroy(struct T3*);
void t3Reset(struct T3*);
// The button on its back: the chip starts anew, with the memory and the time as they are
void t3Button(struct T3*);
// Runs for so many ticks of the 3.6864 MHz clock
void t3Run(struct T3*, uint32_t ticks);
// How fast its processor is, in percent of its own speed; its clocks and its sound keep theirs. At any time
void t3Speed(struct T3*, int percent);
// Unseen, only what the LCD unit itself keeps of a picture (its palette, its size) is brought up to date
void t3Draw(struct T3*, bool seen);
// state.c
size_t t3StateSize(const struct T3*);
void t3SaveState(const struct T3*, uint8_t* out);
// The same, but for memory that is at out since a state was last taken or put back there: only what changed is written. Such a
// state is put back as quickly. The memory of the T3 may be changed only by it running, or t3ForgetPlaces called
void t3SaveQuick(struct T3*, uint8_t* out);
void t3ForgetPlaces(struct T3*);
// (false for another card's: the one in it, by its base, is to be in, or none)
bool t3LoadState(struct T3*, const uint8_t* in, size_t size);
uint32_t t3StateCard(const struct T3*, const uint8_t* in, size_t size);

// A program is about to ask for an event, or was answered: its 68000's registers are at `block`
void t3Asks(struct T3* t3, uint32_t block);
void t3Answered(struct T3* t3, uint32_t block);
// The part of the memory that the picture is in, by its place there: a change of it is noted in rest.drawn
uint32_t t3Screen(struct T3*, uint32_t* size);
void t3WatchScreen(struct T3*, uint32_t at, uint32_t size);

// install.c: a game's databases put in, and it started; how many things were refused, -1 when no program asked for an event
struct PalmFiles;
int t3Install(struct T3*, const struct PalmFiles* files, uint32_t time);
// The game of a system that has it already
int t3Start(struct T3*, const struct PalmFiles* files);

// What stands in a blank part of the ROM, so that a game keeps the program buttons
void t3PrepareRom(struct T3*);
// The Zodiac takes programs without Tapwave's signature. For before it starts
void t3TakeUnsigned(struct T3*);

// keep.c: its memory from and to a file (palm/keep.h), and its ROM by its contents
struct PalmKept;
struct PalmKept t3Kept(struct T3*);
bool t3KeepRead(struct T3*, const uint8_t* data, size_t size, uint64_t now);
bool t3RomKnown(const uint8_t* data, size_t size, bool zodiac);
// Goes to the launcher, so that a program saves what it has to
void t3Leave(struct T3*);

// cpu.c
void t3CpuReset(struct T3*);
void t3CpuRun(struct T3*, int32_t instructions);
void t3ForgetPages(struct T3*);
// A page of RAM, for writing
void t3ForgetWrites(struct T3*, const uint8_t* host);
void t3ForgetAllWrites(struct T3*);
void t3Refetch(struct T3*);
bool t3Translate(struct T3*, uint32_t address, bool write, bool privileged, uint32_t* physical, uint32_t* status);
uint8_t* t3Memory(struct T3*, uint32_t physical, bool write);
uint32_t t3Peek(struct T3*, uint32_t address, int size);

// codec.c
void t3CodecReset(struct T3Codec*);
void t3CodecSelect(struct T3Codec*, bool selected);
uint16_t t3CodecWord(struct T3Codec*, uint16_t word);
void t3CodecPen(struct T3Codec*, bool down, uint16_t x, uint16_t y);

// slot.c
enum { T3_PIN_CARD = 2 /* low with a card in */, T3_PIN_SLOT = 8 /* low when the slot's chip has something to say */ };
// Puts a card in the slot, or with an empty one takes it out: what was in it is the caller's again
struct PalmDisk t3Insert(struct T3*, struct PalmDisk card);
void t3SlotReset(struct T3*);
void t3SlotLoaded(struct T3*);
uint16_t t3SlotRead(struct T3*, uint32_t at);
void t3SlotWrite(struct T3*, uint32_t at, uint16_t value);
// The card itself, for another slot: a command, and whether it did something about it (its answer is in the slot); a byte of data
bool t3CardCommand(struct T3*, uint8_t number, uint32_t argument);
// Up to so many of the bytes it sends next at once, never the last of a block (that one is t3CardByte's); NULL for none
const uint8_t* t3CardRun(struct T3*, uint32_t* size);
uint8_t t3CardByte(struct T3*);
// And a byte to it; how many of a block it still waits for, 0 when it waits for none
void t3CardPut(struct T3*, uint8_t byte);
unsigned t3CardWaits(const struct T3*);

// chip.c
void t3ChipReset(struct T3*);
void t3ChipRun(struct T3*, uint32_t ticks);
// How long until something ends that interrupts, but that t3NextEvent leaves to be seen soon after
uint32_t t3NextEnd(struct T3*);
// Has the chips do what they owe
void t3ChipCatchUp(struct T3*);
uint32_t mx1NextEnd(struct T3*);
uint32_t ma2NextEnd(const struct T3*);
uint32_t t3ChipRead(struct T3*, uint32_t physical, int size);
void t3ChipWrite(struct T3*, uint32_t physical, uint32_t value, int size);
// Sets or clears output pins, as 40E00018 to 40E0002C do, if that is all it does: false, and nothing done, where an
// interrupt waits or would come of it
bool t3ChipPins(struct T3* t3, uint32_t physical, uint32_t value);
uint32_t t3NextEvent(const struct T3*);
void t3Interrupt(struct T3*, int number, bool on);
// ma2.c
void ma2Reset(struct T3*);
void ma2Run(struct T3*, uint32_t ticks);
uint32_t ma2Read(struct T3*, uint32_t at);
void ma2Write(struct T3*, uint32_t at, uint8_t value);
void ma2Drop(struct T3*);   // forgets what it played so far
void ma2Mix(struct T3*, int16_t out[MA2_PAIRS * 2]);   // adds what it played in the frame just run
// w4200.c, by what is in its window
void w4200Reset(struct T3*);
bool w4200Lies(const struct T3* t3);
void w4200Draw(struct T3*, bool seen);
void w4200Run(struct T3*, uint32_t ticks);
uint32_t w4200NextEvent(const struct T3*);   // in ticks
uint8_t* w4200Memory(struct T3*, uint32_t at);
// Where the picture lies, in all of the machine's memory
uint32_t w4200Screen(struct T3*);
// Whether reading a register changes nothing
bool w4200StandsStill(uint32_t at);
uint32_t w4200Read(struct T3*, uint32_t at);
void w4200Write(struct T3*, uint32_t at, uint32_t value, uint32_t mask);
// mx1.c
// The sound port's pairs a second, 0 when it is off
uint32_t mx1SoundRate(const struct T3* t3);
void mx1Pen(struct T3* t3, bool down, int x, int y);
void mx1NewMemory(struct T3* t3);
void mx1Reset(struct T3*);
// Whether reading a register of the unit for the card changes nothing
bool mx1StandsStill(uint32_t physical);
uint8_t* mx1Memory(struct T3*, uint32_t physical, bool write);
uint32_t mx1Read(struct T3*, uint32_t physical, int size);
void mx1Write(struct T3*, uint32_t physical, uint32_t value, int size);
void mx1Run(struct T3*, uint32_t ticks);
uint32_t mx1NextEvent(const struct T3*);
void mx1Pin(struct T3*, int port, int pin, bool high);
// The T3's, row by row, as they are wired; the names are the system's own for what each reports
enum T3Button {
	T3_BUTTON_1 = 0, T3_BUTTON_UP = 1,
	T3_BUTTON_2 = 3, T3_BUTTON_DOWN = 4,
	T3_BUTTON_LEFT = 7, T3_BUTTON_4 = 8,
	T3_BUTTON_RIGHT = 10, T3_BUTTON_3 = 11,
	T3_BUTTON_MEMO = 12, T3_BUTTON_SELECT = 14,
};
// The Zodiac's: four in a ring, clockwise from the top, two on its shoulders, and the rest
enum ZodiacButton {
	ZODIAC_BUTTON_A, ZODIAC_BUTTON_B, ZODIAC_BUTTON_C, ZODIAC_BUTTON_D, ZODIAC_BUTTON_LEFT, ZODIAC_BUTTON_RIGHT,
	ZODIAC_BUTTON_STICK, ZODIAC_BUTTON_FUNCTION, ZODIAC_BUTTON_HOME, ZODIAC_BUTTONS,
};
void t3Buttons(struct T3*, uint32_t down);
// The Zodiac's stick, each way from -32768 (left, up) to 32767
void t3Stick(struct T3*, int x, int y);
void t3PowerButton(struct T3*, bool held);
void t3Pin(struct T3*, int pin, bool high);
// What it played in the frame just run, at 48,000 pairs a second: T3_PAIRS of them, going on from before, the last two of the frame before
enum { T3_RATE = 48000, T3_PAIRS = T3_RATE / 60 };

// Whole T3_CLOCKs, and T3_RATEs, in a count below 2^46 and 2^39: the same as dividing by them, but a 32-bit ARM has no
// division of 64 bits, and these are done for every sample and event
static inline uint32_t t3Clocks(uint64_t count) { return (uint32_t) (count >> 14) / (T3_CLOCK >> 14); }
static inline int32_t t3OfClock(int64_t count) { return count < 0 ? -(int32_t) t3Clocks((uint64_t) -count) : (int32_t) t3Clocks((uint64_t) count); }
static inline int32_t t3OfRate(int64_t count) {
	uint32_t const whole = (uint32_t) ((uint64_t) (count < 0 ? -count : count) >> 7) / (T3_RATE >> 7);
	return count < 0 ? -(int32_t) whole : (int32_t) whole;
}
void t3Sound(struct T3*, int16_t before[4], int16_t out[T3_PAIRS * 2]);
// The stylus on the screen, in its dots
void t3Pen(struct T3*, bool down, int x, int y);
static inline bool t3Fast(const struct T3* t3) { return t3->chip.intPending & t3->chip.intMask & t3->chip.intFast; }
static inline bool t3Irq(const struct T3* t3) { return t3->chip.intPending & t3->chip.intMask & ~t3->chip.intFast; }

#endif
