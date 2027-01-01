# Roadmap

arqPALM emulates Palm OS handhelds in one core, the machine being a setting. The hardware comes from Motorola's
DragonBall manuals and the makers' data sheets, and from what the system ROMs do with it.

## 1. A colour machine to its launcher: the m515

- [x] The 68000 (Arqulators') with all 32 address lines, which the DragonBall's chip selects use
- [x] System ROMs found by their contents, whole or without the boot program before the system
- [x] Save states, the runner, the libretro core and the app
- [x] The DragonBall VZ, each part against its manual
  - [x] The PLL and the system clock, sleeping and waking
  - [x] Chip selects: where memory, the ROM and the screen chip answer, and their wait states
  - [x] The interrupt controller, and the ports with their interrupts
  - [x] The two timers and the watchdog
  - [x] The real-time clock, its alarms and its stopwatch
  - [x] Both SPIs, both UARTs with nothing plugged in
  - [x] PWM sound
- [x] The m515's colour screen chip. Its backlight (off, half and full, by a pin of that chip and one of port K) can be set and
      read by programs but isn't drawn: a picture as dark as the screen without it would help nobody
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
- [x] A test of our own for the clock, timers, sound, sleep, serial units and greys, against the manual
      (`tests/chiptest.c`; needs no ROM)
- [x] The app buttons and the stylus set for games: which pad button presses what
- [x] Memory cards: the slot of the m505, m515 and m130, for the game collections sold on cards, which are images of
      whole cards. What is written is kept with the memory and in states, and the image stays as it is
- [x] Every game to hand starts and answers input, at full speed on the slowest handheld: of 234 on the m515, 231 do. Two
      ask for functions its system doesn't have, and one draws on a grey Palm's screen. The heaviest take 10 ms a frame at
      most there, in the slowest second of 30, so no recompiler is needed

## 3. The older machines

- [x] The DragonBall EZ: the V, Vx, m100, IIIc and Visor
- [x] The first DragonBall: the Pilots, the PalmPilots and the III
- [x] The DragonBall's own screen controller, for the grey screens, and Palm OS 1 to 4
- [x] The IIIc's colour screen chip
- [x] The m130's colour screen chip and its drawing engine, worked out from its system for want of a document
- [ ] The m500 and IIIe (no ROM of either yet)
- [x] A choice when there are several ROMs for one machine, such as the Japanese Palm V's
- [x] The machine a game needs: left to the Machine option. Of 3,493 programs tried on the m515 about 14 failed there and ran on a
      grey machine, nearly all of them a game's edition for grey screens beside one for colour, so nothing is guessed

## 4. ARM machines with Palm OS 5

Two machines: the Tungsten T3 first, on Intel's PXA26x, then the Zodiac, which has Motorola's MX1. The processor is
Arqulators' ARM core with memory management added. Palm OS 6 is not planned.

- [x] The Tungsten T3 to its launcher: memory management, interrupts, timers, DMA, the screen unit, the pen, the buttons
- [x] Games put in and started by the same steps as on the older machines, a new one without its introduction
- [x] Its memory kept, save states, sound, and the machine in the core
- [x] Its memory card slot, whose chip is a Winbond W86L488
- [x] Cards put in, changed and taken out while a machine runs, by the frontend's disk control. What is written to one that
      isn't the game itself has a file of its own in the save folder
- [x] A recompiler after arqGBA's for 64-bit ARM and x86-64. It gives what the interpreter gives, instruction for instruction,
      but where a program writes over the system's page table: compiled code sees that later, as a real chip's TLB would
- [x] Save states quick enough for run-ahead: of the 64 MB only the pages written since are copied
- [x] The recompiler for 32-bit ARM
- [x] Where there is no recompiler, or the host lets no code be made: blocks as rows of operations that C runs, found, linked and
      dropped as compiled ones are. `PALM_JIT=0` picks them, `PALM_JIT=step` the interpreter alone; `cputest` holds the three
      against each other
- [x] Its speed measured on every handheld. Milliseconds a frame through the core, on average, and with one frame of run-ahead
      (16.7 is full speed). The Nova's and the Classic's are of their small cores; the RG353M had other work beside it:

      | | Retroid Pocket Nova | Retroid Pocket Classic | RG353M |
      |---|---|---|---|
      | m515, two games | 3.4-3.5, 6.4-8.4 | 4.9-5.9, 9.7-16.7 | 7.2, 14 |
      | T3, a light game | 1.5, 1.5 | 2.3, 2.7 | 2.9, 3.2 |
      | T3, two heavier games | 2.5-4.0, 3.7-7.3 | 4.2-7.2, 6.6-13 | 6.1-10.7, 9.7-20 |
      | Zodiac, a 3D game | 5.3-5.6, 11 | 9.7-9.8, 21 | 10.6, 22 |

      Without the core, on an RG353M with nothing else on it, before this round of work and after: the 3D game 11.6 and 8.9,
      two more Zodiac games in play 13.1 and 9.3, 16.0 and 11.2, and T3 games 24.4 and 8.4, 20.7 and 4.7, 13.1 and 10.0
- [x] A program that waits by asking for its next event over and over rests between, as long as it draws nothing. It used
      to take all the processor there is
- [x] An older game whose menu redraws without a pause takes all the time there is: 24 ms a frame on the RG353M. Its matches
      take 8 to 11, which is full speed; the option CPU Clock at 50% brings the menu to 14 or 15
- [x] The library's games that stop, stay blank or lose their picture on it: 20 of 234, each looked into, and none found to be
      the emulator's doing. Most of them run on the m515. Nine write into the ROM, where the serial number is; four write to
      the first Palms' screen registers; two ask for a drawing call this system lacks; one takes a new bitmap's pixels to
      follow its header; one looks for a colour in an 8-bit picture that is a 16-bit one here; two write 160-dot rows straight
      to the 320-dot screen; one writes black-and-white dots straight to it, and needs a grey Palm
- [x] The Zodiac to its launcher: the MX1's units, and the graphics chip, whose commands were worked out from what its driver sends
- [x] The Zodiac in the core: games, saves, states, the stick and the buttons, and the recompilers
- [x] The Zodiac's second card slot, and a card made from the files that come with a game
- [x] The Zodiac's first card slot, which is on its graphics chip (a card goes in the second; no option chooses the first yet)
- [x] Its smooth scaling, which one of its own games stretches its picture with (how the chip rounds is not known)
- [x] Its lines, which writing on the screen is drawn with (which dots the chip takes at a slant is not known)
- [x] Its music chip, one of Yamaha's MA-2 family with 16 FM voices, which plays the songs of games that have MIDI music. Its
      operators are taken to be an OPL3's; its loudness, its rates at the edges and its mixing are not known
- [ ] The music chip's recorded sounds, which end as soon as they are given to it. Left until something plays one: none of 20
      Zodiac games gave it any, each run three times for about a minute with different input. Two of them use the chip at all,
      for music
- [x] Copies that mirror a picture or give it a quarter turn (the turn follows from the direction bits; no picture of it was checked)
- [ ] The rest of its graphics chip: its 3D side, which none of its games has asked for so far (18 were run into their menus or play, some for minutes)
