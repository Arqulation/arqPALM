# arqPALM

An emulator of Palm OS handhelds, for ARM and x86 handhelds and desktops: a libretro core and a standalone app.
It is at its beginning: a Palm m515 and an m505 start their own system and run its programs, with the stylus and the
buttons. It can't load games yet (`docs/ROADMAP.md`).

## System ROMs

It needs the machine's system ROM in the system folder. The file is known by its contents, so its name doesn't
matter; `palmos41-en-m515.rom` is the usual one for the m515 and `palmos40-en-m500.rom`, whatever its name says, for
the m505. A dump of the system without the 64 KB before it is fine.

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
