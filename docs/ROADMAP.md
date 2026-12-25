# Roadmap

arqPALM emulates Palm OS handhelds in one core, the machine being a setting. The hardware comes from Motorola's
DragonBall manuals and the makers' data sheets, and from what the system ROMs do with it.

## 1. A colour machine to its launcher: the m515

- [x] The 68000 (Arqulators') with all 32 address lines, which the DragonBall's chip selects use
- [x] System ROMs found by their contents, whole or without the boot program before the system
- [x] Save states, the runner, the libretro core and the app
- [ ] The DragonBall VZ, each part against its manual
  - [x] The PLL and the system clock, sleeping and waking
  - [x] Chip selects: where memory, the ROM and the screen chip answer, and their wait states
  - [x] The interrupt controller, and the ports with their interrupts
  - [x] The two timers and the watchdog
  - [ ] The real-time clock and its alarms
  - [ ] Both SPIs, both UARTs with nothing plugged in
  - [x] PWM sound
- [ ] The m515's colour screen chip and its backlight
- [x] The digitiser, with the screen's own calibration
- [x] The buttons
- [x] The printed strip under the screen: writing area and four buttons, drawn by us, with an option to hide it
- [x] The system tick measured against the clock, before any tuning for speed
- [x] The m505 on the same machine. Its usual ROM file is called `palmos40-en-m500.rom`, but the system in it works the
      colour chip, so it is not the grey m500's

## 2. Games

- [x] .prc and .pdb files, and .zip files of them, put into the running system through its own database calls
- [x] The game started by itself, with its data from a second file beside it
- [x] Memory kept in the save folder, never in the ROM or the game's file, and the clock going on meanwhile
- [ ] Test programs of our own for the timers, sound and screen modes
- [x] The app buttons and the stylus set for games: which pad button presses what
- [ ] Every game to hand starts and answers input, at full speed on the slowest handheld. A recompiler only if
      measuring there says it's needed

## 3. The older machines

- [ ] The DragonBall EZ: the m100, IIIc, IIIe, Vx and their like
- [ ] The first DragonBall: the Pilots, the PalmPilots, the III and V
- [ ] The DragonBall's own screen controller, for the grey screens: the m500 (no ROM of it yet) and all the older
      ones; and Palm OS 1 to 4
- [ ] The machine a game needs, by what it asks of the system

## 4. ARM machines with Palm OS 5

After the older machines run their games well, not before. Two machines: the Tungsten T3 and the Zodiac, on the ARM
cores arqGBA and arqNDS have. Until then the only thing asked of the first three stages is that a second processor can
be added beside the 68000. Palm OS 6 is not planned.
