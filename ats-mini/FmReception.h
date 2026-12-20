#pragma once

#include <cstdint>
#include <atomic>

enum class FmReception : std::uint8_t { Ccir, Oirt, Both };
extern std::atomic<FmReception> fmReception;

struct FmReceiveRange {
  std::uint32_t low, high;
  constexpr bool contains(std::uint32_t hz) const { return hz >= low && hz <= high; }
};

inline constexpr FmReceiveRange fmRange(bool oirt)
{
  return oirt ? FmReceiveRange{65800000, 74000000} : FmReceiveRange{87500000, 108000000};
}

// Display coordinates keep both ranges linear and replace the unreceivable interval with a small gap.
struct FmScaleAxis {
  FmReception mode;
  std::uint32_t gap;

  constexpr bool includes(bool oirt) const {
    return mode != (oirt ? FmReception::Ccir : FmReception::Oirt);
  }
  constexpr std::uint32_t low() const { return fmRange(includes(true)).low; }
  constexpr std::uint32_t high() const { return fmRange(!includes(false)).high; }
  constexpr std::uint32_t position(std::uint32_t hz) const {
    if(hz <= low()) return 0;
    if(hz > high()) hz = high();
    if(mode != FmReception::Both) return hz - low();
    const auto oirt = fmRange(true);
    const auto ccir = fmRange(false);
    if(hz <= oirt.high) return hz - oirt.low;
    const auto next = oirt.high - oirt.low + gap;
    if(hz >= ccir.low) return next + hz - ccir.low;
    return hz - oirt.high < ccir.low - hz ? next - gap : next;
  }
};

inline bool fmBandEnabled(bool oirt)
{
  return fmReception != (oirt ? FmReception::Ccir : FmReception::Oirt);
}

inline bool fmCanTune(std::uint32_t hz)
{
  return (fmBandEnabled(false) && fmRange(false).contains(hz)) ||
         (fmBandEnabled(true) && fmRange(true).contains(hz));
}

inline std::uint32_t nearestFmFrequency(std::uint32_t hz)
{
  if(fmCanTune(hz)) return hz;
  const auto ccir = fmRange(false);
  const auto oirt = fmRange(true);
  if(!fmBandEnabled(true)) return hz < ccir.low ? ccir.low : ccir.high;
  if(!fmBandEnabled(false)) return hz < oirt.low ? oirt.low : oirt.high;
  if(hz <= oirt.low) return oirt.low;
  if(hz >= ccir.high) return ccir.high;
  return hz - oirt.high < ccir.low - hz ? oirt.high : ccir.low;
}
