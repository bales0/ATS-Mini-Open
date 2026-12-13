# Third-party notices

This repository is derived from [ESP32-SI4732 Radio ATS Mini v2.50](https://github.com/esp32-si4732/ats-mini/tree/8c33ad47d71a1fa05ae7cdacd26bd2438440aa54). Its MIT license and original project attributions are in [LICENSE](LICENSE) and [README](README.md).

The build profiles resolve PU2CLR SI4735, LovyanGFX, Async TCP, ESP Async WebServer and the Espressif Arduino core and SDK. Each retains its own terms. See [the dependency audit](docs/open/LICENSE_AUDIT.md) for exact versions, archive checksums, license locations and outstanding checks. The upstream SSB patch has a separate provenance notice in [patch_init.h](ats-mini/patch_init.h). The EiBi schedule is retrieved separately at runtime.

The host and ADC1_MOD FT decoders use the same receive-side subset of Karlis Goba's ft8_lib under MIT and Mark Borgerding's Kiss FFT under BSD-3-Clause. [Pinned source](https://github.com/kgoba/ft8_lib/tree/9fec6ca39886edbf96f4f5e71edc76da5074e871) · [MIT](third_party/ft8_lib/LICENSE) · [BSD-3-Clause](third_party/ft8_lib/fft/COPYING) · [Local changes](third_party/ft8_lib/README.md)

The optional WSPR command runs the user's external [WSJT-X wsprd](https://github.com/WSJTX/wsjtx/tree/v3.0.2/lib/wsprd) executable in a separate process. The repository includes the command adapter and links to the upstream WSPR and FT2 reference recordings.

The R7 receivers use channel-code parameters and wire alphabets for interoperability. The references are [JS8Call](https://github.com/js8call/js8call/blob/main/lib/js8/genjs8.f90), [WSJT-X 3.0.2](https://github.com/WSJTX/wsjtx/tree/v3.0.2/lib), the [JTTY design at WSJT-X 3.2.0-rc1](https://github.com/WSJTX/wsjtx/blob/v3.2.0-rc1/lib/jtty/jtty_design.md), the [IZ8BLY MFSK Varicode](https://www.qsl.net/zl1bpu/MFSK/Varicode.htm), the [DominoEX description](https://www.qsl.net/zl1bpu/MFSK/Technical.htm) and [Fldigi interoperability tables](https://github.com/w1hkj/fldigi). The firmware implements its own receive logic and uses the existing Kiss FFT. Reference audio and tools are used separately for comparison.

The embedded JS8 dictionary is derived from the [MIT release of JSC](https://github.com/js8call/jsc/tree/657a6eceb7af9aca816d1350aac12a473fbf0343). The packed data retains all original wire indices and is covered by the [JSC MIT notice](third_party/jsc/LICENSE). The optional maintenance tool `scripts/generate-js8-dictionary.py` reproduces the checked-in table from `jsc_map.cpp` at that revision.

The Diamond Radio and Extended Edition repositories served as documented feature references. This project carries their links and attribution.

The internet radio diagnostic uses only the core `minimp3.h` from [minimp3 at a01e51e](https://github.com/lieff/minimp3/tree/a01e51e230b58a27f234b60ceece2e76f501f517) under [CC0-1.0](third_party/minimp3/LICENSE). Its source SHA-256 is `d7a8c371adca8bd4000b08b5b99767747739a49a4431d0f36f7cdb6f04652a43`.
