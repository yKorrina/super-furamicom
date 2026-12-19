# Super Furamicom

A Super Nintendo / Super Famicom emulator written in C++17 with SDL2.

It started as a "how hard can it be" project and turned into a full machine:
65C816, SPC700 and S-DSP, a PPU that draws as the beam moves, DMA and HDMA,
the SuperFX, SA-1, DSP-1 to DSP-4, ST010/ST011, S-DD1, OBC1 and S-RTC
cartridge chips, and MSU-1. It has save states, rewind, two-player netplay,
and can produce the console's analog video signals (RGB, component, S-Video,
composite) for anyone who wants to build a CRT look on top of it.

The front end is a plain Windows-style window with a game list, and there are
two extra tool windows for poking at what the console is doing.

![Game list](docs/screenshots/library.png)

## What works

- **CPU**: 65C816 timed per bus access in master clocks (6/8/12 clock
  memory, FastROM, DRAM refresh), NMI/IRQ, H/V timers, WAI/STP, the
  multiply/divide unit.
- **Sound**: SPC700, timers, the IPL boot ROM, and the S-DSP with BRR
  decoding, ADSR/GAIN envelopes, hardware-style interpolation, noise, pitch
  modulation and echo with the FIR filter.
- **Video**: modes 0-7, offset-per-tile, mosaic, windows, color math, hi-res
  and pseudo hi-res, interlace, Mode 7 with EXTBG, sprite range/time limits.
  Lines are drawn up to the current dot before every register write, so
  mid-line raster effects show. Video RAM writes outside blanking are
  ignored, like on the real console.
- **DMA / HDMA** running in real time (8 clocks a byte), auto joypad
  reading, the serial joypad ports with both data lines.
- **Controllers**: pads, the **SNES Mouse**, the **Super Scope** and the
  **Multitap** (five players). See [Controllers](#controllers).
- **Cartridges**: LoROM, HiROM, ExHiROM, copier headers, battery saves
  (`.srm`, written to a temp file first so a crash can't eat your save).
- **SuperFX** (GSU-1 and GSU-2): instruction pipeline, cache, ROM/RAM buffers,
  plot unit with all bit depths and screen heights, and an optional overclock.
- **SA-1**: second 65C816, I-RAM/BW-RAM, memory mapping, DMA and character
  conversion, math unit, variable-length bit reader, timers and interrupts.
- **NEC DSP** (DSP-1, DSP-2, DSP-3, DSP-4) and **Seta ST010/ST011**: the
  chips run their own program from a firmware file (see below). DSP-1 games
  also run without the file, using built-in math for each command.
- **S-DD1** decompression, **OBC1** sprite helper, **S-RTC** clock.
- **Cx4** (Mega Man X2, X3): the chip's own processor runs Capcom's code from
  the ROM. Its constant table is built from the formulas it follows and
  matches a dump of the real chip exactly, so no file is needed.
- **SPC7110** (Far East of Eden Zero, Momotarou Dentetsu Happy, Super Power
  League 4): decompressor, data port, multiply/divide unit, bank switching
  and the RTC-4513 clock. Hudson's own chip test passes.
- **Sufami Turbo**: mini cartridges (`.st` files) run on the adaptor's BIOS,
  which is found by its contents in the game's folder or the `firmware`
  folder, whatever the file is called. Images that already have the BIOS in
  front of the game work too (including patched headers). Saves go to `game.srm`.
- **BS-X Satellaview**: boots the BS-X BIOS into BS-X Town with 512 KB PSRAM,
  32 KB battery SRAM, the MCC mapper and the `$2188-$219F` time channel.
  Memory pack images (`.bs` files) load with the BS-X BIOS from the game's
  folder or `firmware`. Memory pack writes are saved next to the original
  image as `game.bs.<pack-crc>.flash`, without modifying the `.bs` or `.srm` format.
- **MSU-1**: put `game.msu` and `game-N.pcm` next to `game.sfc`.
- **Save states** in 9 slots, **rewind** (up to a few minutes back),
  **netplay** for two players.
- **Analog video**: the picture can go through a modelled RGB, component,
  S-Video or composite signal and back through a TV-style decoder. See
  [docs/VIDEO_SIGNAL.md](docs/VIDEO_SIGNAL.md).
- **Low input lag**: frames are locked to the display's refresh, started as
  late as is safe before it, and can run ahead of the game's own lag. See
  [Input lag](#input-lag) below.

Games that have been played through their intros and into gameplay while
testing include Super Mario World, Super Mario All-Stars, Yoshi's Island,
Super Mario RPG, Super Mario Kart, A Link to the Past, Super Punch-Out!!,
Street Fighter II, Tetris & Dr. Mario, Mega Man X2 and X3, Far East of Eden
Zero, Momotarou Dentetsu Happy and Super Power League 4.

### Not done yet

- ST018 and the Super Game Boy. Games that need them load and tell you so,
  but won't run properly.

### Chip firmware

The DSP and Seta chips hold a program inside them that is not part of the
game ROM. Put a dump of it next to the game or in a `firmware` folder next to
`furamicom.exe`:

| Chip   | File                         | Size     | Games (examples)               |
|--------|------------------------------|----------|--------------------------------|
| DSP-1  | `dsp1b.rom` (or `dsp1.rom`)  | 8 KB     | Super Mario Kart, Pilotwings   |
| DSP-2  | `dsp2.rom`                   | 8 KB     | Dungeon Master                 |
| DSP-3  | `dsp3.rom`                   | 8 KB     | SD Gundam GX                   |
| DSP-4  | `dsp4.rom`                   | 8 KB     | Top Gear 3000                  |
| ST010  | `st010.rom`                  | 52 KB    | F1 ROC II                      |
| ST011  | `st011.rom`                  | 52 KB    | Hayazashi Nidan Morita Shougi  |

A ROM with the firmware appended to its end works too. Without the file the
game still starts and a message says which file is missing (DSP-1 games fall
back to the built-in version).

## Using it

![Setup](docs/screenshots/setup.png)

The first time it runs, a short setup asks where your games are: pick the
folder you already keep them in, or let it make a new one. **Quick setup**
stops there. **Custom setup** goes on through picture, sound and controls.
**Tools > Setup...** runs it again.

Saves already in that folder are picked up, whether they sit next to the
ROMs (`game.srm`, `game.sfc.srm`, `game.sav`) or in a `saves` folder beside
or one level above them, and they keep being written where they were found.

Double-click a game (or press Enter) to play it. You can also drop a ROM or
a folder onto the window, or pass a ROM on the command line. ROMs copied
into the folder while the program is open show up when you switch back to
it.

Typing while the list has focus searches it. Esc opens the pause menu while
a game is running. Everything else lives in the menu bar and in
**Tools > Settings**.

### Default keys

| SNES        | Keyboard   |
|-------------|------------|
| D-pad       | Arrow keys |
| A / B       | S / X      |
| X / Y       | A / Z      |
| L / R       | Q / W      |
| Start       | Enter      |
| Select      | Backspace  |

| Hotkey              | Key |
|---------------------|-----|
| Pause               | P   |
| Fast forward (hold) | Tab |
| Rewind (hold)       | R   |
| Reset               | F2  |
| Save state          | F5  |
| Next state slot     | F6  |
| Load state          | F7  |
| Visualizer          | F9  |
| Manipulator         | F10 |
| Fullscreen          | F11 |
| Screenshot          | F12 |

All of them can be changed in Settings > Controls. Game controllers work
too; the face buttons go by position, so the bottom button is always B.

If you used an older build, the first start picks up `controls.cfg` and
`launcher.cfg` from the same folder and turns them into `furamicom.ini`.

### Controllers

**Settings > Controls** has a setting for each port. On **Automatic**,
Mario Paint gets a mouse in port 1, games made only for the Super Scope get
one in port 2, and games with Multitap support get a Multitap in port 2.
Everything else gets pads.

- **Mouse**: click the picture to hand the mouse to the game; Esc gives it
  back.
- **Super Scope**: point with the mouse. Left button fires, right button is
  the cursor button, the middle button or Start is pause, Select flips the
  turbo switch.
- **Multitap**: players 2-5 are game controllers 2-5.

Netplay always uses pads.

### Save states and rewind

**Emulation > Save State** writes `game.st1` to `game.st9` next to the game.
States are tied to the ROM they were made with. Rewind keeps a snapshot every
other frame, stored as differences, so 30 seconds costs a few MB; hold R to
go back. Both can be turned off or resized under Settings > Emulation. A
state file dropped on the window while a game runs is loaded.

If a game crashes into empty memory, a message says so and a state from about
ten seconds earlier is written next to the game as `game-before-crash.st`.
That file is what's needed to track the problem down.

### Netplay

Both players open the same game. Player 1 picks **Tools > Netplay... > Host
Game**, player 2 types player 1's address and clicks **Join Game**. The host
sends its whole machine state, then both sides run in lock step with three
frames of input delay. TCP port 7845 has to be reachable on the host's side
(forward it on the router when playing over the internet). Pausing, loading
states, rewind and fast forward are off while connected.

### Input lag

A button press normally reaches the screen two to four frames later on an
emulator: the game reads the pad once a frame, works for a frame, draws the
next one, and then the graphics driver and the display add their own delay.
Super Furamicom cuts each of those down:

- **Frames follow the display.** With vsync on and a 60 Hz (or 120 Hz)
  screen, exactly one game frame is made per refresh, so motion never
  stutters. The sound speeds up or slows down by a fraction of a percent to
  match, which you can't hear. On other refresh rates, or with vsync off,
  frames run off a precise clock instead.
- **Late start.** Each frame starts as late as it safely can before the
  next refresh and reads the controller right then. How late is worked out
  from how long frames take on your PC and from a smoothed estimate of when
  the display refreshes, and it backs off if a refresh is ever missed.
  (Settings > Video > *Frame delay*, under advanced settings.)
- **Run-ahead.** Most games show a press one frame after they read it. With
  run-ahead on, the emulator runs that frame in the background and shows
  the one after it, so the response lands on the very next frame. The frames
  run ahead are kept, sound included: while the buttons stay the same they
  are exactly what the game does next, so only a change of input costs
  extra time. Use the lowest setting that removes a game's delay: higher
  settings can show a response earlier than the game would. Run-ahead can
  be off or set to one through four frames, and turns itself down if your
  PC can't keep up. (Settings >
  Video > *Run-ahead*, under advanced settings.)
- **Short queues.** On Windows only one finished frame may wait in the
  graphics driver (the default is three). The sound buffer starts at 24 ms;
  if it ever runs dry it gets a little deeper, and it shrinks back after a
  quiet minute (Settings > Sound > *Buffer*, under advanced settings).
- The pad is read when the console's own automatic read finishes, early in
  the frame, so a game sees a press in the same frame it was polled.

Fullscreen can save one more frame, because Windows may then show frames
directly instead of passing them through the desktop compositor.

### Scaling

**Sharp** (the default) enlarges the picture by whole numbers with plain
pixels and blends only the last, fractional step, so every pixel is the
same size and scrolling doesn't shimmer, without the blur of **Smooth**.
**Pixelated** is the raw look; with **Integer scaling** on, the two are the
same.

### CRT display model

The CRT filter treats the decoded RGB codes as drive voltages. The gamma
control sets a voltage-to-light power law, following the zero-black form of
[ITU-R BT.1886](https://www.itu.int/rec/R-REC-BT.1886). The simulated red,
green and blue phosphors use the SMPTE RP 145 (SMPTE-C) primaries with a D65
white point, converted to sRGB for presentation.

Three neighboring beam traces overlap in linear light. The vertical spot
gets wider as beam current rises; the horizontal spot, phosphor mask and
glass halo are sampled at finite resolution. The Gaussian spot is an
[approximation to the measured bell-shaped profile](https://doi.org/10.5594/j09404),
not a calibration of a specific tube. The filter also keeps a small afterglow
between frames. Actual [P22 decay curves](https://doi.org/10.1016/j.jneumeth.2010.06.018)
vary with the tube and phosphor mix; this filter models only the residual
tail at frame cadence, not the light pulse at each beam strike.

See [CRT display model](docs/crt-model.md) for sources, numerical parameters
and the limits of the approximation.

### Settings

![Settings](docs/screenshots/settings.png)

- **Video**: picture shape (8:7 like a TV, 4:3 or square pixels), scaling,
  theme, interface size, fullscreen, frame rate counter.
- **Sound**: on/off and volume.
- **Controls**: the pad and the hotkeys.
- **Games**: ROM folders, fast-forward speed, rewind, pausing in the
  background. Games keep running when you switch away unless you turn on
  **Pause in the background**.

**Show advanced settings** adds the rest: video signal, run-ahead, frame
delay, vsync, integer scaling and the menu bar while playing; the sound
buffer, interpolation and echo; rewind length and how often saves are
written; and an **Emulation** tab with region, SuperFX speed, power-on RAM,
sprite limit, opposite d-pad directions and opening the tool windows with
each game.

Settings are kept in `furamicom.ini` next to the program. Text uses the
system's own fonts and the interface follows the Windows display scale
(or a fixed size from 100% to 250%). There are eight color themes, from the
default gray to darker ones (Settings > Video > *Theme*):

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
  --load-state FILE      start from a save state

  --headless N           run N frames without a window and exit
  --screenshot FILE      with --headless: save the last frame (.bmp)
  --screenshot-every N   with --headless: also save every Nth frame
  --pad1-script SPEC     with --headless: pad input, e.g. "60:1000,70:0"
  --pad2-script SPEC     the same for port 2
  --port1 KIND           pad or mouse
  --port2 KIND           pad, mouse, scope or multitap
  --mouse-script SPEC    with --headless: "frame:dx/dy/buttons,..."
  --scope-script SPEC    with --headless: "frame:x/y/buttons,..."
  --wav FILE             with --headless: record the sound
  --video-out KIND       rgb, component, svideo or composite
  --signal FILE          with --headless: dump the raw analog signal
  --netplay-host PORT    with --headless: host a netplay game
  --netplay-join A:PORT  with --headless: join one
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
the SuperFX, SA-1, DSP-1, the NEC DSP core, mid-line PPU writes, the sound
chip, the frame pacing and sound rate control (against simulated displays
and sound cards), and run-ahead (same frames and sound as without it).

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
  superfx, sa1, necdsp,    cartridge chips
  dsp1, sdd1, srtc, msu1
  system, state, rewind    runs frames, save states
  analog                   video signal encoder and TV decoder
  netplay                  two-player lock step over TCP
  pacer, audioout          frame timing, sound rate control
  runahead                 running ahead of the game, keeping those frames
  app, ui, font, ...       window, widgets, text, game list, tool windows
tests/      unit tests and the vector test runners
tools/      scripts that generate the font and icon data
assets/     icon and Windows resource file
docs/       notes and screenshots
```

## Games

No games are included. Use dumps of cartridges you own.

## License

MIT — see [LICENSE](LICENSE). SDL2 and the fallback interface font have
their own licenses, listed in [THIRD_PARTY.md](THIRD_PARTY.md).

Super Nintendo and Super Famicom are trademarks of Nintendo. This project
isn't affiliated with Nintendo.
