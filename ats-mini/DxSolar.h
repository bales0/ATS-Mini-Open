#pragma once

#include "DxFormat.h"

namespace dx {
constexpr double Degree = 0.017453292519943295;
struct SolarPosition { double latitude; double longitude; };

// NOAA fractional-year approximation. UTC input, geometric Sun centre, no refraction.
inline SolarPosition sunPosition(unsigned yearDays, unsigned dayOfYear, double utcHours)
{
  const double g = 360 * Degree / yearDays * (dayOfYear + (utcHours - 12) / 24);
  const double c = std::cos(g), s = std::sin(g), c2 = std::cos(2*g), s2 = std::sin(2*g);
  const double minutes = 229.18 * (0.000075 + 0.001868*c - 0.032077*s - 0.014615*c2 - 0.040849*s2);
  const double decl = 0.006918 - 0.399912*c + 0.070257*s - 0.006758*c2 + 0.000907*s2
                    - 0.002697*std::cos(3*g) + 0.00148*std::sin(3*g);
  return {decl / Degree, std::remainder(180 - 15*utcHours - minutes/4, 360)};
}

inline double solarSine(Location point, SolarPosition sun)
{
  const double lat = point.latitude * Degree / 1e6;
  const double decl = sun.latitude * Degree;
  const double angle = (point.longitude / 1e6 - sun.longitude) * Degree;
  return std::sin(lat) * std::sin(decl) + std::cos(lat) * std::cos(decl) * std::cos(angle);
}

struct SolarEvent {
  enum class Type { Rise, Set, PolarDay, PolarNight } type;
  unsigned minutes;
};

inline SolarEvent nextSolarEvent(Location point, SolarPosition sun)
{
  constexpr double horizon = -0.0145380805; // sin(-0.833 degrees)
  const double lat = point.latitude * Degree / 1e6, decl = sun.latitude * Degree;
  const double vertical = std::sin(lat) * std::sin(decl), horizontal = std::cos(lat) * std::cos(decl);
  if(vertical - horizontal >= horizon) return {SolarEvent::Type::PolarDay, 0};
  if(vertical + horizontal <= horizon) return {SolarEvent::Type::PolarNight, 0};
  const bool day = solarSine(point, sun) >= horizon;
  const double eventAngle = std::acos((horizon - vertical) / horizontal) / Degree;
  const double hourAngle = point.longitude / 1e6 - sun.longitude;
  const double degrees = std::fmod((day ? eventAngle : -eventAngle) - hourAngle + 720, 360);
  return {day ? SolarEvent::Type::Set : SolarEvent::Type::Rise, unsigned(std::lround(degrees * 4))};
}
} // namespace dx
