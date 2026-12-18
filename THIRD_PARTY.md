# Third-party material

## SDL2

The program links against [SDL2](https://www.libsdl.org/) for the window,
input and sound. The Windows release links it statically.

```
Copyright (C) 1997-2024 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

## DejaVu fonts

The interface draws text with the fonts already installed on the system
(Segoe UI, Tahoma and Consolas on Windows; DejaVu, Liberation or Noto on
Linux), read by the program's own TrueType renderer. No font files are
shipped.

If no usable system font is found, it falls back to the small bitmap fonts in
`src/font_data.inc`, rendered from DejaVu Sans, DejaVu Sans Bold and DejaVu
Sans Mono by `tools/make_font.py`. DejaVu changes
are in the public domain; the glyphs come from Bitstream Vera, under this
license:

```
Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is
a trademark of Bitstream, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license ("Fonts") and associated
documentation files (the "Font Software"), to reproduce and distribute the
Font Software, including without limitation the rights to use, copy, merge,
publish, distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to the
following conditions:

The above copyright and trademark notices and this permission notice shall
be included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional glyphs or characters may be added to the Fonts, only if the fonts
are renamed to names not containing either the words "Bitstream" or the word
"Vera".

This License becomes null and void to the extent applicable to Fonts or Font
Software that has been modified and is distributed under the "Bitstream
Vera" names.

The Font Software may be sold as part of a larger software package but no
copy of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING
ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE
FONT SOFTWARE.

Except as contained in this notice, the names of Gnome, the Gnome
Foundation, and Bitstream Inc., shall not be used in advertising or
otherwise to promote the sale, use or other dealings in this Font Software
without prior written authorization from the Gnome Foundation or Bitstream
Inc., respectively.
```

## Console data

Two small tables in the source are data from the console itself rather than
code: the 64-byte SPC700 boot ROM (`src/apu.cpp`) and the S-DSP's 512-entry
interpolation table (`src/dsp.cpp`). Every SNES emulator needs them, and they
are widely documented. The S-DD1 decompressor's state tables (`src/sdd1.cpp`)
are the chip's own constants, taken from nocash's fullsnes documentation.

The firmware of the NEC DSP chips and the Seta ST010/ST011 is not included.
It belongs to the chips' makers; see the README for where to put it.

## Test vectors

`tests/fetch_vectors.sh` downloads the
[SingleStepTests](https://github.com/SingleStepTests) 65816 and SPC700 files
(MIT licensed). They are not part of this repository.
