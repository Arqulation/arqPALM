# arqPALM

An emulator of Palm OS handhelds, for ARM and x86 handhelds and desktops: a libretro core and a standalone app.
It runs a Palm m515 and an m505 with their own system, puts a game in and starts it. The older machines are next
(`docs/ROADMAP.md`).

## Games

A game is a `.prc`, or a `.zip` with it and its `.pdb` files. It goes into the running system through the system's own
calls and starts by itself. When its data is in a second zip beside it, "Name (USA) (Data).zip" for "Name (USA)
(LoRes).zip", that is found and put in too. Games made for Palm OS 5 say that they need it: these machines have Palm
OS 4.

A Palm's memory is its disk, and a battery keeps it. Here it is a file in the save folder, named after the game and the
machine (`Name.m515.ram`): scores, settings and registrations are in it, and the clock goes on while it is off. The
game's own file is never written to. Delete that file to start afresh.

## Controls

| Pad | Palm |
| --- | --- |
| Up, Down | Up, Down |
| Left, Right | Date Book and Address Book, or Date Book and Memo Pad (an option) |
| Y, X, B, A | Date Book, Address Book, To Do, Memo Pad |
| Start | Power |
| Left stick, R | moves the stylus, puts it down |

A mouse or a finger on the picture is the stylus too. While a game is in, the four program buttons are the game's
alone: one it has no use for doesn't leave it, as it would on a real Palm. The strip's Home button does.

## System ROMs

It needs the machine's system ROM in the system folder, or in a folder named `palm` in it. The file is known by its contents, so its name doesn't
matter; `palmos41-en-m515.rom` is the usual one for the m515 and `palmos40-en-m500.rom`, whatever its name says, for
the m505. Other dumps known are the whole flash of both, with Palm OS 4.1 for the m515 and 4.0 or 4.1 for the m505;
memory saved with one ROM isn't used with another. A dump of the system without the 64 KB before it is fine.

## Building

```sh
git submodule update --init
cmake -B build && make -C build
```

This makes `arq_palm_libretro.so`. `-DARQ_PALM_APP=ON` builds the app too.

## Testing

- `palmrun` runs the machine without a screen and prints checksums (`tests/palmrun.c` lists what it can do).
- `coretest` drives the libretro core and checks that save states replay exactly.

## Licence

GPL-2.0-or-later. Arqulators lists its own parts' licences.
