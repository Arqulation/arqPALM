# arqPALM

An emulator of Palm OS handhelds, for ARM and x86 handhelds and desktops: a libretro core and a standalone app.
It runs fourteen machines with their own system, puts a game in and starts it:

- in colour: Palm m515, m505, m130 and IIIc;
- in grey: Palm Vx, V, m100 and III, Handspring Visor, PalmPilot Professional and Personal, Pilot 1000 and 5000;
- with an ARM processor and Palm OS 5: Palm Tungsten T3. It is quick on ARM (64-bit and 32-bit) and x86-64
  hosts, which have a recompiler for it; on others, or where no code may be made, it needs a faster device;
- the Tapwave Zodiac, a console with Palm OS 5 and a stick.

Of the older ones the m515 runs the most. `docs/ROADMAP.md` has what is left.

## Games

A game is a `.prc`, or a `.zip` with it and its `.pdb` files. It goes into the running system through the system's own
calls and starts by itself. When its data is in a second zip beside it, "Name (USA) (Data).zip" for "Name (USA)
(LoRes).zip", that is found and put in too. Games made for Palm OS 5 say that they need it: take the Tungsten T3 for
those. The other machines have Palm OS 1 to 4. An older system turns many games away: the III has 3.0 or 3.3, and quite a few ask for 3.5.

The m515, which the Machine option starts with, runs nearly everything. A game's edition for grey screens may refuse it or
look wrong on it: take the colour edition, or a grey machine such as the Vx.

A game collection sold on a memory card is an image of the whole card (`.bin` or `.img`, or in a `.zip`). It goes into
the slot of the Tungsten T3, Zodiac, m515, m505 or m130, and the launcher shows its programs. What is written to the card
is kept with the Palm's memory, up to about 4 MB of it, and the image itself is never changed.

A card can also be put in while one of these machines runs, with a game or without: Load New Disc in RetroArch's Disk
Control, or Memory Cards in the app's menu. The same menu takes it out and changes it for another. Wait about a second for
the system to notice. What is written to a card put in like this is kept in the save folder as a `.card` file of its own,
and is there again whichever game it is put in with. A save state needs the card it was made with to be in the list.

A Palm's memory is its disk, and a battery keeps it. Here it is a file in the save folder, named after the game and the
machine (`Name.m515.ram`): scores, settings, registrations and what was written to a
memory card are in it, and the clock goes on while it is off. The
game's own file is never written to. Delete that file to start afresh.

## Controls

| Pad | Palm |
| --- | --- |
| Up, Down | Up, Down |
| Left, Right | Date Book and Address Book, or Date Book and Memo Pad (an option) |
| Y, X, B, A | Date Book, Address Book, To Do, Memo Pad |
| Start | Power |
| Left stick | the pad as well, or the stylus (the option Left Stick as D-Pad, on at first) |
| Right stick, R | moves the stylus, puts it down |

A mouse or a finger on the picture is the stylus too. While a game is in, the four program buttons are the game's
alone: one it has no use for doesn't leave it, as it would on a real Palm. The strip's Home button does.

The Tungsten T3 has a pad with a left and a right of its own, and L is the button in its middle. Its program buttons are
Calendar, Contacts, Tasks and Note Pad. Select is Voice Memo when no game is in.

The Zodiac's own stick is the left stick or the pad, and L2 or L3 presses it. X, A, B and Y are its ring of four from the top
round, L and R its triggers, Select its Function button. The right stick moves the stylus and R2 puts it down. R3 is Home when
no game is in.

## System ROMs

It needs the machine's system ROM in the system folder, or in a folder named `palm` in it. The file is known by its contents, so its name doesn't
matter; `palmos41-en-m515.rom` is the usual one for the m515 and `palmos40-en-m500.rom`, whatever its name says, for
the m505. Other dumps known are the whole flash of both, with Palm OS 4.1 for the m515 and 4.0 or 4.1 for the m505;
memory saved with one ROM isn't used with another. A dump of the system without the 64 KB before it is fine.

When a machine has several, the options Palm OS Version and System Language pick one, such as the Palm V's Japanese
system, which text in Japanese games needs. Each keeps a memory of its own.

The Tungsten T3's is `palmos52-en-t3.rom`, the 16 MB of its whole flash. It has the one version.

The Zodiac's is version 1.1, `Tapwave Zodiac (USA) (v1.1).rom`, of 8,192,000 bytes. Its screen has 256 or 65,536 colours and no
fewer, so a few older games that ask for four greys stop with a message, as they do on a real one. Its system wants a
signature in every program that uses its own features, and refuses one without; the option Run Unsigned Zodiac Programs lets
those run too.

The option CPU Clock makes the processor of these two slower or faster, from 50% to 200%. On a device too slow for a game,
50% takes about 30 to 40% less time a frame in the four measured; the heavy games then draw fewer pictures a second.

A card goes into its second slot. Many of its own games keep their data on
a card: when such a game's archive, or the "(Data)" one beside it, has files besides the program, arqPALM makes a card with them.

The other machines' ROMs are known by the names MAME has them under; when one is missing, the message names it. The
IIIc's early 3.5 ROM isn't enough by itself: it lacks the boot program that a real one has before it.

## Building

```sh
git submodule update --init
cmake -B build && make -C build
```

This makes `arq_palm_libretro.so`. `-DARQ_PALM_APP=ON` builds the app too.

## Testing

- `palmrun` runs the machine without a screen and prints checksums (`tests/palmrun.c` lists what it can do).
- `t3run` does the same for the Tungsten T3 and the Zodiac.
- `chiptest` and `cardtest` check the processor's own units and the memory card against their documents, with no ROM
  (`ctest` runs both).
- `coretest` drives the libretro core and checks that save states replay exactly.

## Licence

GPL-2.0-or-later. Arqulators lists its own parts' licences.
