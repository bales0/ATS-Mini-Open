#include "DxSolar.h"

#include <cassert>

int main()
{
  // Seasonal declination benchmarks and the UTC day boundary.
  const auto equinox = dx::sunPosition(365, 79, 12);
  const auto june = dx::sunPosition(365, 171, 12);
  const auto december = dx::sunPosition(365, 354, 12);
  assert(std::abs(equinox.latitude) < 1);
  assert(std::abs(june.latitude - 23.44) < 0.3);
  assert(std::abs(december.latitude + 23.44) < 0.3);
  assert(dx::solarSine({0, 0}, equinox) > 0.99);
  assert(dx::solarSine({0, 180000000}, equinox) < -0.99);
  assert(std::abs(dx::solarSine({0, 180000000}, equinox) -
                  dx::solarSine({0, -180000000}, equinox)) < 1e-10);
  assert(dx::nextSolarEvent({90000000, 0}, june).type == dx::SolarEvent::Type::PolarDay);
  assert(dx::nextSolarEvent({90000000, 0}, december).type == dx::SolarEvent::Type::PolarNight);
  const auto set = dx::nextSolarEvent({0, 0}, {0, 0});
  const auto rise = dx::nextSolarEvent({0, 180000000}, {0, 0});
  assert(set.type == dx::SolarEvent::Type::Set && set.minutes >= 362 && set.minutes <= 365);
  assert(rise.type == dx::SolarEvent::Type::Rise && rise.minutes >= 355 && rise.minutes <= 358);
  const auto before = dx::sunPosition(366, 365, 24);
  const auto after = dx::sunPosition(365, 0, 0);
  assert(std::abs(before.latitude - after.latitude) < 0.01);
  assert(std::abs(std::remainder(before.longitude - after.longitude, 360)) < 0.01);
  // Prague, 21 December 2026: 16:02 CET / 15:02 UTC (timeanddate.com).
  const auto prague = dx::nextSolarEvent({50080000, 14430000}, dx::sunPosition(365, 354, 12));
  assert(prague.type == dx::SolarEvent::Type::Set && std::abs(int(prague.minutes) - 182) <= 8);
}
