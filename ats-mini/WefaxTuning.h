#pragma once

#include <cstdint>

namespace wefaxTuning {
constexpr int offsetHz = 1900;
constexpr int gridHalfHz = 14000;

enum class Polarity : uint8_t { Auto, Normal, Reverse };
constexpr bool reverse(Polarity polarity, int sideband)
{
  return polarity == Polarity::Auto ? sideband < 0 : polarity == Polarity::Reverse;
}

struct Dial {
  uint32_t hz = 0;
  uint16_t gridKhz = 0;
  int bfoHz = 0;
};

constexpr uint32_t nearestGrid(uint32_t hz, uint32_t low, uint32_t high)
{
  const auto rounded = ((uint64_t(hz) + gridHalfHz) / (2 * gridHalfHz)) * (2 * gridHalfHz);
  return rounded < low ? low : rounded > high ? high : uint32_t(rounded);
}

constexpr Dial plan(uint32_t nominal, uint32_t low, uint32_t high, int calibration,
                    int sideband, bool automatic)
{
  const int64_t effective = int64_t(nominal) - (automatic ? offsetHz * sideband : 0);
  if((sideband != 1 && sideband != -1) || effective <= 0 || effective < low || effective > high) return {};
  const auto grid = nearestGrid(uint32_t(effective), low, high) / 1000;
  const auto offset = effective - int64_t(grid) * 1000;
  const auto bfo = -(offset + calibration);
  if(!grid || grid > UINT16_MAX || offset < -gridHalfHz || offset > gridHalfHz || bfo < -16000 || bfo > 16000)
    return {};
  return {uint32_t(effective), uint16_t(grid), int(bfo)};
}
}
