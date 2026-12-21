# Radio font sources and verification

The generated supplement derives Latin accents from the original LovyanGFX 1.3.0
GLCD Font0, TFT_eSPI Font2 and Font4 bitmaps. ASCII rendering calls the original
font objects. The supplemental bitmap data is generated separately for each role.

`xorg-6x13.txt` is the subset of the public-domain X.Org 6x13 bitmap needed for
additional glyphs, including Greek and Cyrillic. Its original notice is
“Public domain font. Share and enjoy.” The input was `6x13.bdf` from
[font-misc-misc 1.1.3](https://xorg.freedesktop.org/releases/individual/font/font-misc-misc-1.1.3.tar.xz),
archive SHA-256 `79abe361f58bb21ade9f565898e486300ce1cc621d5285bec26e14b6a8618fed`.
The original file identifies the Unicode extension maintained by Markus Kuhn.

From the repository root, regenerate with the LovyanGFX version obtained by
the project's normal PlatformIO build.

```powershell
py -3 tools/fonts/generate.py --lovyangfx .pio/libdeps/universal-n8r2/LovyanGFX --atlas build/unicode-fonts/atlas
```

The optional `--extract-xorg-bdf` argument rebuilds the pinned subset from the
original file. The firmware build consumes the checked-in
`ats-mini/RadioFontGlyphs.inc` directly.

The optional verifier uses LovyanGFX sprites with its SDL2 desktop backend and
the repository's ICY parser. With GCC, Ninja and SDL2 available, run from the
repository root. Set `CMAKE_PREFIX_PATH` to the SDL2 development package if
CMake cannot locate it.

```powershell
cmake -S tools/fonts -B build/font-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/font-check
build/font-check/verify_fonts.exe build/font-check/atlas
```

The verifier creates representative host renders of the original roles, the
efont roles and the Unicode roles using sample text. The executable has no
`.exe` suffix on Unix. This verification project is separate from the
PlatformIO and Arduino firmware builds.

## Preserved upstream notices

Adafruit_GFX ORIGINAL LIBRARY LICENSE:

Software License Agreement (BSD License)

Copyright (c) 2012 Adafruit Industries.  All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

- Redistributions of source code must retain the above copyright notice,
  this list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.


TFT_eSPI ORIGINAL LIBRARY LICENSE:
Software License Agreement (FreeBSD License)

Copyright (c) 2020 Bodmer (https://github.com/Bodmer)

All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

The views and conclusions contained in the software and documentation are those
of the authors and should not be interpreted as representing official policies,
either expressed or implied, of the FreeBSD Project.
