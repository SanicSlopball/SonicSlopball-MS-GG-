[README.md](https://github.com/user-attachments/files/36357837/README.md)
# Sonic Spinball — Widescreen PC Port (Master System & Game Gear)

A native Windows/Linux port of the 8-bit **Sonic Spinball** (Sega Master System and Game Gear, 1994) that plays in **16:9 widescreen**. It has its own small Z80 / VDP / SN76489 engine that knows how the game is built. On Game Gear it rebuilds the missing side areas from the game's real level data. On Master System it frames the full 256-pixel picture as a moving 16:9 view.

**No ROM is included.** You need your own copy of the game.

---

## Features

### Widescreen: Game Gear
- **256×144 (16:9) instead of the Game Gear's 160×144.** That's 96 extra pixels of real playfield.
- **Side areas rebuilt from level data.** The Game Gear's screen is only 160 pixels wide, so the game never draws beyond it. The engine reads the level's chunk map directly to fill the extra width with the correct tiles. Nothing is stretched, mirrored or invented.
- **Live tile changes appear in the margins too.** Buttons, breakable walls and other background changes go through one game routine that only accepts tiles inside the 160-pixel window. In widescreen that limit is widened, and every change is remembered so the side areas stay in sync with the middle.
- **Camera framed for the wider view.** A small in-memory patch pulls the camera limits in by 48 pixels on wide-enough tables, so each table's edges line up with the edges of the screen.
- **Menus and title screens** stay at the native 160×144.

### Widescreen: Master System
- **The game's own full 256×192 picture**, shown as a 256×144 (16:9) band that follows the ball up and down during play. The movement is smoothed and stops at the top and bottom of the table.
- **Nothing synthesised.** No added side strips, no overlays, and the game logic isn't touched.
- **Menus, title and cutscenes** show the whole 4:3 frame.

### Accuracy
- **Gameplay is unchanged.** The widescreen hooks only watch the CPU. Game RAM is identical frame by frame with widescreen on or off.
- **Z80 core checked against a reference Z80:** 250,000 documented instructions, zero differences.
- **Ball physics and object reactions** were compared with the Gearsystem emulator and behave the same.
- **Sprite collision fix.** The game uses the VDP's hardware sprite-collision flag for enemy and wall-button hits. The engine now reports that flag correctly (two solid sprite pixels overlapping on a line), so those hits register as on real hardware.
- **Safety-checked patching.** Every ROM byte the camera patch touches is checked against the expected original first. On any other ROM revision the patch is skipped. The ROM file on disk is never modified.

### Gameplay extras (F1 menu, game pauses while open)
- **Map select:** jump straight to any of the 8 tables with "Go to map" (starts a new game there).
- **Unlimited lives.**
- **Faster logic 1.5×:** runs 3 game frames for every 2 displayed, to cut the slowdown. The music pitch rises to match.
- **Widescreen on/off** and **vsync** toggles.

### PC features
- **Automatic detection** of whether the ROM is the Master System or Game Gear version.
- **Controller support** through SDL (Xbox/XInput, PlayStation, Switch and more). Add a `gamecontrollerdb.txt` next to the exe for extra pad mappings.
- **Display options:** fullscreen, sharp or smooth filtering, integer scaling, stretch, black or mirrored side bars, and a resizable window.
- **Accurate timing:** paced at 59.92 Hz with SN76489 sound at 44.1 kHz.
- **IPS patch support** (`--patch FILE.ips`), applied in memory.
- **Libretro fallback:** other Game Gear ROMs can be played through a libretro core such as Genesis Plus GX.

---

## Getting started (Windows)

1. Download the latest release zip and extract it.
2. Put your ROM in the folder as `spinball.sms` (Master System, Europe/Brazil build, recommended) or `spinball.gg` (Game Gear).
3. Double-click `play.bat`.

## Controls

| Action | Keyboard | Gamepad |
|---|---|---|
| D-pad | Arrow keys | D-pad / left stick |
| Button 1 | Z | A / X |
| Button 2 | X | B / Y |
| Start / Pause | Enter | Start |
| Menu | F1 | — |
| Cycle view (16:9 / 4:3 / native) | V | — |
| Fullscreen | F11 | — |
| Filter / Integer scale / Stretch | F / I / S | — |
| Side bars (black / mirrored) | B | — |
| Quit | Esc | — |

## Command line

```
ggfrontend [options] game.sms|game.gg
  --scale N              initial window scale (default 4)
  --view MODE            wide (default), native, 4:3
  --fullscreen --linear --integer --stretch
  --bars black|mirror    fill for the side bars
  --patch FILE.ips       apply an extra IPS patch in memory
  --no-wspatch           skip the camera patch
  --engine auto|builtin|libretro, --core PATH   use a libretro core instead
```

---

## Building from source

**Linux** (needs `libsdl2-dev`):
```sh
make
./ggfrontend spinball.sms
```

ROM files (`*.sms`, `*.gg`) are listed in `.gitignore` so they can't be committed by accident.

**Windows (MSYS2 MinGW64 shell):**
```sh
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-SDL2 make
make
```

**Cross-compiling for Windows from Linux** (mingw-w64 plus the SDL2 `-mingw` dev package):
```sh
x86_64-w64-mingw32-gcc -O2 -I$SDL/include/SDL2 -Dmain=SDL_main frontend.c ggcore.c \
  -o ggfrontend.exe -L$SDL/lib -lmingw32 -lSDL2main -lSDL2 -static-libgcc
```
Ship `SDL2.dll` next to the exe.

---

## Supported ROMs

- **Sonic Spinball (Master System)**, Europe/Brazil build (recommended).
- **Sonic Spinball (Game Gear)**.

Other revisions run without the camera patch.

## Technical notes

| | Master System | Game Gear |
|---|---|---|
| Level index | `C842` | `C737` |
| Camera | Y at `C8C6` | `C7B9` / `C7BB` |
| Object table | pointer at ROM `1688h` (slot 0 = ball) | `162Ah` |
| Lives counter | `DA2F` (5→0) | `DA16` |
| Sprite-collision check | `D3E9` | `D3D1` |

Map select works by swapping the level index in the loader at `11CFh` (SMS map indices 6, 9, 12, 15, 18, 19, 21, 24). Pause is sent as an NMI, as on real hardware.

## Licence

The source code is released under the **MIT License** (see [`LICENSE`](LICENSE)). Windows releases ship with SDL2, which is under the zlib licence.

## Legal

Sonic Spinball and Sonic the Hedgehog are trademarks of SEGA. This project is not affiliated with or endorsed by SEGA, and it contains no game data.
