# Changes

## 0.3.7

- Faster rendering and lower run-ahead/rewind overhead:
  - PPU skips clearing unused sprite-math flags and hi-res buffers on low-res
    lines, rejects off-line sprites earlier, and uses a branch-free path for
    plain scanlines.
  - Save states append without zero-filling first (cutting run-ahead and rewind
    write bandwidth in half); rewind delta packing scans 8 bytes at a time.
  - Audio FIFO copies blocks with `memcpy` and power-of-two masks; analog
    encoder/decoder no longer allocate temporary vectors per frame.
- Removed duplicate civil-calendar/clock code (`clock.hpp`), duplicate mapper
  label formatting, and a dead branch in Settings.
- Hardened bounds checks in the TrueType font parser, netplay packet framing,
  rewind varint decoder, and save-state index loading (verified under UBSan +
  bounds-checking fuzzer).

## 0.3.6

- BS-X Satellaview: MCC memory mapper, 512 KB PSRAM, 32 KB battery SRAM,
  8M flash memory pack (`.bs` files and Sharp flash commands) and the
  expansion-port base unit registers (`$2188-$219F`) with the broadcast time
  channel. Tested with both Japanese and English BS-X BIOS dumps into BS-X Town.
- Sufami Turbo verified with real dumps (Poi Poi Ninja World, SD Gundam
  Generation and SD Ultra Battle), including combined BIOS+game images with
  patched headers.
- S-RTC and RTC-4513 clocks now advance from emulated time during a session so
  replays, rewind, run-ahead and netplay stay deterministic across second
  boundaries, while keeping the real-time offset between sessions.
- Mid-line OAM, OBSEL and sprite palette writes now show up on the same line
  instead of one line late.
- Windows fixes and smoothness:
  - Fixed a stack overflow on Windows caused by large framebuffers on the stack.
  - High-resolution waitable timer for frame delay and timer pacing, avoiding
    15 ms OS sleep overshoots.
  - Native Unicode file/folder dialogs (`IFileOpenDialog` / `GetOpenFileNameW`),
    cancelling a Windows dialog no longer opens a second prompt, and clicking
    the picture to capture the SNES Mouse no longer fires a stray click.
  - Fixed redirected CLI output on Windows and stale-sample playback during an
    audio underrun.

## 0.3.5

- First start: a short setup asks where your games are (a folder you
  already have, or a new one). Quick setup stops there; custom setup goes on
  through picture, sound and controls. Tools > Setup... runs it again.
- Simpler windows: the game list shows title, region, save and file; the
  settings have Video, Sound, Controls and Games, and "Show advanced
  settings" adds run-ahead, frame delay, the video signal, the sound buffer
  and an Emulation tab. The theme is chosen in Settings > Video.
- Saves left by other emulators are found and kept where they are:
  `game.srm`, `game.sfc.srm`, `game.sav`, or a `saves` folder beside or one
  level above the ROM.
- ROMs copied into the game folders show up when you switch back to the
  window. Dropping a folder on the window adds it.
- Cx4 (Mega Man X2 and X3): the chip's processor runs Capcom's code; its
  constant table is computed and matches the real chip.
- SPC7110 (Far East of Eden Zero, Momotarou Dentetsu Happy, Super Power
  League 4): decompression, the data port, multiply/divide, bank switching
  and the RTC-4513 clock. Hudson's own test program reports all OK.
- SNES Mouse, Super Scope and Multitap, picked per port in Settings >
  Controls or automatically for games that need them. Both data lines of
  each port are wired, so JOY3/JOY4 and the multitap's second line work.
- Sufami Turbo: mini cartridges run on the adaptor's BIOS, with their save
  RAM; `.st` files show up in the game list.
- The game's clock (S-RTC, RTC-4513) is saved even when nothing else in the
  save changed.
- Windows: file names with any characters work (the program runs in UTF-8),
  and text fields take Ctrl+V.

## 0.3.4

- Run-ahead keeps the frames it runs ahead, with their sound. While the
  buttons don't change they are exactly the frames the game goes through
  next and are used as they are, so run-ahead now costs about 5-10% extra
  CPU time instead of nearly double. Frames and every sound sample are the
  same as without run-ahead (checked on every game tested).
- Frame delay follows a smoothed estimate of the display's refresh instead
  of the last time a frame was shown, so OS wake-up jitter doesn't move the
  start of the frame. It also leaves a slightly smaller safety margin.
- Sound buffer starts at 24 ms. If it ever runs dry it deepens by 8 ms, and
  it shrinks back after a minute without trouble. Pausing, fast forward and
  rewind no longer count as running dry.
- New default scaling, Sharp pixels: whole-number enlargement with plain
  pixels, then a blended last step. No uneven pixels, no blur.
- About 15% less CPU time per frame: rows of a tile that are completely
  see-through are skipped, and window masks come from a small table.

## 0.3.3

- SuperFX: the GSU now waits when the S-CPU takes the ROM or RAM bus away
  while it runs, as the real chip does, instead of carrying on regardless.
- Crash catcher: when a game's CPU runs off into empty memory, the emulator
  pauses, says so, and writes a save state from about ten seconds before.
- Save states can be loaded by dropping the file on the window, or with
  `--load-state` on the command line.
- Messages wrap onto several lines instead of being cut off.
- About 10% less CPU time per frame: the PPU picks the front pixel one layer
  at a time across a line, and the bus remembers when its next event is.

## 0.3.2

- Frames are locked to the display when vsync works and the refresh rate
  fits the game (60 Hz, 120 Hz, 50 Hz for PAL games): one frame per refresh,
  no stutter. Other rates and vsync off use a precise clock.
- Sound is resampled by the emulator itself and its speed is nudged by a
  fraction of a percent to keep the queue steady. Default buffer 32 ms.
- Frame delay: each frame starts as late as is safe before the refresh,
  learned from how long frames take and backed off after a missed refresh.
- Run-ahead (1 frame by default, up to 2), turned down automatically when a
  PC is too slow for it.
- On Windows the Direct3D 11 renderer is used with only one frame allowed
  to queue in the driver.
- The automatic joypad read now delivers its result when it finishes, three
  lines into vblank, instead of at the start of vblank. Games see a press
  one frame sooner.
- About a quarter less CPU time per frame: backgrounds are drawn a tile at
  a time, tiles are decoded with a lookup table, and frames that aren't
  shown (run-ahead, fast forward) aren't drawn.
- While playing, only the rows of the interface that have something on them
  are redrawn and uploaded; idle screens wait for input instead of spinning.
- Save states reuse their buffer and a state load no longer reopens MSU-1
  audio when the track hasn't changed.

## 0.3.1

- The CPU now reports the time of every bus access as it happens, and the
  rest of the machine moves forward right then instead of after each
  instruction.
- The PPU draws lines in pieces as the beam moves, so raster effects that
  change registers in the middle of a line show up.
- DMA runs in real time, one byte every 8 clocks, and gets cut off by HDMA on
  the same channel.
- HDMA channels switched on in the middle of a frame start from their own
  table registers. This fixes the stray stripe and missing narration in
  Yoshi's Island's intro.
- Save states (9 slots), rewind, and two-player netplay.
- NEC DSP core running the real chip program: DSP-1, DSP-2, DSP-3, DSP-4,
  ST010 and ST011, from firmware files.
- S-DD1, OBC1 and S-RTC.
- Video signal outputs: RGB, component, S-Video and composite, built at one
  sample per master clock, with a TV-style decoder and a raw signal dump.
- Interface text uses the system's fonts through a small TrueType renderer,
  follows the Windows display scale, and the game list got a toolbar,
  search-as-you-type and clearer panels.
- New hotkeys: F5 save state, F6 next slot, F7 load state, R rewind. The
  Visualizer and Manipulator moved to F9 and F10.
- Games with unsupported chips now say so when they start.

## 0.3.0

A rewrite of most of the emulator, after 0.2.2.

- New 65C816 and SPC700 cores, checked against the SingleStepTests vectors
  (all cases pass, cycle counts included).
- New S-DSP with hardware interpolation, envelopes, noise, pitch modulation
  and echo.
- New bus, PPU, SuperFX, SA-1 and DSP-1 code; GSU speed setting.
- Classic desktop-style interface with a game list, menus and dialogs,
  keeping the eight color themes.
- Settings for video, audio, emulation, controls and folders, stored in
  `furamicom.ini`; old `controls.cfg` / `launcher.cfg` are imported.
- Power-on RAM pattern option, opposite d-pad directions option.
- README, license, build files for CMake, make and MSYS2.
