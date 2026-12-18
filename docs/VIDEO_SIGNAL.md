# Video signal output

The SNES doesn't output pixels, it outputs a voltage. Super Furamicom can
build that voltage from each frame so the picture can be shown the way a TV
would decode it, or handed to something else (a CRT shader, a DAC, a scope
view) that wants the real waveform.

Pick the signal under **View > Signal** or Settings > Video:

| Signal     | Wires                 | What you see                                  |
|------------|-----------------------|-----------------------------------------------|
| RGB        | R, G, B, sync         | the clean picture                             |
| Component  | Y with sync, Pb, Pr   | same as RGB, slightly softer color edges      |
| S-Video    | Y, C                  | softer color, no dot crawl                    |
| Composite  | one wire              | color bleed, dot crawl and rainbow fringes    |

RGB is the default and costs nothing. The others add about 3-5 ms a frame.

## Where it comes from

The PPU keeps a second copy of every frame before any conversion to screen
colors: 15-bit color plus the 4-bit brightness from $2100, 512 pixels a line
(`PPU::rawFrame()`). `analog::Encoder` turns that into a signal and
`analog::Decoder` turns the signal back into a picture.

## Timing

- One sample per master clock: 21.477272 MHz (NTSC).
- The color subcarrier is the master clock divided by 6 (3.579545 MHz), so a
  cycle is exactly six samples.
- 1364 samples a line, 262 lines a frame. A line is 2 samples longer than a
  whole number of subcarrier cycles, so the color phase moves 120 degrees
  from line to line.
- On non-interlaced frames every other frame is 4 clocks shorter, like the
  real console. That flips the dot pattern between frames.

Line layout (sample numbers from the leading edge of horizontal sync):

| Samples     | Content                               |
|-------------|---------------------------------------|
| 0 - 100     | horizontal sync                       |
| 114 - 167   | color burst (S-Video and composite)   |
| 287 - 1310  | picture, 1024 samples = 512 pixels    |

Frame layout: lines 0-8 hold vertical sync (equalizing pulses on 0-2 and
6-8, serrated broad pulses on 3-5). The PPU's first visible line is signal
line 20.

## Levels

All values are volts into 75 ohms, with blanking at 0 V.

**Composite and S-Video Y** use the NTSC scale of 0.714 V for 100 IRE:

| Level        | IRE  | Volts   |
|--------------|------|---------|
| sync tip     | -40  | -0.286  |
| blanking     | 0    | 0       |
| black        | 7.5  | 0.054   |
| white        | 100  | 0.714   |
| burst        | ±20  | ±0.143  |

The 7.5 IRE setup can be set to 0 (`Levels::setup_ire`) for Japanese sets.
Chroma is QAM of U and V on the subcarrier, with the burst at 180 degrees.

**Component**: Y 0 to 0.7 V with sync at -0.3 V, Pb and Pr ±0.35 V.

**RGB**: each color 0 to 0.7 V, separate sync channel at -0.3 V during sync.

## The TV decoder

`analog::Decoder` locks to the burst on each line, demodulates U and V with a
one-cycle average, and takes luma from the same signal with a short filter
that leaves some chroma in it (composite) or from the Y wire (S-Video). The
`sharpness` value trades luma detail for less dot crawl. This is a simple
TV, not a model of a specific one; it's there so the signal can be seen.

## Dumping the raw signal

```
furamicom --headless 3 --video-out composite --signal out.raw game.sfc
```

writes every frame of the run as 32-bit little-endian floats, channels
interleaved (for composite, one channel; for RGB: R, G, B, Sync), 1364 x 262
samples a frame. `out.raw.txt` describes the file. It opens in Audacity
(raw import, 32-bit float) or numpy:

```python
import numpy as np
s = np.fromfile("out.raw", dtype="<f4").reshape(-1, 262, 1364)
```

## Using it from code

```cpp
analog::Encoder enc;
analog::Decoder tv;
analog::Signal signal;

enc.encode(sys.ppu.rawFrame(), visible_lines, interlace, analog::Output::Composite, signal);
tv.decode(signal, visible_lines, pixels, 512);
```

`Signal::ch[n]` holds each channel as one long array of volts for the whole
frame. A CRT model can work from those samples directly instead of using
`Decoder`.
