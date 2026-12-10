# Accuracy notes

How each part is put together, how it was checked, and what is still
missing. Everything here was written from public documentation of the
hardware (the SNESdev wiki, nocash's fullsnes, anomie's timing and S-DSP
notes, and the various chip write-ups) and checked against test ROMs and
recorded test vectors.

## Timing model

The whole machine runs off the 21.477 MHz master clock (21.281 MHz on PAL).
The 65C816 reports how many master clocks each instruction took, and the bus
moves the PPU counters, DMA, HDMA, IRQ timers and the sound chip forward by
that much. A line is 1364 clocks, with the 40-clock DRAM refresh at 538.

The PPU draws each line once the CPU has reached the end of the visible part
of that line. Register writes in the middle of a line show up on the next
one, which is fine for nearly all games but not for a few raster tricks.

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

## DMA and HDMA

All eight transfer patterns, both directions, fixed/increment/decrement,
indirect HDMA, the repeat flag, the 8-bit line counter, and the clocks DMA
takes away from the CPU.

## SuperFX

- All GSU instructions with the ALT1/2/3 prefixes, which combine and survive
  branches the way the real chip does, plus the one-instruction delay slot
  after jumps and branches.
- Instruction cache and ROM buffer with their wait states, and the plot unit
  (including the time spent flushing pixel rows) for 2/4/8 bpp at
  128/160/192 lines and OBJ mode.
- SNES reads from ROM while the GSU owns it return the interrupt vector
  pattern the hardware gives.
- The GSU homebrew instruction test ROMs pass; Yoshi's Island runs.
- Speed can be raised to 400% for less slowdown.

## SA-1

A second copy of the 65C816 core on its own bus: I-RAM, BW-RAM (including
the 2/4 bpp bitmap view), Super MMC banking, normal and character-conversion
DMA (types 1 and 2), the arithmetic unit, the variable-length bit reader, H/V
timers and the interrupt registers. Super Mario RPG runs.

## DSP-1

The command set is implemented with ordinary math following the documented
behaviour of each command (multiply, inverse, triangle, radius, range,
distance, rotate, polar, the projection setup and raster/project/target
commands, attitude and the coordinate conversions). It doesn't reproduce the
chip's exact rounding, so values can be off by one in the last bit.
Super Mario Kart races work.

## MSU-1

Data file seeking and reading, track selection, volume, repeat and the
status flags. PCM tracks are resampled from 44.1 kHz to the console's
32 kHz and mixed after the S-DSP.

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

- Mid-line register changes are not visible (see above).
- The DSP-1 is not bit exact.
- Chips that are missing entirely: S-DD1, SPC7110, Cx4, DSP-2/3/4,
  ST010/011/018, OBC1, S-RTC, BS-X, Super Game Boy.
- A thin stray stripe appears in one of Yoshi's Island's intro text boxes.
