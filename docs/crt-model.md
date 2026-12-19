# CRT display model

The filter renders a generic NTSC-era color tube. It is **not a calibration of a
specific CRT**. Published standards supply the reference colorimetry and scan
geometry; the table below distinguishes those values from the filter's tunable
approximations. The output is a sampled sRGB image on a modern display, not an
actual moving light pulse.

## Beam spot and drive voltage

- **Electron spot.** Aurelius Sandor's [*Effective Spot Size in Beam Scanning
  Tubes*](https://doi.org/10.5594/J09404) describes bell-shaped, sometimes
  elliptical measured spots and explains why a real spot is not exactly
  Gaussian: aberrations, space charge and masking matter. No measured
  current-versus-spot curve for a particular consumer set is used here.
- **In the filter.** The square of normalized linear-light current `L` interpolates the
  vertical standard deviation `σy` between `0.43 − 0.25f` (dim) and
  `0.50 − 0.06f` (bright), where the effective scanline setting `s` controls
  focus through `f = s / (0.18 + 0.82s)`. At Consumer TV's `s = 0.45` the
  limits are **0.225** and **0.451** input line pitches (about **0.53** and
  **1.06** at full width at half maximum). These limits are model choices,
  not laboratory measurements. The three nearest same-field traces
  contribute `exp(−dy² / (2σy²))`. Each width is normalized to unit mean
  across the sampled line pitch before mask and output clipping, so narrower
  traces concentrate light rather than simply darkening the field.
  Horizontally, the filter blends `[0, 1, 0]` toward the linear-light
  `[0.15, 0.70, 0.15]` kernel with effective scanline strength. The full
  kernel is a sampled Gaussian-like spot (about **0.57 input pixels**
  standard deviation before truncation, inferred from the side-to-center
  ratio). The two axes need not have the same spot size.
- **EOTF.** [ITU-R BT.1886](https://www.itu.int/rec/R-REC-BT.1886) specifies a
  reference display curve derived from CRT behavior. The zero-black,
  unit-white case is `L = V^2.4`. The filter uses `L = V^gamma` for normalized
  decoded voltage, not sRGB decoding. Preset exponents range from **2.25**
  (Living Room) to **2.45** (Arcade); Consumer TV uses **2.35**, PVM **2.40**.

## Color and persistence

[SMPTE ST 170, §4](https://pub.smpte.org/pub/st170/st0170-2004_stable2010.pdf)
lists the SMPTE-C reference primaries (also documented with D65 in
[Poynton, table 7.3](https://poynton.ca/pdf/Poynton-1996-TechIntrDigiVide.pdf)).
These reference color coordinates are not a measurement of every P22 tube.

| Chromaticity | x | y |
| --- | ---: | ---: |
| Red | 0.630 | 0.340 |
| Green | 0.310 | 0.595 |
| Blue | 0.155 | 0.070 |
| D65 white | 0.3127 | 0.3290 |

The matrix below converts the linear gun values through CIE XYZ into linear
sRGB. Both sets of primaries use D65. After multiplication, the result is
clamped and encoded with the sRGB transfer curve.

```text
 0.93954206   0.05018136   0.01027658
 0.01777222   0.96579286   0.01643491
-0.00162160  -0.00436975   1.00599135
```

P22 is a family of red, green and blue mixes, not a single compound. Examples
include yttrium oxysulfide activated with europium (**Y₂O₂S:Eu**, red),
copper/aluminum-activated zinc/cadmium sulfide (**ZnCdS:Cu,Al**, a green
formulation), and silver-activated zinc sulfide (**ZnS:Ag**, blue).
[Elze, §1.2.2](https://doi.org/10.1016/j.jneumeth.2010.06.018) cites **1.5–6 ms
to 10%** for P22 and notes that the late-time decay is not simply exponential.
The renderer adds a small residual of the previous linear-light trace per frame:
**0.7% red, 0.3% green, 0.2% blue**. These are chosen tail coefficients for a
short, red-biased afterglow at roughly 60 Hz, not a fit to the cited 10% times,
and not a claim that red always takes longest to reach 10%. Skipped frames
exponentiate the coefficients; frame zero and dimension changes discard history.

## Mask and faceplate

[EP0020909B1, §3](https://data.epo.org/publication-server/rest/v1.2/publication-dates/19821229/patents/EP0020909NWB1/document.html)
describes continuous grille slits, offset columns of short slots, and hexagonal
dot masks. [RCA's black-matrix patent](https://patents.google.com/patent/US3979630A/en)
describes non-reflective material between phosphors. Sony's
[GDM-FW900 specifications](https://www.sony.jp/cat/products/GDM-FW900/spec.html)
give **0.23–0.27 mm** as one measured-design pitch specification, not a
universal pitch.

The render target uses a **6 × 4 output-pixel** tile, not a millimeter-scale
model or the host panel's physical subpixels:

| Setting | Sampled geometry |
| --- | --- |
| Aperture Grille | Continuous vertical RGB stripes, one RGB repeat per three output columns. |
| Slot Mask | RGB stripes interrupted by darker bridges every fourth row; adjacent RGB groups are staggered by two rows. |
| Shadow Mask | Two-column gun groups offset on alternating rows with a checker of darker gaps to approximate dot triads. |

At full mask strength the stripes use gains **1.76** (selected gun) and
**0.62** (other guns), giving unit mean for each gun over an RGB repeat.
The slot's bridge gain is **0.55** and its open stripe gain is scaled by
**1.15**; the shadow mask's gap gain is **0.70**, its open positions scale by
**1.30**. This compensates for the sampled black matrix; it does not predict
absolute luminance or physical mask transmission. These gains are blended
with a neutral screen: at **52%** strength on Consumer TV, **58%** on PVM,
**62%** on Arcade and **40%** on Living Room. Existing saved mask strengths
are preserved; reselect a named preset to apply its new default.

[*Performance tests and quality control of cathode ray tube displays*](https://doi.org/10.1007/BF03167599)
describes glass scatter as a shallow, long point-spread tail; reported veiling
glare examples differ with the pattern (**0.35%** and **1.36%**). The current
Bloom setting adds a separable linear-light `[¼, ½, ¼]` halo at source
resolution, with gain `0.05 × bloom` (about **1.2%** on Consumer TV). Keeping
this contribution weak avoids obscuring the dark gaps. It is an image-space
proxy mixed into the trace, not a measured
faceplate point-spread function or an optical ray trace.
It captures near-feature light spread, not the full low-frequency glare tail.

## Interlace and the composite comb filter

In [SMPTE ST 170](https://pub.smpte.org/pub/st170/st0170-2004_stable2010.pdf),
525-line NTSC scans alternate lines at **59.94 fields/s** (2:1 interlace).
The filter shifts alternate fields by **−0.25 and +0.25 of a same-field line
pitch**, placing them half a pitch apart. Progressive frames do not shift.
This is spatial placement of the field supplied by the emulator; it does not
reconstruct an opposite field or simulate flyback and per-line scan times.

The signal stage is separate from the CRT. It models the SNES NTSC master clock
at about **21.477 MHz**, six samples per approximately **3.58 MHz** color-carrier
cycle. A nominal **1,364**-sample SNES line advances the phase by two samples
(**120°**). At one horizontal position, the previous, current and next lines
have phases 120° apart, whose complex carriers sum to zero. Their average
estimates luma where content repeats; the residual estimates chroma. The
decoder compares phase-matched neighboring samples (previous `n+2`, next
`n−2`) and fades to its one-dimensional separator at luma or chroma edges.
This is the SNES model's line-clock relationship, not the line-to-line phase
relationship of a generic broadcast NTSC receiver.

## CPU budget and validation limits

The voltage and output transfer functions use **256** and **4,096** entries
respectively. The Gaussian weights use **64** quantized current levels and
**three to twelve** vertical samples per input line, depending on render
height. The desktop's 3× texture keeps its three samples per line; a direct
8× render evaluates eight rather than interpolating a three-sample trace.
Curvature and convergence use bilinear sampling. Geometry is cached per
field. Large traces and targets
render independent row bands in parallel when worker threads are available;
the bands retain the same deterministic noise sequence. There is no
per-tube calibration, continuous raster timing, or host-panel optical model.
For a quantitative physical comparison, measure the intended tube's spot
profile at multiple drive levels, the three phosphor decays, mask pitch and
faceplate scatter. Gameplay captures show the model's rendered effects, not
agreement to those measurements.

The desktop renders the CRT at the pixel dimensions of the aspect-correct
game rectangle up to 850,000 pixels. Above that budget, it divides both
dimensions by the smallest whole number that fits, rounding down, then
centers the result enlarged by exactly that factor with nearest-neighbor
sampling. For example, a 1411 × 1080 game rectangle shades 705 × 540 pixels
and displays them at 1410 × 1080. The mask can look coarser at larger scales,
but each mask pixel covers an equal block of display pixels, avoiding the
moiré from fractional texture scaling. Headless captures retain their fixed
CRT output dimensions.

Consumer TV defaults to 3% curvature and 6% vignette. The curvature slider
can flatten the geometry completely without disabling the other CRT effects.
