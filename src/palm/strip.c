/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The strip printed under the screen, drawn by us: its four buttons and the writing area, where the system looks for
// the stylus. The corners of the writing area are places to tap too: the clock, the brightness and both keyboards.
#include "palm.h"

enum { PAPER = 0xc9cdc6, AREA = 0xdde0da, LINE = 0x8b9196, INK = 0x434a55, GLYPH = 0xf4f6f2, MARK = 0x767d84 };

static const char* const home[] = {
	"     #     ",
	"    ###    ",
	"   ## ##   ",
	"  ##   ##  ",
	" ##     ## ",
	"##       ##",
	"  #     #  ",
	"  #  #  #  ",
	"  #  #  #  ",
	"  #######  ", NULL,
};
static const char* const menu[] = {
	"###########",
	"# ## ##   #",
	"###########",
	" #     #   ",
	" # ### #   ",
	" #     #   ",
	" # ### #   ",
	" #     #   ",
	" #######   ", NULL,
};
static const char* const calculator[] = {
	"  #     #  ",
	"  #    # # ",
	"#####      ",
	"  #        ",
	"  #        ",
	"           ",
	"       ### ",
	" # #       ",
	"  #    ### ",
	" # #       ", NULL,
};
static const char* const find[] = {
	"   ####    ",
	"  #    #   ",
	" #      #  ",
	" #      #  ",
	" #      #  ",
	"  #    #   ",
	"   #####   ",
	"       ##  ",
	"        ## ",
	"         ##", NULL,
};
static const char* const clockFace[] = { " ### ", "# # #", "# ###", "#   #", " ### ", NULL };
static const char* const sun[] = { "# # #", " ### ", "## ##", " ### ", "# # #", NULL };
static const char* const letters[] = {
	"    #      ",
	"    #      ",
	" ## ##   ##",
	"# # # # #  ",
	" ## ##   ##", NULL,
};
static const char* const figures[] = {
	" #  ##  ## ",
	"##    #   #",
	" #   #   # ",
	" #  #     #",
	"### ### ## ", NULL,
};

static void glyph(uint32_t* strip, int x, int y, const char* const* rows, uint32_t colour) {
	for (; *rows; rows++, y++) {
		for (int i = 0; (*rows)[i]; i++) {
			if ((*rows)[i] == '#') {
				strip[y * PALM_WIDTH + x + i] = colour;
			}
		}
	}
}

static void button(uint32_t* strip, int cx, int cy, const char* const* rows) {
	enum { R = 11 };
	for (int y = -R; y <= R; y++) {
		for (int x = -R; x <= R; x++) {
			if (x * x + y * y <= R * R + R / 2) {
				strip[(cy + y) * PALM_WIDTH + cx + x] = INK;
			}
		}
	}
	glyph(strip, cx - 5, cy - 5, rows, GLYPH);
}

void palmDrawStrip(uint32_t* strip) {
	enum { LEFT = 28, RIGHT = 131, TOP = 3, BOTTOM = 56, SPLIT = 95 };
	for (int i = 0; i < PALM_WIDTH * PALM_SILK; i++) {
		strip[i] = PAPER;
	}
	for (int y = TOP; y <= BOTTOM; y++) {
		for (int x = LEFT; x <= RIGHT; x++) {
			bool const across = x == LEFT || x == RIGHT, down = y == TOP || y == BOTTOM;
			if (!(across && down)) {
				strip[y * PALM_WIDTH + x] = across || down ? LINE : AREA;
			}
		}
	}
	// Letters are written left of the marks and figures right of them
	for (int i = 0; i < 4; i++) {
		for (int x = SPLIT - 3 + i; x <= SPLIT + 3 - i; x++) {
			strip[(TOP + 1 + i) * PALM_WIDTH + x] = strip[(BOTTOM - 1 - i) * PALM_WIDTH + x] = LINE;
		}
	}
	glyph(strip, LEFT + 3, TOP + 3, clockFace, MARK);
	glyph(strip, RIGHT - 7, TOP + 3, sun, MARK);
	glyph(strip, LEFT + 3, BOTTOM - 7, letters, MARK);
	glyph(strip, RIGHT - 13, BOTTOM - 7, figures, MARK);
	button(strip, 14, 15, home);
	button(strip, 14, 44, menu);
	button(strip, 145, 15, calculator);
	button(strip, 145, 44, find);
}
