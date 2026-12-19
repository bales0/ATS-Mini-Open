#include "DxPropagation.h"

#include <algorithm>

namespace dx {
namespace {
const Sounding *nearest(const IonosondeData &data, uint32_t now, Location point,
                        double maxKm, double &kilometres)
{
  const Sounding *best = nullptr;
  kilometres = maxKm;
  for(unsigned i = 0; i < data.count && i < SoundingLimit; ++i)
  {
    const auto &station = data.stations[i];
    if(station.utc > now || now - station.utc > SoundingAge ||
       std::abs(double(station.location.latitude) - point.latitude) * (Degree * EarthRadiusKm / 1e6) > kilometres)
      continue;
    const auto distance = direction(point, station.location).kilometres;
    if(distance < kilometres)
    {
      kilometres = distance;
      best = &station;
    }
  }
  return best;
}

// Spherical thin-shell geometry. The projection at the shell is R(1-cos(a))+h.
double secant(double halfAngle, double height)
{
  const auto vertical = height + EarthRadiusKm * (1 - std::cos(halfAngle));
  return std::hypot(vertical, EarthRadiusKm * std::sin(halfAngle)) / vertical;
}

double virtualHeight(const Sounding &station)
{
  constexpr auto reference = 1500 / EarthRadiusKm;
  const auto ratio = station.muf3000 / station.fof2;
  double lower = EarthRadiusKm * (1 / std::cos(reference) - 1), upper = 650;
  if(!(ratio <= secant(reference, lower) && ratio >= secant(reference, upper))) return NAN;
  for(unsigned i = 0; i < 12; ++i)
  {
    const auto middle = (lower + upper) / 2;
    if(secant(reference, middle) > ratio) lower = middle;
    else upper = middle;
  }
  return (lower + upper) / 2;
}
}

PropagationEstimate estimatePropagation(const IonosondeData &data, uint32_t utc, Location from,
                                        Location to, bool longPath, SolarPosition sun)
{
  PropagationEstimate result;
  if(!utc || !from.valid() || !to.valid()) return result;
  double distance;
  if(const auto *local = nearest(data, utc, from, 400, distance))
  {
    result.localFof2 = local->fof2;
    result.localUtc = local->utc;
  }
  const auto route = direction(from, to);
  if(!std::isfinite(route.azimuth) && (longPath || route.kilometres >= 1)) return result;
  const auto azimuth = longPath ? std::fmod(route.azimuth + 180, 360) : route.azimuth;
  const auto length = longPath ? 2 * Pi * EarthRadiusKm - route.kilometres : route.kilometres;
  const auto hops = std::max(1u, unsigned(std::ceil(length / 3000)));
  const auto hopLength = length / hops;
  const auto halfAngle = hopLength / (2 * EarthRadiusKm);
  const auto horizon = EarthRadiusKm * (1 / std::cos(halfAngle) - 1);
  result.kilometres = length;
  result.azimuth = azimuth;
  result.hops = hops;
  for(unsigned i = 0; i < hops; ++i)
  {
    const auto point = length < 1 ? from : destination(from, azimuth, (i + 0.5) * hopLength);
    if(solarSine(point, sun) >= 0) ++result.sunlit;
    const auto *station = nearest(data, utc, point, 900, distance);
    if(!station) continue;
    const auto height = virtualHeight(*station);
    if(!std::isfinite(height)) continue;
    // Sensitivity envelope for assumed virtual height and spatial variation of foF2.
    const auto low = 0.9 * station->fof2 * secant(halfAngle, height + 50);
    const auto high = 1.1 * station->fof2 * secant(halfAngle, std::max(horizon, height - 50));
    result.lowerMuf = result.covered ? std::min(result.lowerMuf, float(low)) : low;
    result.upperMuf = result.covered ? std::min(result.upperMuf, float(high)) : high;
    result.oldest = result.covered ? std::min(result.oldest, station->utc) : station->utc;
    result.quality = result.covered ? std::min(result.quality, unsigned(station->quality)) : station->quality;
    result.farthestStationKm = std::max(result.farthestStationKm, float(distance));
    ++result.covered;
  }
  return result;
}
}
