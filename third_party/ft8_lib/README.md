# FT8 decoder source

The files under `common/`, `fft/` and `ft8/` are the receive-side subset of [kgoba/ft8_lib](https://github.com/kgoba/ft8_lib/tree/9fec6ca39886edbf96f4f5e71edc76da5074e871). Kārlis Goba's code is covered by the [MIT license](LICENSE). The FFT files carry Mark Borgerding's copyright and a BSD-3-Clause identifier. The [license text](fft/COPYING) comes from [Kiss FFT](https://github.com/mborgerding/kissfft/blob/de93ec32a1bed6360d6c37a71bea4d984394bb42/LICENSES/BSD-3-Clause).

Local changes handle allocation failure, reuse FFT scratch buffers, clear analysis history on reset, and allow time scaling for FT2 in `common/monitor.{c,h}`. The monitor stores waterfall magnitudes in PSRAM for Arduino ESP32 builds. `ft8/decode.c` validates symbol indexes before forming pointers and searches the complete FT4/FT2 slot. `ft8/message.c` writes the two-character acknowledgment prefix with portable C and uses fixed-width format specifiers for diagnostics. Line endings and trailing whitespace may be normalized. The Arduino build adapter in `dsp/AtsOpenDsp` includes these same sources.

The drift retry can retain normalized likelihoods for deferred LDPC decoding. The decoder can cancel between LDPC iterations and uses the existing CRC validation for completed attempts.
