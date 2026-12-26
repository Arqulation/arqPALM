/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "libretro.h"
#include "files.h"
#include "options.h"
#include "palm/keep.h"
#include "palm/palm.h"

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
static bool loaded;
static struct PalmFiles files;       // the game's: a reset starts it again
static struct PalmKeep keep;
static char keepPath[4096];          // where its memory is kept; empty: nowhere
static bool keepFailed;
static bool greyTold;
static void writeKeep(void);

// --- The options

static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "arq_palm_model", "Machine", NULL,
		"The m515, m505, m130 and IIIc have colour screens, the others grey ones. The newer the system, the more games run: the first Pilots "
		"take few. Each needs its own system ROM, and keeps its own memory. Applies when a game is loaded.",
		NULL, "system", { { "m515", "Palm m515" }, { "m505", "Palm m505" }, { "vx", "Palm Vx" }, { "v", "Palm V" }, { "m100", "Palm m100" },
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
	{ "arq_palm_strip", "Handwriting Area", NULL,
		"The printed strip under the screen, with the writing area and its four buttons. Off gives the picture's "
		"room to the screen.",
		NULL, "video", { { "enabled", "On" }, { "disabled", "Off" }, { NULL, NULL } }, "enabled" },
	{ "arq_palm_sideways", "Left and Right", NULL,
		"A Palm has no buttons for left and right: games use two of the four round its Up and Down. Most take the first two.",
		NULL, "input", { { "first", "Date Book, Address Book" }, { "outer", "Date Book, Memo Pad" }, { "disabled", "Off" }, { NULL, NULL } }, "first" },
	{ "arq_palm_stick_speed", "Stylus Speed", NULL,
		"How fast the left stick moves the stylus. R puts it down on the screen.",
		NULL, "input", { { "50", "50%" }, { "75", "75%" }, { "100", "100%" }, { "150", "150%" }, { "200", "200%" }, { NULL, NULL } }, "100" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};

static struct retro_core_option_v2_category categories[] = {
	{ "system", "System", "The handheld." },
	{ "video", "Video", "The screen." },
	{ "input", "Input", "The buttons and the stylus." },
	{ NULL, NULL, NULL },
};
static struct retro_core_options_v2 options = { categories, optionDefinitions };

static bool strip = true;
static int stylusSpeed = 100;
static uint8_t leftButton, rightButton;

static unsigned pictureHeight(void) { return strip ? PALM_HEIGHT + PALM_SILK : PALM_HEIGHT; }

static void readOptions(void) {
	optionsRefresh(environ_cb);
	strip = !optionIs(environ_cb, "arq_palm_strip", "disabled");
	bool const outer = optionIs(environ_cb, "arq_palm_sideways", "outer"), off = optionIs(environ_cb, "arq_palm_sideways", "disabled");
	leftButton = off ? 0 : PALM_APP1;
	rightButton = off ? 0 : outer ? PALM_APP4 : PALM_APP2;
	const char* const speed = optionValue(environ_cb, "arq_palm_stick_speed");
	stylusSpeed = speed && atoi(speed) > 0 ? atoi(speed) : 100;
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

// The stylus as the stick and the mouse move it, in 1/256 dots: in the save states, so a frame run again goes the same way
static struct Stylus {
	int32_t x, y;
	int32_t shown;   // frames left to draw where it is
} stylus = { PALM_WIDTH * 128, PALM_HEIGHT * 128, 0 };
enum { SHOWN_FRAMES = 180 };

static void giveDescriptors(void) {
	static struct retro_input_descriptor d[BUTTONS + 6];
	unsigned n = 0;
	for (int i = 0; i < BUTTONS; i++) {
		d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, buttons[i].id, buttons[i].name };
	}
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Stylus Down" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Stylus X" };
	d[n++] = (struct retro_input_descriptor) { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Stylus Y" };
	d[n] = (struct retro_input_descriptor) { 0 };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, d);
}

// The stick's move for a frame, up to 3 dots: finer near the middle
static int stickMove(unsigned axis) {
	int const v = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, axis) / 328;   // to 100
	int const past = v > 15 ? v - 15 : v < -15 ? v + 15 : 0;
	return past * abs(past) * 768 / (85 * 85) * stylusSpeed / 100;
}

static int32_t within(int32_t v, int32_t end) { return v < 0 ? 0 : v >= end ? end - 1 : v; }

static void readInput(void) {
	palm.input.buttons = 0;
	for (int i = 0; i < BUTTONS; i++) {
		palm.input.buttons |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, buttons[i].id) ? buttons[i].button : 0;
	}
	palm.input.buttons |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT) ? leftButton : 0;
	palm.input.buttons |= input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT) ? rightButton : 0;
	int const width = PALM_WIDTH, height = (int) pictureHeight();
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
	palm.input.pen = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R) ||
		input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT);
	palm.input.penX = (int16_t) (stylus.x >> 8);
	palm.input.penY = (int16_t) (stylus.y >> 8);
	if (moveX || moveY || palm.input.pen) {
		stylus.shown = SHOWN_FRAMES;
	} else if (stylus.shown) {
		stylus.shown--;
	}
}

// Where the stylus is, for a player moving it with a stick: a cross with the picture's colours turned round
static const uint32_t* withStylus(void) {
	static uint32_t shown[PALM_WIDTH * (PALM_HEIGHT + PALM_SILK)];
	if (!stylus.shown) {
		return palm.picture;
	}
	memcpy(shown, palm.picture, sizeof(shown));
	int const x = stylus.x >> 8, y = stylus.y >> 8;
	for (int i = -4; i <= 4; i++) {
		if (i && x + i >= 0 && x + i < PALM_WIDTH) {
			shown[y * PALM_WIDTH + x + i] ^= 0xffffff;
		}
		if (i && y + i >= 0 && y + i < PALM_HEIGHT + PALM_SILK) {
			shown[(y + i) * PALM_WIDTH + x] ^= 0xffffff;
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
	info->library_version = "0.1";
	info->valid_extensions = "prc|pdb|pqa|bin|img|zip";
	info->need_fullpath = false;
	info->block_extract = true;   // (a zip's files belong together)
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	info->geometry.base_width = info->geometry.max_width = PALM_WIDTH;
	info->geometry.base_height = pictureHeight();
	info->geometry.max_height = PALM_HEIGHT + PALM_SILK;
	info->geometry.aspect_ratio = (float) PALM_WIDTH / (float) pictureHeight();
	info->timing.fps = (double) PALM_CRYSTAL / PALM_FRAME_TICKS;
	info->timing.sample_rate = PALM_CRYSTAL;
}

unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

void retro_run(void) {
	input_poll_cb();
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		bool const before = strip;
		readOptions();
		if (strip != before) {
			struct retro_system_av_info info;
			retro_get_system_av_info(&info);
			environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &info.geometry);
		}
	}
	readInput();
	palmRunFrame(&palm);
	if (palm.wantsGrey && !greyTold) {
		greyTold = true;
		arqLoadError(environ_cb, logger, "arqPALM", "this program draws on a grey Palm's screen: if its picture is missing here, choose the Palm Vx under Machine");
	}
	if (keepPath[0] && palmKeepStep(&keep, &palm)) {
		writeKeep();
	}
	audio_batch_cb(palm.samples, PALM_FRAME_TICKS);
	video_cb(withStylus(), PALM_WIDTH, pictureHeight(), PALM_WIDTH * sizeof(uint32_t));
}

// --- The system ROM, by its contents whatever the file is called

// Whether a ROM is one the options ask for
static bool asked(const struct PalmRom* rom) {
	const char* const os = optionValue(environ_cb, "arq_palm_os");
	const char* const language = optionValue(environ_cb, "arq_palm_language");
	return (!os || !strcmp(os, "auto") || atoi(os) == rom->os) && (!language || !strcmp(language, "auto") || !strcmp(language, rom->language));
}

static bool useRom(const char* path, enum PalmModelId wanted, bool any) {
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
	if (palm.version) {
		snprintf(version, sizeof(version), "-%d", palm.version);
	}
	if (snprintf(keepPath, sizeof(keepPath), "%s/%.*s.%s%s.ram", folder, length, name, palmModels[palm.model].key, version) >= (int) sizeof(keepPath) - 8) {
		keepPath[0] = 0;
	}
}

static void writeKeep(void) {
	size_t size = 0;
	uint8_t* const data = keepPath[0] ? palmKeepFile(&keep, &palm, (uint64_t) time(NULL), &size) : NULL;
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

// Whether there is a game, or a card with some
static bool someGame(void) { return files.count || files.card; }

// The machine as it was left; false when there is nothing to go on from
static bool readKeep(void) {
	size_t size = 0;
	uint8_t* const data = keepPath[0] ? arqReadFile(keepPath, &size) : NULL;
	if (!data) {
		return false;
	}
	bool good = palmKeepRead(&palm, data, size, (uint64_t) time(NULL));
	free(data);
	good = good && (!someGame() || palmStart(&palm, &files) >= 0);
	if (!good) {
		char other[sizeof(keepPath) + 8];
		snprintf(other, sizeof(other), "%s.bad", keepPath);
		rename(keepPath, other);
		arqLoadError(environ_cb, logger, "arqPALM", "the Palm didn't start from its saved memory, which is kept as .ram.bad: it starts anew");
		palmPower(&palm);
	}
	return good;
}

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
	bool const asIs = findRom(wanted, false);
	if (!asIs && findRom(wanted, true)) {
		arqLoadError(environ_cb, logger, "arqPALM", "the %s's system ROM of that version and language isn't in the system folder: another one starts",
			palmModels[wanted].name);
	} else if (!asIs) {
		arqLoadError(environ_cb, logger, "arqPALM", "the %s's system ROM (%s) isn't in the system folder", palmModels[wanted].name, usualRom(wanted));
		return false;
	}
	palmPower(&palm);
	greyTold = palm.wantsGrey = false;
	setKeepPath(game && game->path ? game->path : "arqPALM");
	if (game && game->data) {
		// (The program may be in the second file, and only some of its data in the game's own)
		if (palmFilesRead(&files, game->data, game->size)) {
			addData(&files, game->path);
		}
		if (files.card && !palmHasSlot(&palm)) {
			arqLoadError(environ_cb, logger, "arqPALM", "it is a memory card, which goes into an m515, m505 or m130");
			palmFilesFree(&files);
			return false;
		}
		if (!files.card && (files.program < 0 || !files.count)) {
			arqLoadError(environ_cb, logger, "arqPALM", files.count ? "there is no program in it, only data for one" : "it isn't a Palm program");
			palmFilesFree(&files);
			return false;
		}
	}
	bool const resumed = readKeep();
	if (someGame() && !resumed) {
		palm.time = timeNow();
		int const refused = palmInstall(&palm, &files);
		if (refused) {
			arqLoadError(environ_cb, logger, "arqPALM", refused < 0 ? "the system didn't start" : "the system hadn't room for all of it");
		}
		if (refused < 0) {
			palmFilesFree(&files);
			return false;
		}
	}
	palm.card = files.card;
	palm.cardSize = files.cardSize;
	palmInsert(&palm, true);
	stylus = (struct Stylus) { PALM_WIDTH * 128, PALM_HEIGHT * 128, 0 };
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
			palmLeave(&palm);
			if (palmKeepAll(&keep, &palm)) {
				writeKeep();
			}
		}
		palmKeepFree(&keep);
		palmFilesFree(&files);
		palm.card = NULL;
	}
	loaded = false;
}

void retro_reset(void) {
	palmInsert(&palm, false);   // (a card is put in again once the system runs, as it takes notice of that)
	palmReset(&palm);
	if (someGame()) {
		palmStart(&palm, &files);
	}
	palmInsert(&palm, true);
}

size_t retro_serialize_size(void) { return loaded ? palmStateSize(&palm) + sizeof(stylus) : 0; }

bool retro_serialize(void* data, size_t size) {
	if (!loaded || size < retro_serialize_size()) {
		return false;
	}
	// Run-ahead's states (and preemptive frames') are only for this core as it runs, and made every frame
	enum retro_savestate_context context = RETRO_SAVESTATE_CONTEXT_NORMAL;
	if (environ_cb(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &context) && context == RETRO_SAVESTATE_CONTEXT_RUNAHEAD_SAME_INSTANCE) {
		palmSaveQuick(&palm, data);
	} else {
		palmSaveState(&palm, data);
	}
	memcpy((uint8_t*) data + palmStateSize(&palm), &stylus, sizeof(stylus));
	return true;
}

bool retro_unserialize(const void* data, size_t size) {
	if (!loaded || size < retro_serialize_size() || !palmLoadState(&palm, data, palmStateSize(&palm))) {
		return false;
	}
	memcpy(&stylus, (const uint8_t*) data + palmStateSize(&palm), sizeof(stylus));
	stylus.x = within(stylus.x, PALM_WIDTH * 256);
	stylus.y = within(stylus.y, (PALM_HEIGHT + PALM_SILK) * 256);
	stylus.shown = within(stylus.shown, SHOWN_FRAMES + 1);
	return true;
}

void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned index, bool enabled, const char* code) {
	(void) index, (void) enabled, (void) code;
}

void* retro_get_memory_data(unsigned id) { return loaded && id == RETRO_MEMORY_SYSTEM_RAM ? palm.ram : NULL; }
size_t retro_get_memory_size(unsigned id) { return loaded && id == RETRO_MEMORY_SYSTEM_RAM ? palmModels[palm.model].ramSize : 0; }
