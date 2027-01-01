/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "cards.h"
#include "files.h"
#include "options.h"
#include "stickdpad.h"
#include "palm/keep.h"
#include "palm/palm.h"
#include "t3/t3.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t logger;

static struct Palm palm;
static struct T3* t3;                // the machine when it is a Tungsten T3, and then palm is left alone
static bool loaded;
static struct PalmFiles files;       // the game's: a reset starts it again
static struct PalmKeep keep;
static char keepPath[4096];          // where its memory is kept; empty: nowhere
static bool keepFailed;
static bool greyTold;
static void writeKeep(void);
static struct PalmKept keptNow(void);

// --- The options

static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_palm_model", "Machine", NULL,
		"The m515, m505, m130 and IIIc have colour screens, the others grey ones. The newer the system, the more games run: the first Pilots "
		"take few. The Tungsten T3 is for games made for Palm OS 5: it runs many of the older ones too, and needs a much faster device. The Zodiac is for those made for it. "
		"Each needs its own system ROM, and keeps its own memory. Applies when a game is loaded.",
		NULL, "system", { { "m515", "Palm m515" }, { "t3", "Palm Tungsten T3" }, { "zodiac", "Tapwave Zodiac" }, { "m505", "Palm m505" }, { "vx", "Palm Vx" }, { "v", "Palm V" }, { "m100", "Palm m100" },
			{ "m130", "Palm m130" }, { "iiic", "Palm IIIc" }, { "visor", "Handspring Visor" }, { "iii", "Palm III" },
			{ "professional", "PalmPilot Professional" }, { "personal", "PalmPilot Personal" }, { "pilot", "Pilot 1000 and 5000" }, { NULL, NULL } }, "m515" },
	{ "arq_palm_os", "Palm OS Version", NULL,
		"Which system to start when the system folder has several for the machine. Each keeps its own memory. Automatic takes the usual one. "
		"Applies when a game is loaded.",
		NULL, "system", { { "auto", "Automatic" }, { "41", "4.1" }, { "40", "4.0" }, { "35", "3.5" }, { "33", "3.3" }, { "31", "3.1" }, { "30", "3.0" },
			{ NULL, NULL } }, "auto" },
	{ "arq_palm_language", "System Language", NULL,
		"The language of the system, for the machines whose ROMs come in several: text a game has the system draw needs the game's own. "
		"Automatic takes the usual one. Applies when a game is loaded.",
		NULL, "system", { { "auto", "Automatic" }, { "en", "English" }, { "de", "German" }, { "fr", "French" }, { "es", "Spanish" },
			{ "ja", "Japanese" }, { "zh", "Chinese" }, { NULL, NULL } }, "auto" },
	{ "arq_palm_cpu_clock", "CPU Clock", NULL,
		"The speed of the Tungsten T3's and the Zodiac's processor, against the real one's. Below 100% is for a device too slow for a "
		"game: most games keep their pace, but the heavy ones draw fewer pictures a second and load longer, and a few slow down. Above 100% makes "
		"heavy ones smoother and takes a faster device. The other machines always run at their own speed.",
		NULL, "system", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" }, { NULL, NULL } }, "100" },
	{ "arq_palm_strip", "Handwriting Area", NULL,
		"The printed strip under the screen, with the writing area and its four buttons. Off gives the picture's "
		"room to the screen. The Tungsten T3 and the Zodiac have none: that part of their screens is the system's.",
		NULL, "video", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_palm_sideways", "Left and Right", NULL,
		"A Palm has no buttons for left and right: games use two of the four round its Up and Down. Most take the first two. "
		"The Tungsten T3 has them, and the Zodiac a stick, and always use those.",
		NULL, "input", { { "first", "Date Book, Address Book" }, { "outer", "Date Book, Memo Pad" }, { "disabled", "Off" }, { NULL, NULL } }, "first" },
	{ "arq_palm_left_stick_dpad", "Left Stick as D-Pad", NULL,
		"The left stick presses the D-pad too, and the right stick moves the stylus. Off: the left stick moves the stylus as well, "
		"for a device with only one. The Zodiac's own stick is always the left one.",
		NULL, "input", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_palm_stick_speed", "Stylus Speed", NULL,
		"How fast a stick moves the stylus. R puts it down on the screen, or R2 on the Zodiac.",
		NULL, "input", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" }, { NULL, NULL } }, "100" },
	{ "arq_palm_unsigned", "Run Unsigned Zodiac Programs", NULL,
		"The Zodiac refuses a program that uses its own features and lacks Tapwave's signature. On starts those too, which a real "
		"one doesn't. Applies when a game is loaded.",
		NULL, "advanced", { { "disabled", "Off" }, { "enabled", "On" }, { NULL, NULL } }, "disabled" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The handheld." },
	{ "video", "Video", "The screen." },
	{ "input", "Input", "The buttons and the stylus." },
	{ "advanced", "Advanced", "What is rarely needed." },
	{ NULL, NULL, NULL },
};
static struct retro_core_options_v2 options = { categories, optionDefinitions };

static bool strip = true;
static int stylusSpeed = 100;
static bool stickDpad = true;
static uint8_t leftButton, rightButton;

static int pictureWidth(void) { return t3 ? t3->zodiac ? T3_HEIGHT : T3_WIDTH : PALM_WIDTH; }
static int pictureHeight(void) { return t3 ? t3->zodiac ? T3_WIDTH : T3_HEIGHT : strip ? PALM_HEIGHT + PALM_SILK : PALM_HEIGHT; }

static void setClock(void) {
	const char* const clock = optionValue(environ_cb, "arq_palm_cpu_clock");
	if (t3) {
		t3Speed(t3, clock && atoi(clock) > 0 ? atoi(clock) : 100);
	}
}

static void readOptions(void) {
	optionsRefresh(environ_cb);
	strip = !optionIs(environ_cb, "arq_palm_strip", "disabled");
	bool const outer = optionIs(environ_cb, "arq_palm_sideways", "outer"), off = optionIs(environ_cb, "arq_palm_sideways", "disabled");
	leftButton = off ? 0 : PALM_APP1;
	rightButton = off ? 0 : outer ? PALM_APP4 : PALM_APP2;
	const char* const speed = optionValue(environ_cb, "arq_palm_stick_speed");
	stylusSpeed = speed && atoi(speed) > 0 ? atoi(speed) : 100;
	stickDpad = !optionIs(environ_cb, "arq_palm_left_stick_dpad", "disabled");
	setClock();
}

// --- Input

static const struct {
	unsigned id;
	uint8_t button;
	const char* name;
} buttons[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, PALM_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, PALM_DOWN, "Down" },
	{ RETRO_DEVICE_ID_JOYPAD_Y, PALM_APP1, "Date Book" }, { RETRO_DEVICE_ID_JOYPAD_X, PALM_APP2, "Address Book" },
	{ RETRO_DEVICE_ID_JOYPAD_B, PALM_APP3, "To Do" }, { RETRO_DEVICE_ID_JOYPAD_A, PALM_APP4, "Memo Pad" },
	{ RETRO_DEVICE_ID_JOYPAD_START, PALM_POWER, "Power" },
};
enum { BUTTONS = sizeof(buttons) / sizeof(*buttons) };

// The Tungsten T3's, whose Up and Down are part of a pad with a button in the middle
static const struct {
	unsigned id;
	enum T3Button button;
	const char* name;
} t3Pad[] = {
	{ RETRO_DEVICE_ID_JOYPAD_UP, T3_BUTTON_UP, "Up" }, { RETRO_DEVICE_ID_JOYPAD_DOWN, T3_BUTTON_DOWN, "Down" },
	{ RETRO_DEVICE_ID_JOYPAD_LEFT, T3_BUTTON_LEFT, "Left" }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, T3_BUTTON_RIGHT, "Right" },
	{ RETRO_DEVICE_ID_JOYPAD_L, T3_BUTTON_SELECT, "Centre" }, { RETRO_DEVICE_ID_JOYPAD_Y, T3_BUTTON_1, "Calendar" },
	{ RETRO_DEVICE_ID_JOYPAD_X, T3_BUTTON_2, "Contacts" }, { RETRO_DEVICE_ID_JOYPAD_B, T3_BUTTON_3, "Tasks" },
	{ RETRO_DEVICE_ID_JOYPAD_A, T3_BUTTON_4, "Note Pad" }, { RETRO_DEVICE_ID_JOYPAD_SELECT, T3_BUTTON_MEMO, "Voice Memo" },
};
enum { T3_PAD = sizeof(t3Pad) / sizeof(*t3Pad) };

// The Zodiac's: its ring of four where the pad has them
static const struct {
	unsigned id;
	enum ZodiacButton button;
	const char* name;
} zodiacPad[] = {
	{ RETRO_DEVICE_ID_JOYPAD_X, ZODIAC_BUTTON_A, "Action A (Top)" }, { RETRO_DEVICE_ID_JOYPAD_A, ZODIAC_BUTTON_B, "Action B (Right)" },
	{ RETRO_DEVICE_ID_JOYPAD_B, ZODIAC_BUTTON_C, "Action C (Bottom)" }, { RETRO_DEVICE_ID_JOYPAD_Y, ZODIAC_BUTTON_D, "Action D (Left)" },
	{ RETRO_DEVICE_ID_JOYPAD_L, ZODIAC_BUTTON_LEFT, "Left Trigger" }, { RETRO_DEVICE_ID_JOYPAD_R, ZODIAC_BUTTON_RIGHT, "Right Trigger" },
	{ RETRO_DEVICE_ID_JOYPAD_L2, ZODIAC_BUTTON_STICK, "Stick Press" }, { RETRO_DEVICE_ID_JOYPAD_L3, ZODIAC_BUTTON_STICK, "Stick Press" },
	{ RETRO_DEVICE_ID_JOYPAD_SELECT, ZODIAC_BUTTON_FUNCTION, "Function" }, { RETRO_DEVICE_ID_JOYPAD_R3, ZODIAC_BUTTON_HOME, "Home" },
};
enum { ZODIAC_PAD = sizeof(zodiacPad) / sizeof(*zodiacPad) };
static const char* const ways[] = { [RETRO_DEVICE_ID_JOYPAD_UP] = "Up", [RETRO_DEVICE_ID_JOYPAD_DOWN] = "Down", [RETRO_DEVICE_ID_JOYPAD_LEFT] = "Left", [RETRO_DEVICE_ID_JOYPAD_RIGHT] = "Right" };
static bool onZodiac(void) { return t3 && t3->zodiac; }

// The stylus as the stick and the mouse move it, in 1/256 dots: in the save states, so a frame run again goes the same way
static struct Stylus {
	int32_t x, y;
	int32_t shown;   // frames left to draw where it is
} stylus;
static int16_t t3Heard[4];   // the last of what it played, in the states as well
enum { SHOWN_FRAMES = 180 };

// Whether the left stick moves the stylus too, beside the right one
static bool leftStylus(void) { return !onZodiac() && !stickDpad; }
static unsigned stylusDown(void) { return onZodiac() ? RETRO_DEVICE_ID_JOYPAD_R2 : RETRO_DEVICE_ID_JOYPAD_R; }

static void giveDescriptors(void) {
	static struct retro_input_descriptor d[BUTTONS + T3_PAD + ZODIAC_PAD + 12];
	unsigned n = 0;
	for (int i = 0; onZodiac() && i < ZODIAC_PAD; i++) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, zodiacPad[i].id, zodiacPad[i].name };
	}
	for (unsigned i = RETRO_DEVICE_ID_JOYPAD_UP; onZodiac() && i <= RETRO_DEVICE_ID_JOYPAD_RIGHT; i++) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, i, ways[i] };
	}
	for (int i = 0; t3 && !t3->zodiac && i < T3_PAD; i++) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, t3Pad[i].id, t3Pad[i].name };
	}
	for (int i = 0; !t3 && i < BUTTONS; i++) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, buttons[i].id, buttons[i].name };
	}
	if (t3) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Power" };
	} else {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" };
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" };
	}
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, stylusDown(), "Stylus Down" };
	// (The left stick by what it does: the Zodiac's own stick, the stylus or the pad)
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Stylus X" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Stylus Y" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X,
		onZodiac() ? "Stick X" : leftStylus() ? "Stylus X" : "Left / Right" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y,
		onZodiac() ? "Stick Y" : leftStylus() ? "Stylus Y" : "Up / Down" };
	d[n] = (struct retro_input_descriptor) { 0 };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, d);
}

// A stick's move for a frame, up to 3 dots: finer near the middle
static int moveOf(unsigned stick, unsigned axis) {
	int const v = input_state_cb(0, RETRO_DEVICE_ANALOG, stick, axis) / 328;   // to 100
	int const past = v > 15 ? v - 15 : v < -15 ? v + 15 : 0;
	return past * abs(past) * 768 / (85 * 85) * stylusSpeed / 100 * (t3 ? 2 : 1);
}

static int stickMove(unsigned axis) {
	return moveOf(RETRO_DEVICE_INDEX_ANALOG_RIGHT, axis) + (leftStylus() ? moveOf(RETRO_DEVICE_INDEX_ANALOG_LEFT, axis) : 0);
}

static int32_t within(int32_t v, int32_t end) { return v < 0 ? 0 : v >= end ? end - 1 : v; }

static void readStylus(void) {
	int const width = pictureWidth(), height = pictureHeight();
	// A finger or a pen on the picture itself
	if (input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED)) {
		int const x = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X) + 0x8000;
		int const y = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y) + 0x8000;
		palm.input.pen = true;
		palm.input.penX = (int16_t) within(x * width >> 16, width);
		palm.input.penY = (int16_t) within(y * height >> 16, height);
		stylus = (struct Stylus) { palm.input.penX * 256 + 128, palm.input.penY * 256 + 128, 0 };
		return;
	}
	int const moveX = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X) * 256 + stickMove(RETRO_DEVICE_ID_ANALOG_X);
	int const moveY = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y) * 256 + stickMove(RETRO_DEVICE_ID_ANALOG_Y);
	stylus.x = within(stylus.x + moveX, width * 256);
	stylus.y = within(stylus.y + moveY, height * 256);
	palm.input.pen = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, stylusDown()) ||
		input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT);
	palm.input.penX = (int16_t) (stylus.x >> 8);
	palm.input.penY = (int16_t) (stylus.y >> 8);
	if (moveX || moveY || palm.input.pen) {
		stylus.shown = SHOWN_FRAMES;
	} else if (stylus.shown) {
		stylus.shown--;
	}
}

// Whether there is a game, or a card with some
static bool someGame(void) { return files.count || files.card; }

// The Zodiac's stick along one axis: the left stick, or as far as it goes by the pad
static int zodiacStick(unsigned axis, unsigned less, unsigned more) {
	int const pad = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, more) - input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, less);
	return pad ? pad * 32767 : input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, axis);
}

static unsigned stickHeld;   // what the left stick presses of the pad this frame
static bool pressed(unsigned id) { return input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, id) || (stickHeld >> id & 1); }

static void readInput(void) {
	stickHeld = stickDpad && !onZodiac() ? stickDpadHeld(input_state_cb, 0) : 0;
	readStylus();
	if (onZodiac()) {
		uint32_t held = 0;
		for (int i = 0; i < ZODIAC_PAD; i++) {
			// (Home would leave a game)
			bool const none = someGame() && zodiacPad[i].button == ZODIAC_BUTTON_HOME;
			held |= !none && input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, zodiacPad[i].id) ? 1u << zodiacPad[i].button : 0;
		}
		t3Buttons(t3, held);
		t3Stick(t3, zodiacStick(RETRO_DEVICE_ID_ANALOG_X, RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT),
			zodiacStick(RETRO_DEVICE_ID_ANALOG_Y, RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN));
		t3PowerButton(t3, input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START));
		t3Pen(t3, palm.input.pen, palm.input.penX, palm.input.penY);
		return;
	}
	if (t3) {
		uint32_t held = 0;
		for (int i = 0; i < T3_PAD; i++) {
			// (Voice Memo would leave a game, which has no use for it)
			bool const none = someGame() && t3Pad[i].button == T3_BUTTON_MEMO;
			held |= !none && pressed(t3Pad[i].id) ? 1u << t3Pad[i].button : 0;
		}
		t3Buttons(t3, held);
		t3PowerButton(t3, pressed(RETRO_DEVICE_ID_JOYPAD_START));
		t3Pen(t3, palm.input.pen, palm.input.penX, palm.input.penY);
		return;
	}
	palm.input.buttons = 0;
	for (int i = 0; i < BUTTONS; i++) {
		palm.input.buttons |= pressed(buttons[i].id) ? buttons[i].button : 0;
	}
	palm.input.buttons |= pressed(RETRO_DEVICE_ID_JOYPAD_LEFT) ? leftButton : 0;
	palm.input.buttons |= pressed(RETRO_DEVICE_ID_JOYPAD_RIGHT) ? rightButton : 0;
}

// Where the stylus is, for a player moving it with a stick: a cross with the picture's colours turned round
// (NULL for a frame nobody sees, which isn't drawn)
static const uint32_t* withStylus(bool seen) {
	static uint32_t shown[T3_WIDTH * T3_HEIGHT];
	if (t3) {
		t3Draw(t3, seen);
	}
	if (!seen) {
		return NULL;
	}
	int const width = pictureWidth(), height = t3 ? pictureHeight() : PALM_HEIGHT + PALM_SILK;
	if (t3) {
		for (int i = 0; i < T3_WIDTH * T3_HEIGHT; i++) {
			uint32_t const c = t3->picture[i], red = c >> 11, green = c >> 5 & 63, blue = c & 31;
			shown[i] = (red << 3 | red >> 2) << 16 | (green << 2 | green >> 4) << 8 | (blue << 3 | blue >> 2);
		}
	}
	if (!stylus.shown) {
		return t3 ? shown : palm.picture;
	}
	if (!t3) {
		memcpy(shown, palm.picture, sizeof(palm.picture));
	}
	int const x = stylus.x >> 8, y = stylus.y >> 8, arm = t3 ? 8 : 4;
	for (int i = -arm; i <= arm; i++) {
		if (i && x + i >= 0 && x + i < width) {
			shown[y * width + x + i] ^= 0xffffff;
		}
		if (i && y + i >= 0 && y + i < height) {
			shown[(y + i) * width + x] ^= 0xffffff;
		}
	}
	return shown;
}

// --- The frontend

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	bool noGame = true;  // (a Palm has programs of its own)
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	arqVfsSetup(cb);
	optionsGive(cb, &options);
	struct retro_log_callback log;
	logger = cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log) ? log.log : NULL;
}

void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
void retro_set_audio_sample(retro_audio_sample_t cb) { (void) cb; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
void retro_init(void) {}
void retro_deinit(void) {}
unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_set_controller_port_device(unsigned port, unsigned device) { (void) port, (void) device; }

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "arqPALM";
	info->library_version = "1.0";
	info->valid_extensions = "prc|pdb|pqa|bin|img|zip";
	info->need_fullpath = false;
	info->block_extract = true;   // (a zip's files belong together)
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	info->geometry.base_width = (unsigned) pictureWidth();
	info->geometry.base_height = (unsigned) pictureHeight();
	info->geometry.max_width = (unsigned) pictureWidth();
	info->geometry.max_height = t3 ? (unsigned) pictureHeight() : PALM_HEIGHT + PALM_SILK;
	info->geometry.aspect_ratio = (float) pictureWidth() / (float) pictureHeight();
	info->timing.fps = t3 ? 60 : (double) PALM_CRYSTAL / PALM_FRAME_TICKS;
	info->timing.sample_rate = t3 ? T3_RATE : PALM_CRYSTAL;
}

unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		bool const before = strip;
		bool const was = stickDpad;
		optionsForget();   // (a frontend may say so only once)
		readOptions();
		if (stickDpad != was) {
			giveDescriptors();
		}
		if (strip != before && !t3) {
			struct retro_system_av_info info;
			retro_get_system_av_info(&info);
			environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &info.geometry);
		}
	}
	readInput();
	cardsFrame();
	// Those the frontend shows nobody, as run-ahead's and netplay's
	int wanted = RETRO_AV_ENABLE_VIDEO;
	bool dupe = false;
	bool const seen = !environ_cb(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &wanted) || wanted & RETRO_AV_ENABLE_VIDEO ||
		!environ_cb(RETRO_ENVIRONMENT_GET_CAN_DUPE, &dupe) || !dupe;
	if (t3) {
		static int16_t pairs[T3_PAIRS * 2];
		t3Run(t3, T3_FRAME);
		t3Sound(t3, t3Heard, pairs);
		if (keepPath[0]) {
			struct PalmKept const kept = keptNow();
			if (palmKeepStep(&keep, &kept)) {
				writeKeep();
			}
		}
		audio_batch_cb(pairs, T3_PAIRS);
		const uint32_t* const picture = withStylus(seen);
		video_cb(picture, (unsigned) pictureWidth(), (unsigned) pictureHeight(), (size_t) pictureWidth() * sizeof(uint32_t));
		return;
	}
	palm.unseen = !seen;
	palmRunFrame(&palm);
	palm.unseen = false;
	if (palm.wantsGrey && !greyTold) {
		greyTold = true;
		arqLoadError(environ_cb, logger, "arqPALM", "this program draws on a grey Palm's screen: if its picture is missing here, choose the Palm Vx under Machine");
	}
	if (keepPath[0]) {
		struct PalmKept const kept = keptNow();
		if (palmKeepStep(&keep, &kept)) {
			writeKeep();
		}
	}
	audio_batch_cb(palm.samples, PALM_FRAME_TICKS);
	video_cb(withStylus(seen), PALM_WIDTH, (unsigned) pictureHeight(), PALM_WIDTH * sizeof(uint32_t));
}

// --- The system ROM, by its contents whatever the file is called

#define MODEL_T3 PALM_MODELS   // where one of palmModels is asked for
#define MODEL_ZODIAC (PALM_MODELS + 1)
static const char* const t3RomFile[] = { "palmos52-en-t3.rom", "Tapwave Zodiac (USA) (v1.1).rom" };

// Whether a ROM is one the options ask for
static bool asked(const struct PalmRom* rom) {
	const char* const os = optionValue(environ_cb, "arq_palm_os");
	const char* const language = optionValue(environ_cb, "arq_palm_language");
	return (!os || !strcmp(os, "auto") || atoi(os) == rom->os) && (!language || !strcmp(language, "auto") || !strcmp(language, rom->language));
}

static bool useT3Rom(const char* path, bool zodiac) {
	struct stat about;
	if (stat(path, &about) || !S_ISREG(about.st_mode) || about.st_size != (zodiac ? ZODIAC_ROM_SIZE : T3_ROM_SIZE)) {
		return false;
	}
	size_t size = 0;
	uint8_t* const data = arqReadFile(path, &size);
	t3 = data && t3RomKnown(data, size, zodiac) ? t3Create(data, size) : NULL;
	setClock();
	free(data);
	if (t3 && logger) {
		logger(RETRO_LOG_INFO, "arqPALM: system ROM %s\n", path);
	}
	return t3;
}

static bool useRom(const char* path, enum PalmModelId wanted, bool any) {
	if (wanted >= PALM_MODELS) {
		return useT3Rom(path, wanted == MODEL_ZODIAC);
	}
	struct stat about;
	if (stat(path, &about) || !S_ISREG(about.st_mode) || about.st_size > PALM_ROM_SIZE || about.st_size < 0x8000) {
		return false;
	}
	size_t size = 0;
	uint8_t* const data = arqReadFile(path, &size);
	// (Its card header's signature first, which spares hashing every other file)
	int const known = data && size > 12 && !memcmp(data + 8, "\xfe\xed\xbe\xef", 4) ? palmRomFind(data, size) : -1;
	bool const good = known >= 0 && palmRoms[known].model == wanted && (any || asked(&palmRoms[known])) && palmSetRom(&palm, data, size);
	free(data);
	if (good && logger) {
		logger(RETRO_LOG_INFO, "arqPALM: system ROM %s\n", path);
	}
	return good;
}

// In the system folder or its "palm" folder: by the usual names first, then whatever else is there. Those the options
// ask for, or any of the machine's.
static bool findRom(enum PalmModelId wanted, bool any) {
	const char* folder = NULL;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &folder) || !folder) {
		return false;
	}
	static const char* const within[] = { "", "/palm" };
	char path[4096];
	for (int w = 0; w < 2 && wanted >= PALM_MODELS; w++) {
		int const length = snprintf(path, sizeof(path), "%s%s/%s", folder, within[w], t3RomFile[wanted - PALM_MODELS]);
		if (length < (int) sizeof(path) && useRom(path, wanted, any)) {
			return true;
		}
	}
	for (int i = 0; i < PALM_ROMS; i++) {
		for (int w = 0; w < 2 && palmRoms[i].model == wanted && (any || asked(&palmRoms[i])); w++) {
			int const length = snprintf(path, sizeof(path), "%s%s/%s", folder, within[w], palmRoms[i].file);
			if (length < (int) sizeof(path) && useRom(path, wanted, any)) {
				return true;
			}
		}
	}
	bool found = false;
	for (int w = 0; w < 2 && !found; w++) {
		snprintf(path, sizeof(path), "%s%s", folder, within[w]);
		DIR* const files = opendir(path);
		for (const struct dirent* e; files && !found && (e = readdir(files));) {
			int const length = snprintf(path, sizeof(path), "%s%s/%s", folder, within[w], e->d_name);
			found = length < (int) sizeof(path) && useRom(path, wanted, any);
		}
		if (files) {
			closedir(files);
		}
	}
	return found;
}

static const char* usualRom(enum PalmModelId model) {
	if (model >= PALM_MODELS) {
		return t3RomFile[model - PALM_MODELS];
	}
	int i = 0;
	while (i < PALM_ROMS - 1 && palmRoms[i].model != model) {
		i++;
	}
	return palmRoms[i].file;
}

// The time here, as a Palm counts it
static uint32_t timeNow(void) {
	time_t const now = time(NULL);
	const struct tm* const t = localtime(&now);
	if (!t) {
		return 0;
	}
	int const year = t->tm_year - 4;   // since 1904, a leap year
	return (uint32_t) ((year * 365 + (year + 3) / 4 + t->tm_yday) * 86400ll + t->tm_hour * 3600 + t->tm_min * 60 + (t->tm_sec > 59 ? 59 : t->tm_sec));
}

// Some games come as two files, "Name (USA) (LoRes).zip" and "Name (USA) (Data).zip": the second belongs to the first when
// the names before the brackets are the same and each of its other tags is one of the game's. Its colours may be told
// apart where the game's aren't: these machines take the coloured one.
static bool belongs(const char* data, const char* game) {
	const char* const tags = strstr(data, " (");
	if (!tags || !strstr(data, "(Data)") || strstr(game, "(Data)") || strncmp(data, game, (size_t) (tags - data) + 2)) {
		return false;
	}
	for (const char* t = strchr(tags, '('); t; t = strchr(t + 1, '(')) {
		const char* const end = strchr(t, ')');
		size_t const length = end ? (size_t) (end - t) + 1 : strlen(t);
		char tag[128];
		if (length >= sizeof(tag)) {
			return false;
		}
		memcpy(tag, t, length);
		tag[length] = 0;
		bool const coloured = !strcmp(tag, "(Color)") && !strstr(game, "(BW)") && !strstr(game, "Greyscale)");
		if (strcmp(tag, "(Data)") && !coloured && !strstr(game, tag)) {
			return false;
		}
	}
	return true;
}

static void addData(struct PalmFiles* files, const char* path) {
	const char* const slash = path ? strrchr(path, '/') : NULL;
	if (!slash) {
		return;
	}
	char other[4096], best[512] = "";
	snprintf(other, sizeof(other), "%.*s", (int) (slash - path), path);
	DIR* const folder = opendir(*other ? other : "/");
	for (const struct dirent* e; folder && (e = readdir(folder));) {
		// Of several the one with the most tags in common, which is the longest
		size_t const length = strlen(e->d_name), before = strlen(best);
		if (belongs(e->d_name, slash + 1) && length < sizeof(best) && (length > before || (length == before && strcmp(e->d_name, best) < 0))) {
			memcpy(best, e->d_name, length + 1);
		}
	}
	if (folder) {
		closedir(folder);
	}
	if (*best && snprintf(other, sizeof(other), "%.*s/%s", (int) (slash - path), path, best) < (int) sizeof(other)) {
		size_t size = 0;
		uint8_t* const data = arqReadFile(other, &size);
		if (data) {
			palmFilesAdd(files, data, size);
			if (logger) {
				logger(RETRO_LOG_INFO, "arqPALM: with %s\n", best);
			}
		}
		free(data);
	}
}

// --- The machine's memory, in the save folder: named after the game, and the model, whose memories aren't alike

static void setKeepPath(const char* game) {
	const char* folder = NULL;
	keepPath[0] = 0;
	if (!environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &folder) || !folder || !*folder) {
		return;
	}
	const char* const slash = strrchr(game, '/');
	const char* const name = slash ? slash + 1 : game;
	const char* const dot = strrchr(name, '.');
	int const length = dot && dot != name ? (int) (dot - name) : (int) strlen(name);
	// (Another ROM of the same model keeps its own: "m515-1")
	char version[8] = "";
	if (!t3 && palm.version) {
		snprintf(version, sizeof(version), "-%d", palm.version);
	}
	if (snprintf(keepPath, sizeof(keepPath), "%s/%.*s.%s%s.ram", folder, length, name, t3 ? t3->zodiac ? "zodiac" : "t3" : palmModels[palm.model].key, version) >= (int) sizeof(keepPath) - 8) {
		keepPath[0] = 0;
	}
}

// (With what was written to the game's own card, whichever is in the slot)
static struct PalmKept keptNow(void) {
	struct PalmKept kept = t3 ? t3Kept(t3) : palmKept(&palm);
	kept.written = (uint8_t*) cardsWritten();
	return kept;
}

static void writeKeep(void) {
	size_t size = 0;
	struct PalmKept const kept = keptNow();
	uint8_t* const data = keepPath[0] ? palmKeepFile(&keep, &kept, (uint64_t) time(NULL), &size) : NULL;
	if (!data) {
		return;
	}
	// (Whole or not at all: the old one stays until the new one is written)
	char other[sizeof(keepPath) + 8];
	snprintf(other, sizeof(other), "%s.new", keepPath);
	FILE* const f = fopen(other, "wb");
	bool good = f && fwrite(data, 1, size, f) == size;
	good = f && !fclose(f) && good;
	good = good && !rename(other, keepPath);
	free(data);
	if (!good) {
		remove(other);
		keep.unsaved = true;
		if (!keepFailed) {
			arqLoadError(environ_cb, logger, "arqPALM", "the Palm's memory can't be saved in the save folder");
		}
	}
	keepFailed = !good;
}

// The machine as it was left; false when there is nothing to go on from
static bool readKeep(void) {
	size_t size = 0;
	uint8_t* const data = keepPath[0] ? arqReadFile(keepPath, &size) : NULL;
	if (!data) {
		return false;
	}
	uint64_t const now = (uint64_t) time(NULL);
	bool good = t3 ? t3KeepRead(t3, data, size, now) : palmKeepRead(&palm, data, size, now);
	if (good && (t3 ? t3->card.lost : palm.card.lost)) {
		char other[sizeof(keepPath) + 8];
		snprintf(other, sizeof(other), "%s.old", keepPath);
		FILE* const f = fopen(other, "wb");
		if (f) {
			fwrite(data, 1, size, f);
			fclose(f);
		}
		arqLoadError(environ_cb, logger, "arqPALM", "this is another memory card than before: what was saved to that one is kept as .ram.old");
	}
	free(data);
	// (A T3 goes to its launcher when there is none)
	good = good && (t3 ? t3Start(t3, &files) >= 0 : !someGame() || palmStart(&palm, &files) >= 0);
	if (!good) {
		char other[sizeof(keepPath) + 8];
		snprintf(other, sizeof(other), "%s.bad", keepPath);
		rename(keepPath, other);
		arqLoadError(environ_cb, logger, "arqPALM", "the Palm didn't start from its saved memory, which is kept as .ram.bad: it starts anew");
		if (t3) {
			memset(t3->ram, 0, T3_RAM_SIZE);
			t3ForgetPlaces(t3);
			t3Reset(t3);
		} else {
			palmPower(&palm);
		}
	}
	return good;
}

static void giveUp(void) {
	palmDiskClose(&palm.card);
	palmFilesFree(&files);
	t3Destroy(t3);
	t3 = NULL;
}

static struct PalmDisk swapCard(struct PalmDisk card) { return t3 ? t3Insert(t3, card) : palmSwapCard(&palm, card); }

bool retro_load_game(const struct retro_game_info* game) {
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	readOptions();
	enum PalmModelId wanted = PALM_M515;
	for (int i = 0; i < PALM_MODELS; i++) {
		if (optionIs(environ_cb, "arq_palm_model", palmModels[i].key)) {
			wanted = (enum PalmModelId) i;
		}
	}
	if (optionIs(environ_cb, "arq_palm_model", "t3")) {
		wanted = MODEL_T3;
	} else if (optionIs(environ_cb, "arq_palm_model", "zodiac")) {
		wanted = MODEL_ZODIAC;
	}
	const char* const name = wanted == MODEL_T3 ? "Palm Tungsten T3" : wanted == MODEL_ZODIAC ? "Tapwave Zodiac" : palmModels[wanted].name;
	bool const asIs = findRom(wanted, false);
	if (!asIs && findRom(wanted, true)) {
		arqLoadError(environ_cb, logger, "arqPALM", "the %s's system ROM of that version and language isn't in the system folder: another one starts", name);
	} else if (!asIs) {
		arqLoadError(environ_cb, logger, "arqPALM", "the %s's system ROM (%s) isn't in the system folder", name, usualRom(wanted));
		return false;
	}
	if (!t3) {
		palmPower(&palm);
	} else if (optionIs(environ_cb, "arq_palm_unsigned", "enabled")) {
		t3TakeUnsigned(t3);
	}
	greyTold = palm.wantsGrey = false;
	setKeepPath(game && game->path ? game->path : "arqPALM");
	if (game && game->data) {
		// (The program may be in the second file, and only some of its data in the game's own)
		if (palmFilesRead(&files, game->data, game->size)) {
			addData(&files, game->path);
		}
		if (onZodiac()) {
			palmFilesMakeCard(&files);
		}
		palmFilesDropLoose(&files);
		if (files.card && !t3 && !palmHasSlot(&palm)) {
			arqLoadError(environ_cb, logger, "arqPALM", "it is a memory card, which goes into a Tungsten T3, Zodiac, m515, m505 or m130");
			giveUp();
			return false;
		}
		if (!files.card && (files.program < 0 || !files.count)) {
			arqLoadError(environ_cb, logger, "arqPALM", files.count ? "there is no program in it, only data for one" : "it isn't a Palm program");
			giveUp();
			return false;
		}
	}
	if (!files.count) {
		files.program = -1;
	}
	if (t3) {   // (in its slot before it starts)
		palmDiskOpen(&t3->card, files.card, files.cardSize);
	} else {
		palmDiskOpen(&palm.card, files.card, files.cardSize);
	}
	bool const resumed = readKeep();
	if ((t3 || someGame()) && !resumed) {
		palm.time = timeNow();
		int const refused = t3 ? t3Install(t3, &files, palm.time) : palmInstall(&palm, &files);
		if (refused) {
			arqLoadError(environ_cb, logger, "arqPALM", refused < 0 ? "the system didn't start" : "the system hadn't room for all of it");
		}
		if (refused < 0) {
			giveUp();
			return false;
		}
	}
	if (!t3) {
		palmInsert(&palm, true);
	}
	if (t3 || palmHasSlot(&palm)) {
		cardsOpen(environ_cb, logger, swapCard, t3 ? &t3->card : &palm.card, files.card && game ? game->path ? game->path : "Card" : NULL);
	}
	memset(t3Heard, 0, sizeof(t3Heard));
	stylus = (struct Stylus) { pictureWidth() * 128, (t3 && t3->zodiac ? pictureHeight() : pictureWidth()) * 128, 0 };
	loaded = true;
	giveDescriptors();
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	(void) type, (void) info, (void) num;
	return false;
}

void retro_unload_game(void) {
	if (loaded) {
		if (keepPath[0]) {
			if (t3) {
				t3Leave(t3);
			} else {
				palmLeave(&palm);
			}
			struct PalmKept const kept = keptNow();
			if (palmKeepAll(&keep, &kept)) {
				writeKeep();
			}
		}
		palmKeepFree(&keep);
		cardsClose();
		giveUp();
	}
	loaded = false;
}

void retro_reset(void) {
	if (t3) {
		t3Button(t3);
		t3Start(t3, &files);
		return;
	}
	palmInsert(&palm, false);   // (a card is put in again once the system runs, as it takes notice of that)
	palmReset(&palm);
	if (someGame()) {
		palmStart(&palm, &files);
	}
	palmInsert(&palm, true);
}

static size_t machineStateSize(void) { return t3 ? t3StateSize(t3) + sizeof(t3Heard) : palmStateSize(&palm); }
size_t retro_serialize_size(void) { return loaded ? machineStateSize() + sizeof(stylus) + sizeof(struct CardsComing) : 0; }

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < retro_serialize_size()) {
		return false;
	}
	// Run-ahead's states (and preemptive frames') are only for this core as it runs, and made every frame
	enum retro_savestate_context context = RETRO_SAVESTATE_CONTEXT_NORMAL;
	bool const quick = environ_cb(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &context) && context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE;
	if (t3) {
		if (quick) {
			t3SaveQuick(t3, data);
		} else {
			t3SaveState(t3, data);
		}
		memcpy((uint8_t*) data + t3StateSize(t3), t3Heard, sizeof(t3Heard));
	} else if (quick) {
		palmSaveQuick(&palm, data);
	} else {
		palmSaveState(&palm, data);
	}
	struct CardsComing const coming = cardsComing();
	memcpy((uint8_t*) data + machineStateSize(), &stylus, sizeof(stylus));
	memcpy((uint8_t*) data + machineStateSize() + sizeof(stylus), &coming, sizeof(coming));
	return true;
}

bool retro_unserialize(const void* data, size_t size) {
	if (!loaded) {
		return false;
	}
	// States from before a card could be put in at any time have nothing of one that is coming, and are shorter still when
	// none was in
	size_t const heard = t3 ? sizeof(t3Heard) : 0, whole = machineStateSize() - heard;
	bool const slot = t3 || palmHasSlot(&palm);
	struct CardsComing coming = { 0, 0 };
	size_t machine = whole;
	if (size >= retro_serialize_size()) {
		memcpy(&coming, (const uint8_t*) data + whole + heard + sizeof(stylus), sizeof(coming));
	} else if (slot && size == whole - DISK_KEPT + heard + sizeof(stylus)) {
		machine -= DISK_KEPT;
	} else if (size != whole + heard + sizeof(stylus)) {
		return false;
	}
	if (slot && !cardsReturn(t3 ? t3StateCard(t3, data, machine) : palmStateCard(&palm, data, machine), coming)) {
		arqLoadError(environ_cb, logger, "arqPALM", "that state was made with another memory card in: load it as a new disc first");
		return false;
	}
	if (!(t3 ? t3LoadState(t3, data, machine) : palmLoadState(&palm, data, machine))) {
		return false;
	}
	memcpy(t3Heard, (const uint8_t*) data + machine, heard);
	memcpy(&stylus, (const uint8_t*) data + machine + heard, sizeof(stylus));
	stylus.x = within(stylus.x, pictureWidth() * 256);
	stylus.y = within(stylus.y, (t3 ? T3_HEIGHT : PALM_HEIGHT + PALM_SILK) * 256);
	stylus.shown = within(stylus.shown, SHOWN_FRAMES + 1);
	return true;
}

void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index, (void) enabled, (void) code;
}

void* retro_get_memory_data(unsigned id) { return !loaded || id != RETRO_MEMORY_SYSTEM_RAM ? NULL : t3 ? t3->ram : palm.ram; }
size_t retro_get_memory_size(unsigned id) {
	return !loaded || id != RETRO_MEMORY_SYSTEM_RAM ? 0 : t3 ? (size_t) T3_RAM_SIZE : palmModels[palm.model].ramSize;
}
