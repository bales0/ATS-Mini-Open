#pragma once

#include "DxIonosonde.h"
#include "DxSolar.h"

namespace dx {
struct PropagationTarget { const char *name; Location location; };
inline constexpr PropagationTarget PropagationTargets[] = {
  {"Berlin", {52520000, 13405000}}, {"Boston", {42360000, -71059000}},
  {"Sao Paulo", {-23550000, -46630000}}, {"Nairobi", {-1286000, 36817000}},
  {"Singapore", {1352000, 103820000}}, {"Sydney", {-33868000, 151209000}}
};
inline constexpr unsigned PropagationTargetCount = sizeof(PropagationTargets) / sizeof(*PropagationTargets);

struct PropagationEstimate {
  float kilometres{}, azimuth = NAN, lowerMuf{}, upperMuf{}, localFof2{}, farthestStationKm{};
  uint32_t oldest{}, localUtc{};
  unsigned hops{}, covered{}, sunlit{}, quality{};
};

PropagationEstimate estimatePropagation(const IonosondeData &data, uint32_t utc, Location from,
                                        Location to, bool longPath, SolarPosition sun);
}
