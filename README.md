# Super Furamicom

A Super Nintendo / Super Famicom emulator written in C++17 with SDL2.

It started as a "how hard can it be" project and turned into a full machine:
65C816, SPC700 and S-DSP, the PPU with all background modes, DMA and HDMA,
plus the SuperFX, SA-1 and DSP-1 cartridge chips and MSU-1. The front end is a
plain Windows-style window with a game list, and there are two extra tool
windows for poking at what the console is doing while a game runs.

![Game list](docs/screenshots/library.png)

## What works

- **CPU**: 65C816 with master-clock timing (6/8/12 clock memory, FastROM,
  DRAM refresh), NMI/IRQ, H/V timers, WAI/STP, the multiply/divide unit.
- **Sound**: SPC700, timers, the IPL boot ROM, and the S-DSP with BRR
  decoding, ADSR/GAIN envelopes, hardware-style interpolation, noise, pitch
  modulation and echo with the FIR filter.
- **Video**: modes 0-7, offset-per-tile, mosaic, windows, color math, hi-res
  and pseudo hi-res, interlace, Mode 7 with EXTBG, sprite range/time limits.
  Video RAM writes outside blanking are ignored, like on the real console.
- **DMA / HDMA**, auto joypad reading, the serial joypad ports.
- **Cartridges**: LoROM, HiROM, ExHiROM, copier headers, battery saves
  (`.srm`, written to a temp file first so a crash can't eat your save).
- **SuperFX** (GSU-1 and GSU-2): instruction pipeline, cache, ROM/RAM buffers,
  plot unit with all bit depths and screen heights, and an optional overclock.
- **SA-1**: second 65C816, I-RAM/BW-RAM, memory mapping, DMA and character
  conversion, math unit, variable-length bit reader, timers and interrupts.
- **DSP-1**: the full command set, checked with Super Mario Kart.
- **MSU-1**: put `game.msu` and `game-N.pcm` next to `game.sfc`.

Games that have been played through their intros and into gameplay while
testing include Super Mario World, Super Mario All-Stars, Yoshi's Island,
Super Mario RPG, Super Mario Kart, A Link to the Past, Super Punch-Out!!,
Street Fighter II and Tetris & Dr. Mario.

### Not done yet

- S-DD1, SPC7110, Cx4, DSP-2/3/4, ST010/011/018, OBC1, S-RTC, BS-X and the
  Super Game Boy. Games that need them will load but won't run properly.
- Save states, rewind and netplay.
- The PPU draws a whole line at a time, so effects that change registers in
  the middle of a line aren't shown.
- Yoshi's Island shows a thin stray stripe in one text box during the intro.

## Using it

Run `furamicom.exe`, click **Add Folder...** and pick the folder with your
games. Double-click a game (or press Enter) to start it. You can also drop a
ROM onto the window or pass it on the command line.

Esc opens the pause menu while a game is running. Everything else lives in
the menu bar and in **Tools > Settings**.

### Default keys

| SNES        | Keyboard   |
|-------------|------------|
| D-pad       | Arrow keys |
| A / B       | S / X      |
| X / Y       | A / Z      |
| L / R       | Q / W      |
| Start       | Enter      |
| Select      | Backspace  |

| Hotkey             | Key |
|--------------------|-----|
| Pause              | P   |
| Fast forward (hold)| Tab |
| Reset              | F2  |
| Visualizer         | F5  |
| Manipulator        | F6  |
| Fullscreen         | F11 |
| Screenshot         | F12 |

All of them can be changed in Settings > Controls. Game controllers work
too; the face buttons go by position, so the bottom button is always B.

If you used an older build, the first start picks up `controls.cfg` and
`launcher.cfg` from the same folder and turns them into `furamicom.ini`.

### Settings

![Settings](docs/screenshots/settings.png)

- **Video**: picture shape (8:7 like a TV, 4:3 or square pixels), interface
  size, integer scaling, smoothing, vsync, fullscreen, frame rate counter,
  menu bar while playing.
- **Audio**: volume, buffer size, interpolation, echo.
- **Emulation**: region, SuperFX speed, fast-forward speed, how often saves
  are written, power-on RAM pattern, sprite limit, opposite d-pad directions,
  pausing in the background.
- **Controls** and **Folders**.

Settings are kept in `furamicom.ini` next to the program. There are eight
color themes under **View**, from the default gray to darker ones:

![Themes](docs/screenshots/themes.png)

### Visualizer and Manipulator

**Tools > Visualizer** shows the CPU (registers, recent instructions),
video (the picture, palette, VRAM tiles, PPU registers), audio (all eight
voices, the output wave and a scrolling spectrum), memory, and the cartridge chips — for SuperFX
games it draws the GSU's own frame buffer.

**Tools > Manipulator** lets you mute voices, switch background layers and
sprites off on the main and sub screens, and turn echo, interpolation, the
sprite limit and color math on and off while the game runs.

![Visualizer](docs/screenshots/visualizer.png)

### Command line

```
furamicom [options] [rom]

  --fullscreen           start in fullscreen
  --visualizer           open the Visualizer with the game
  --manipulator          open the Manipulator with the game
  --trace FILE           write a CPU instruction trace

  --headless N           run N frames without a window and exit
  --screenshot FILE      with --headless: save the last frame (.bmp)
  --screenshot-every N   with --headless: also save every Nth frame
  --pad1-script SPEC     with --headless: pad input, e.g. "60:1000,70:0"
  --wav FILE             with --headless: record the sound
```

## Building

You need a C++17 compiler and SDL2.

**Windows (MSYS2)** — open the *MSYS2 MINGW64* shell:

```
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-ninja mingw-w64-x86_64-SDL2
cmake -B build -G Ninja
cmake --build build
```

Copy `SDL2.dll` from `C:\msys64\mingw64\bin` next to `furamicom.exe`, or
link statically. There is also `build.bat` for a one-shot build from a
MinGW prompt.

**Linux**

```
sudo apt install g++ cmake libsdl2-dev
cmake -B build
cmake --build build -j
```

A plain `make` works on Linux, macOS and MSYS2 as well.

## Tests

`ctest --test-dir build` (or `make test`) runs the small built-in tests for
the SuperFX, SA-1, DSP-1 and the sound chip.

The CPU cores are also checked against the
[SingleStepTests](https://github.com/SingleStepTests) vectors:

```
sh tests/fetch_vectors.sh
build/cpu_vectors tests/vectors/65816
build/spc_vectors tests/vectors/spc700
```

Current results: 65C816 255084/255084 cases, SPC700 96609/96609 (registers,
memory and cycle counts). On top of that the usual homebrew CPU, SPC700 and
GSU instruction test ROMs all report PASS, and the emulator has been run
under AddressSanitizer/UBSan over a pile of test ROMs and fuzzed ROM images.

More detail is in [docs/ACCURACY.md](docs/ACCURACY.md).

## Layout

```
src/        emulator and front end
  cpu, spc700, dsp, apu    processors and sound
  ppu, bus, cartridge      video, memory map, DMA, cartridge boards
  superfx, sa1, dsp1, msu1 cartridge chips
  system                   ties it all together, runs frames
  app, ui, settings, ...   window, widgets, game list, tool windows
tests/      unit tests and the vector test runners
tools/      scripts that generate the font and icon data
assets/     icon and Windows resource file
docs/       notes and screenshots
```

## Games

No games are included. Use dumps of cartridges you own.

## License

MIT — see [LICENSE](LICENSE). SDL2 and the font used for the interface have
their own licenses, listed in [THIRD_PARTY.md](THIRD_PARTY.md).

Super Nintendo and Super Famicom are trademarks of Nintendo. This project
isn't affiliated with Nintendo.
