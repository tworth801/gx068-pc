# gx068-pc

An unofficial Windows port of Konami's 1992 arcade game *Asterix* (GX068 hardware): a built-in emulator for this one game,
with its own OpenGL renderer, widescreen, up to 4K and optional enhanced graphics. **No ROM included.**

**[Download the latest version for Windows](https://github.com/tworth801/gx068-pc/releases/latest)**: get the Windows zip and add your own `asterix.zip`.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

> **Unofficial fan project, free of charge.** Not affiliated with or endorsed by Konami or the publisher of Asterix.
> All trademarks and game content belong to their owners.
>
> **No game data is included.** You need your own ROM set. Please do not ask for ROMs or post links to them here.

## Screenshots

Each pair shows the same moment in the game. Left: the original look (4:3, *Sharp pixels*, glow off).
Right: the optional enhanced look (widescreen 16:9, *Comic lines*, subtle glow). You can switch between them at any time in the F1 menu.

| Original | Enhanced (optional) |
|---|---|
| ![Village, original](docs/screenshots/village-original.png) | ![Village, enhanced](docs/screenshots/village-enhanced.png) |
| ![Egypt, original](docs/screenshots/egypt-original.png) | ![Egypt, enhanced](docs/screenshots/egypt-enhanced.png) |
| ![Battlefield, original](docs/screenshots/battlefield-original.png) | ![Battlefield, enhanced](docs/screenshots/battlefield-enhanced.png) |
| ![Flying carpet, original](docs/screenshots/carpet-original.png) | ![Flying carpet, enhanced](docs/screenshots/carpet-enhanced.png) |

Up close, original on the left and enhanced on the right:

![Close-up of the comic lines](docs/screenshots/detail-lines.png)
![Close-up of the glow on fire](docs/screenshots/detail-fire.png)

The settings menu:

![Settings menu](docs/screenshots/menu.png)

## Features

- Real widescreen (16:9 and 16:10): more of the level is visible, built from the level maps in your ROM. 4:3 is available too.
- Picture filters: sharp pixels (original), comic lines, soft, CRT tube, comic lines + CRT.
- Optional glow on the magic potion and on fire.
- Up to 4K, full screen or in a window.
- Xbox controllers for two players, or the keyboard.
- Settings menu (F1) that works with controller, mouse and keyboard.
- Free Play, infinite lives, unlimited continues, lives per credit and difficulty.
- Save and load your game at any moment.

The enhancements only change the picture. The game code runs unmodified on the emulated hardware;
infinite lives, when switched on, tops up the life counter in memory.

## Playing

1. Download the Windows zip from [Releases](https://github.com/tworth801/gx068-pc/releases/latest) and unpack it, but not in `Program Files`: settings are stored next to the program.
2. Put your own `asterix.zip` next to `gx068-pc.exe`.
3. Start `gx068-pc.exe`. The program is not signed, so Windows SmartScreen may warn you.

It has been tested with the European EAD set (`068_ea_d01.8c`). The EAC, EAA, AAD and JAD sets are recognised but untested.
You need 64-bit Windows and a graphics card with OpenGL 3.3.

This version was tested under Wine with software rendering, not yet on real Windows hardware. Something wrong?
Please open an [issue](https://github.com/tworth801/gx068-pc/issues) with the level, your graphics card and a screenshot.

| | Punch | Jump | Start | Coin | Move |
|---|---|---|---|---|---|
| Xbox controller | X / B | A / Y | Menu | View | D-pad or left stick |
| Keyboard, player 1 | Z | X | 1 | 5 | Arrow keys |
| Keyboard, player 2 | G | H | 2 | 6 | WASD |

To start with a ROM from another place: `gx068-pc.exe --game "D:\Games\asterix.zip"`.

`F1` or View + Menu: settings. `F2`: the arcade service menu. `F5`: save. `F8`: load. `F11`: window or full screen.

### With RecompLauncher

The release contains a `recomplauncher.json`, so [RecompLauncher](https://github.com/elripalda/RecompLauncher) can ask for your ROM and show the main settings.
Settings and saves then go in the launcher's data folder (`RECOMPLAUNCHER_DATA`).

## Settings (F1)

| Setting | What it does |
|---|---|
| Infinite lives | Cheat for players 1 and 2, works immediately |
| Unlimited continues | Removes the game's continue limit * |
| Free Play | No coins needed * |
| Lives per credit, Difficulty | 1 to 5 lives, 8 difficulty levels * |
| Resolution, Full screen | Up to 3840 x 2160; *Automatic* follows your display |
| Aspect ratio | Widescreen 16:9, widescreen 16:10 or original 4:3 |
| Picture filter | *Sharp pixels (original)*, *Comic lines*, *Soft*, *CRT tube*, *Comic lines + CRT* |
| Glow | Light from the magic potion and fire: off, subtle or strong (graphics card renderer only) |
| Renderer | *Graphics card*, or *Processor (fallback)* if the picture is wrong or stutters |
| VSync, Frame counter | Prevents tearing; shows the frames per second |
| Volume, Stereo, Sound during the demo | Stereo and demo sound: * |
| Punch / jump, Stick dead zone, Swap controllers | Controller setup |
| Skip the arcade self-test | Starts the game faster |
| Save game, Load game | One save slot, also with F5 and F8 |

\* takes effect after *Restart game*.

On by default: comic lines, subtle glow, widescreen 16:9, Free Play, infinite lives and unlimited continues.
**For the original experience**, choose *Original 4:3*, *Sharp pixels (original)*, turn *Glow* and the first three settings off, and restart the game.

## Building

On Linux (Debian/Ubuntu), cross-compiling for Windows:

```sh
sudo apt install build-essential cmake curl g++-mingw-w64-x86-64
sh build.sh
```

This downloads the official SDL2 package, checks it, and produces `build/win/gx068-pc.exe`.

For a Linux build with the test tools:

```sh
sudo apt install libsdl2-dev
sh tools/gen.sh
cmake -S . -B build/linux && cmake --build build/linux -j4
```

`gpucheck` plays by itself and compares the graphics card's picture with the CPU renderer, pixel by pixel:

```sh
build/linux/gpucheck asterix.zip - 0 2500 48 10
```

## How it works

This is an emulator for a single game, not a static recompilation: the game code is read from your own ROM and is not part of this project. `src/machine.cpp` contains the board: 68000 and Z80,
YM2151 and K053260 sound, the K056832 tilemaps, K053244/K053245 sprites and K053251 priority mixer.
Once per frame it copies the video state (`src/video_state.h`), and `src/render_gpu.cpp` draws from that copy.
The renderer cannot influence the game.

## Credits and licences

The project's own code is under the MIT License, see [LICENSE](LICENSE).
[LICENSES.txt](LICENSES.txt) has the full texts for the parts by others; keep it with any copy you distribute.

- Hardware behaviour follows the [MAME](https://www.mamedev.org/) drivers by Olivier Galibert, David Haywood and others (BSD-3-Clause)
- Musashi (68000), superzazu's z80 (with a small fix to `BIT n,(HL)`), ymfm (YM2151)
- SDL2, Dear ImGui, miniz
- OmniScale by Lior Halphon, from SameBoy (altered)

Screenshots show the game *Asterix*; its artwork belongs to its owners and is not covered by the licences above.

The code was written with the help of Claude, an AI model by Anthropic.
