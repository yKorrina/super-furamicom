# Accuracy notes

How each part is put together, how it was checked, and what is still
missing. Everything here was written from public documentation of the
hardware (the SNESdev wiki, nocash's fullsnes, anomie's timing and S-DSP
notes, and the various chip write-ups) and checked against test ROMs and
recorded test vectors.

## Timing model

The whole machine runs off the 21.477 MHz master clock (21.281 MHz on PAL).
The 65C816 reports the time of every bus access and internal cycle as it
happens, and the bus moves the PPU counters, HDMA, IRQ timers and the sound
chip forward right then, so a register read in the middle of an instruction
sees the counters at that exact cycle. A line is 1364 clocks, with the
40-clock DRAM refresh at 538.

The PPU works out which sprites are on a line at its start and then draws the
line in pieces: before every write to a PPU register it draws the pixels the
beam has already passed (dot x sits at clock 88 + 4x). Scroll, color, window,
mode and mid-line OAM/OBSEL changes land on the right pixel. The rest of the
line is drawn at clock 1100, just before HDMA runs.

The SPC700 and S-DSP run on their own clock (1.024 MHz) and are caught up
with the CPU whenever the CPU touches the sound ports, and at the end of each
frame.

## 65C816

- Every opcode in native and emulation mode, all addressing modes, decimal
  mode, the page and bank wrapping rules.
- Memory speed per address (6, 8 or 12 clocks), FastROM via $420D, I/O
  cycles.
- Checked with SingleStepTests: 255084 of 255084 cases (registers, memory and
  the list of bus cycles). The homebrew CPU instruction test ROMs pass.

## SPC700 and S-DSP

- All 256 opcodes with cycle counts, the three timers, the boot ROM, port
  latches. SingleStepTests: 96609 of 96609, cycle counts included.
- S-DSP: 32 kHz output, BRR decoding with the four filters, the hardware
  Gaussian interpolation table, ADSR and the five GAIN modes on the rate
  counter, noise, pitch modulation, key-on/key-off latching every other
  sample, echo with the 8-tap FIR and the echo buffer in sound RAM.

## PPU

- Modes 0 to 7 with the right layer priorities, 2/4/8 bpp tiles, 8x8 and
  16x16 tiles, all four map sizes.
- Offset-per-tile (modes 2, 4, 6), mosaic, the two windows with all logic
  modes, color math with half/add/subtract and the fixed color, clip-to-black.
- Hi-res (modes 5/6), pseudo hi-res, interlace for backgrounds and sprites,
  overscan (239 lines).
- Mode 7 with the 13-bit fixed-point math, wrap/transparent/tile-0 fill,
  flips and EXTBG.
- Sprites: all size pairs, the 32 sprites / 34 tiles per line limits (can be
  turned off), the range/time over flags, priority rotation.
- VRAM is only writable during blanking; OAM and CGRAM address handling
  follows the hardware.

## Joypad

Automatic reading starts with vblank and takes about three lines; $4212 bit
0 is set for those lines and $4218-$421F hold the result once it ends. A
game that reads them while the read is still running sees the previous
values.

Each port is modelled as a device on the strobe, clock and two data lines.
The automatic read strobes both ports and clocks 16 bits out of all four
lines, so whatever is plugged in sees the same pulses as on the console:

- Pad: 16 bits, then ones.
- Mouse: 32 bits (buttons, speed setting, ID 1, then direction and size of
  the motion since the last strobe). A clock while the strobe is held steps
  the speed setting, which is how games set it. Motion that isn't read piles
  up, and each axis reports at most 127 per strobe.
- Super Scope: fire (once per press, or while held in turbo mode), cursor,
  turbo, pause (once per press), offscreen and ID $F. While fire or cursor is
  reported, the gun pulls the I/O line low as the beam passes where it
  points, which latches the PPU counters at H = X + 40, V = Y + 1 if $4201
  bit 7 is left high.
- Multitap: four pads behind one port; $4201 bit 7 (bit 6 for port 1) picks
  players 2/3 or 4/5 on the two data lines, and the second line reads high
  while strobed, which is how games detect it.

## DMA and HDMA

All eight transfer patterns, both directions, fixed/increment/decrement,
indirect HDMA, the repeat flag, the 8-bit line counter, and the clocks DMA
takes away from the CPU. General DMA moves one byte every 8 clocks in real
time, so the counters, HDMA and the PPU keep going while it runs, and an HDMA
channel that starts stops a DMA on the same channel. Channels switched on in
the middle of a frame start from whatever their table registers hold (this is
what Yoshi's Island's intro text relies on).

## SuperFX

- All GSU instructions with the ALT1/2/3 prefixes, which combine and survive
  branches the way the real chip does, plus the one-instruction delay slot
  after jumps and branches.
- Instruction cache and ROM buffer with their wait states, and the plot unit
  (including the time spent flushing pixel rows) for 2/4/8 bpp at
  128/160/192 lines and OBJ mode.
- SNES reads from ROM while the GSU owns it return the interrupt vector
  pattern the hardware gives.
- When the S-CPU takes the ROM or RAM bus back (clearing RON/RAN) while the
  GSU runs, the GSU waits as soon as it needs that bus and carries on when
  it gets it back, including a ROM buffer fetch started in between.
- The GSU homebrew instruction test ROMs pass; Yoshi's Island runs.
- Speed can be raised to 400% for less slowdown.

## SA-1

A second copy of the 65C816 core on its own bus: I-RAM, BW-RAM (including
the 2/4 bpp bitmap view), Super MMC banking, normal and character-conversion
DMA (types 1 and 2), the arithmetic unit, the variable-length bit reader, H/V
timers and the interrupt registers. Super Mario RPG runs.

## NEC DSP and Seta chips

The uPD77C25 (DSP-1 to DSP-4) and uPD96050 (ST010, ST011) are emulated at the
instruction level from nocash's description of the chip: the 24-bit
instruction word with its ALU, move and jump forms, the two accumulators and
flag sets, the 16x16 multiplier that runs every cycle, the data pointer
modifiers, the stack, and the status/data registers the SNES talks to. With
the firmware file present the games run the real program, so results are bit
exact. The ST010/ST011 data RAM is battery backed and mapped at $68-$6F.

A unit test assembles a tiny program by hand and checks the result through
the SNES side.

When `dsp1b.rom` is missing, DSP-1 games use a fallback that evaluates each
command with ordinary math. It doesn't reproduce the chip's rounding, so
values can be off by one in the last bit; Super Mario Kart races work.

## S-DD1, OBC1, S-RTC

- S-DD1: the bank registers for $C0-$FF and the decompressor (bit-plane
  modes, the context model and the probability state machine). Compressed
  data is produced as DMA reads it, the way the chip does it.
- OBC1: the sprite attribute helper in Metal Combat.
- S-RTC: the nibble command protocol; the clock starts from real time plus its
  saved offset and advances from emulated master clocks during a session so
  replays, rewind, run-ahead and netplay stay deterministic.

## Cx4

The HG51B169 runs Capcom's program from the cartridge ROM: 16-bit opcodes
in 256-word pages, a page register for far jumps and calls, an 8-entry call
stack, 24-bit A, multiply result, 16 general registers shared with the S-CPU
at $7F80, and the 3 KB data RAM. The flag behaviour was checked against how
the game's own code uses it (moves and exchanges leave the flags alone; add,
subtract and compare set N, Z and C, with carry meaning no borrow). The
1024-entry constant table is computed from the formulas it follows, rounded
down; it matches a dump of the chip entry for entry. A command runs to its
end as soon as it is started, since the chip's timing isn't known.

## SPC7110

- Decompression: the three modes (1, 2 and 4 bits per pixel) with the
  adaptive context model, checked against reference data. Output is made
  as $4800 or bank $50 is read. The start offset counts bytes, pairs or
  groups of four depending on the mode.
- The data port at $4810/$481A with its step, offset, sign and auto-add
  options. It reads zeros until it's set up, which Hudson's own test
  program checks.
- Multiply and divide, unsigned or signed ($482E bit 0). Results are
  ready at once.
- Banks $D0-$FF map 1 MB pieces of the data ROM through $4831-$4833;
  save RAM only answers once $4830 bit 7 is set.
- The RTC-4513 for Far East of Eden Zero: command, index and data nibbles,
  12/24-hour modes, emulated-time ticking during a session, and the control
  registers kept with the save.
- A fresh save RAM gets the "SPC7110 CHECK OK" mark that the factory test
  leaves, so the games start instead of running the test.

## Sufami Turbo

BIOS at $00-$1F, slot A ROM at $20-$3F and its save RAM at $60-$63 (all in
the upper half of each bank), sized from the mini cartridge's header. Slot B
is empty. Tested with Poi Poi Ninja World, SD Gundam Generation and SD Ultra
Battle (both `.st` files and combined BIOS+game images).

## BS-X Satellaview

MCC mapper at `$00-$0F:5000-$5FFF` (staged writes committed on `$0E`), 512 KB
PSRAM, 32 KB battery SRAM at `$10-$17:5000-$5FFF`, 8M Sharp flash memory pack
commands (array read, status `$70`, vendor info `$75`, byte program `$10`,
sector/chip erase `$20`/`$A7` + `$D0`), and the expansion-port base unit
registers at `$2188-$219F` with the broadcast time channel on emulated time.
Tested with Japanese and English BS-X BIOS dumps into BS-X Town.

## Save states, rewind, netplay

Every part of the machine (both CPUs, the PPU and its in-progress line, the
sound chips, DMA, cartridge RAM and coprocessors) is written to a tagged
binary state. Saving and loading the same state gives the same next frames
bit for bit, which was checked across several games. Rewind stores the
difference between neighbouring states with runs of zeroes packed, so a push
takes about 0.2 ms. Netplay sends the full state once and then only the pads,
and both sides compare a work-RAM hash every two seconds.

## MSU-1

Data file seeking and reading, track selection, volume, repeat and the
status flags. PCM tracks are resampled from 44.1 kHz to the console's
32 kHz and mixed after the S-DSP.

## Analog video

See [VIDEO_SIGNAL.md](VIDEO_SIGNAL.md).

## How it was tested

- SingleStepTests vectors for both CPUs (see the README).
- Homebrew test ROMs for the CPU, SPC700, GSU, PPU modes, Mode 7, HDMA,
  windows and DMA. Screens were compared with reference captures; the ones
  that didn't match were animations or interlaced output caught on a
  different field.
- AddressSanitizer and UBSan over those ROMs, the UI, and randomly damaged
  ROM images.
- Commercial games run headless with scripted button presses, comparing
  screenshots by eye.

## Known problems

- The DSP-1 fallback (without `dsp1b.rom`) is not bit exact.
- Chips that are missing entirely: ST018, Super Game Boy.
- The Cx4 and the SPC7110's multiply/divide unit finish instantly.
- The sound chip is caught up when the CPU touches its ports and once per
  frame, not cycle by cycle against the CPU.
